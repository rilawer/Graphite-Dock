#include <windows.h>
#include "ui/ContextMenu.h"
#include <cassert>
#include <iostream>
#include <objbase.h>
bool ExerciseHiddenPopup();

static void checkPopupFrames() {
    // Emulate an animation wakeup while the nested menu pump owns input.
    HANDLE timer=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    assert(timer);
    static int frames{};
    popup::FramePump pump{timer,[] { ++frames; }};
    MSG msg{};
    PeekMessageW(&msg,nullptr,0,0,PM_NOREMOVE);
    for(int i=1;i<=16;++i) {
        assert(PostThreadMessageW(GetCurrentThreadId(),WM_APP+100,0,0));
        assert(SetEvent(timer));
        do {assert(pump.next(msg)>0);} while(msg.message!=WM_APP+100);
        std::cerr<<"menu frame "<<frames<<" of "<<i<<std::endl;
        assert(frames==i);
        assert(WaitForSingleObject(timer,0)==WAIT_TIMEOUT);
    }
    CloseHandle(timer);
}
int main() {
    checkPopupFrames();
    if (FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 4;
    struct Cleanup { ~Cleanup(){ CoUninitialize(); } } cleanup;
    for(int i=0;i<4;++i) if(!ExerciseHiddenPopup()) return 1;
    GdiFlush();
    auto process=GetCurrentProcess();
    const auto gdi=GetGuiResources(process,GR_GDIOBJECTS);
    const auto user=GetGuiResources(process,GR_USEROBJECTS);
    for(int i=0;i<100;++i) if(!ExerciseHiddenPopup()) return 2;
    GdiFlush();
    const auto afterGdi=GetGuiResources(process,GR_GDIOBJECTS);
    const auto afterUser=GetGuiResources(process,GR_USEROBJECTS);
    std::cout<<"100 hidden menu cycles, GDI "<<gdi<<" -> "<<afterGdi
             <<", USER "<<user<<" -> "<<afterUser<<'\n';
    return afterGdi>gdi+3 || afterUser>user+3 ? 3 : 0;
}
