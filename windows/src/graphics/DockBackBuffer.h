#pragma once
#include <windows.h>
struct DockBackBuffer {
    DockBackBuffer() = default;
    DockBackBuffer(const DockBackBuffer&) = delete;
    DockBackBuffer& operator=(const DockBackBuffer&) = delete;
    ~DockBackBuffer() { reset(); }
    void reset() noexcept;
    bool ensure(int w, int h);
    HDC screenDc{};
    HDC memoryDc{};
    HBITMAP bitmap{};
    HGDIOBJ originalBitmap{};
    void* pixels{};
    int width{};
    int height{};
};
