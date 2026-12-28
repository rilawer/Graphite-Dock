#pragma once
#include <windows.h>
#include <shellapi.h>
#include <string_view>

namespace tray {
enum class Handler { Other, Qt, Electron };
inline Handler handler(HWND window,UINT id) {
    wchar_t buffer[256]{};
    if(!GetClassNameW(window,buffer,256)) return Handler::Other;
    const std::wstring_view cls(buffer);
    if(cls==L"Electron_NotifyIconHostWindow") return Handler::Electron;
    if(id==0 && (cls.starts_with(L"Qt") || cls==L"TrayIconMessageWindowClass") &&
       cls.find(L"TrayIconMessageWindowClass")!=cls.npos) return Handler::Qt;
    return Handler::Other;
}
// Formats implemented by Qt's qwindowssystemtrayicon.cpp (version 4)
// and Electron's notify_icon_host.cc (legacy notification format).
inline bool dispatch(HWND window,DWORD pid,UINT id,POINT point,bool menu,bool twice) {
    DWORD current{};
    if(!window || !pid || !GetWindowThreadProcessId(window,&current) || current!=pid) return false;
    switch(handler(window,id)) {
    case Handler::Qt: {
        auto coords=MAKEWPARAM(point.x,point.y);
        auto event=menu?WM_CONTEXTMENU:twice?WM_LBUTTONDBLCLK:NIN_SELECT;
        if(!PostMessageW(window,WM_APP+101,coords,MAKELPARAM(event,id))) return false;
        if(twice && !menu) PostMessageW(window,WM_APP+101,coords,MAKELPARAM(NIN_SELECT,id));
        return true;
    }
    case Handler::Electron:
        return PostMessageW(window,WM_APP+1,id,menu?WM_RBUTTONDOWN:twice?WM_LBUTTONDBLCLK:WM_LBUTTONDOWN)!=FALSE;
    default:return false;
    }
}
}
