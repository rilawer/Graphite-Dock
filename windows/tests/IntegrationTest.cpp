#include "platform/WorkArea.h"
#include "platform/TraySource.h"
#include <cassert>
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
int main() {
    RECT s{0,0,1920,1080};
    for(auto b:{RECT{0,0,1920,48},RECT{0,1032,1920,1080},RECT{0,0,48,1080},RECT{1872,0,1920,1080}}) {
        RECT work{};
        assert(SubtractRect(&work,&s,&b));
        auto result=taskbar::reclaim(s,work,b);
        assert(EqualRect(&s,&result));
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
