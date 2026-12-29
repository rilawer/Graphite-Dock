#include "platform/WorkArea.h"
#include "platform/DeviceMenu.h"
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
        if(tray::positionDeviceMenu(menu,targets.anchor,8) && GetWindowRect(menu,&rect))
            moved=rect.left>100 && rect.bottom==targets.anchor.top-8;
    }
    if(located || ++ticks>20) {
        KillTimer(hwnd,id);
        EndMenu();
    }
}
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
