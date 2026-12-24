#include <windows.h>
#include <windowsx.h>
#include <shlobj.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <string>
#include <vector>
using Microsoft::WRL::ComPtr;

struct Item { std::wstring path; bool folder, selected, isText = false; };   // for text items, path holds the text
static std::vector<Item> items;
static HWND wnd;
static HHOOK hook;
static ComPtr<ID2D1Factory> d2d;
static ComPtr<IDWriteFactory> dw;
static ComPtr<ID2D1HwndRenderTarget> rt;
static ComPtr<IDWriteTextFormat> fTitle, fName, fSmall, fChip;
static float scale = 1, slide = 0, tint = 1;
static bool wantOpen, dark, dragging, pressed, dropping, overClear;
static int hover = -1, scroll = 0, edgeLeft = 0;
static POINT downAt, hookDown;
static RECT home;
constexpr UINT WM_TRAY = WM_APP + 1, WM_DISMISS = WM_APP + 2;
constexpr float HEAD = 56, ROW = 52, FOOT = 52;

static float Width() { RECT r; GetClientRect(wnd, &r); return r.right / scale; }
static float Height() { RECT r; GetClientRect(wnd, &r); return r.bottom / scale; }
static int Visible() { return std::max(1, int((Height() - HEAD - FOOT) / ROW)); }
static void Redraw() { InvalidateRect(wnd, nullptr, FALSE); }

static const wchar_t* RUN_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

