#pragma once
#include <windows.h>
#include <dwmapi.h>

// A separate DWM backdrop keeps the layered icon bitmap fully transparent.
// The dock stays above this non-activating surface in the topmost band.
class GlassPanel {
    HWND window{};
    RECT last{};
    int lastRadius=-1;
    bool unsupported{};
    static LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
        if (msg == WM_NCHITTEST) return HTTRANSPARENT;
        if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        if (msg == WM_ERASEBKGND) return 1;
        return DefWindowProcW(hwnd, msg, w, l);
    }
    bool create() {
        WNDCLASSW cls{};
        cls.lpfnWndProc = Proc;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = L"GraphiteDockAcrylic";
        if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW |
            WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP, cls.lpszClassName, L"", WS_POPUP,
            0, 0, 1, 1, nullptr, nullptr, cls.hInstance, nullptr);
        if (!window) return false;
        // Numeric DWM constants keep builds with an older Windows SDK working.
        const MARGINS full{-1,-1,-1,-1};
        // A no-activate popup otherwise inherits the light DWM backdrop.
        // Fall back to the renderer's dark tint if dark acrylic is unavailable.
        const BOOL dark = TRUE;
        const int transientWindow = 3; // DWMSBT_TRANSIENTWINDOW
        const int roundCorners = 2;
        const DWORD noBorder = 0xfffffffeu;
        if (FAILED(DwmSetWindowAttribute(window, 20, &dark, sizeof(dark))) ||
            FAILED(DwmExtendFrameIntoClientArea(window, &full)) ||
            FAILED(DwmSetWindowAttribute(window, 38, &transientWindow, sizeof(transientWindow)))) {
            destroy();
            return false;
        }
        DwmSetWindowAttribute(window, 33, &roundCorners, sizeof(roundCorners));
        DwmSetWindowAttribute(window, 34, &noBorder, sizeof(noBorder));
        return true;
    }
public:
    void hide() {
        if (window && IsWindowVisible(window)) ShowWindow(window, SW_HIDE);
    }
    void destroy() {
        if (window) DestroyWindow(window);
        window = nullptr;
    }
    void sync(HWND dock, RECT bounds, bool enabled,int radius) {
        if (!enabled || unsupported || IsRectEmpty(&bounds)) { hide(); return; }
        if (!window && !create()) { unsupported = true; return; }
        const int w=bounds.right-bounds.left,h=bounds.bottom-bounds.top;
        const bool resized=w!=last.right-last.left || h!=last.bottom-last.top;
        if(radius!=lastRadius || (radius>=0 && resized)) {
            const int corners=radius<0?2:1;
            DwmSetWindowAttribute(window,33,&corners,sizeof(corners));
            if(radius>0) {
                HRGN shape=CreateRoundRectRgn(0,0,w+1,h+1,2*radius,2*radius);
                if(shape && !SetWindowRgn(window,shape,TRUE)) DeleteObject(shape);
            } else SetWindowRgn(window,nullptr,TRUE);
            lastRadius=radius;
        }
        if (IsWindowVisible(window) && EqualRect(&bounds, &last) &&
            GetWindow(dock, GW_HWNDNEXT) == window) return;
        last = bounds;
        SetWindowPos(window, dock, bounds.left, bounds.top, bounds.right-bounds.left,
            bounds.bottom-bounds.top, SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);
    }
};
