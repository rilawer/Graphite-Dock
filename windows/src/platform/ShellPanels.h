#pragma once
#include "ui/MenuPlacement.h"
#include <windows.h>
#include <dwmapi.h>
#include <array>
#include <tuple>
#include <cwchar>
#include <string_view>

namespace shellpanels {
enum class Kind { None, Start, Search, QuickLink, Controls };
inline bool isHost(std::wstring_view cls) {
    return cls==L"Windows.UI.Core.CoreWindow" || cls==L"XamlExplorerHostIslandWindow" ||
        cls==L"Microsoft.UI.Content.PopupWindowSiteBridge" ||
        cls==L"ControlCenterWindow" || cls==L"Xaml_WindowedPopupClass" ||
        cls==L"Windows.UI.Composition.DesktopWindowContentBridge";
}
inline Kind classify(const wchar_t* exe,std::wstring_view cls,bool shell,bool quickLink) {
    const bool controls=!_wcsicmp(exe,L"ShellExperienceHost.exe") || !_wcsicmp(exe,L"ShellHost.exe");
    if((shell || controls) && (cls==L"LauncherTipWnd" ||
       (quickLink && (cls==L"#32768" || isHost(cls))))) return Kind::QuickLink;
    // Newer Start builds may change their root class. Only accept the
    // dedicated Windows host, still subject to the panel size checks.
    if(!_wcsicmp(exe,L"StartMenuExperienceHost.exe")) return Kind::Start;
    if(!isHost(cls)) return Kind::None;
    if(!_wcsicmp(exe,L"SearchHost.exe") || !_wcsicmp(exe,L"SearchApp.exe")) return Kind::Search;
    if(controls) return Kind::Controls;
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
inline Kind identify(HWND w,DWORD pid,bool requested,bool broad=false) {
    wchar_t cls[128]{};
    if(!pid || !GetClassNameW(w,cls,128)) return Kind::None;
    const bool menu=!wcscmp(cls,L"#32768"),tip=!wcscmp(cls,L"LauncherTipWnd");
    const bool candidate=menu || tip || isHost(cls);
    if(!candidate && !broad && !requested) return Kind::None;
    const bool shell=pid==process(GetShellWindow());
    GUITHREADINFO info{sizeof(info)};
    const bool quick=requested || (candidate && (launcher(GetWindow(w,GW_OWNER)) ||
        (GetGUIThreadInfo(GetWindowThreadProcessId(w,nullptr),&info) && launcher(info.hwndMenuOwner)) ||
        (((GetAsyncKeyState(VK_LWIN)|GetAsyncKeyState(VK_RWIN)) & 0x8000) &&
         (GetAsyncKeyState('X')&0x8000))));
    if(shell) {
        // Some Explorer builds expose a separate popup HWND after the small
        // launcher owner. Only consider an unfamiliar class on explicit Win+X.
        if(requested && !candidate && launcher(GetWindow(w,GW_OWNER)) &&
           (GetWindowLongPtrW(w,GWL_STYLE)&WS_POPUP)) return Kind::QuickLink;
        return classify(L"",cls,true,quick);
    }
    if(!broad && !candidate) return Kind::None;
    if(menu && !quick) return Kind::None;
    HANDLE p=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if(!p) return Kind::None;
    wchar_t image[1024]{},dir[MAX_PATH]{};
    DWORD size=1024;
    bool ok=QueryFullProcessImageNameW(p,0,image,&size)!=FALSE;
    CloseHandle(p);
    UINT n=GetWindowsDirectoryW(dir,MAX_PATH);
    if(!ok || !n || n>=MAX_PATH || size<=n || image[n]!=L'\\' || _wcsnicmp(image,dir,n)) return Kind::None;
    auto leaf=wcsrchr(image,L'\\');
    return leaf?classify(leaf+1,cls,false,quick):Kind::None;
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
inline bool adjust(HWND w,DWORD pid,Kind kind,const Layout& layout,bool* recognized=nullptr,DWORD* error=nullptr) {
    if(recognized) *recognized=false;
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
    RECT common{};
    if(!IntersectRect(&common,&m.rcMonitor,&layout.dock) &&
       !IntersectRect(&common,&m.rcMonitor,&layout.bar)) return false;
    if(recognized) *recognized=true;
    auto screen=box(m.rcMonitor);
    auto target=placement::shell(screen,box(r),box(layout.dock),layout.inward,box(layout.bar),layout.gap);
    if(placement::same(target,box(r)) || process(w)!=pid) return false;
    const bool queued=SetWindowPos(w,nullptr,target.left,target.top,0,0,SWP_NOSIZE|SWP_NOACTIVATE|
        SWP_NOZORDER|SWP_NOOWNERZORDER|SWP_ASYNCWINDOWPOS)!=FALSE;
    if(error) *error=queued?ERROR_SUCCESS:GetLastError();
    return queued;
}

// One short settling period for a shell animation. No location-change loop
// and no permanent polling of windows or rewriting of the desktop work area.
struct Controller {
    static constexpr UINT_PTR timer=8;
    struct Entry {
        HWND window{};
        DWORD pid{};
        Kind kind{};
        ULONGLONG since{};
        DWORD error{};
        unsigned moves{},phase{};
        bool recognized{},reported{};
    };
    std::array<Entry,5> panels{};
    ULONGLONG scanUntil{},nextScan{};
    Kind expected{};
    bool missed{};
    HWND foreground{};
    bool tracking() const {
        for(const auto& p:panels) if(p.window && p.recognized) return true;
        return false;
    }
    bool blocksHover() const {return tracking() || (scanUntil && GetTickCount64()<scanUntil);}
    void reset(HWND dock) {
        KillTimer(dock,timer);
        panels={};scanUntil=nextScan=0;foreground=nullptr;
        missed=false;expected=Kind::None;
    }
    bool forget(HWND w) {
        bool changed=false;
        for(auto& p:panels) if(p.window==w) {changed|=p.recognized;p={};}
        if(foreground==w) foreground=nullptr;
        return changed;
    }
    void settle(Entry& p,ULONGLONG now,const Layout& layout) {
        // Reserve the final correction for the end of shell animation.
        // A hidden or not-yet-sized owner never consumes a discovery request.
        const auto elapsed=now-p.since;
        const unsigned phase=elapsed>=420?3:elapsed>=160?2:1;
        if(p.phase>=phase) return;
        if(adjust(p.window,p.pid,p.kind,layout,&p.recognized,&p.error)) ++p.moves;
        if(!p.recognized) return;
        p.phase=phase;
        if(p.kind==expected) scanUntil=0;
    }
    void request(HWND dock,Kind kind) {
        const auto now=GetTickCount64();
        expected=kind;missed=false;
        scanUntil=now+1000;nextScan=0;
        // A reused host may have kept its handle between two opens.
        for(auto& p:panels) if(p.kind==kind) p={};
        if(!SetTimer(dock,timer,32,nullptr)) scanUntil=0;
    }
    void notice(HWND dock,HWND w,const Layout& layout,bool broad=false) {
        if(!w || w==dock || GetAncestor(w,GA_ROOT)!=w) return;
        auto now=GetTickCount64();
        DWORD pid=process(w);
        if(!pid || pid==GetCurrentProcessId()) return;
        for(auto& p:panels) if(p.window==w && p.pid==pid) {
            if(p.recognized || now-p.since<=700) return;
            p={};
        }
        auto kind=identify(w,pid,expected==Kind::QuickLink && now<scanUntil,broad);
        if(kind==Kind::None) return;
        if(kind==Kind::QuickLink && launcher(w) && !scanUntil && !tracking()) {
            // Keyboard Win+X can release both keys before the popup appears.
            expected=Kind::QuickLink;
            scanUntil=now+1000;nextScan=0;
        }
        Entry* slot=&panels.front();
        for(auto& p:panels) {
            if(!p.window || !visible(p.window,p.pid)) {slot=&p;break;}
            if(p.since<slot->since) slot=&p;
        }
        *slot={w,pid,kind,now};
        settle(*slot,now,layout);
        SetTimer(dock,timer,32,nullptr);
    }
    // The launcher can reuse a previously cloaked HWND without a fresh
    // SHOW event. Use a short discovery pass only after a dock request.
    void discover(HWND dock,const Layout& layout) {
        struct Lookup {Controller* self;HWND dock;const Layout& layout;};
        Lookup state{this,dock,layout};
        EnumWindows([](HWND w,LPARAM data)->BOOL {
            const auto& ctx=*reinterpret_cast<Lookup*>(data);
            RECT r{};
            if(!IsWindowVisible(w) || IsIconic(w) || !GetWindowRect(w,&r) ||
               r.bottom-r.top<220 || r.right-r.left<140) return TRUE;
            ctx.self->notice(ctx.dock,w,ctx.layout);
            if(!ctx.self->scanUntil) return FALSE;
            return TRUE;
        },reinterpret_cast<LPARAM>(&state));
    }
    void tick(HWND dock,const Layout& layout) {
        auto now=GetTickCount64();
        if(scanUntil && now>=scanUntil) {missed=true;scanUntil=0;}
        if(scanUntil && now>=nextScan) {
            nextScan=now+165;
            notice(dock,GetForegroundWindow(),layout,true);
            if(scanUntil) discover(dock,layout);
            now=GetTickCount64();
        }
        bool pending=scanUntil!=0;
        for(auto& p:panels) if(p.window) {
            if(!visible(p.window,p.pid) && (p.recognized || now-p.since>700)) {p={};continue;}
            if(now-p.since<=700) {
                pending=true;
                settle(p,now,layout);
            } else if(!p.recognized) p={};
        }
        if(!pending) KillTimer(dock,timer);
    }
    // SetWindowPos with ASYNCWINDOWPOS only queues a request. Re-read the
    // real bounds after the animation, including panels that snapped back.
    placement::Fit fit(RECT screen,RECT normal,RECT bar,int dpi,ULONGLONG now) {
        RECT occupied{};
        std::array<bool,std::tuple_size_v<decltype(panels)>> overlaps{};
        bool opening=false;
        for(size_t i=0;i<panels.size();++i) {
            const auto& p=panels[i];
            // Leave two discovery ticks for an asynchronous move. Once a
            // usable fit is selected, do not move the same menu underneath
            // the pointer while the dock is already animating out of its way.
            if(!p.window || !p.recognized || now-p.since<64 || !visible(p.window,p.pid)) continue;
            RECT r{},common{};
            if(!GetWindowRect(p.window,&r) || !IntersectRect(&common,&screen,&r) ||
               !placement::touches(box(normal),box(common),MulDiv(3,dpi,96))) continue;
            RECT joined{};
            UnionRect(&joined,&occupied,&common);
            occupied=joined;
            overlaps[i]=true;
            opening|=p.phase<2;
        }
        const auto result=placement::belowPanels(box(screen),box(normal),box(occupied),box(bar),dpi);
        // While sliding up from the screen edge a popup may briefly
        // leave no space below it. Don't start a large sideways detour.
        if(opening && result.shift) return {};
        if(result!=placement::Fit{}) {
            for(size_t i=0;i<panels.size();++i) if(overlaps[i]) panels[i].phase=3;
        }
        return result;
    }
    void relayout(HWND dock,const Layout& layout) {
        const auto now=GetTickCount64();
        for(auto& p:panels) if(p.window && p.recognized) {
            p={p.window,p.pid,p.kind,now};
            settle(p,now,layout);
            SetTimer(dock,timer,32,nullptr);
        }
    }
    bool active(HWND dock,const Layout& layout) {
        HWND w=GetForegroundWindow();
        if(foreground!=w) {foreground=w;notice(dock,w,layout,true);}
        bool result=false;
        for(auto& p:panels) if(p.window) {
            if(visible(p.window,p.pid)) result=result || p.recognized;
            else if(p.recognized || GetTickCount64()-p.since>700) p={};
        }
        return result;
    }
};
}
