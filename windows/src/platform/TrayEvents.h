#pragma once
#include "platform/TraySource.h"
#include <algorithm>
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
inline const char* handlerName(Handler kind) {
    return kind==Handler::Electron?"electron":kind==Handler::Qt?"qt":"shell";
}
inline bool liveOwner(HWND window,DWORD pid) {
    DWORD current{};
    return window && pid && GetWindowThreadProcessId(window,&current) && current==pid;
}

// Restrict tracking to transient menus. A normal Settings window must stay
// under the application's control even when it opens in the same process.
inline bool transientMenu(HWND window,DWORD pid) {
    if(!liveOwner(window,pid) || !IsWindowVisible(window) || IsIconic(window)) return false;
    wchar_t buffer[256]{};
    if(!GetClassNameW(window,buffer,256)) return false;
    const std::wstring_view cls(buffer);
    const auto style=GetWindowLongPtrW(window,GWL_STYLE);
    const auto ex=GetWindowLongPtrW(window,GWL_EXSTYLE);
    return cls==L"#32768" ||
        ((style&WS_POPUP) && !(style&(WS_CAPTION|WS_THICKFRAME|WS_CHILD)) && !(ex&WS_EX_APPWINDOW) &&
         ((cls.starts_with(L"Qt") && cls.find(L"Popup")!=cls.npos) ||
          cls.starts_with(L"Chrome_WidgetWin_") || cls.starts_with(L"WindowsForms10.") ||
          cls==L"SDL_app" || cls==L"SDL_WindowClass" || cls==L"vguiPopupWindow" ||
          cls==L"CefBrowserWindow")));
}
// Enumerate once per sample even for applications with many renderers.
// A popup already present at the time of the click cannot confirm delivery.
inline HWND probeMenu(const MenuTargets& targets,POINT origin,std::vector<HWND>* initial=nullptr) {
    if(targets.processes.empty()) return nullptr;
    struct Probe {const MenuTargets& targets;POINT where;HWND hit;std::vector<HWND>* initial;};
    Probe state{targets,origin,nullptr,initial};
    EnumWindows([](HWND window,LPARAM data)->BOOL {
        auto& p=*reinterpret_cast<Probe*>(data);
        auto& t=p.targets;
        DWORD pid{};
        GetWindowThreadProcessId(window,&pid);
        if(std::find(t.processes.begin(),t.processes.end(),pid)==t.processes.end() ||
           !transientMenu(window,pid)) return TRUE;
        if(p.initial) {
            try {p.initial->push_back(window);} catch(...) {return FALSE;}
            return TRUE;
        }
        if(std::find(t.previous.begin(),t.previous.end(),window)!=t.previous.end()) return TRUE;
        RECT r{},common{};
        if(GetWindowRect(window,&r) && !IsRectEmpty(&r)) {
            const int pad=MulDiv(72,GetDpiForWindow(window),96);
            InflateRect(&r,pad,pad);
            if(PtInRect(&r,p.where) || IntersectRect(&common,&t.anchor,&r)) {
                p.hit=window;return FALSE;
            }
        }
        return TRUE;
    },reinterpret_cast<LPARAM>(&state));
    return state.hit;
}
inline HWND findMenu(DWORD pid,POINT origin) {
    MenuTargets t;
    if(pid) t.processes.push_back(pid);
    return probeMenu(t,origin);
}
inline HWND modalOwner(DWORD pid) {
    GUITHREADINFO info{sizeof(info)};
    if(pid && GetGUIThreadInfo(0,&info) && (info.flags&GUI_INMENUMODE) &&
       liveOwner(info.hwndMenuOwner,pid)) return info.hwndMenuOwner;
    return nullptr;
}

// Formats implemented by Qt's qwindowssystemtrayicon.cpp (version 4)
// and Electron's notify_icon_host.cc (legacy notification format).
inline bool dispatch(HWND window,DWORD pid,UINT id,POINT point,bool menu,bool twice) {
    if(!liveOwner(window,pid)) return false;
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