static bool AutoStart() {
    return RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, L"GlassShelf", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

static void SetAutoStart(bool on) {
    LSTATUS r;
    if (on) {
        wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(exe) + L"\"";
        r = RegSetKeyValueW(HKEY_CURRENT_USER, RUN_KEY, L"GlassShelf", REG_SZ, cmd.c_str(), DWORD((cmd.size() + 1) * sizeof(wchar_t)));
    } else r = RegDeleteKeyValueW(HKEY_CURRENT_USER, RUN_KEY, L"GlassShelf");
    if (r != ERROR_SUCCESS)
        MessageBoxW(nullptr, L"Windows did not allow the startup setting to change.", L"GlassShelf", MB_ICONWARNING);
}

// Asks once, on the first launch. If already allowed, keeps the path current after the exe moves.
static void AskAutoStart() {
    if (AutoStart()) { SetAutoStart(true); return; }
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\GlassShelf", L"AskedAutoStart", RRF_RT_REG_DWORD, nullptr, nullptr, nullptr) == ERROR_SUCCESS) return;
    int answer = MessageBoxW(nullptr, L"Start GlassShelf automatically when you sign in to Windows?\n\nYou can change this later from the tray icon.",
                             L"GlassShelf", MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND);
    if (answer == IDYES) SetAutoStart(true);
    DWORD asked = 1;
    RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\GlassShelf", L"AskedAutoStart", REG_DWORD, &asked, sizeof asked);
}

static void Glass() {
    DWORD light = 1, size = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    dark = !light;
    BOOL d = dark; DwmSetWindowAttribute(wnd, 20, &d, sizeof d);
    int round = 2; DwmSetWindowAttribute(wnd, 33, &round, sizeof round);
    MARGINS m{-1, -1, -1, -1}; DwmExtendFrameIntoClientArea(wnd, &m);
    int acrylic = 3;
    if (SUCCEEDED(DwmSetWindowAttribute(wnd, 38, &acrylic, sizeof acrylic))) { tint = .45f; return; }
    struct Accent { int state, flags; DWORD color; int anim; } a{3, 0, 0, 0};
    struct Data { int attr; void* p; SIZE_T size; } data{19, &a, sizeof a};
    using Fn = BOOL(WINAPI*)(HWND, Data*);
    auto set = (Fn)GetProcAddress(GetModuleHandleW(L"user32"), "SetWindowCompositionAttribute");
    tint = (set && set(wnd, &data)) ? .72f : 1.f;
}

static void Text(const std::wstring& s, IDWriteTextFormat* f, D2D1_RECT_F r, ID2D1Brush* b) {
    rt->DrawText(s.c_str(), (UINT32)s.size(), f, r, b, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

static void Paint() {
    if (!rt) {
        RECT r; GetClientRect(wnd, &r);
        d2d->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 0, 0, D2D1_RENDER_TARGET_USAGE_GDI_COMPATIBLE),
            D2D1::HwndRenderTargetProperties(wnd, D2D1::SizeU(r.right, r.bottom)), &rt);
        if (!rt) return;
        rt->SetDpi(96 * scale, 96 * scale);
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }
    float w = Width(), h = Height();
    ComPtr<ID2D1SolidColorBrush> b;
    rt->BeginDraw();
    const UINT32 EDGE = dark ? 0x5FE3C0 : 0x12957A;   // the green of a real glass edge
    rt->Clear(dark ? D2D1::ColorF(0x0E2229, tint) : D2D1::ColorF(0xEDF6F4, tint));
    rt->CreateSolidColorBrush(D2D1::ColorF(0), &b);
    auto ink = [&](float a) { b->SetColor(D2D1::ColorF(dark ? 0xF0FAF9 : 0x10303A, a)); return b.Get(); };
    auto col = [&](UINT32 c, float a = 1) { b->SetColor(D2D1::ColorF(c, a)); return b.Get(); };
    auto box = [&](float l, float t, float r, float bt, float rad, ID2D1Brush* br) {
        rt->FillRoundedRectangle({{l, t, r, bt}, rad, rad}, br);
    };
    auto centred = [&](const wchar_t* s, IDWriteTextFormat* f, float top, float a) {
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        Text(s, f, {12, top, w - 12, top + 22}, ink(a));
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    };
    // The logo (a G whose crossbar is a shelf), taken from the exe's icon; used by the header and the empty state.
    ComPtr<ID2D1GdiInteropRenderTarget> gdi;
    auto art = [&](float x, float y, float size) {
        HDC dc;
        if (FAILED(rt.As(&gdi)) || FAILED(gdi->GetDC(D2D1_DC_INITIALIZE_MODE_COPY, &dc))) return;
        int px = int(size * scale);
        HICON icon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, px, px, 0);
        DrawIconEx(dc, int(x * scale), int(y * scale), icon, px, px, 0, nullptr, DI_NORMAL);
        DestroyIcon(icon);
        gdi->ReleaseDC(nullptr);
    };
    art(16, 14, 32);
    Text(L"GlassShelf", fTitle.Get(), {58, 8, w - 12, 36}, ink(1));
    Text(std::to_wstring(items.size()) + (items.size() == 1 ? L" item" : L" items"),
         fSmall.Get(), {58, 33, w - 12, HEAD}, ink(.6f));
    if (items.empty()) {
        float mid = h * .40f;
        art(w / 2 - 48, mid - 90, 96);
        centred(L"Drop files or text here", fName.Get(), mid + 30, .95f);
        centred(L"Drag them out again when you need them", fSmall.Get(), mid + 54, .55f);
    }
    for (int i = scroll; i < (int)items.size() && i < scroll + Visible(); ++i) {
        const Item& it = items[i];
        float y = HEAD + (i - scroll) * ROW;
        if (it.selected) box(8, y + 3, w - 8, y + ROW - 4, 8, col(EDGE, .22f));
        else if (hover == i) box(8, y + 3, w - 8, y + ROW - 4, 8, ink(.07f));
        box(12, y + ROW - 3, w - 12, y + ROW - 1.5f, .75f, col(EDGE, it.selected || hover == i ? .9f : .28f));
        auto slash = it.path.find_last_of(L'\\');
        std::wstring name = it.path.substr(slash + 1), dir = it.path.substr(0, slash);
        auto dot = name.find_last_of(L'.');
        std::wstring ext = (it.folder || dot == std::wstring::npos) ? L"" : name.substr(dot + 1, 4);
        const UINT32 hues[] = {0x3B78C9, 0x2E8B72, 0x8A62B8, 0xB0663A, 0xB34C6B};
        UINT sum = 0; for (wchar_t c : ext) sum += towlower(c);
        if (it.isText) {
            name = it.path.substr(0, 200);
            for (auto& c : name) if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
            dir = L"Text, " + std::to_wstring(it.path.size()) + L" characters";
            box(22, y + 8, 48, y + 42, 4, col(hues[1]));
            Text(L"Aa", fChip.Get(), {20, y + 17, 50, y + 35}, col(0xFFFFFF));
        } else if (it.folder) {
            box(20, y + 11, 35, y + 22, 3, col(0xF2B246));
            box(20, y + 16, 50, y + 40, 4, b.Get());
        } else {
            box(22, y + 8, 48, y + 42, 4, col(hues[sum % 5]));
            box(39, y + 8, 48, y + 17, 2, col(0xFFFFFF, .45f));
            Text(ext, fChip.Get(), {20, y + 24, 50, y + 40}, col(0xFFFFFF));
        }
        Text(name, fName.Get(), {62, y + 7, w - 40, y + 27}, ink(1));
        Text(dir, fSmall.Get(), {62, y + 27, w - 40, y + 45}, ink(.55f));
        if (hover == i) {
            box(w - 36, y + 13, w - 12, y + 37, 12, ink(.12f));
            Text(L"\u00D7", fName.Get(), {w - 28.5f, y + 14, w - 10, y + 38}, ink(.9f));
        }
    }
    if ((int)items.size() > Visible()) {   // scroll position
        float track = Visible() * ROW, len = track * Visible() / items.size();
        float top = HEAD + track * scroll / items.size();
        box(w - 5, top, w - 2, top + len, 1.5f, ink(.3f));
    }
    if (!items.empty()) {
        if (overClear) box(12, h - 44, w - 12, h - 12, 8, col(0xE5636B, .28f));
        else box(12, h - 44, w - 12, h - 12, 8, ink(.08f));
        Text(L"Clear GlassShelf", fChip.Get(), {12, h - 36, w - 12, h - 14}, ink(.9f));
    } else centred(L"Ctrl+click selects several", fSmall.Get(), h - 36, .4f);
    if (dropping) rt->DrawRoundedRectangle({{5, 5, w - 5, h - 5}, 8, 8}, col(EDGE), 2);
    else rt->DrawRoundedRectangle({{.5f, .5f, w - .5f, h - .5f}, 8, 8}, ink(.16f), 1);
    if (rt->EndDraw() == D2DERR_RECREATE_TARGET) rt.Reset();
}

