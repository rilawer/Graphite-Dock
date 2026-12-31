#include "platform/WorkArea.h"
#include "platform/DeviceMenu.h"
#include "platform/ShellPanels.h"
#include <cassert>
#include <iostream>

// Only the disposable hosted Windows runner exercises SPI_SETWORKAREA.
// No taskbar window is hidden and no profile setting is persisted.
using taskbar::WorkArea;
void logRect(const char* stage,RECT r) {
    std::cerr<<stage<<" ["<<r.left<<","<<r.top<<","<<r.right<<","<<r.bottom<<"]"<<std::endl;
}
bool checkRestore(HWND bar) {
    RECT screen{},saved{};
    if(!WorkArea::current(screen,saved)) return false;
    struct Restore { RECT rect; ~Restore(){ WorkArea::publish(rect); } } restore{saved};
    logRect("monitor",screen);
    logRect("saved",saved);
    for(int edge=0;edge<4;++edge) {
        RECT before=screen;
        switch(edge) {
        case 0:before.top+=48;break;
        case 1:before.bottom-=48;break;
        case 2:before.left+=48;break;
        default:before.right-=48;
        }
        logRect("setting",before);
        // Set up the synthetic inset without notifying the real Explorer
        // taskbar that another shell has claimed its edge.
        if(!SystemParametersInfoW(SPI_SETWORKAREA,0,&before,0)) {
            std::cerr<<"SPI_SETWORKAREA error "<<GetLastError()<<std::endl;
            return false;
        }
        WorkArea guard;
        guard.capture(bar);
        logRect("captured",guard.original);
        logRect("base",guard.base);
        if(!guard.captured || !EqualRect(&guard.original,&before)) return false;
        guard.sync(GetCurrentProcessId());
        RECT monitor{},now{};
        std::cerr<<"sync "<<guard.previous<<" owned="<<guard.owned<<std::endl;
        if(!WorkArea::current(monitor,now)) return false;
        logRect("released",now);
        if(!EqualRect(&now,&screen)) return false;
        // A broadcast to Explorer can revert rcWork *after* a successful SPI.
        Sleep(350);
        if(!WorkArea::current(monitor,now)) return false;
        logRect("settled",now);
        if(!EqualRect(&now,&screen)) return false;
        guard.restore();
        Sleep(150);
        if(!WorkArea::current(monitor,now)) return false;
        logRect("restored",now);
        if(!EqualRect(&now,&before)) return false;
    }
    return true;
}
namespace {
tray::MenuTargets targets;
bool located{},moved{};
unsigned ticks{};
void CALLBACK menuTimer(HWND hwnd,UINT,UINT_PTR id,DWORD) {
    auto menu=tray::newDeviceMenu(targets);
    if(menu) {
        located=true;
        RECT rect{};
        if(tray::positionTrayMenu(menu,targets.anchor,8) && GetWindowRect(menu,&rect))
            moved=rect.left>100 && rect.bottom==targets.anchor.top-8;
    }
    if(located || ++ticks>20) {
        KillTimer(hwnd,id);
        EndMenu();
    }
}
}
void checkShellPanels(RECT screen) {
    using namespace shellpanels;
    constexpr auto core=L"Windows.UI.Core.CoreWindow";
    assert(classify(L"StartMenuExperienceHost.exe",core,false,false)==Kind::Start);
    assert(classify(L"SearchHost.exe",core,false,false)==Kind::Search);
    assert(classify(L"ShellHost.exe",L"ControlCenterWindow",false,false)==Kind::Controls);
    assert(classify(L"ShellExperienceHost.exe",core,false,false)==Kind::Controls);
    assert(classify(L"",L"#32768",true,true)==Kind::QuickLink);
    assert(classify(L"",L"LauncherTipWnd",true,false)==Kind::QuickLink);
    assert(classify(L"",L"#32768",true,false)==Kind::None);
    assert(classify(L"Other.exe",L"#32768",false,true)==Kind::None);
    assert(classify(L"Other.exe",core,false,false)==Kind::None);
    assert(classify(L"ShellHost.exe",L"#32768",false,true)==Kind::QuickLink);
    assert(classify(L"ShellHost.exe",L"#32768",false,false)==Kind::None);
    assert(classify(L"ShellHost.exe",L"Microsoft.UI.Content.PopupWindowSiteBridge",false,false)==Kind::Controls);
    assert(classify(L"Other.exe",L"Microsoft.UI.Content.PopupWindowSiteBridge",false,true)==Kind::None);
    assert(classify(L"StartMenuExperienceHost.exe",L"NewStartRoot",false,false)==Kind::Start);
    assert(classify(L"ShellHost.exe",L"TopLevelWindowForOverflowXamlIsland",false,false)==Kind::None);
    // Exercise actual positioning on an owned popup. No user windows moved.
    auto window=CreateWindowExW(WS_EX_TOOLWINDOW,L"STATIC",L"",WS_POPUP,
        screen.right-330,screen.bottom-458,310,450,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(window);
    ShowWindow(window,SW_SHOWNOACTIVATE);
    const auto pid=GetCurrentProcessId();
    Layout layout{{screen.right-380,screen.bottom-85,screen.right-80,screen.bottom-25},{},popup::Side::Above,10};
    RECT r{};
    const auto fg=GetForegroundWindow();
    assert(!adjust(window,pid+1,Kind::QuickLink,layout));
    assert(!adjust(window,pid,Kind::None,layout));
    assert(adjust(window,pid,Kind::QuickLink,layout));
    assert(GetWindowRect(window,&r) && r.bottom==layout.dock.top-10 && r.left==screen.right-330);
    assert(r.right-r.left==310 && r.bottom-r.top==450 && GetForegroundWindow()==fg);
    assert(!adjust(window,pid,Kind::QuickLink,layout));
    layout.bar={screen.right-340,screen.bottom-140,screen.right-10,screen.bottom-80};
    assert(adjust(window,pid,Kind::Controls,layout));
    assert(GetWindowRect(window,&r) && r.bottom==layout.bar.top-10);
    // Model a shell host that snaps back after its opening animation.
    Controller c;
    auto& p=c.panels.front();
    p={window,pid,Kind::QuickLink,1000};
    c.expected=Kind::QuickLink;
    c.scanUntil=2000;
    c.settle(p,1000,layout);
    assert(c.tracking() && c.blocksHover() && !c.scanUntil && !p.moves);
    c.settle(p,1180,layout);
    assert(SetWindowPos(window,nullptr,screen.right-330,screen.bottom-490,0,0,
                        SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER));
    const auto fit=c.fit(screen,layout.dock,{},96,1300);
    assert(fit.height && placement::fitted(box(screen),box(layout.dock),fit).top>=screen.bottom-35);
    c.settle(p,1450,layout);
    // Fitting the dock and repositioning the popup must not compete.
    assert(!p.moves && GetWindowRect(window,&r) && r.bottom==screen.bottom-40);
    assert(c.fit(screen,layout.dock,{},96,1500)==fit);
    assert(c.forget(window) && !c.forget(window));
    assert(c.fit(screen,layout.dock,{},96,1510)==placement::Fit{});
    // A fresh opening of the same handle can be repositioned again.
    p={window,pid,Kind::QuickLink,1600};
    c.settle(p,1600,layout);
    assert(p.moves==1 && GetWindowRect(window,&r) && r.bottom==layout.bar.top-10);
    assert(c.fit(screen,layout.dock,{},96,1700)==placement::Fit{});
    assert(GetForegroundWindow()==fg);
    c.forget(window);
    assert(!c.tracking() && !c.blocksHover());
    ShowWindow(window,SW_HIDE);
    assert(!adjust(window,pid,Kind::Search,layout));
    DestroyWindow(window);
}
int main() {
    wchar_t kind[64]{};
    GetEnvironmentVariableW(L"RUNNER_ENVIRONMENT",kind,64);
    if(wcscmp(kind,L"github-hosted")) return 77;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW cls{};
    cls.hInstance=GetModuleHandleW(nullptr);cls.lpfnWndProc=DefWindowProcW;
    cls.lpszClassName=L"GraphiteDockNativeDock";
    assert(RegisterClassW(&cls));
    HWND dock=CreateWindowExW(0,cls.lpszClassName,L"Test dock",WS_POPUP,
        0,0,50,48,nullptr,nullptr,cls.hInstance,nullptr);
    auto bar=CreateWindowExW(0,L"STATIC",L"Test bar",WS_POPUP,0,0,
        GetSystemMetrics(SM_CXSCREEN),48,nullptr,nullptr,cls.hInstance,nullptr);
    RECT screen{},before{},after{};
    assert(dock && bar && WorkArea::current(screen,before));
    checkShellPanels(screen);
    assert(WorkArea::current(screen,after) && EqualRect(&before,&after));
    const bool restored=checkRestore(bar);
    const bool reset=WorkArea::current(screen,after) && EqualRect(&before,&after);
    logRect("final",after);
    // Exercise a live, owned Win32 popup without invoking any shell item.
    ShowWindow(dock,SW_SHOWNOACTIVATE);
    HMENU menu=CreatePopupMenu();
    assert(menu && AppendMenuW(menu,MF_STRING,1,L"Test removable device"));
    targets.processes.push_back(GetCurrentProcessId());
    targets.anchor={screen.right-90,screen.bottom-110,screen.right-50,screen.bottom-70};
    tray::probeMenu(targets,{},&targets.previous);
    assert(SetTimer(dock,5,50,menuTimer));
    TrackPopupMenuEx(menu,TPM_NONOTIFY|TPM_RETURNCMD,24,220,dock,nullptr);
    KillTimer(dock,5);
    DestroyMenu(menu);
    DestroyWindow(dock);DestroyWindow(bar);
    std::cerr<<"menu located="<<located<<" moved="<<moved<<std::endl;
    assert(located && moved);
    assert(restored && reset);
    std::cout<<"Four work areas reclaimed and restored; native menu moved above test icon.\n";
}
