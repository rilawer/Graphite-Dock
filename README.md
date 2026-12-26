# Graphite Dock for Windows 11

**0.29.3 · Windows 11 x64 · C++20**

A native desktop dock for Windows 11 with live window previews and media controls. 

## Install

Open [Windows builds](https://github.com/rilawer/Graphite-Dock/actions/workflows/windows.yml), select a successful main build and download the Windows x64 artifact while signed in. Extract the artifact and run `GraphiteDock-Setup.exe`. The English and Russian installer supports per-user installation, optional startup and a desktop shortcut. Close the dock from the tray before upgrades. Uninstalling keeps the user profile.

For installation-free use, extract `GraphiteDock-Portable.zip` and launch GraphiteDock.exe. Both packages share the Windows user profile. The binaries are unsigned. SHA256SUMS.txt lists checksums for both files.

## Build packages

With the build tools below and Inno Setup 6.3 or later in the 6.x series including Russian messages, run `PACKAGE.cmd`. Packages are written to `dist`. Keep the staging folder `stage` free before packaging. The MSVC runtime is linked statically.

[Руководство на русском](docs/GUIDE.ru.md) · [Roadmap](ROADMAP.md)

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

Keep the resource folders beside the executable. Settings and pinned apps live in `%LOCALAPPDATA%\GraphiteDock\config`. Files in `windows/config` are starter templates.

## Testing

The Windows workflow builds the app and runs 13 tests. Validate live thumbnails, media controls and display scaling on an interactive Windows desktop. To run the portable logic tests on other platforms with a C++20 compiler, use

```sh
cmake -S windows -B build-tests -DCMAKE_BUILD_TYPE=Release
cmake --build build-tests --parallel
ctest --test-dir build-tests --output-on-failure
```

## Credits and licensing

See [AUTHORS](AUTHORS) and [COPYRIGHT](COPYRIGHT) for copyright and attribution notices. The included license texts are [GPL v3](COPYING) and [LGPL v2.1](COPYING.LGPL2.1). External icon packs are optional and have their own licensing terms.

## Existing profiles

For an existing compatible profile, exit both dock applications, disable startup in the previous application, and run `powershell -NoProfile -ExecutionPolicy Bypass -File .\MIGRATE-PROFILE.ps1` before the first launch. The script copies the profile without overwriting an existing destination. Enable startup in Graphite Dock afterwards if desired.
