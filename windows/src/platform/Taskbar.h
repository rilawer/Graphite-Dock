#pragma once
#include <windows.h>
#include <string>

namespace taskbar {
inline constexpr wchar_t argument[]=L"--taskbar-guard=";
inline constexpr UINT_PTR timer=7;
inline constexpr int toggleKey=0x3040;
inline constexpr DWORD emergency=11;
int guard(const wchar_t* parentId);
bool restoreNative();
bool enable(HWND dock,bool startVisible=false);
void disable();
void reveal(bool show);
void recheck();
bool enabled();
bool revealed();
bool hidden();
DWORD health();
}
