#pragma once
#include "platform/TrayEvents.h"
#include "ui/PopupRules.h"

namespace tray {
// Only reposition a newly opened, standard Win32 menu from this click's
// shell/notification process. Never send commands to a device or menu item.
inline HWND newDeviceMenu(const MenuTargets& targets) {
    struct Probe {
        const MenuTargets& targets;
        HWND match{};
    } state{targets};
    EnumWindows([](HWND window,LPARAM data)->BOOL {
        auto& p=*reinterpret_cast<Probe*>(data);
        DWORD pid{};
        GetWindowThreadProcessId(window,&pid);
        auto& allowed=p.targets.processes;
        auto& old=p.targets.previous;
        if(!pid || std::find(allowed.begin(),allowed.end(),pid)==allowed.end() ||
           std::find(old.begin(),old.end(),window)!=old.end() || !IsWindowVisible(window)) return TRUE;
        wchar_t cls[64]{};
        if(!GetClassNameW(window,cls,64) || wcscmp(cls,L"#32768")) return TRUE;
        RECT rect{};
        if(!GetWindowRect(window,&rect) || IsRectEmpty(&rect)) return TRUE;
        if(p.match) {p.match=nullptr;return FALSE;}
        p.match=window;
        return TRUE;
    },reinterpret_cast<LPARAM>(&state));
    return state.match;
}
inline bool positionDeviceMenu(HWND menu,RECT cell,int gap) {
    MONITORINFO info{sizeof(info)};
    RECT r{};
    if(IsRectEmpty(&cell) || !GetWindowRect(menu,&r) || IsRectEmpty(&r) ||
       !GetMonitorInfoW(MonitorFromRect(&cell,MONITOR_DEFAULTTONEAREST),&info)) return false;
    const auto& work=info.rcMonitor;
    auto toRect=[](RECT a){return popup::Rect{a.left,a.top,a.right,a.bottom};};
    auto target=popup::place(toRect(work),toRect(cell),popup::Side::Above,
                             r.right-r.left,r.bottom-r.top,gap);
    return SetWindowPos(menu,nullptr,target.left,target.top,0,0,
        SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOOWNERZORDER|SWP_ASYNCWINDOWPOS)!=FALSE;
}
}
