#pragma once
#include <windows.h>
namespace tray {
inline constexpr UINT requestNative=WM_APP+0x49;
void sync(HWND dock,bool visible,const RECT& dockRect);
void close();
void remember(HWND frame,DWORD pid);
bool isFullscreen();
bool corner(POINT p);
void tick(bool smart,bool automatic,bool full);
void prepare(const wchar_t* directory);
bool prepared();
void cancelPreparation();
}
