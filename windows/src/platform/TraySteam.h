#pragma once
#include "platform/TrayFrames.h"
#include <shellapi.h>

namespace tray::steam {
inline bool eligible(const Job& job,const std::wstring& image) {
    const auto& t=job.target;
    return !job.context && !job.cancelled && !job.ambiguous && job.allowAlias &&
           t.pid && identity(t)==Product::Steam && product(image,true)==Product::Steam &&
           (t.image.empty() || !_wcsicmp(image.c_str(),t.image.c_str()));
}
inline bool requestMain() {
#ifdef GRAPHITE_SHELL_TEST
    return false; // Never launch the registered URL handler on a test desktop.
#else
    SHELLEXECUTEINFOW info{sizeof(info)};
    info.fMask=SEE_MASK_FLAG_NO_UI|SEE_MASK_NOASYNC;
    info.lpVerb=L"open";
    info.lpFile=L"steam://open/main";
    info.nShow=SW_SHOWNORMAL;
    return ShellExecuteExW(&info)!=FALSE;
#endif
}
// Keep a single action per press. A Steam UIA Invoke can succeed without
// restoring a window. An accepted protocol request must not be toggled again.
template<class Request>
bool show(Job& job,const std::map<DWORD,std::wstring>& allowed,Request request) {
    auto mainWindow=[&] {
        frames::Search search{allowed};
        search.steamMain=true;
        EnumWindows(frames::visit,reinterpret_cast<LPARAM>(&search));
        if(search.ties!=1 || job.cancelled || frames::pidOf(search.frame)!=search.pid ||
           _wcsicmp(frames::pathOf(search.pid).c_str(),allowed.at(search.pid).c_str())) return HWND{};
        return search.frame;
    };
    auto focus=[&](HWND w) {
        if(!w || job.cancelled || !IsWindowVisible(w) || IsIconic(w)) return false;
        return GetForegroundWindow()==w || SetForegroundWindow(w)!=FALSE;
    };
    job.stage="steam-frame";
    if(auto w=mainWindow()) {
        if(IsIconic(w)) {
            ShowWindowAsync(w,SW_RESTORE);
            for(int i=0;i<15 && !job.cancelled && IsIconic(w);++i) Sleep(10);
        }
        if(focus(w)) {job.method="steam-frame";return true;}
    }
    if(job.cancelled || (job.target.owner && frames::pidOf(job.target.owner)!=job.target.pid) ||
       !allowed.contains(job.target.pid) ||
       _wcsicmp(frames::pathOf(job.target.pid).c_str(),allowed.at(job.target.pid).c_str())) return false;
    job.stage="steam-request";
    job.foregroundGranted=AllowSetForegroundWindow(job.target.pid)!=FALSE;
    if(!request()) return false;
    job.method="steam-requested";
    for(int i=0;i<18 && !job.cancelled;++i) {
        if(auto w=mainWindow();w && IsWindowVisible(w) && !IsIconic(w)) {
            job.method=focus(w)?"steam-opened":"steam-visible";
            break;
        }
        Sleep(40);
    }
    return true;
}
inline bool open(Job& job) {
    if(job.context || !job.target.pid || identity(job.target)!=Product::Steam) return false;
    auto image=frames::pathOf(job.target.pid);
    if(!eligible(job,image)) return false;
    return show(job,frames::family(job.target,image),requestMain);
}
}
