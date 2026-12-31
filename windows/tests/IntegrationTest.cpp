#include "platform/WorkArea.h"
#include "platform/TraySource.h"
#include <cassert>
#include <thread>
#include "platform/TrayMask.h"
#include "platform/TrayDiscord.h"
#include "platform/TrayEvents.h"
#include "platform/TrayLookup.h"
#include <iostream>
#include "platform/TrayCleanup.h"
#include "platform/TraySteam.h"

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
    tray::Job request;
    request.context=true;request.cell={-380,860,-340,915};request.menuGap=10;request.point={-351,900};
    const auto origin=tray::contextPoint(request,tray::handler(w,id));
    assert(origin.x==(qt?-360:-351) && origin.y==(qt?850:900));
    request.context=false;
    assert(tray::contextPoint(request,tray::handler(w,id)).y==900);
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
void testDiscordGuid() {
    auto instance=GetModuleHandleW(nullptr);
    HWND host=CreateWindowExW(0,L"Electron_NotifyIconHostWindow",L"",WS_POPUP,
        0,0,0,0,nullptr,nullptr,instance,nullptr);
    HWND worker=CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,0,0,nullptr,nullptr,instance,nullptr);
    const auto pid=GetCurrentProcessId();
    tray::Item discord;
    discord.supplemental=true;discord.guid.Data1=42;discord.image=L"C:/Example/Discord.exe";
    discord.pid=pid+1;
    tray::lookup::Processes running{{pid,{discord.image,{worker,host}}},{pid+1,{discord.image,{}}}};
    assert(host && worker);
    auto duplicate=discord;
    assert(!tray::lookup::bindGuidHost(duplicate,running,{discord,duplicate}));
    assert(tray::lookup::bindGuidHost(discord,running,{discord}));
    assert(discord.owner==host && discord.pid==pid && discord.id==3 && discord.guidHost);
    assert(tray::dispatch(discord.owner,discord.pid,discord.id,{},true,false));
    MSG msg{};
    assert(PeekMessageW(&msg,host,WM_APP+1,WM_APP+1,PM_REMOVE));
    assert(msg.wParam==3 && msg.lParam==WM_RBUTTONDOWN);
    duplicate.id=17;
    assert(tray::lookup::bindGuidHost(duplicate,running,{duplicate}) && duplicate.id==17);
    DestroyWindow(host);DestroyWindow(worker);
}

