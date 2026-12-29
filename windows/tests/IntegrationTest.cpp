#include "platform/WorkArea.h"
#include "platform/TraySource.h"
#include <cassert>
#include "platform/TrayEvents.h"
#include <iostream>

bool activateFrame(HWND hwnd,DWORD pid,bool remembered=true,bool twice=false) {
    auto job=std::make_shared<tray::Job>();
    job->target.pid=pid;
    job->target.owner=hwnd;
    job->remembered=remembered?hwnd:nullptr;
    job->twice=twice;
    job->action=true;
    job->ambiguous=true; // Never invoke any real Explorer buttons in this test.
    tray::submit(job);
    auto end=GetTickCount64()+4000;
    while(!job->ready && GetTickCount64()<end) {
        MSG m{};
        while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&m);
        Sleep(5);
    }
    assert(job->ready);
    return job->success;
}
void testEvents(bool qt) {
    WNDCLASSW cls{};
    cls.hInstance=GetModuleHandleW(nullptr);cls.lpfnWndProc=DefWindowProcW;
    cls.lpszClassName=qt?L"Qt6TrayIconMessageWindowClass":L"Electron_NotifyIconHostWindow";
    assert(RegisterClassW(&cls));
    HWND w=CreateWindowExW(0,cls.lpszClassName,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,cls.hInstance,nullptr);
    UINT id=qt?0:42;
    assert(w && !tray::dispatch(w,0,id,{},true,false));
    for(int i=0;i<3;++i) {
        assert(tray::dispatch(w,GetCurrentProcessId(),id,{320,450},i==1,i==2));
        MSG m{};
        UINT code=WM_APP+(qt?101:1);
        assert(PeekMessageW(&m,w,code,code,PM_REMOVE));
        assert(m.wParam==(qt?MAKEWPARAM(320,450):id));
        assert(m.lParam==(i==2?WM_LBUTTONDBLCLK:i==1?(qt?WM_CONTEXTMENU:WM_RBUTTONDOWN):(qt?NIN_SELECT:WM_LBUTTONDOWN)));
        if(qt && i==2) assert(PeekMessageW(&m,w,code,code,PM_REMOVE) && m.lParam==NIN_SELECT);
    }
    assert(tray::liveOwner(w,GetCurrentProcessId()));
    DestroyWindow(w);
    assert(!tray::liveOwner(w,GetCurrentProcessId()));
}
void testMenuTracking() {
    WNDCLASSW cls{};
    cls.hInstance=GetModuleHandleW(nullptr);cls.lpfnWndProc=DefWindowProcW;
    cls.lpszClassName=L"Qt6QWindowPopup";
    assert(RegisterClassW(&cls));
    HWND menu=CreateWindowExW(WS_EX_TOOLWINDOW,cls.lpszClassName,L"",WS_POPUP,
        -4000,-4000,160,200,nullptr,nullptr,cls.hInstance,nullptr);
    HWND settings=CreateWindowExW(0,cls.lpszClassName,L"Settings",WS_OVERLAPPEDWINDOW,
        -4000,-4000,400,300,nullptr,nullptr,cls.hInstance,nullptr);
    const auto pid=GetCurrentProcessId();
    assert(menu && settings);
    ShowWindow(settings,SW_SHOWNOACTIVATE);
    assert(!tray::transientMenu(settings,pid) && !tray::transientMenu(menu,pid));
    ShowWindow(menu,SW_SHOWNOACTIVATE);
    RECT r{};
    assert(GetWindowRect(menu,&r));
    assert(tray::findMenu(pid,{r.left,r.top})==menu);
    assert(!tray::findMenu(pid,{r.right+2000,r.bottom+2000}));
    assert(!tray::transientMenu(menu,pid+1));
    ShowWindow(menu,SW_HIDE);
    assert(!tray::findMenu(pid,{r.left,r.top}) && IsWindowVisible(settings));
    DestroyWindow(menu);DestroyWindow(settings);
}
void testDelayedMenu() {
    // The test owns both ends. No real notification button is invoked.
    auto instance=GetModuleHandleW(nullptr);
    WNDCLASSW cls{};
    cls.hInstance=instance;cls.lpfnWndProc=DefWindowProcW;
    cls.lpszClassName=L"Chrome_WidgetWin_2";
    assert(RegisterClassW(&cls));
    HWND host=CreateWindowExW(0,L"Electron_NotifyIconHostWindow",L"",WS_POPUP,
        0,0,0,0,nullptr,nullptr,instance,nullptr);
    HWND menu=CreateWindowExW(WS_EX_TOOLWINDOW,cls.lpszClassName,L"",WS_POPUP,
        -4000,-4000,160,200,nullptr,nullptr,instance,nullptr);
    assert(host && menu);
    auto job=std::make_shared<tray::Job>();
    job->target.owner=host;job->target.id=19;job->target.pid=GetCurrentProcessId();
    job->point={-4000,-4000};job->context=job->action=job->ambiguous=true;
    tray::submit(job);
    MSG message{};
    auto end=GetTickCount64()+4000;
    int posted=0;
    while(!job->ready && GetTickCount64()<end) {
        while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
            if(message.hwnd==host && message.message==WM_APP+1) {
                ++posted;
                assert(message.wParam==19 && message.lParam==WM_RBUTTONDOWN);
                Sleep(550); // longer than the old native wait
                ShowWindow(menu,SW_SHOWNOACTIVATE);
            } else DispatchMessageW(&message);
        }
        Sleep(5);
    }
    assert(job->ready && posted==1 && job->success && job->popup==menu);
    assert(job->menuPid==GetCurrentProcessId() && !job->freshAttempt && !job->cachedAttempt);
    tray::MenuTargets targets;
    targets.processes={GetCurrentProcessId()+1,GetCurrentProcessId()};
    RECT bounds{};assert(GetWindowRect(menu,&bounds));
    targets.anchor=bounds;
    assert(tray::probeMenu(targets,{100,100})==menu);
    tray::probeMenu(targets,{100,100},&targets.previous);
    assert(!tray::probeMenu(targets,{100,100}));
    DestroyWindow(menu);DestroyWindow(host);
}
int main() {
    testEvents(true);testEvents(false);testMenuTracking();testDelayedMenu();
    RECT s{0,0,1920,1080};
    for(auto b:{RECT{0,0,1920,48},RECT{0,1032,1920,1080},RECT{0,0,48,1080},RECT{1872,0,1920,1080}}) {
        RECT work{};
        assert(SubtractRect(&work,&s,&b));
        auto result=taskbar::reclaim(s,work,b);
        assert(EqualRect(&s,&result));
        RECT resized{};
        assert(taskbar::alignFrame(work,work,s,16,resized) && EqualRect(&resized,&s));
        assert(!taskbar::alignFrame({15,40,645,712},work,s,16,resized));
        auto legacy=taskbar::legacyStrip(s,work,96);
        assert(EqualRect(&legacy,&s));
        RECT shifted{0,1100,1920,1148};
        auto recovered=taskbar::resolveInset(s,work,shifted,{});
        assert(EqualRect(&s,&recovered));
        auto reported=taskbar::resolveInset(s,work,{},b);
        assert(EqualRect(&s,&reported));
    }
    RECT other{0,128,1920,1020};
    auto unchanged=taskbar::reclaim(s,other,{0,0,1920,48});
    assert(EqualRect(&unchanged,&other));
    auto protectedArea=taskbar::resolveInset(s,other,{0,1080,1920,1128},{});
    assert(EqualRect(&other,&protectedArea));
    RECT top{0,48,1920,1080};
    auto moved=taskbar::resolveInset(s,top,{0,1032,1920,1080},{});
    assert(EqualRect(&moved,&s));
    assert(taskbar::reserved(s,s,0,96,63).bottom==984);
    assert(taskbar::reserved(s,s,0,0,63).bottom==1080);
    auto left=taskbar::reserved(s,s,2,80,63);
    assert(left.left==80 && left.bottom==1017);
    HWND frame=CreateWindowExW(0,L"STATIC",L"Tray activation",WS_OVERLAPPEDWINDOW,
        -4000,-4000,400,300,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(frame && !IsWindowVisible(frame));
    assert(!activateFrame(frame,0));
    assert(activateFrame(frame,GetCurrentProcessId()) && IsWindowVisible(frame));
    ShowWindow(frame,SW_SHOWMINNOACTIVE);
    assert(activateFrame(frame,GetCurrentProcessId()) && !IsIconic(frame));
    ShowWindow(frame,SW_HIDE);
    assert(activateFrame(frame,GetCurrentProcessId(),false,true) && IsWindowVisible(frame));
    HWND otherFrame=CreateWindowExW(0,L"STATIC",L"Second frame",WS_OVERLAPPEDWINDOW,
        -4000,-4000,400,300,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    ShowWindow(frame,SW_HIDE);
    assert(otherFrame && !activateFrame(frame,GetCurrentProcessId(),false));
    assert(!IsWindowVisible(frame) && !IsWindowVisible(otherFrame));
    assert(activateFrame(frame,GetCurrentProcessId()) && !IsWindowVisible(otherFrame));
    DestroyWindow(otherFrame);
    DestroyWindow(frame);
    std::cout<<"Reclaimed edges, protected insets and restored real hidden/minimized windows\n";
}
