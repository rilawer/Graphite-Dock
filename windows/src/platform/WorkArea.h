#pragma once
#include <windows.h>
#include <algorithm>
#include <cstdlib>
#include <shellapi.h>

namespace taskbar {
// Only reclaim an inset whose boundary actually coincides with Explorer.
// Leave the other edges (e.g. third party appbars) alone.
inline RECT reclaim(RECT screen,RECT work,RECT bar) {
    auto sameBoundary=[](LONG a,LONG b){return std::abs(a-b)<=2;};
    if(bar.right-bar.left>=(screen.right-screen.left)*3/4) {
        if(sameBoundary(bar.top,screen.top) && sameBoundary(bar.bottom,work.top)) work.top=screen.top;
        else if(sameBoundary(bar.bottom,screen.bottom) && sameBoundary(bar.top,work.bottom)) work.bottom=screen.bottom;
    } else if(bar.bottom-bar.top>=(screen.bottom-screen.top)*3/4) {
        if(sameBoundary(bar.left,screen.left) && sameBoundary(bar.right,work.left)) work.left=screen.left;
        else if(sameBoundary(bar.right,screen.right) && sameBoundary(bar.left,work.right)) work.right=screen.right;
    }
    return work;
}
// Shell extensions can move the work inset without moving Shell_TrayWnd.
inline RECT resolveInset(RECT screen,RECT work,RECT window,RECT shell) {
    for(auto bounds:{shell,window}) {
        auto result=reclaim(screen,work,bounds);
        if(!EqualRect(&result,&work)) return result;
    }
    const LONG gaps[]{work.left-screen.left,work.top-screen.top,
                      screen.right-work.right,screen.bottom-work.bottom};
    int candidate=-1;
    for(int i=0;i<4;++i) {
        if(!gaps[i]) continue;
        if(candidate!=-1 || gaps[i]<1) return work;
        candidate=i;
    }
    if(candidate<0) return work;
    for(auto b:{shell,window}) {
        const auto w=b.right-b.left,h=b.bottom-b.top;
        if(w<=0 || h<=0) continue;
        if(w<(screen.right-screen.left)*3/4 && h<(screen.bottom-screen.top)*3/4) continue;
        if(std::abs(std::min(w,h)-gaps[candidate])<=2) return screen;
    }
    return work;
}
inline RECT reserved(RECT screen,RECT work,int edge,int pixels,int tray) {
    if(pixels<=0) return work;
    LONG x=std::min<LONG>(pixels,(screen.right-screen.left)/3);
    LONG y=std::min<LONG>(pixels,(screen.bottom-screen.top)/3);
    if(edge==1) work.top=std::max(work.top,screen.top+y);
    else if(edge==2) work.left=std::max(work.left,screen.left+x);
    else if(edge==3) work.right=std::min(work.right,screen.right-x);
    else work.bottom=std::min(work.bottom,screen.bottom-y);
    work.bottom=std::min<LONG>(work.bottom,screen.bottom-tray);
    return work;
}

struct WorkArea {
    RECT screen{},original{},base{},last{};
    bool captured{},owned{};
#ifndef GRAPHITE_TASKBAR_TEST
    static bool current(RECT& screen,RECT& work) {
        MONITORINFO m{sizeof(m)};
        if(!GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&m)) return false;
        screen=m.rcMonitor;work=m.rcWork;
        return true;
    }
    static bool publish(RECT r) {
        // Notify maximized windows without writing the user's profile.
        return SystemParametersInfoW(SPI_SETWORKAREA,0,&r,SPIF_SENDCHANGE)!=FALSE;
    }
    HWND taskbar{};
    void capture(HWND shell) {
        RECT bar{};
        if(captured || !current(screen,original) || !GetWindowRect(shell,&bar)) return;
        taskbar=shell;
        APPBARDATA data{sizeof(data)};
        data.hWnd=shell;
        if(!SHAppBarMessage(ABM_GETTASKBARPOS,&data)) data.rc={};
        base=resolveInset(screen,original,bar,data.rc);
        last=original;captured=true;
    }
    void sync(DWORD parent) {
        RECT monitor{},now{};
        if(!current(monitor,now)) return;
        if(!captured || !EqualRect(&monitor,&screen)) {
            captured=owned=false;
            capture(taskbar);
            if(!captured) return;
        }

        if(!EqualRect(&now,&last) && !EqualRect(&now,&original) && !EqualRect(&now,&base)) {
            // Explorer may publish a new inset after resume or a DPI change.
            RECT bar{};
            if(!GetWindowRect(taskbar,&bar)) return;
            auto updated=reclaim(screen,now,bar);
            if(EqualRect(&updated,&now)) return;
            original=now;base=updated;last=now;owned=false;
        }
        HWND dock=FindWindowW(L"GraphiteDockNativeDock",nullptr);
        DWORD pid{};
        if(!dock || !GetWindowThreadProcessId(dock,&pid) || pid!=parent) return;
        int code=static_cast<int>(reinterpret_cast<ULONG_PTR>(GetPropW(dock,L"Graphite.Reserve")));
        const int height=static_cast<int>(reinterpret_cast<ULONG_PTR>(GetPropW(dock,L"Graphite.TrayHeight")));
        auto target=reserved(screen,base,code%4,code/4,MulDiv(std::clamp(height,59,83),GetDpiForWindow(dock),96));
        if(IsRectEmpty(&target) || EqualRect(&now,&target)) return;
        if(publish(target)) {owned=true;last=target;}
    }
    void restore() {
        RECT monitor{},now{};
        if(owned && current(monitor,now) && EqualRect(&screen,&monitor) && EqualRect(&last,&now) &&
           !EqualRect(&now,&original)) publish(original);
        owned=captured=false;
    }
#else
    void capture(HWND) {}
    void sync(DWORD) {}
    void restore() {}
#endif
};
}