// Expose the test button only when the flyout opens. The shell adapter
// is restricted to this process, so CI cannot click a real tray icon.
void testEmptyTray() {
    auto instance=GetModuleHandleW(nullptr);
    WNDCLASSW cls{};
    cls.hInstance=instance;cls.lpfnWndProc=DefWindowProcW;
    cls.lpszClassName=L"TopLevelWindowForOverflowXamlIsland";
    assert(RegisterClassW(&cls));
    HWND root=CreateWindowExW(WS_EX_TOOLWINDOW,cls.lpszClassName,L"",WS_POPUP,
        -4000,-4000,300,220,nullptr,nullptr,instance,nullptr);
    cls.lpszClassName=L"Windows.UI.Composition.DesktopWindowContentBridge";
    assert(RegisterClassW(&cls));
    HWND bridge=CreateWindowExW(0,cls.lpszClassName,L"",WS_CHILD|WS_VISIBLE,
        0,0,300,220,root,nullptr,instance,nullptr);
    assert(root && bridge);
    tray::testFlyout=root;
    auto job=std::make_shared<tray::Job>();
    job->target.owner=root;job->target.id=1;job->target.pid=GetCurrentProcessId();
    job->target.name=L"Steam — синхронизация";
    job->point={-4000,-4000};job->context=job->action=job->allowAlias=true;
    tray::submit(job);
    auto end=GetTickCount64()+6000;
    HWND button{};
    while((!job->ready || IsWindowVisible(root)) && GetTickCount64()<end) {
        MSG m{};
        while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&m);
        if(!button && IsWindowVisible(root)) {
            assert(tray::mask::clipped(root));
            button=CreateWindowExW(0,L"BUTTON",L"Steam",WS_CHILD|WS_VISIBLE,
                12,12,100,36,bridge,nullptr,instance,nullptr);
            assert(button);
        }
        Sleep(3);
    }
    assert(job->ready && button && !IsWindowVisible(root));
    assert(job->accessible==0 && job->bridges && job->expandedButtons==1);
    assert(job->freshAttempt && job->aliasMatch && job->menuResult!=E_PENDING);
    // A second click sees the existing button under a hidden flyout. Simulate
    // an asynchronous provider while retaining real Windows UIA discovery.
    static std::atomic<int> requests{};
    static std::atomic<ULONGLONG> requestedAt{};
    auto repeat=std::make_shared<tray::Job>();
    repeat->target=job->target;repeat->point=job->point;
    repeat->context=repeat->action=repeat->allowAlias=true;
    repeat->testContext=[]()->HRESULT {
        ++requests;
        if(!IsWindowVisible(tray::testFlyout) || !tray::mask::clipped(tray::testFlyout)) return E_FAIL;
        requestedAt=GetTickCount64();
        return S_OK;
    };
    HWND popup=CreateWindowExW(WS_EX_TOOLWINDOW,L"Chrome_WidgetWin_2",L"",WS_POPUP,
        -4000,-4000,160,200,nullptr,nullptr,instance,nullptr);
    assert(popup);
    tray::submit(repeat);
    end=GetTickCount64()+4800;
    while((!repeat->ready || IsWindowVisible(root)) && GetTickCount64()<end) {
        MSG m{};
        while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&m);
        if(requestedAt.load() && GetTickCount64()>=requestedAt.load()+130 && !IsWindowVisible(popup)) {
            assert(IsWindowVisible(root));
            ShowWindow(popup,SW_SHOWNOACTIVATE);
        }
        Sleep(3);
    }
    assert(repeat->ready && requests==1 && repeat->success && repeat->popup==popup);
    assert(!repeat->cachedAttempt && repeat->freshAttempt && !IsWindowVisible(root));
    assert(IsWindowVisible(popup));
    assert(repeat->masked && !tray::mask::clipped(root) && !GetPropW(root,tray::mask::marker));
    DestroyWindow(popup);
    // If the user opened the flyout, a lookup miss must leave it visible.
    ShowWindow(root,SW_SHOWNOACTIVATE);
    auto miss=std::make_shared<tray::Job>();
    miss->target.owner=root;miss->target.pid=GetCurrentProcessId();
    miss->target.name=L"Unrelated application";
    miss->context=miss->action=true;
    tray::submit(miss);
    end=GetTickCount64()+4800;
    while(!miss->ready && GetTickCount64()<end) {
        MSG m{};
        while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&m);
        Sleep(3);
    }
    assert(miss->ready && !miss->success && !miss->freshAttempt && IsWindowVisible(root));
    assert(std::string_view(miss->expansion)=="already-visible");
    tray::testFlyout=nullptr;
    DestroyWindow(root);
}
// Simulate Explorer before its first overflow grid exists. The only way to
// create it is through a real UI Automation click on a localized button.
void testMissingFlyout() {
    static int clicks{};
    static std::atomic<int> requests{};
    auto instance=GetModuleHandleW(nullptr);
    WNDCLASSW cls{};
    cls.hInstance=instance;cls.lpszClassName=L"GraphiteTestBar";
    cls.lpfnWndProc=[](HWND w,UINT msg,WPARAM wp,LPARAM lp)->LRESULT {
        if(msg!=WM_COMMAND || HIWORD(wp)!=BN_CLICKED) return DefWindowProcW(w,msg,wp,lp);
        assert(LOWORD(wp)==2 && !tray::testFlyout.load());
        ++clicks;
        HWND grid=CreateWindowExW(WS_EX_TOOLWINDOW,L"TopLevelWindowForOverflowXamlIsland",L"",
            WS_POPUP,-4000,-4000,300,220,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        assert(grid && CreateWindowExW(0,L"BUTTON",L"Steam",WS_CHILD|WS_VISIBLE,
            12,12,100,36,grid,nullptr,GetModuleHandleW(nullptr),nullptr));
        ShowWindow(grid,SW_SHOWNOACTIVATE);
        tray::testFlyout=grid;
        return 0;
    };
    assert(RegisterClassW(&cls));
    HWND bar=CreateWindowExW(WS_EX_TOOLWINDOW,cls.lpszClassName,L"",WS_POPUP|WS_VISIBLE,
        -4000,-4000,420,48,nullptr,nullptr,instance,nullptr);
    assert(bar);
    tray::testTaskbar=bar;
    assert(CreateWindowExW(0,L"BUTTON",L"Steam - Show hidden icons",WS_CHILD|WS_VISIBLE,
        0,0,180,40,bar,reinterpret_cast<HMENU>(1),instance,nullptr));
    auto run=[&](const std::shared_ptr<tray::Job>& job,HWND popup=nullptr) {
        tray::submit(job);
        auto end=GetTickCount64()+4800;
        while((!job->ready || IsWindowVisible(tray::testFlyout.load())) && GetTickCount64()<end) {
            MSG m{};
            while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&m);
            if(popup && requests.load() && !IsWindowVisible(popup)) ShowWindow(popup,SW_SHOWNOACTIVATE);
            Sleep(3);
        }
        assert(job->ready && !IsWindowVisible(tray::testFlyout.load()));
    };
    auto miss=std::make_shared<tray::Job>();
    miss->preparing=true;
    run(miss);
    assert(!clicks && !miss->chevron && !miss->accessible);
    HWND arrow=CreateWindowExW(0,L"BUTTON",L"Показать скрытые значки",WS_CHILD|WS_VISIBLE,
        180,0,220,40,bar,reinterpret_cast<HMENU>(2),instance,nullptr);
    assert(arrow);
    auto warm=std::make_shared<tray::Job>();
    warm->preparing=true;
    run(warm);
    assert(clicks==1 && warm->chevron && warm->expandedButtons==1 && warm->accessible==1);
    assert(std::string_view(warm->expansion)=="chevron");
    for(int pass=0;pass<2;++pass) {
        if(pass==0) tray::testTaskbar=nullptr; // hidden taskbar, grid was prepared
        else {
            tray::testTaskbar=bar;
            SetWindowTextW(arrow,L"Show hidden icons");
        }
        HWND popup=CreateWindowExW(WS_EX_TOOLWINDOW,L"Chrome_WidgetWin_2",L"",WS_POPUP,
            -4000,-4000,160,200,nullptr,nullptr,instance,nullptr);
        assert(popup);
        requests=0;
        auto job=std::make_shared<tray::Job>();
        job->target.owner=bar;job->target.id=1;job->target.pid=GetCurrentProcessId();
        job->target.name=L"Steam — синхронизация";
        job->point={-4000,-4000};job->context=job->action=job->allowAlias=true;
        job->testContext=[]()->HRESULT {
            if(!IsWindowVisible(tray::testFlyout.load())) return E_FAIL;
            ++requests;
            return S_OK;
        };
        run(job,popup);
        assert(clicks==1); // a context click must never invoke the system arrow
        if(!pass) {
            assert(job->success && requests==1 && job->popup==popup && job->expandedButtons==1);
            assert(job->aliasMatch && job->freshAttempt && job->masked);
            assert(!tray::mask::clipped(tray::testFlyout));
        } else {
            assert(!job->success && !requests && !tray::testFlyout.load() && job->chevron);
            assert(std::string_view(job->expansion)=="no-flyout");
        }
        DestroyWindow(popup);
        if(auto grid=tray::testFlyout.exchange(nullptr)) DestroyWindow(grid);
    }
    tray::testTaskbar=nullptr;
    DestroyWindow(bar);
}
void testDiscordOpen() {
    auto instance=GetModuleHandleW(nullptr);
    WNDCLASSW cls{};
    cls.hInstance=instance;cls.lpfnWndProc=DefWindowProcW;cls.lpszClassName=L"Chrome_WidgetWin_1";
    assert(RegisterClassW(&cls));
    HWND host=CreateWindowExW(0,L"Electron_NotifyIconHostWindow",L"",WS_POPUP,
        0,0,0,0,nullptr,nullptr,instance,nullptr);
    HWND overlay=CreateWindowExW(WS_EX_TOOLWINDOW,cls.lpszClassName,L"Discord",WS_POPUP,
        -4000,-4000,400,320,nullptr,nullptr,instance,nullptr);
    auto createMain=[&] {
        return CreateWindowExW(WS_EX_APPWINDOW,cls.lpszClassName,L"General | Discord",WS_OVERLAPPEDWINDOW,
            -4000,-4000,650,480,nullptr,nullptr,instance,nullptr);
    };
    HWND frame=createMain();
    assert(frame && host && overlay);
    auto pid=GetCurrentProcessId();
    const std::map<DWORD,std::wstring> group{{pid,tray::frames::pathOf(pid)}};
    tray::Job job;
    job.target.name=L"Discord";job.target.pid=pid;job.target.id=3;job.target.owner=host;
    job.allowAlias=true;
    assert(tray::discord::eligible(job,L"Discord.exe"));
    assert(!tray::discord::eligible(job,L"DiscordHelper.exe"));
    job.context=true;
    assert(!tray::discord::eligible(job,L"Discord.exe"));
    job.context=false;
    for(int pass=0;pass<3;++pass) {
        if(pass==1) ShowWindow(frame,SW_MINIMIZE);
        if(pass==2) {DestroyWindow(frame);frame=nullptr;}
        job.nativeSent=false;
        std::atomic<bool> done{};
        bool ok=false;
        std::thread worker([&] {ok=tray::discord::open(job,group);done=true;});
        int posts=0;
        auto until=GetTickCount64()+3000;
        while(!done && GetTickCount64()<until) {
            MSG m{};
            while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) {
                if(m.hwnd==host && m.message==WM_APP+1) {
                    assert(pass==2 && !frame && m.wParam==3 && m.lParam==WM_LBUTTONDBLCLK);
                    ++posts;frame=createMain();
                    ShowWindow(frame,SW_SHOWNOACTIVATE);
                } else DispatchMessageW(&m);
            }
            Sleep(2);
        }
        assert(done);
        worker.join();
        assert(ok && posts==(pass==2) && job.nativeSent==(pass==2));
        assert(IsWindowVisible(frame) && !IsIconic(frame) && !IsWindowVisible(overlay));
    }
    DestroyWindow(frame);DestroyWindow(overlay);DestroyWindow(host);
}
void testRestoreClip() {
    HWND w=CreateWindowExW(WS_EX_TOOLWINDOW,L"TopLevelWindowForOverflowXamlIsland",L"",WS_POPUP,
        -4000,-4000,240,200,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    const auto pid=GetCurrentProcessId();
    assert(w && SetWindowRgn(w,CreateRectRgn(3,4,123,128),FALSE));
    {
        tray::mask::Clip session;
        assert(session.apply(w,pid) && tray::mask::clipped(w));
        ShowWindow(w,SW_SHOWNOACTIVATE);
        tray::mask::recover(w,pid,pid+1);
        assert(tray::mask::clipped(w));
    }
    RECT rect{};
    assert(!IsWindowVisible(w) && !GetPropW(w,tray::mask::marker));
    assert(GetWindowRgnBox(w,&rect)==SIMPLEREGION && rect.left==3 && rect.bottom==128);
    ShowWindow(w,SW_SHOWNOACTIVATE);
    {tray::mask::Clip session;assert(!session.apply(w,pid));}
    assert(IsWindowVisible(w));
    ShowWindow(w,SW_HIDE);
    assert(SetWindowRgn(w,nullptr,FALSE));
    {
        tray::mask::Clip session;
        assert(session.apply(w,pid));
        tray::mask::recover(w,pid,pid);
        assert(!tray::mask::clipped(w) && !GetPropW(w,tray::mask::marker));
    }
    DestroyWindow(w);
}
void testSnapshot() {
    std::vector<BYTE> png{137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,16,0,0,0,16,8,6,0,0,0,31,243,255,97,0,0,0,25,73,68,65,84,120,156,99,16,170,89,245,159,18,204,48,106,192,168,1,163,6,12,23,3,0,132,242,55,31,51,34,103,249,0,0,0,0,73,69,78,68,174,66,96,130};
    auto h=tray::lookup::decodeIcon(png);
    assert(h);DestroyIcon(h);
    png[16]=1;
    assert(!tray::lookup::decodeIcon(png));
    png.resize(16);
    assert(!tray::lookup::decodeIcon(png));
    using tray::Artwork;
    std::vector<tray::lookup::ArtRecord> entries{{L"A",L"",L"NVIDIA Settings",Artwork::Nvidia}};
    assert(tray::lookup::artIndex(entries,L"NVIDIA App")==0);
    entries.push_back({L"B",L"",L"NVIDIA Control Panel",Artwork::Nvidia});
    assert(tray::lookup::artIndex(entries,L"NVIDIA App")==-1);
    assert(tray::lookup::artIndex(entries,L"NVIDIA Settings")==0);
}
void testStaleFrame() {
    RECT screen{0,0,1920,1080};
    for(int dpi:{96,120,144,168,192,240,288}) for(int side=0;side<4;++side) {
        auto stale=screen;
        int n=MulDiv(48,dpi,96);
        if(side==0) stale.top+=n;
        if(side==1) stale.left+=n;
        if(side==2) stale.bottom-=n;
        if(side==3) stale.right-=n;
        auto frame=stale;
        InflateRect(&frame,8,8);
        RECT dest{},expected=screen;
        InflateRect(&expected,8,8);
        assert(taskbar::staleFrame(frame,stale,screen,screen,dpi,0,dest));
        assert(EqualRect(&dest,&expected));
        auto released=taskbar::releasedArea(screen,stale,{},{},dpi);
        assert(EqualRect(&released,&screen));
        assert(!taskbar::staleFrame(expected,screen,screen,stale,dpi,0,dest));
    }
    RECT result{};
    for(auto keep:{RECT{0,48,1920,1032},RECT{80,80,900,740},RECT{0,160,1920,1080}})
        assert(!taskbar::staleFrame(keep,keep,screen,screen,96,48,result));
}
void testCleanup() {
    using namespace tray;
    Job scan;
    auto push=[&](const wchar_t* name,DWORD pid,const wchar_t* path,UINT id) {
        Item t;
        t.name=name;t.image=path;t.pid=pid;t.id=id;
        t.owner=pid?reinterpret_cast<HWND>(static_cast<UINT_PTR>(pid)):nullptr;
        scan.items.push_back(t);
    };
    push(L"Explorer",41,L"explorer.exe",1);
    push(L"Проводник",0,L"",0);
    push(L"Безопасное извлечение устройств и дисков",41,L"explorer.exe",2);
    push(L"Safely Remove Hardware and Eject Media",0,L"",0);
    scan.items.back().promoted=true;
    push(L"Bluetooth",41,L"explorer.exe",3);
    push(L"Safely Remove Hardware",42,L"DeviceTool.exe",1);
    push(L"Same label",43,L"tool.exe",1);
    push(L"Same label",43,L"tool.exe",2);
    push(L"Changed title",43,L"tool.exe",2);
    push(L"Another",44,L"test.exe",2);
    scan.items.back().guid.Data1=19;
    push(L"Same registration",45,L"test.exe",3);
    scan.items.back().guid.Data1=19;
    cleanNotifications(scan,41);
    assert(scan.filtered==2 && scan.merged==3 && scan.items.size()==6);
    assert(scan.items[0].pid==41 && scan.items[0].promoted && scan.items[1].name==L"Bluetooth");
    assert(scan.items[2].pid==42 && scan.items[3].id==1 && scan.items[4].id==2);
}
void testIconPriority() {
    using namespace tray;
    Item live;
    live.pid=41;live.owner=GetDesktopWindow();live.id=42;
    live.name=L"Steam";live.image=L"C:\\Steam\\Steam.exe";live.guid.Data1=19;
    live.takeIcon(CopyIcon(LoadIconW(nullptr,IDI_INFORMATION)),IconSource::Live);
    assert(live.icon);
    auto fallback=live;
    fallback.supplemental=true;fallback.owner=nullptr;
    fallback.takeIcon(CopyIcon(LoadIconW(nullptr,IDI_APPLICATION)),IconSource::File);
    assert(fallback.icon && fallback.icon!=live.icon);
    auto cache=fallback;
    cache.takeIcon(CopyIcon(LoadIconW(nullptr,IDI_WARNING)),IconSource::Snapshot);
    assert(sameRegistration(live,fallback));
    for(bool reverse:{false,true}) {
        Job scan;
        scan.items={fallback,cache,live};
        if(reverse) std::reverse(scan.items.begin(),scan.items.end());
        cleanNotifications(scan,90);
        assert(scan.items.size()==1 && scan.items.front().icon==live.icon);
        assert(scan.items.front().owner==live.owner && scan.items.front().source==IconSource::Live);
    }
    fallback.preferIcon(cache);
    assert(fallback.icon==cache.icon);
    fallback.preferIcon(live);
    assert(fallback.icon==live.icon);
    fallback.pid++;
    assert(!sameRegistration(live,fallback));
    fallback.pid=live.pid;fallback.guid.Data1++;
    assert(!sameRegistration(live,fallback));
    std::vector<lookup::ArtRecord> records{{L"A",live.image,L"Steam",Artwork::Generic},
        {L"B",L"C:\\Another.exe",L"Steam",Artwork::Generic}};
    assert(lookup::artIndex(records,L"Steam")==-1);
    assert(lookup::artIndex(records,L"Steam",live.image)==0);
    assert(lookup::artIndex(records,L"Steam",L"C:\\Unknown.exe")==-1);
}
void testSteam() {
    using namespace tray;
    Job job;
    auto pid=GetCurrentProcessId();
    job.target.name=L"Steam";job.target.pid=pid;job.allowAlias=true;
    assert(steam::eligible(job,L"C:\\Steam\\Steam.exe"));
    assert(!steam::eligible(job,L"steamwebhelper.exe"));
    job.context=true;
    assert(!steam::eligible(job,L"steam.exe"));
    job.context=false;job.ambiguous=true;
    assert(!steam::eligible(job,L"steam.exe"));
    job.ambiguous=false;
    HWND main=CreateWindowExW(WS_EX_APPWINDOW,L"STATIC",L"Steam",WS_OVERLAPPEDWINDOW,
        20,20,600,350,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    HWND other=CreateWindowExW(WS_EX_APPWINDOW,L"STATIC",L"Friends",WS_OVERLAPPEDWINDOW|WS_VISIBLE,
        20,20,350,240,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(main && other);
    const std::map<DWORD,std::wstring> group{{pid,frames::pathOf(pid)}};
    int calls=0;
    assert(steam::show(job,group,[&]{++calls;ShowWindow(main,SW_SHOW);return true;}));
    assert(calls==1 && IsWindowVisible(main) && strcmp(job.method,"steam-requested"));
    ShowWindow(main,SW_HIDE);
    assert(!steam::show(job,group,[&]{++calls;return false;}));
    assert(calls==2);
    job.cancelled=true;
    assert(!steam::show(job,group,[&]{++calls;return true;}) && calls==2);
    DestroyWindow(main);DestroyWindow(other);
}
int main() {
    testCleanup();testIconPriority();testSteam();
    testSnapshot();testStaleFrame();
    testEvents(true);testEvents(false);testMenuTracking();testDelayedMenu();testDiscordGuid();testEmptyTray();testMissingFlyout();testRestoreClip();testDiscordOpen();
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
