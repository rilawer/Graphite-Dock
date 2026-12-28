#include "activation/ActivationService.h"
#include "activation/WindowLifecycle.h"
#include <iostream>

namespace {
int commands = 0;
bool cancelClose = false;

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_SYSCOMMAND && (wParam & 0xFFF0) == SC_CLOSE) {
        ++commands;
        if (!cancelClose) ShowWindow(hwnd, SW_HIDE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool dispatchClose(HWND frame) {
    if (!activation::requestClose(frame)) return false;
    MSG msg{};
    if (!PeekMessageW(&msg, frame, WM_SYSCOMMAND, WM_SYSCOMMAND, PM_REMOVE)) return false;
    DispatchMessageW(&msg);
    return true;
}

int test(HWND frame) {
    wchar_t image[32768]{};
    if (!GetModuleFileNameW(nullptr, image, 32768)) return 3;
    ShowWindow(frame, SW_SHOWNOACTIVATE);
    cancelClose = true;
    if (!dispatchClose(frame) || commands != 1 || !activation::hasDockWindow(frame)) return 4;
    cancelClose = false;
    ShowWindow(frame, SW_SHOWMINNOACTIVE);
    if (!IsIconic(frame) || !activation::hasPreviewFrame(frame)) return 5;
    if (!dispatchClose(frame) || commands != 2 || activation::hasDockWindow(frame)) return 6;
    if (activation::hasPreviewFrame(frame) || activation::requestClose(frame)) return 7;
    // The fallback path is empty so success requires restoring this exact HWND.
    if (!activation::enqueue({42, L"", image, frame, GetCurrentProcessId()})) return 8;
    const auto end = GetTickCount64() + 4000;
    while (GetTickCount64() < end) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == activation::completed) {
                return msg.wParam == 42 && msg.lParam == static_cast<LPARAM>(activation::Result::Restored)
                       && activation::hasDockWindow(frame) && !IsIconic(frame) ? 0 : 9;
            }
            DispatchMessageW(&msg);
        }
        Sleep(1);
    }
    return 10;
}
}

int main() {
    WNDCLASSW cls{};
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpfnWndProc = WindowProc;
    cls.lpszClassName = L"GraphiteDockCloseTest";
    if (!RegisterClassW(&cls)) return 1;
    HWND frame = CreateWindowExW(0, cls.lpszClassName, L"Graphite tray test", WS_OVERLAPPEDWINDOW,
        50, 50, 360, 240, nullptr, nullptr, cls.hInstance, nullptr);
    if (!frame || !activation::start(frame)) return 2;
    const int status = test(frame);
    activation::stop();
    DestroyWindow(frame);
    std::cout << "Close and restore status " << status << '\n';
    return status;
}
