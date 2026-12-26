#include "ui/TrayPanel.h"
#include "platform/TraySource.h"
#include "ui/ContextMenu.h"
#include <cassert>
#include <iostream>

namespace {
int count=29,actions=0;
bool right=false,succeed=true;
std::wstring last;
}
namespace tray {
// Replace the shell boundary only. Never invoke a real desktop icon in CI.
void submit(const std::shared_ptr<Job>& job) {
    if(job->action) {
        ++actions;
        right=job->context;
        last=job->target.name;
        job->success=succeed;
    } else {
        for(int i=0;i<count;++i) {
            Item entry;
            entry.name=std::to_wstring(i);
            entry.icon.reset(CopyIcon(LoadIconW(nullptr,IDI_APPLICATION)),DestroyIcon);
            job->items.push_back(std::move(entry));
        }
        job->success=true;
    }
    job->ready=true;
}
}
void exercise(HWND owner) {
    tray::sync(owner,true,{});
    tray::sync(owner,true,{});
    HWND panel=FindWindowW(L"GraphiteDock.TrayPanel",nullptr);
    assert(panel && !IsWindowVisible(panel));
    auto click=[&](int column,int row,bool context=false){
        auto px=[&](int n){return MulDiv(n,GetDpiForWindow(panel),96);};
        auto point=MAKELPARAM(px(22+column*34),px(22+row*34));
        SendMessageW(panel,context?WM_RBUTTONDOWN:WM_LBUTTONDOWN,0,point);
        SendMessageW(panel,context?WM_RBUTTONUP:WM_LBUTTONUP,0,point);
        tray::sync(owner,true,{});
    };
    auto render=[&]{
        RECT r{};
        GetClientRect(panel,&r);
        assert(r.right>0 && r.bottom>0);
        auto dc=GetDC(panel);
        SendMessageW(panel,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(dc),PRF_CLIENT);
        ReleaseDC(panel,dc);
        return r.bottom;
    };
    auto native=[&]{
        MSG msg{};
        return PeekMessageW(&msg,owner,tray::requestNative,tray::requestNative,PM_REMOVE)!=FALSE;
    };
    auto small=render();
    auto before=actions;
    if(count>3) {
        click(0,0);
        assert(render()>small);
        click(4,4);
        click(0,0,true);
        assert(right && last==L"23" && actions==before+1 && !native());
        assert(render()==small);
        succeed=false;
        click(1,0);
        assert(!right && last==L"0" && actions==before+2 && native());
        succeed=true;
        click(4,0);
    } else {
        click(0,0);
        assert(render()>small && !native());
        click(3-count,1);
        assert(render()==small && !native());
        click(count+1,0);
    }
    assert(native());
    tray::sync(owner,false,{});
    assert(!IsWindow(panel));
}
int main() {
    HWND owner=CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(owner);
    for(count=0;count<=3;++count) exercise(owner);
    count=29;exercise(owner);
    auto self=GetCurrentProcess();
    GdiFlush();
    auto gdi=GetGuiResources(self,GR_GDIOBJECTS),user=GetGuiResources(self,GR_USEROBJECTS);
    for(int n=0;n<40;++n) exercise(owner);
    GdiFlush();
    assert(GetGuiResources(self,GR_GDIOBJECTS)<=gdi+3);
    assert(GetGuiResources(self,GR_USEROBJECTS)<=user+3);
    DestroyWindow(owner);
    std::cout<<"40 tray cycles with mock shell, paging, actions, fallback and GDI/USER checks passed\n";
}
