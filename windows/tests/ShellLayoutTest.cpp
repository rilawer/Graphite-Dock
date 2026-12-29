#include "platform/WorkArea.h"
#include "platform/DeviceMenu.h"
#include <cassert>
#include <iostream>

// Only the disposable hosted Windows runner exercises SPI_SETWORKAREA.
// No taskbar window is hidden and no profile setting is persisted.
using taskbar::WorkArea;
bool checkRestore(HWND bar) {
    RECT screen{},saved{};
    if(!WorkArea::current(screen,saved)) return false;
    struct Restore { RECT rect; ~Restore(){ WorkArea::publish(rect); } } restore{saved};
    for(int edge=0;edge<4;++edge) {
        RECT before=screen;
        switch(edge) {
        case 0:before.top+=48;break;
        case 1:before.bottom-=48;break;
        case 2:before.left+=48;break;
        default:before.right-=48;
        }
        if(!WorkArea::publish(before)) return false;
        WorkArea guard;
        guard.capture(bar);
        if(!guard.captured || !EqualRect(&guard.original,&before)) return false;
        guard.sync(GetCurrentProcessId());
        RECT monitor{},now{};
        if(!WorkArea::current(monitor,now) || !EqualRect(&now,&screen)) return false;
        guard.restore();
        if(!WorkArea::current(monitor,now) || !EqualRect(&now,&before)) return false;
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
    assert(restored && WorkArea::current(screen,after) && EqualRect(&before,&after));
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
    assert(located && moved);
    std::cout<<"Four work areas reclaimed and restored; native menu moved above test icon.\n";
}
