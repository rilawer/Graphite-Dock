#pragma once
#include <windows.h>
namespace tray {
inline constexpr UINT requestNative=WM_APP+0x49;
void sync(HWND dock,bool visible,const RECT& dockRect);
void close();
}
