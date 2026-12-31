#include <iterator>
#include "platform/WorkArea.h"
#include "platform/Taskbar.h"
#include "platform/TrayMask.h"
#include "platform/Startup.h"
#include <cwchar>

namespace taskbar {
namespace {
struct Handle {
    HANDLE value{};
    Handle()=default;
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    ~Handle(){reset();}
    void reset(HANDLE next=nullptr){if(value) CloseHandle(value); value=next;}
    bool signalled() const {return value && WaitForSingleObject(value,0)==WAIT_OBJECT_0;}
};

// Each session is tied to a live dock process. The guard opens its own
// SYNCHRONIZE handle so it also wakes if the dock exits without cleanup.
struct Signals {
    Handle stop,show,wake,owned;
    bool open(DWORD pid,bool create) {
        const auto prefix=L"Local\\GraphiteDock.Taskbar."+std::to_wstring(pid)+L".";
        auto event=[&](Handle& h,const wchar_t* suffix,bool manual=true) {
            auto name=prefix+suffix;
            if(create) {
                SetLastError(ERROR_SUCCESS);
                HANDLE e=CreateEventW(nullptr,manual,FALSE,name.c_str());
                const auto error=GetLastError();
                h.reset(e);
                return e && error!=ERROR_ALREADY_EXISTS;
            }
            h.reset(OpenEventW(SYNCHRONIZE|EVENT_MODIFY_STATE,FALSE,name.c_str()));
            return h.value!=nullptr;
        };
        return event(stop,L"Stop") && event(show,L"Show") &&
               event(wake,L"Wake",false) && event(owned,L"Owned");
    }
    void close(){stop.reset();show.reset();wake.reset();owned.reset();}
};
Signals signals;
Handle process;
HWND owner{};
DWORD windowPid(HWND w) {
    DWORD pid{};
    if(w) GetWindowThreadProcessId(w,&pid);
    return pid;
}
HWND primary() {
#ifdef GRAPHITE_TASKBAR_TEST
    return FindWindowW(L"GraphiteDock.Test.Taskbar",nullptr);
#else
    HWND w=FindWindowW(L"Shell_TrayWnd",nullptr);
    const auto pid=windowPid(w);
    return pid && pid==windowPid(GetShellWindow())?w:nullptr;
#endif
}
bool sameImage(HANDLE parent) {
    wchar_t image[32768];
    DWORD size=static_cast<DWORD>(std::size(image));
    return QueryFullProcessImageNameW(parent,0,image,&size) &&
           !_wcsicmp(image,CurrentExecutablePath().c_str());
}
struct Bar {
    WorkArea area;
    HWND window{};
    DWORD pid{};
    bool changed=false;
    unsigned attempts=0;
    bool valid() const {return window && windowPid(window)==pid && window==primary();}
    void restore() {
        area.restore();
        if(changed && valid()) ShowWindowAsync(window,SW_SHOWNOACTIVATE);
        changed=false;
        attempts=0;
    }
    ~Bar(){restore();}
};
} // namespace

int guard(const wchar_t* parentId) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    wchar_t* end{};
    const auto pid=wcstoul(parentId,&end,10);
    if(!pid || *end) return 1;
    Handle parent;
    parent.reset(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    if(!parent.value || !sameImage(parent.value) || !signals.open(pid,false)) return 2;
#ifndef GRAPHITE_TASKBAR_TEST
    if(!RegisterHotKey(nullptr,1,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,VK_F11)) return 3;
#endif
    // No persistent changes to Explorer, work areas or auto-hide settings.
    HANDLE waits[]={parent.value,signals.stop.value,signals.wake.value};
    struct ReleaseOverflow {
        DWORD dock;
        ~ReleaseOverflow(){tray::mask::recoverShell(dock);}
    } release{pid};
    Bar bar;
    unsigned missing=0;
    for(;;) {
        if(parent.signalled() || signals.stop.signalled()) return 0;
        if(signals.show.signalled()) {
            bar.restore();
            tray::mask::recoverShell(pid);
            ResetEvent(signals.owned.value);
        } else {
            if(!bar.valid()) {
                bar.restore();
                ResetEvent(signals.owned.value);
                bar.window=primary();
                bar.pid=windowPid(bar.window);
            }
            if(!bar.window || !bar.pid) {
                if(++missing>20) return 4;
            } else if(IsWindowVisible(bar.window)) {
                missing=0;
                if(++bar.attempts>3) return 5;
                if(!SetEvent(signals.owned.value)) return 6;
                bar.area.capture(bar.window);
                bar.changed=true;
                if(!ShowWindowAsync(bar.window,SW_HIDE)) return 7;
            } else if(bar.changed) {
                bar.area.sync(pid);
                bar.attempts=0;
            } else if(++missing>20) {
                // A panel already hidden by another application is not ours.
                return 8;
            }
        }
        const DWORD timeout=signals.show.signalled()?INFINITE:
            (bar.attempts || missing?80:bar.area.retrySoon()?125:1500);
        const DWORD result=MsgWaitForMultipleObjectsEx(3,waits,timeout,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(result==WAIT_FAILED) return 9;
        if(result==WAIT_OBJECT_0+3) {
            MSG m{};
            while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) {
                if(m.message==WM_HOTKEY || m.message==WM_QUIT) return emergency;
                DispatchMessageW(&m);
            }
        }
    }
}

bool restoreNative() {
    // Explicit recovery command only. This also handles terminating the
    // whole process tree, where neither participant can run cleanup.
    const HWND w=primary();
    return w && (IsWindowVisible(w) || ShowWindowAsync(w,SW_SHOWNOACTIVATE));
}
bool enabled(){return process.value!=nullptr;}
bool revealed(){return signals.show.signalled();}
bool hidden(){return enabled() && !revealed() && signals.owned.signalled();}
void recheck() {
    if(hidden()) SetEvent(signals.wake.value);
}
void reveal(bool show) {
    if(!enabled()) return;
    if(show) SetEvent(signals.show.value);
    else ResetEvent(signals.show.value);
    SetEvent(signals.wake.value);
}
DWORD health() {
    if(!enabled() || !process.signalled()) return STILL_ACTIVE;
    DWORD code{};
    return GetExitCodeProcess(process.value,&code)?code:1;
}
void disable() {
    if(owner) {
        KillTimer(owner,timer);
        UnregisterHotKey(owner,toggleKey);
        owner=nullptr;
    }
    if(enabled()) {
        SetEvent(signals.stop.value);
        // The helper posts visibility changes asynchronously and never waits
        // on this UI thread. Also cover an unexpected helper termination.
        WaitForSingleObject(process.value,600);
        if(signals.owned.signalled()) {
            HWND w=primary();
            if(w && !IsWindowVisible(w)) ShowWindowAsync(w,SW_SHOWNOACTIVATE);
        }
        process.reset();
    }
    signals.close();
}
bool enable(HWND dock,bool startVisible) {
    if(enabled()) return true;
    const auto exe=CurrentExecutablePath();
    if(exe.empty() || !dock) return false;
#ifndef GRAPHITE_TASKBAR_TEST
    if(!RegisterHotKey(dock,toggleKey,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,'T')) return false;
#endif
    owner=dock;
    const auto pid=GetCurrentProcessId();
    if(!SetTimer(dock,timer,750,nullptr) || !signals.open(pid,true)) {
        disable();
        return false;
    }
    if(startVisible) SetEvent(signals.show.value);
    std::wstring cmd=L"\""+exe+L"\" "+argument+std::to_wstring(pid);
    STARTUPINFOW startup{};
    startup.cb=sizeof(startup);
    PROCESS_INFORMATION info{};
    if(!CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
                       nullptr,nullptr,&startup,&info)) {
        disable();
        return false;
    }
    CloseHandle(info.hThread);
    process.reset(info.hProcess);
    return true;
}
}
