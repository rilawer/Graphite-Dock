#pragma once
#include <windows.h>
#include "ui/TrayOptions.h"
namespace tray {
inline constexpr UINT requestFlyout=WM_APP+0x4c;
inline constexpr UINT requestNative=WM_APP+0x49;
void sync(HWND dock,bool visible,const RECT& dockRect);
void close();
void remember(HWND frame,DWORD pid);
bool isFullscreen();
bool corner(POINT p);
inline constexpr UINT requestSettings=WM_APP+0x4a,requestMenu=WM_APP+0x4b;
void tick(bool full,bool menu);
RECT visibleBar();
bool popupShown(HWND w);
void bindFrameTimer(HANDLE timer,unsigned hz);
void advanceFrame();
void setIcon(HICON icon);
void refresh();
void configure(Options next);
void prepare(const wchar_t* directory);
bool prepared();
void cancelPreparation();
}
