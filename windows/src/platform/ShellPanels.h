#pragma once
#include "ui/MenuPlacement.h"
#include <windows.h>
#include <dwmapi.h>
#include <array>
#include <cwchar>
#include <string_view>

namespace shellpanels {
enum class Kind { None, Start, Search, QuickLink, Controls };
inline bool isHost(std::wstring_view cls) {
    return cls==L"Windows.UI.Core.CoreWindow" || cls==L"XamlExplorerHostIslandWindow" ||
        cls==L"ControlCenterWindow" || cls==L"Xaml_WindowedPopupClass" ||
        cls==L"Windows.UI.Composition.DesktopWindowContentBridge";
}
inline Kind classify(const wchar_t* exe,std::wstring_view cls,bool shell,bool quickLink) {
    if(shell && (cls==L"LauncherTipWnd" ||
       (quickLink && (cls==L"#32768" || isHost(cls))))) return Kind::QuickLink;
    if(!isHost(cls)) return Kind::None;
    if(!_wcsicmp(exe,L"StartMenuExperienceHost.exe")) return Kind::Start;
    if(!_wcsicmp(exe,L"SearchHost.exe") || !_wcsicmp(exe,L"SearchApp.exe")) return Kind::Search;
    if(!_wcsicmp(exe,L"ShellExperienceHost.exe") || !_wcsicmp(exe,L"ShellHost.exe"))
        return Kind::Controls;
    return Kind::None;
}
inline DWORD process(HWND w) {
    DWORD pid{};
    if(w) GetWindowThreadProcessId(w,&pid);
    return pid;
}
inline bool launcher(HWND w) {
    wchar_t cls[64]{};
    return w && GetClassNameW(w,cls,64) && !wcscmp(cls,L"LauncherTipWnd");
}
inline Kind identify(HWND w,DWORD pid,bool requested) {
    wchar_t cls[128]{};
    if(!pid || !GetClassNameW(w,cls,128) ||
       (wcscmp(cls,L"#32768") && wcscmp(cls,L"LauncherTipWnd") && !isHost(cls))) return Kind::None;
    if(pid==process(GetShellWindow())) {
        GUITHREADINFO info{sizeof(info)};
        bool quick=requested || launcher(GetWindow(w,GW_OWNER)) ||
            (GetGUIThreadInfo(GetWindowThreadProcessId(w,nullptr),&info) && launcher(info.hwndMenuOwner)) ||
            (((GetAsyncKeyState(VK_LWIN)|GetAsyncKeyState(VK_RWIN)) & 0x8000) &&
             (GetAsyncKeyState('X')&0x8000));
        return classify(L"",cls,true,quick);
    }
    if(!isHost(cls)) return Kind::None;
    HANDLE p=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if(!p) return Kind::None;
    wchar_t image[1024]{},dir[MAX_PATH]{};
    DWORD size=1024;
    bool ok=QueryFullProcessImageNameW(p,0,image,&size)!=FALSE;
    CloseHandle(p);
    UINT n=GetWindowsDirectoryW(dir,MAX_PATH);
    if(!ok || !n || n>=MAX_PATH || size<=n || image[n]!=L'\\' || _wcsnicmp(image,dir,n)) return Kind::None;
    auto leaf=wcsrchr(image,L'\\');
    return leaf?classify(leaf+1,cls,false,false):Kind::None;
}
inline bool visible(HWND w,DWORD pid) {
    DWORD cloaked{};
    return w && IsWindowVisible(w) && !IsIconic(w) && process(w)==pid &&
        (!SUCCEEDED(DwmGetWindowAttribute(w,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) || !cloaked);
}
struct Layout {
    RECT dock,bar;
    popup::Side inward;
    int gap;
};
inline placement::Rect box(RECT r) {return {r.left,r.top,r.right,r.bottom};}
inline bool adjust(HWND w,DWORD pid,Kind kind,const Layout& layout,bool* recognized=nullptr) {
    if(kind==Kind::None || !visible(w,pid) || GetAncestor(w,GA_ROOT)!=w ||
       (GetWindowLongPtrW(w,GWL_STYLE)&WS_CHILD)) return false;
    RECT r{};
    MONITORINFO m{sizeof(m)};
    if(!GetWindowRect(w,&r) || !GetMonitorInfoW(MonitorFromWindow(w,MONITOR_DEFAULTTONULL),&m) ||
       EqualRect(&r,&m.rcMonitor) || IsZoomed(w)) return false;
    auto dpi=GetDpiForWindow(w);
    if(!dpi || r.right-r.left<MulDiv(kind==Kind::QuickLink?150:210,dpi,96) ||
       r.bottom-r.top<MulDiv(kind==Kind::QuickLink?300:235,dpi,96)) return false;
    // Do not move an ordinary Explorer context menu or a small notification.
    if(kind==Kind::QuickLink && r.right-r.left>r.bottom-r.top) return false;
    if(kind==Kind::Controls && r.right<m.rcMonitor.right-MulDiv(160,dpi,96)) return false;
    if(recognized) *recognized=true;
    auto screen=box(m.rcMonitor);
    auto target=placement::shell(screen,box(r),box(layout.dock),layout.inward,box(layout.bar),layout.gap);
    if(placement::same(target,box(r)) || process(w)!=pid) return false;
    return SetWindowPos(w,nullptr,target.left,target.top,0,0,SWP_NOSIZE|SWP_NOACTIVATE|
        SWP_NOZORDER|SWP_NOOWNERZORDER|SWP_ASYNCWINDOWPOS)!=FALSE;
}

// One short settling period for a shell animation. No location-change loop
// and no permanent polling of windows or rewriting of the desktop work area.
struct Controller {
    static constexpr UINT_PTR timer=8;
    struct Entry {
        HWND window{};
        DWORD pid{};
        Kind kind{};
        ULONGLONG since{},lastMove{};
        unsigned moves{};
        bool recognized{},reported{};
    };
    std::array<Entry,5> panels{};
    ULONGLONG quickUntil{};
    HWND foreground{};
    void reset(HWND dock) {
        KillTimer(dock,timer);
        panels={};quickUntil=0;foreground=nullptr;
    }
    void forget(HWND w) {
        for(auto& p:panels) if(p.window==w) p={};
        if(foreground==w) foreground=nullptr;
    }
    static void settle(Entry& p,ULONGLONG now,const Layout& layout) {
        if(p.moves>=2 || (p.moves && now-p.lastMove<100)) return;
        if(adjust(p.window,p.pid,p.kind,layout,&p.recognized)) {++p.moves;p.lastMove=now;}
    }
    void notice(HWND dock,HWND w,const Layout& layout) {
        if(!w || w==dock || GetAncestor(w,GA_ROOT)!=w) return;
        auto now=GetTickCount64();
        DWORD pid=process(w);
        if(!pid || pid==GetCurrentProcessId()) return;
        for(auto& p:panels) if(p.window==w && p.pid==pid) return;
        auto kind=identify(w,pid,now<quickUntil);
        if(kind==Kind::None) return;
        if(kind==Kind::QuickLink && !launcher(w)) quickUntil=0;
        Entry* slot=&panels.front();
        for(auto& p:panels) {
            if(!p.window || !visible(p.window,p.pid)) {slot=&p;break;}
            if(p.since<slot->since) slot=&p;
        }
        *slot={w,pid,kind,now};
        settle(*slot,now,layout);
        SetTimer(dock,timer,32,nullptr);
    }
    void tick(HWND dock,const Layout& layout) {
        const auto now=GetTickCount64();
        bool pending=false;
        for(auto& p:panels) if(p.window && now-p.since<=480) {
            pending=true;
            settle(p,now,layout);
        }
        if(!pending) KillTimer(dock,timer);
    }
    bool active(HWND dock,const Layout& layout) {
        HWND w=GetForegroundWindow();
        if(foreground!=w) {foreground=w;notice(dock,w,layout);}
        bool result=false;
        for(auto& p:panels) if(p.window) {
            if(visible(p.window,p.pid)) result=result || p.recognized;
            else if(GetTickCount64()-p.since>480) p={};
        }
        return result;
    }
};
}
