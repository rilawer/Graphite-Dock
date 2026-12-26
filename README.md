# Graphite Dock for Windows 11

**0.29.2 · Windows 11 x64 · C++20**

A native desktop dock for Windows 11 with live window previews and media controls. This development snapshot is distributed as source code.

## Features

- Pin and rearrange apps, switch between open windows and restore supported tray apps.
- Position the dock on any screen edge and adjust hiding, spacing and animations.
- Choose a dock theme, icon style and interface accent.
- Right-click an assigned player to view artwork and control its Windows media session.

## Build and run

Install Visual Studio 2022 or Build Tools with **Desktop development with C++**, the Windows SDK with C++/WinRT and CMake 3.24 or newer.

1. Clone the repository or extract the source archive.
2. Run `BUILD.cmd` from the project root. It builds Release x64 and runs CTest.
3. Exit any previous instance from the tray. Launch `build-windows\Release\GraphiteDock.exe`.

## Development status

The full 0.29.2 source tree is being prepared for upload. This repository currently contains bootstrap files only. Do not expect it to build until the source tree is uploaded.

## Credits and licensing

Original copyright notices and applicable licenses must be preserved in the full source distribution. External icon packs are optional and have their own licensing terms.