static void CopyToClipboard(const std::vector<std::wstring>& paths) {
    std::wstring list;
    for (auto& p : paths) { list += p; list += L'\0'; }
    list += L'\0';
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + list.size() * sizeof(wchar_t));
    if (!g) return;
    auto df = (DROPFILES*)GlobalLock(g);
    df->pFiles = sizeof(DROPFILES); df->fWide = TRUE;
    memcpy(df + 1, list.data(), list.size() * sizeof(wchar_t));
    GlobalUnlock(g);
    if (!OpenClipboard(wnd)) { GlobalFree(g); return; }
    EmptyClipboard();
    if (!SetClipboardData(CF_HDROP, g)) GlobalFree(g);
    CloseClipboard();
}

static void CopyText(const std::wstring& s) {
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * sizeof(wchar_t));
    if (!g) return;
    memcpy(GlobalLock(g), s.c_str(), (s.size() + 1) * sizeof(wchar_t));
    GlobalUnlock(g);
    if (!OpenClipboard(wnd)) { GlobalFree(g); return; }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
    CloseClipboard();
}

static void AddText(const std::wstring& s) {
    if (s.empty()) return;
    bool dup = std::any_of(items.begin(), items.end(), [&](const Item& x) { return x.isText && x.path == s; });
    if (!dup) items.push_back({s, false, false, true});
    CopyText(s);
}

