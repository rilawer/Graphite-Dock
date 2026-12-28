#pragma once
#include <windows.h>

namespace activation {
// WS_MINIMIZE can remain set after a frame has been hidden in the tray.
// An ordinary minimized window still has WS_VISIBLE.
inline bool hasDockWindow(HWND window) noexcept {
    return window && IsWindowVisible(window) != FALSE;
}

inline bool hasPreviewFrame(HWND window) noexcept {
    if (!hasDockWindow(window)) return false;
    // Windows can park minimized frames off screen with a tiny rectangle.
    if (IsIconic(window)) return true;
    RECT bounds{};
    return GetWindowRect(window,&bounds) && bounds.right-bounds.left>=120 && bounds.bottom-bounds.top>=80;
}

inline bool requestClose(HWND window) noexcept {
    // Let the application handle the title bar's Close command, including
    // save prompts, cancellation and its own minimize-to-tray preference.
    return hasDockWindow(window) && PostMessageW(window, WM_SYSCOMMAND, SC_CLOSE, 0) != FALSE;
}
}
