#include "ui/TrayPanel.h"
#include "platform/TraySource.h"
#include "ui/ContextMenu.h"
#include <objbase.h>
#include <cassert>
#include <iostream>

namespace {
int count=29,actions=0;
bool right=false,succeed=true,twice=false,accessibleOnly=false;
std::wstring last;
bool steamFixture{};
std::shared_ptr<tray::Job> pendingOpen,pendingMenu;
}
namespace tray {
bool checkFrames();
// Replace the shell boundary only. Never invoke a real desktop icon in CI.
void submit(const std::shared_ptr<Job>& job) {
    if(job->action) {
        ++actions;
        right=job->context;twice=job->twice;
        last=job->target.name;
        job->success=succeed;
        if(steamFixture && !right) {pendingOpen=job;return;}
        if(steamFixture && right) {pendingMenu=job;return;}
    } else {
        for(int i=0;i<count;++i) {
            Item entry;
            entry.promoted=count>3 && i==0;
            entry.name=steamFixture && !i ? L"Steam" : std::to_wstring(i);
            entry.pid=accessibleOnly?0:0xffff0000u+static_cast<DWORD>(i);
            entry.icon.reset(CopyIcon(LoadIconW(nullptr,i%3==0?IDI_APPLICATION:i%3==1?IDI_INFORMATION:IDI_WARNING)),DestroyIcon);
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
    if(count==9) {assert(tray::checkFrames());tray::sync(owner,false,{});return;}
    auto click=[&](int column,int row,bool context=false){
        auto px=[&](int n){return MulDiv(n,GetDpiForWindow(panel),96);};
        auto point=MAKELPARAM(px(33+column*36),px(33+row*36));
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
    auto collapsedHeight=render();
    auto before=actions;
    click(0,0);
    assert(render()>collapsedHeight && !native());
    if(count>3) {
        RECT r{};
        GetClientRect(panel,&r);
        auto send=[&](int x,int y,bool context) {
            SendMessageW(panel,context?WM_RBUTTONDOWN:WM_LBUTTONDOWN,0,MAKELPARAM(x,y));
            SendMessageW(panel,context?WM_RBUTTONUP:WM_LBUTTONUP,0,MAKELPARAM(x,y));
            tray::sync(owner,true,{});
        };
        auto px=[&](int n){return MulDiv(n,GetDpiForWindow(panel),96);};
        send(r.right/2+px(80),px(199),false);
        send(r.right/2-px(80),px(33),true);
        assert(right && last==L"21" && actions==before+1 && !native());
        assert(render()>collapsedHeight);
        GetClientRect(panel,&r);
        succeed=false;
        send(px(69),r.bottom-px(33),false);
        assert(!right && last==L"0" && actions==before+2 && !native());
        succeed=true;
        auto drag=[&](int fromX,int fromY){
            SendMessageW(panel,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(fromX,fromY));
            auto arrow=MAKELPARAM(px(33),r.bottom-px(33));
            SendMessageW(panel,WM_MOUSEMOVE,MK_LBUTTON,arrow);
            SendMessageW(panel,WM_LBUTTONUP,0,arrow);
        };
        drag(px(69),r.bottom-px(33));
        RECT changed{};
        GetClientRect(panel,&changed);
        assert(changed.right<r.right && actions==before+2 && !native());
        drag(changed.right/2-px(80),px(33));
        GetClientRect(panel,&changed);
        assert(changed.right==r.right && actions==before+2 && !native());
        auto pin=MAKELPARAM(px(69),r.bottom-px(33));
        SendMessageW(panel,WM_LBUTTONDOWN,MK_LBUTTON,pin);
        SendMessageW(panel,WM_LBUTTONUP,0,pin);
        SendMessageW(panel,WM_LBUTTONDBLCLK,MK_LBUTTON,pin);
        SendMessageW(panel,WM_LBUTTONUP,0,pin);
        tray::sync(owner,true,{});
        assert(actions==before+3 && !native());
        send(px(33),r.bottom-px(33),false);
    } else {
        click(0,2);
    }
    assert(render()==collapsedHeight && !native());
    tray::sync(owner,false,{});
    assert(!IsWindow(panel));
}
int main() {
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    HWND owner=CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(owner);
    for(count=0;count<=3;++count) exercise(owner);
    tray::setIcon(LoadIconW(nullptr,IDI_APPLICATION));
    count=9;exercise(owner);
    tray::setIcon(nullptr);
    count=29;exercise(owner);
    // Accessibility-only buttons take one default action for a double click.
    accessibleOnly=true;
    tray::sync(owner,true,{});tray::sync(owner,true,{});
    auto window=FindWindowW(L"GraphiteDock.TrayPanel",nullptr);
    auto px=[&](int n){return MulDiv(n,GetDpiForWindow(window),96);};
    auto icon=MAKELPARAM(px(69),px(33));
    auto press=[&](UINT first,UINT lastMessage) {
        SendMessageW(window,first,MK_LBUTTON,icon);
        SendMessageW(window,lastMessage,0,icon);
    };
    int before=actions;
    press(WM_LBUTTONDOWN,WM_LBUTTONUP);
    assert(actions==before);
    press(WM_LBUTTONDBLCLK,WM_LBUTTONUP);
    tray::sync(owner,true,{});
    assert(actions==before+1 && twice && !right);
    press(WM_LBUTTONDOWN,WM_LBUTTONUP);
    SendMessageW(window,WM_TIMER,6,0);
    tray::sync(owner,true,{});
    assert(actions==before+2 && !twice);
    tray::close();
    accessibleOnly=false;
    tray::setIcon(LoadIconW(nullptr,IDI_APPLICATION));
    count=0;tray::sync(owner,true,{});tray::sync(owner,true,{});
    window=FindWindowW(L"GraphiteDock.TrayPanel",nullptr);
    assert(window && (GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_TOPMOST));
    MSG cmd{};
    press(WM_LBUTTONDOWN,WM_LBUTTONUP);
    assert(PeekMessageW(&cmd,owner,tray::requestSettings,tray::requestSettings,PM_REMOVE));
    press(WM_RBUTTONDOWN,WM_RBUTTONUP);
    assert(PeekMessageW(&cmd,owner,tray::requestMenu,tray::requestMenu,PM_REMOVE));
    assert(actions==before+2);
    tray::configure({32,20,68,100,22,0,false,false,true});
    assert(!(GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_TOPMOST));
    tray::configure({});tray::setIcon(nullptr);tray::close();
    count=29;
    // A long-running restore must not swallow a right click.
    steamFixture=true;
    tray::sync(owner,true,{});tray::sync(owner,true,{});
    window=FindWindowW(L"GraphiteDock.TrayPanel",nullptr);
    before=actions;
    press(WM_LBUTTONDOWN,WM_LBUTTONUP);
    assert(pendingOpen && !pendingOpen->ready && !right && actions==before+1);
    press(WM_RBUTTONDOWN,WM_RBUTTONUP);
    assert(pendingOpen->cancelled && right && last==L"Steam" && actions==before+2);
    pendingOpen->ready=true;
    // Receive the shell's show notification before the polling timer fires.
    // Keep an unrelated popup and a later submenu at their native positions.
    pendingMenu->menus.processes={GetCurrentProcessId()};
    pendingMenu->armed=true;
    pendingMenu->requested=true;
    WNDCLASSW cls{};cls.hInstance=GetModuleHandleW(nullptr);cls.lpfnWndProc=DefWindowProcW;
    cls.lpszClassName=L"Qt6TestPopup";
    assert(RegisterClassW(&cls));
    auto cell=pendingMenu->cell;
    assert(!IsRectEmpty(&cell));
    HWND menu=CreateWindowExW(WS_EX_TOOLWINDOW,cls.lpszClassName,L"",WS_POPUP,
        cell.left-154,cell.top-120,190,154,nullptr,nullptr,cls.hInstance,nullptr);
    assert(menu);
    ShowWindow(menu,SW_SHOWNOACTIVATE);
    pendingMenu->menus.previous={menu};
    assert(!tray::popupShown(menu));
    pendingMenu->menus.previous.clear();
    assert(tray::popupShown(menu) && pendingMenu->earlyPopup==menu && pendingMenu->earlyMoved);
    RECT result{};
    assert(GetWindowRect(menu,&result) && result.bottom==cell.top-pendingMenu->menuGap);
    assert(!tray::popupShown(menu));
    int nativeX=result.left-19;
    SetWindowPos(menu,nullptr,nativeX,result.top,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER);
    tray::sync(owner,true,{});
    assert(GetWindowRect(menu,&result) && result.left==nativeX);
    DestroyWindow(menu);
    pendingMenu.reset();

    assert(actions==before+2);
    tray::close();pendingOpen.reset();steamFixture=false;
    auto self=GetCurrentProcess();
    GdiFlush();
    auto gdi=GetGuiResources(self,GR_GDIOBJECTS),user=GetGuiResources(self,GR_USEROBJECTS);
    for(int n=0;n<40;++n) exercise(owner);
    GdiFlush();
    assert(GetGuiResources(self,GR_GDIOBJECTS)<=gdi+3);
    assert(GetGuiResources(self,GR_USEROBJECTS)<=user+3);
    DestroyWindow(owner);
    CoUninitialize();
    std::cout<<"40 tray cycles with mock shell, paging, actions, fallback and GDI/USER checks passed\n";
}