static std::vector<std::wstring> AddFiles(HDROP h) {
    std::vector<std::wstring> batch;
    for (UINT i = 0, n = DragQueryFileW(h, ~0u, nullptr, 0); i < n; ++i) {
        std::wstring p(DragQueryFileW(h, i, nullptr, 0), L'\0');
        DragQueryFileW(h, i, p.data(), (UINT)p.size() + 1);
        batch.push_back(p);
        bool dup = std::any_of(items.begin(), items.end(), [&](const Item& x) { return !_wcsicmp(x.path.c_str(), p.c_str()); });
        DWORD a = GetFileAttributesW(p.c_str());
        if (!dup) items.push_back({p, a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY), false});
    }
    return batch;
}

static bool WatchCopies() {
    DWORD on = 1, size = sizeof on;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\GlassShelf", L"AddCopied", RRF_RT_REG_DWORD, nullptr, &on, &size);
    return on != 0;
}

// Screenshots arrive on the clipboard as a bitmap, not a file, so save them as PNG first.
static void SaveShot(IWICImagingFactory* wic, IWICBitmap* bmp) {
    PWSTR pics = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &pics))) { CoTaskMemFree(pics); return; }
    std::wstring dir = std::wstring(pics) + L"\\GlassShelf";
    CoTaskMemFree(pics);
    CreateDirectoryW(dir.c_str(), nullptr);
    SYSTEMTIME t; GetLocalTime(&t);
    wchar_t name[64];
    swprintf(name, 64, L"\\Screenshot %04d-%02d-%02d %02d%02d%02d-%03d.png", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    std::wstring path = dir + name;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))
        || FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc))
        || FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache))
        || FAILED(enc->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr))
        || FAILED(frame->WriteSource(bmp, nullptr)) || FAILED(frame->Commit()) || FAILED(enc->Commit())) return;
    items.push_back({path, false, false});
}

static void AddCopiedFiles() {
    if (!WatchCopies() || GetClipboardOwner() == wnd) return;
    bool files = IsClipboardFormatAvailable(CF_HDROP);
    // Images copied from web pages and documents carry HTML too; screenshots do not.
    bool shot = !files && IsClipboardFormatAvailable(CF_BITMAP) && !IsClipboardFormatAvailable(RegisterClipboardFormatW(L"HTML Format"));
    if (!files && !shot) return;
    for (int tries = 0; !OpenClipboard(wnd); ++tries) { if (tries == 5) return; Sleep(20); }
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> bmp;
    if (files) {
        // Skip Cut (Ctrl+X): those files are about to move, so their paths would go stale.
        bool cut = false;
        if (HANDLE e = GetClipboardData(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT)))
            if (auto v = (DWORD*)GlobalLock(e)) { cut = (*v & DROPEFFECT_MOVE) != 0; GlobalUnlock(e); }
        if (!cut)
            if (HANDLE h = GetClipboardData(CF_HDROP)) AddFiles((HDROP)h);
    } else {
        // Some tools set the clipboard twice for one capture.
        static ULONGLONG last = 0;
        ULONGLONG now = GetTickCount64();
        HBITMAP h = (HBITMAP)GetClipboardData(CF_BITMAP);
        if (h && now - last > 1000
            && SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))
            && SUCCEEDED(wic->CreateBitmapFromHBITMAP(h, nullptr, WICBitmapIgnoreAlpha, &bmp))) last = now;
    }
    CloseClipboard();
    if (bmp) SaveShot(wic.Get(), bmp.Get());
    Redraw();
}

static void Open(bool open);

// Lets Windows keep drawing the dragged file's preview while it is over the shelf.
static ComPtr<IDropTargetHelper> helper;

