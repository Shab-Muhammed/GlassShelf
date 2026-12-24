<p align="center"><img src="logo.png" width="128" alt="Glass Shelf logo"></p>

# Glass Shelf

A small slide-out shelf for Windows 10 and 11. Park files and folders on it, then drag them out where you need them.

Written in C++20 with Win32 and Direct2D. No framework or runtime to install.

## Features

- Opens with **Ctrl+Alt+S**, from the tray icon, or by dragging files to the screen edge
- Files and folders you copy are added automatically (can be turned off)
- Select several items with Ctrl+click and drag them out together
- Hold Shift as you start dragging to allow a move instead of only a copy
- Remove one item with ×, or clear the whole shelf
- Optional start with Windows, asked once on first launch
- Frosted-glass panel that follows the light or dark app theme

## Use

Run `GlassShelf.exe`. Click outside the panel to close it. Right-click the tray icon for options or to exit.

Items dropped on the shelf are also copied to the clipboard. The shelf stores file locations, not copies of the files, and the list is cleared when the app exits.

## Settings

Optionally, create `GlassShelf.ini` beside the exe:

```ini
[shelf]
mods=3   ; hotkey modifiers: Alt=1, Ctrl=2, Shift=4, Win=8 (add them up)
vk=83    ; virtual-key code, 83 = S
left=0   ; 1 puts the shelf on the left edge
```

Comments are shown for explanation. Leave them out of the real file.

## Build

With Visual Studio 2022 and CMake:

```sh
cmake -B build
cmake --build build --config Release
```

With MinGW-w64:

```sh
windres app.rc app.o
g++ -std=c++20 -Os -s -static -mwindows -municode -DUNICODE -D_UNICODE -DNOMINMAX main.cpp app.o -o GlassShelf.exe -ldwmapi -ld2d1 -ldwrite -lole32 -lshell32 -luser32 -ladvapi32 -lgdi32 -luuid
```

## Credits

Inspired by file-shelf apps such as Yoink and Dropover.
