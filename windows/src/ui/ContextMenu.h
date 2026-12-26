#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include "PopupRules.h"

struct DarkDockMenuEntry {
    UINT command{};
    std::wstring text;
    bool enabled{true};
    bool separator{};
    const wchar_t* glyph=L"";
    std::vector<DarkDockMenuEntry> children{};
    bool danger{};
};
struct PopupAnchor {
    RECT area{};
    popup::Side side=popup::Side::Above;
};
UINT TrackDarkDockMenu(HWND owner,PopupAnchor anchor,const std::vector<DarkDockMenuEntry>& entries,
                       const std::wstring& title,HICON icon=nullptr);
void ShowDockLabel(HWND owner,PopupAnchor anchor,std::uint64_t id,const std::wstring& text);
void HideDockLabel(bool immediate=false);