struct DropTarget : IDropTarget {
    HRESULT __stdcall QueryInterface(REFIID id, void** out) override {
        if (id == IID_IUnknown || id == IID_IDropTarget) { *out = this; return S_OK; }
        *out = nullptr; return E_NOINTERFACE;
    }
    ULONG __stdcall AddRef() override { return 2; }
    ULONG __stdcall Release() override { return 1; }
    static DWORD Effect(DWORD allowed) { return dragging ? DROPEFFECT_NONE : (allowed & DROPEFFECT_COPY); }
    HRESULT __stdcall DragEnter(IDataObject* d, DWORD, POINTL pt, DWORD* e) override {
        FORMATETC f{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        FORMATETC t{CF_UNICODETEXT, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        ok = d->QueryGetData(&f) == S_OK || d->QueryGetData(&t) == S_OK;
        *e = ok ? Effect(*e) : DROPEFFECT_NONE; dropping = *e != DROPEFFECT_NONE; if (dropping) Open(true); Redraw();
        POINT p{pt.x, pt.y};
        if (helper) helper->DragEnter(WindowFromPoint(p), d, &p, *e);
        return S_OK;
    }
    HRESULT __stdcall DragOver(DWORD, POINTL pt, DWORD* e) override {
        *e = ok ? Effect(*e) : DROPEFFECT_NONE;
        POINT p{pt.x, pt.y};
        if (helper) helper->DragOver(&p, *e);
        return S_OK;
    }
    HRESULT __stdcall DragLeave() override { if (helper) helper->DragLeave(); dropping = false; Redraw(); return S_OK; }
    HRESULT __stdcall Drop_(IDataObject* d) {
        FORMATETC f{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM m{};
        if (FAILED(d->GetData(&f, &m))) {
            f.cfFormat = CF_UNICODETEXT;
            if (FAILED(d->GetData(&f, &m))) return S_OK;
            if (auto p = (const wchar_t*)GlobalLock(m.hGlobal)) {
                AddText(std::wstring(p, wcsnlen(p, GlobalSize(m.hGlobal) / sizeof(wchar_t))));
                GlobalUnlock(m.hGlobal);
            }
            ReleaseStgMedium(&m);
            Redraw(); return S_OK;
        }
        auto batch = AddFiles((HDROP)m.hGlobal);
        ReleaseStgMedium(&m);
        CopyToClipboard(batch); Redraw(); return S_OK;
    }
    HRESULT __stdcall Drop(IDataObject* d, DWORD, POINTL pt, DWORD* e) override {
        dropping = false; Redraw(); *e = Effect(*e);
        POINT p{pt.x, pt.y};
        if (helper) helper->Drop(d, &p, *e);
        return *e ? Drop_(d) : S_OK;
    }
    bool ok = false;
};
static DropTarget dropTarget;

static void DragOut() {
    std::vector<PIDLIST_ABSOLUTE> ids;
    for (auto& it : items) {
        PIDLIST_ABSOLUTE id;
        if (it.selected && !it.isText && SUCCEEDED(SHParseDisplayName(it.path.c_str(), nullptr, &id, 0, nullptr))) ids.push_back(id);
    }
    ComPtr<IShellItemArray> arr;
    ComPtr<IDataObject> data;
    if (!ids.empty() && SUCCEEDED(SHCreateShellItemArrayFromIDLists((UINT)ids.size(), (PCIDLIST_ABSOLUTE_ARRAY)ids.data(), &arr))
        && SUCCEEDED(arr->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data)))) {
        DWORD effect = 0, allowed = DROPEFFECT_COPY;
        if (GetKeyState(VK_SHIFT) < 0) allowed |= DROPEFFECT_MOVE;
        dragging = true;
        SHDoDragDrop(wnd, data.Get(), nullptr, allowed, &effect);
        dragging = false;
    }
    // Only text selected: drag it out as text.
    std::wstring joined;
    for (auto& it : items)
        if (it.selected && it.isText) { if (!joined.empty()) joined += L"\r\n"; joined += it.path; }
    ComPtr<IDataObject> text;
    if (ids.empty() && !joined.empty() && SUCCEEDED(SHCreateDataObject(nullptr, 0, nullptr, nullptr, IID_PPV_ARGS(&text)))) {
        FORMATETC f{CF_UNICODETEXT, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM m{TYMED_HGLOBAL};
        m.hGlobal = GlobalAlloc(GMEM_MOVEABLE, (joined.size() + 1) * sizeof(wchar_t));
        if (m.hGlobal) {
            memcpy(GlobalLock(m.hGlobal), joined.c_str(), (joined.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(m.hGlobal);
            if (FAILED(text->SetData(&f, &m, TRUE))) GlobalFree(m.hGlobal);
            else {
                DWORD effect = 0;
                dragging = true;
                SHDoDragDrop(wnd, text.Get(), nullptr, DROPEFFECT_COPY, &effect);
                dragging = false;
            }
        }
    }
    for (auto id : ids) CoTaskMemFree(id);
    std::erase_if(items, [](const Item& x) { return !x.isText && GetFileAttributesW(x.path.c_str()) == INVALID_FILE_ATTRIBUTES; });
    Redraw();
}

static LRESULT CALLBACK Mouse(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION) {
        POINT p = ((MSLLHOOKSTRUCT*)lp)->pt;
        if (wp == WM_LBUTTONDOWN) hookDown = p;
        if (wp == WM_LBUTTONUP) {
            RECT r; GetWindowRect(wnd, &r);
            // A drag that starts outside is someone dragging files in, so only a click dismisses.
            if (!PtInRect(&r, p) && !PtInRect(&r, hookDown) && abs(p.x - hookDown.x) <= GetSystemMetrics(SM_CXDRAG)
                && abs(p.y - hookDown.y) <= GetSystemMetrics(SM_CYDRAG))
                PostMessageW(wnd, WM_DISMISS, 0, 0);
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

static void Open(bool open) {
    if (open && !wantOpen && slide == 0) {
        POINT c; GetCursorPos(&c);
        MONITORINFO mi{sizeof mi};
        GetMonitorInfoW(MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST), &mi);
        RECT a = mi.rcWork;
        SetWindowPos(wnd, nullptr, a.left, a.top, 100, 100, SWP_NOACTIVATE | SWP_NOZORDER);
        scale = GetDpiForWindow(wnd) / 96.f;
        int w = int(280 * scale), gap = int(8 * scale);
        // Short and vertically centred, so it does not cover a window's title-bar buttons.
        int ht = std::min(int(400 * scale), int(a.bottom - a.top) - int(96 * scale));
        int top = a.top + (int(a.bottom - a.top) - ht) / 2;
        home = {edgeLeft ? a.left + gap : a.right - w - gap, top, 0, top + ht};
        home.right = home.left + w;
        Glass();
        SetWindowPos(wnd, HWND_TOPMOST, edgeLeft ? a.left - w : a.right, home.top, w, home.bottom - home.top, SWP_NOACTIVATE);
        rt.Reset();
        ShowWindow(wnd, SW_SHOWNOACTIVATE);
        SendMessageW(wnd, WM_NCACTIVATE, TRUE, 0);
    }
    wantOpen = open;
    if (open && !hook) hook = SetWindowsHookExW(WH_MOUSE_LL, Mouse, GetModuleHandleW(nullptr), 0);
    if (!open && hook) { UnhookWindowsHookEx(hook); hook = nullptr; }
    SetTimer(wnd, 1, 10, nullptr);
}

static int RowAt(float y) {
    int i = scroll + int((y - HEAD) / ROW);
    return (y >= HEAD && y < HEAD + Visible() * ROW && i < (int)items.size()) ? i : -1;
}

// Invisible strips on each screen's edge: dragging files onto one opens the shelf.
static std::vector<HWND> edges;

static BOOL CALLBACK AddEdge(HMONITOR mon, HDC, LPRECT, LPARAM) {
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(mon, &mi);
    RECT a = mi.rcWork;
    int skip = (a.bottom - a.top) / 6;   // leave the top corner free for the close button
    HWND e = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"GlassShelfEdge", L"", WS_POPUP,
                             edgeLeft ? a.left : a.right - 3, a.top + skip, 3, a.bottom - a.top - skip, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!e) return TRUE;
    SetLayeredWindowAttributes(e, 0, 1, LWA_ALPHA);
    RegisterDragDrop(e, &dropTarget);
    ShowWindow(e, SW_SHOWNOACTIVATE);
    edges.push_back(e);
    return TRUE;
}

static void MakeEdges() {
    for (HWND e : edges) { RevokeDragDrop(e); DestroyWindow(e); }
    edges.clear();
    EnumDisplayMonitors(nullptr, nullptr, AddEdge, 0);
}

static LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    float x = GET_X_LPARAM(lp) / scale, y = GET_Y_LPARAM(lp) / scale;
    switch (msg) {
    case WM_NCCALCSIZE: if (wp) return 0; break;
    case WM_NCHITTEST: return HTCLIENT;
    case WM_NCACTIVATE: return DefWindowProcW(h, msg, TRUE, lp);
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); Paint(); EndPaint(h, &ps); return 0; }
    case WM_CLIPBOARDUPDATE: AddCopiedFiles(); return 0;
    case WM_DISPLAYCHANGE: MakeEdges(); return 0;
    case WM_SETTINGCHANGE: if (wp == SPI_SETWORKAREA) MakeEdges(); break;
    case WM_HOTKEY: Open(!wantOpen); return 0;
    case WM_DISMISS: Open(false); return 0;
    case WM_TIMER: {
        slide = std::clamp(slide + (wantOpen ? .0625f : -.0625f), 0.f, 1.f);
        float e = 1 - (1 - slide) * (1 - slide);
        int w = home.right - home.left, off = int((1 - e) * (w + 8 * scale));
        SetWindowPos(h, nullptr, home.left + (edgeLeft ? -off : off), home.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (slide == (wantOpen ? 1.f : 0.f)) {
            KillTimer(h, 1);
            if (!wantOpen) { ShowWindow(h, SW_HIDE); rt.Reset(); }
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int i = RowAt(y);
        if (y > Height() - 44) { items.clear(); items.shrink_to_fit(); scroll = 0; hover = -1; }
        else if (i >= 0 && x > Width() - 36) { items.erase(items.begin() + i); hover = -1; scroll = std::min(scroll, std::max(0, (int)items.size() - 1)); }
        else if (i >= 0) {
            if (wp & MK_CONTROL) items[i].selected = !items[i].selected;
            else if (!items[i].selected) for (int k = 0; k < (int)items.size(); ++k) items[k].selected = k == i;
            pressed = true; downAt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}; SetCapture(h);
        }
        Redraw(); return 0;
    }
    case WM_MOUSEMOVE: {
        if (pressed && (abs(GET_X_LPARAM(lp) - downAt.x) > GetSystemMetrics(SM_CXDRAG) || abs(GET_Y_LPARAM(lp) - downAt.y) > GetSystemMetrics(SM_CYDRAG))) {
            pressed = false; ReleaseCapture(); DragOut(); return 0;
        }
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0}; TrackMouseEvent(&t);
        bool c = y > Height() - 44;
        if (RowAt(y) != hover || c != overClear) { hover = RowAt(y); overClear = c; Redraw(); }
        return 0;
    }
    case WM_LBUTTONUP: pressed = false; ReleaseCapture(); return 0;
    case WM_MOUSELEAVE: hover = -1; overClear = false; Redraw(); return 0;
    case WM_MOUSEWHEEL:
        scroll = std::clamp(scroll - GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA, 0, std::max(0, (int)items.size() - Visible()));
        Redraw(); return 0;
    case WM_TRAY:
        if (LOWORD(lp) == WM_LBUTTONUP) Open(true);
        if (LOWORD(lp) == WM_RBUTTONUP) {
            HMENU m = CreatePopupMenu();
            AppendMenuW(m, MF_STRING, 1, L"Show GlassShelf");
            AppendMenuW(m, MF_STRING | (AutoStart() ? MF_CHECKED : 0), 3, L"Start with Windows");
            AppendMenuW(m, MF_STRING | (WatchCopies() ? MF_CHECKED : 0), 4, L"Add copied files");
            AppendMenuW(m, MF_STRING, 2, L"Exit");
            POINT p; GetCursorPos(&p); SetForegroundWindow(h);
            int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, h, nullptr);
            DestroyMenu(m);
            if (c == 1) Open(true);
            if (c == 2) DestroyWindow(h);
            if (c == 3) SetAutoStart(!AutoStart());
            if (c == 4) {
                DWORD on = !WatchCopies();
                RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\GlassShelf", L"AddCopied", REG_DWORD, &on, sizeof on);
            }
        }
        return 0;
    case WM_DESTROY: if (hook) UnhookWindowsHookEx(hook); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    CreateMutexW(nullptr, FALSE, L"Local\\GlassShelf");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(OleInitialize(nullptr))) return 1;
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf());
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)dw.GetAddressOf());
    auto font = [](float size, DWRITE_FONT_WEIGHT weight, ComPtr<IDWriteTextFormat>& f) {
        dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &f);
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    };
    font(22, DWRITE_FONT_WEIGHT_BLACK, fTitle); font(14, DWRITE_FONT_WEIGHT_NORMAL, fName);
    font(12, DWRITE_FONT_WEIGHT_NORMAL, fSmall); font(11, DWRITE_FONT_WEIGHT_SEMI_BOLD, fChip);
    fChip->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);

    WNDCLASSW wc{}; wc.lpfnWndProc = Proc; wc.hInstance = inst; wc.lpszClassName = L"GlassShelf";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassW(&wc);
    wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, wc.lpszClassName, L"GlassShelf",
                          WS_POPUP | WS_THICKFRAME, 0, 0, 340, 600, nullptr, nullptr, inst, nullptr);
    CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&helper));
    RegisterDragDrop(wnd, &dropTarget);

    // Optional GlassShelf.ini beside the exe: [shelf] mods= vk= left=
    wchar_t ini[MAX_PATH]; GetModuleFileNameW(nullptr, ini, MAX_PATH);
    std::wstring cfg = ini; cfg.replace(cfg.find_last_of(L'.'), std::wstring::npos, L".ini");
    UINT mods = GetPrivateProfileIntW(L"shelf", L"mods", MOD_CONTROL | MOD_ALT, cfg.c_str());
    UINT vk = GetPrivateProfileIntW(L"shelf", L"vk", 'S', cfg.c_str());
    edgeLeft = GetPrivateProfileIntW(L"shelf", L"left", 0, cfg.c_str());

    NOTIFYICONDATAW n{sizeof n}; n.hWnd = wnd; n.uID = 1; n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    n.uCallbackMessage = WM_TRAY; n.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED); wcscpy_s(n.szTip, L"GlassShelf");
    Shell_NotifyIconW(NIM_ADD, &n);
    if (!RegisterHotKey(wnd, 1, mods | MOD_NOREPEAT, vk))
        MessageBoxW(nullptr, L"The hotkey is in use by another app. Change it in GlassShelf.ini, or open GlassShelf from the tray.", L"GlassShelf", MB_ICONWARNING);

    WNDCLASSW ec{}; ec.lpfnWndProc = DefWindowProcW; ec.hInstance = inst; ec.lpszClassName = L"GlassShelfEdge";
    RegisterClassW(&ec);
    MakeEdges();
    AddClipboardFormatListener(wnd);
    AskAutoStart();

    for (MSG m; GetMessageW(&m, nullptr, 0, 0) > 0;) { TranslateMessage(&m); DispatchMessageW(&m); }
    Shell_NotifyIconW(NIM_DELETE, &n);
    RevokeDragDrop(wnd);
    helper.Reset(); rt.Reset(); d2d.Reset(); dw.Reset();
    OleUninitialize();
    return 0;
}
