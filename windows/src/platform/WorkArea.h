#pragma once
#include <windows.h>
#include <dwmapi.h>
#include <algorithm>
#include <cstdlib>
#include <shellapi.h>
#include <filesystem>
#include <fstream>
#include <sstream>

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

// Single legacy shell strip. Never discard multiple independent reservations.
inline RECT legacyStrip(RECT screen,RECT work,int dpi) {
    LONG gaps[]={work.left-screen.left,work.top-screen.top,screen.right-work.right,screen.bottom-work.bottom};
    int count=0;
    for(auto g:gaps) if(g) {
        if(g<0 || (std::abs(g-MulDiv(48,dpi,96))>2 && std::abs(g-MulDiv(40,dpi,96))>2)) return work;
        ++count;
    }
    return count==1?screen:work;
}
inline bool alignFrame(RECT frame,RECT before,RECT after,int tolerance,RECT& result) {
    auto border=[&](LONG d){return d>=-2 && d<=tolerance;};
    if(EqualRect(&before,&after) || !border(before.left-frame.left) || !border(before.top-frame.top) ||
       !border(frame.right-before.right) || !border(frame.bottom-before.bottom)) return false;
    result={frame.left+after.left-before.left,frame.top+after.top-before.top,
        frame.right+after.right-before.right,frame.bottom+after.bottom-before.bottom};
    return true;
}
// A maximized window may still have the previous taskbar inset even if the
// shell reports the entire screen. DWM's visible bounds exclude resize borders.
// Accept exactly one known strip, on any edge, and preserve the invisible frame.
inline bool staleFrame(RECT frame,RECT visible,RECT screen,RECT oldWork,int dpi,LONG thickness,RECT& result) {
    if(IsRectEmpty(&visible) || IsRectEmpty(&frame) || IsRectEmpty(&screen)) return false;
    const LONG limit=MulDiv(16,dpi,96);
    LONG gap[]{visible.left-screen.left,visible.top-screen.top,
               screen.right-visible.right,screen.bottom-visible.bottom};
    LONG old[]{oldWork.left-screen.left,oldWork.top-screen.top,
               screen.right-oldWork.right,screen.bottom-oldWork.bottom};
    int edge=-1;
    for(int i=0;i<4;++i) {
        if(gap[i]>=-limit && gap[i]<=2) continue;
        if(edge>=0 || gap[i]<3 || gap[i]>std::min(screen.right-screen.left,screen.bottom-screen.top)/3)
            return false;
        auto matchesGap=[&](LONG expected){return expected>2 && std::abs(expected-gap[i])<=2;};
        if(!matchesGap(old[i]) && !matchesGap(thickness) && !matchesGap(MulDiv(48,dpi,96)) &&
           !matchesGap(MulDiv(40,dpi,96)) && !matchesGap(48) && !matchesGap(40)) return false;
        edge=i;
    }
    if(edge<0) return false;
    result=frame;
    switch(edge) {
    case 0:result.left-=gap[0];break;
    case 1:result.top-=gap[1];break;
    case 2:result.right+=gap[2];break;
    case 3:result.bottom+=gap[3];break;
    }
    return true;
}
inline RECT releasedArea(RECT screen,RECT work,RECT window,RECT shell,int dpi) {
    auto updated=resolveInset(screen,work,window,shell);
    if(!EqualRect(&updated,&work)) return updated;
    updated=legacyStrip(screen,work,dpi);
    if(EqualRect(&updated,&work) && dpi!=96) updated=legacyStrip(screen,work,96);
    return updated;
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
        // Avoid waiting on unrelated windows during launch or guard shutdown.
        if(!SystemParametersInfoW(SPI_SETWORKAREA,0,&r,0)) return false;
        // Broadcasting back to the shell can make Explorer reassert the
        // old inset asynchronously, even after GetMonitorInfo returned the
        // requested area. Notify visible apps, including File Explorer windows.
        DWORD shellPid{};
        if(auto desktop=GetShellWindow()) GetWindowThreadProcessId(desktop,&shellPid);
        EnumWindows([](HWND window,LPARAM shell)->BOOL {
            if(!IsWindowVisible(window)) return TRUE;
            DWORD pid{};
            if(!GetWindowThreadProcessId(window,&pid)) return TRUE;
            if(pid==static_cast<DWORD>(shell)) {
                wchar_t name[64]{};
                GetClassNameW(window,name,64);
                if(wcscmp(name,L"CabinetWClass") && wcscmp(name,L"ExploreWClass")) return TRUE;
            }
            SendNotifyMessageW(window,WM_SETTINGCHANGE,SPI_SETWORKAREA,0);
            return TRUE;
        },static_cast<LPARAM>(shellPid));
        return true;
    }
    HWND taskbar{},adjusted{};
    RECT adjustedBounds{},capturedBar{};
    ULONGLONG adjustedAt{},publishedAt{};
    unsigned attempts{};
    bool pendingFrame{};
    static RECT shellBounds(HWND shell) {
        APPBARDATA data{sizeof(data)};
        data.hWnd=shell;
        if(!SHAppBarMessage(ABM_GETTASKBARPOS,&data)) return {};
        return data.rc;
    }
    std::string previous;
    void trace(RECT now,RECT target,RECT frame,const char* status) try {
        std::ostringstream line;
        line<<"workarea "<<status;
        for(auto r:{screen,original,now,target,frame}) line<<" ["<<r.left<<","<<r.top<<","<<r.right<<","<<r.bottom<<"]";
        if(previous==line.str()) return;
        previous=line.str();
        wchar_t root[4096]{};
        auto n=GetEnvironmentVariableW(L"LOCALAPPDATA",root,4096);
        if(!n || n>=4096) return;
        auto dir=std::filesystem::path(root)/L"GraphiteDock"/L"config"/L"diagnostics";
        std::filesystem::create_directories(dir);
        std::ofstream(dir/L"workarea.log",std::ios::app)<<previous<<std::endl;
    } catch(...) {}
    void checkFrame(RECT now,RECT target,int dpi) {
        pendingFrame=false;
        HWND fg=GetForegroundWindow();
        RECT frame{},dest{},visible{};
        DWORD cloak{};
        if(!fg || !IsWindowVisible(fg) || !IsZoomed(fg) || IsIconic(fg) ||
           fg==taskbar || fg==GetShellWindow() || (GetWindowLongPtrW(fg,GWL_EXSTYLE)&WS_EX_TOOLWINDOW) ||
           MonitorFromWindow(fg,MONITOR_DEFAULTTONULL)!=MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY) ||
           !GetWindowRect(fg,&frame) || (SUCCEEDED(DwmGetWindowAttribute(fg,DWMWA_CLOAKED,&cloak,sizeof(cloak))) && cloak)) {
            adjusted=nullptr;return;
        }
        if(FAILED(DwmGetWindowAttribute(fg,DWMWA_EXTENDED_FRAME_BOUNDS,&visible,sizeof(visible))) ||
           IsRectEmpty(&visible)) visible=frame;
        const LONG thickness=std::min(capturedBar.right-capturedBar.left,capturedBar.bottom-capturedBar.top);
        if(!staleFrame(frame,visible,target,original,dpi,thickness,dest) &&
           (!EqualRect(&visible,&frame) || !alignFrame(frame,original,target,MulDiv(16,dpi,96),dest))) {
            adjusted=nullptr;trace(now,target,visible,"maximized");return;
        }
        const auto time=GetTickCount64();
        // Wait for a stable frame so we never fight the maximize animation.
        if(adjusted!=fg || !EqualRect(&adjustedBounds,&frame)) {
            adjusted=fg;adjustedBounds=frame;adjustedAt=time;attempts=0;pendingFrame=true;
            trace(now,target,visible,"stale-frame");return;
        }
        if(attempts>=2) {trace(now,target,visible,"resize-declined");return;}
        if(time-adjustedAt<(attempts?450u:100u)) {pendingFrame=true;return;}
        if(GetForegroundWindow()!=fg || !IsZoomed(fg) || IsIconic(fg)) return;
        ++attempts;adjustedAt=time;pendingFrame=true;
        const BOOL sent=SetWindowPos(fg,nullptr,dest.left,dest.top,dest.right-dest.left,dest.bottom-dest.top,
            SWP_NOZORDER|SWP_NOACTIVATE|SWP_ASYNCWINDOWPOS|SWP_NOOWNERZORDER|SWP_FRAMECHANGED);
        trace(now,target,visible,sent?"resize-request":"resize-failed");
    }
    void capture(HWND shell) {
        RECT bar{};
        if(captured || !current(screen,original) || !GetWindowRect(shell,&bar)) return;
        taskbar=shell;
        capturedBar=bar;
        base=releasedArea(screen,original,bar,shellBounds(shell),GetDpiForWindow(shell));
        last=original;captured=true;adjusted=nullptr;
        trace(original,base,bar,"capture");
    }
    bool retrySoon() const {return pendingFrame;}
    void sync(DWORD parent) {
        pendingFrame=false;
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
            auto updated=releasedArea(screen,now,bar,shellBounds(taskbar),GetDpiForWindow(taskbar));
            if(EqualRect(&updated,&now) && !EqualRect(&now,&screen)) {
                trace(now,base,bar,"external-change");return;
            }
            if(EqualRect(&now,&screen) && !EqualRect(&base,&screen)) {
                // A third-party reservation was removed. Do not recreate it.
                base=now;last=now;owned=false;
            } else if(!EqualRect(&now,&screen)) {
                original=now;base=updated;last=now;owned=false;
            }
        }
        HWND dock=FindWindowW(L"GraphiteDockNativeDock",nullptr);
        DWORD pid{};
        if(!dock || !GetWindowThreadProcessId(dock,&pid) || pid!=parent) return;
        int code=static_cast<int>(reinterpret_cast<ULONG_PTR>(GetPropW(dock,L"Graphite.Reserve")));
        const int height=static_cast<int>(reinterpret_cast<ULONG_PTR>(GetPropW(dock,L"Graphite.TrayHeight")));
        auto target=reserved(screen,base,code%4,code/4,MulDiv(std::clamp(height,59,83),GetDpiForWindow(dock),96));
        if(IsRectEmpty(&target)) return;
        if(EqualRect(&now,&target)) {
            if(!code && EqualRect(&target,&screen)) checkFrame(now,target,GetDpiForWindow(dock));
            return;
        }
        const auto tick=GetTickCount64();
        if(owned && EqualRect(&last,&target) && tick-publishedAt<750) return;
        publishedAt=tick;
        if(publish(target)) {
            owned=true;last=target;
            RECT actual{},bounds{};
            if(current(bounds,actual)) {
                trace(actual,target,{},EqualRect(&actual,&target)?"applied":"overridden");
                if(!code && EqualRect(&actual,&screen)) checkFrame(actual,target,GetDpiForWindow(dock));
            }
        } else trace(now,target,{},"publish-failed");
    }
    void restore() {
        RECT monitor{},now{};
        if(owned && current(monitor,now) && EqualRect(&screen,&monitor) && EqualRect(&last,&now) &&
           !EqualRect(&now,&original)) publish(original);
        owned=captured=pendingFrame=false;
        adjusted=nullptr;
    }
#else
    bool retrySoon() const {return false;}
    void capture(HWND) {}
    void sync(DWORD) {}
    void restore() {}
#endif
};
}
