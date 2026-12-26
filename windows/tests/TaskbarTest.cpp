#include "platform/Taskbar.h"
#include "platform/Startup.h"
#include <iostream>
#include <cwchar>
#include <iterator>

constexpr auto testClass=L"GraphiteDock.Test.Taskbar";
HWND makeBar(bool visible) {
    return CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,testClass,L"Mock",
        WS_POPUP|(visible?WS_VISIBLE:0),-100,-100,16,16,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
}
template<typename Predicate>
bool until(Predicate complete,int ms=5000) {
    const auto end=GetTickCount64()+ms;
    do {
        MSG m{};
        while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&m);
        if(complete()) return true;
        MsgWaitForMultipleObjects(0,nullptr,FALSE,15,QS_ALLINPUT);
    } while(GetTickCount64()<end);
    return false;
}

int wmain(int argc,wchar_t** argv) {
    if(argc==2 && !wcsncmp(argv[1],taskbar::argument,std::size(taskbar::argument)-1))
        return taskbar::guard(argv[1]+std::size(taskbar::argument)-1);
    auto dock=CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!dock) return 1;
    if(argc==2 && !wcscmp(argv[1],L"--simulate-dock")) {
        if(!taskbar::enable(dock)) return 2;
        // The driver ends this process without allowing normal shutdown.
        Sleep(12000);
        return 3;
    }
    WNDCLASSW cls{};
    cls.hInstance=GetModuleHandleW(nullptr);
    cls.lpfnWndProc=DefWindowProcW;
    cls.lpszClassName=testClass;
    if(!RegisterClassW(&cls)) return 4;
    HWND bar=makeBar(true);
    if(!bar || !taskbar::enable(dock,true)) return 5;
    until([]{return false;},400);
    if(!IsWindowVisible(bar) || taskbar::hidden() || !taskbar::revealed()) return 16;
    taskbar::reveal(false);
    auto visible=[&]{return IsWindowVisible(bar)!=FALSE;};
    auto hidden=[&]{return taskbar::hidden() && !visible();};
    if(!until(hidden)) return 6;
    taskbar::reveal(true);
    if(!until(visible)) return 7;
    taskbar::reveal(false);
    if(!until(hidden)) return 8;
    DestroyWindow(bar);
    bar=makeBar(true);
    if(!bar || !until(hidden)) return 9;
    taskbar::disable();
    if(!until(visible)) return 10;
    ShowWindow(bar,SW_HIDE);
    if(!taskbar::enable(dock)) return 11;
    until([]{return false;},500);
    taskbar::disable();
    if(visible()) return 12;
    if(!taskbar::restoreNative() || !until(visible)) return 15;
    auto exe=CurrentExecutablePath();
    auto cmd=L"\""+exe+L"\" --simulate-dock";
    STARTUPINFOW si{};
    si.cb=sizeof(si);
    PROCESS_INFORMATION pi{};
    if(!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi)) return 13;
    CloseHandle(pi.hThread);
    bool didHide=until([&]{return !visible();});
    bool stopped=TerminateProcess(pi.hProcess,42)!=FALSE;
    CloseHandle(pi.hProcess);
    if(!didHide || !stopped || !until(visible)) return 14;
    DestroyWindow(bar);
    DestroyWindow(dock);
    std::cout<<"Native tray, shell recreation, prior visibility and crash recovery OK\n";
}
