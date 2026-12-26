#include "DockBackBuffer.h"
void DockBackBuffer::reset() noexcept {
    if (memoryDc && originalBitmap) {
        SelectObject(memoryDc, originalBitmap);
    }
    if (bitmap) DeleteObject(bitmap);
    if (memoryDc) DeleteDC(memoryDc);
    if (screenDc) ReleaseDC(nullptr, screenDc);
    screenDc = memoryDc = nullptr;
    originalBitmap = nullptr;
    bitmap = nullptr;
    pixels = nullptr;
    width = height = 0;
}

bool DockBackBuffer::ensure(int w, int h) {
    if (w <= 0 || h <= 0) return false;
    if (memoryDc && bitmap &&
        width == w && height == h) return true;

    if (!screenDc) {
        screenDc = GetDC(nullptr);
        if (!screenDc) return false;
    }
    if (!memoryDc) {
        memoryDc = CreateCompatibleDC(screenDc);
        if (!memoryDc) {
            ReleaseDC(nullptr, screenDc);
            screenDc = nullptr;
            return false;
        }
    }

    if (bitmap) {
        if (originalBitmap) SelectObject(memoryDc, originalBitmap);
        DeleteObject(bitmap);
        bitmap = nullptr;
        pixels = nullptr;
    }

    BITMAPINFO bitmapInfo{};
    bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmapInfo.bmiHeader.biWidth = w;
    bitmapInfo.bmiHeader.biHeight = -h;
    bitmapInfo.bmiHeader.biPlanes = 1;
    bitmapInfo.bmiHeader.biBitCount = 32;
    bitmapInfo.bmiHeader.biCompression = BI_RGB;

    bitmap = CreateDIBSection(screenDc, &bitmapInfo,
        DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!bitmap || !pixels) {
        if (bitmap) DeleteObject(bitmap);
        bitmap = nullptr;
        pixels = nullptr;
        return false;
    }

    const HGDIOBJ previous = SelectObject(memoryDc, bitmap);
    if (!previous || previous == HGDI_ERROR) {
        DeleteObject(bitmap);
        bitmap = nullptr;
        pixels = nullptr;
        return false;
    }
    if (!originalBitmap) originalBitmap = previous;

    width = w;
    height = h;
    return true;
}

