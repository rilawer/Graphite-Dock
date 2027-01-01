# Graphite Dock for Windows 11

**0.33.0 · Windows 11 x64 · C++20**

A native desktop dock for Windows 11 with live window previews and media controls. 

Version 0.33.0 adds three independent presets for the dock and its right-click menus. Choose **Панель** or **Меню ПКМ** in Settings to customize gradients, glass reflections, contrast and geometry. Use **Проверить меню** for a safe preview. Existing profiles still load. See the [Russian guide](docs/GUIDE.ru.md) for limitations and diagnostics.

## Taskbar replacement (experimental)

In the Russian settings, choose **Общие → Заменить панель задач Windows → Применить**. The option is off by default. Only the primary taskbar is affected. Explorer continues to run. Graphite temporarily reclaims the inset matching the hidden primary taskbar. By default the dock hides on overlap. The tray stays above ordinary windows and hides during detected fullscreen sessions. Choose **Трей** to change its size, spacing, appearance, motion, topmost state and auto-hide. Move to the bottom-right screen corner to reveal an auto-hidden tray. **Поведение → Отображение** controls the dock and optional space reservation.

- Click the Graphite Dock icon to open settings or right-click it for the menu, including restart and exit. Drag it to the chevron to move it to the overflow grid.
- Graphite Tray appears at the bottom right and refreshes in the background. Hover for names, click to invoke, right-click for the context menu and use the chevron for more icons.
- The chevron stays visible even when Explorer returns no icons. Graphite checks before hiding Windows and tries an optional undocumented Explorer interface, live shell checks against notification settings and UI Automation. Windows builds and individual apps may expose only some icons or actions. Right-click the chevron for manual access to Windows. Failed actions keep Graphite visible. Drag onto the chevron to toggle visibility or onto another icon to reorder. Volume, network, input language, microphone activity, date and time appear alongside the icons.
- Press **Ctrl+Alt+T** to toggle the native Windows taskbar and tray. Use the same shortcut again after using the tray. The dock context menu also offers this action.
- Press **Ctrl+Alt+F11** to restore the taskbar and turn replacement off. A second GraphiteDock.exe process handles emergency recovery independently of the dock UI. Exiting the dock normally restores the taskbar while keeping your preference for the next launch.
- If both processes were stopped, use the Start menu recovery shortcut or run `GraphiteDock.exe --restore-taskbar`. Details and limitations are in the [Russian guide](docs/GUIDE.ru.md).

Tray callbacks for recognized Qt and Electron owners follow [Qt](https://github.com/qt/qtbase/blob/dev/src/plugins/platforms/windows/qwindowssystemtrayicon.cpp) and [Electron](https://github.com/electron/electron/blob/main/shell/browser/ui/win/notify_icon_host.cc). Other applications use the shell accessibility path. Disable both always-on-top and auto-hide for overlap-only hiding.

## Install

Open [Windows builds](https://github.com/rilawer/Graphite-Dock/actions/workflows/windows.yml), select a successful main build and download the Windows x64 artifact while signed in. Extract the artifact and run `GraphiteDock-Setup.exe`. The English and Russian installer supports per-user installation, optional startup and a desktop shortcut. Close the dock from the tray before upgrades. Uninstalling keeps the user profile.

For installation-free use, extract `GraphiteDock-Portable.zip` and launch GraphiteDock.exe. Both packages share the Windows user profile. The binaries are unsigned. SHA256SUMS.txt lists checksums for both files.

## Build packages

With the build tools below and Inno Setup 6.3 or later in the 6.x series including Russian messages, run `PACKAGE.cmd`. Packages are written to `dist`. Keep the staging folder `stage` free before packaging. The MSVC runtime is linked statically.

[Руководство на русском](docs/GUIDE.ru.md) · [Roadmap](ROADMAP.md)

## Features

- Hover for previews of open and minimized windows. Click a group to choose a window. Clicking a group keeps the picker open until selection, Escape or an outside click. Hover previews include a travel area between the icon and the cards. Some apps restrict live thumbnails.
- Use **Открыть в новом окне** in an app menu to request another window. Single-instance applications can reuse the existing window.
- Pin and rearrange apps and restore supported tray apps.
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

The Windows workflow builds the app and runs 18 tests. TrayPanelTest renders synthetic icons at 96, 120, 144 and 192 DPI. The separate Tray-Render-Tests artifact contains premultiplied BGRA frames with pixel dimensions in each filename. Validate live thumbnails, media controls and display scaling on an interactive Windows desktop. To run the portable logic tests on other platforms with a C++20 compiler, use

```sh
cmake -S windows -B build-tests -DCMAKE_BUILD_TYPE=Release
cmake --build build-tests --parallel
ctest --test-dir build-tests --output-on-failure
```

## License

See the included license files for applicable terms and notices.

## Existing profiles

For an existing compatible profile, exit both dock applications, disable startup in the previous application, and run `powershell -NoProfile -ExecutionPolicy Bypass -File .\MIGRATE-PROFILE.ps1` before the first launch. The script copies the profile without overwriting an existing destination. Enable startup in Graphite Dock afterwards if desired.
