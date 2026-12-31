#pragma once
#include "platform/TrayEvents.h"
#include "platform/TrayFrames.h"

namespace tray::discord {
inline bool eligible(const Job& job,const std::wstring& image) {
    const auto& t=job.target;
    return !job.context && !job.cancelled && !job.ambiguous && job.allowAlias && t.pid &&
        identity(t)==Product::Discord && product(image,true)==Product::Discord &&
        (t.image.empty() || !_wcsicmp(image.c_str(),t.image.c_str()));
}

// An Electron host accepting a message doesn't establish that Discord
// opened a window. Prefer its existing main frame. Never launch another
// executable, activate a voice overlay or retry a successful restore.
inline bool open(Job& job,const std::map<DWORD,std::wstring>& allowed) {
    const auto& t=job.target;
    auto valid=[&] {
        return !job.cancelled && (!t.owner || liveOwner(t.owner,t.pid)) && allowed.contains(t.pid) &&
               !_wcsicmp(frames::pathOf(t.pid).c_str(),allowed.at(t.pid).c_str());
    };
    if(!valid()) return false;
    job.stage="discord-frame";
    job.foregroundGranted=AllowSetForegroundWindow(t.pid)!=FALSE;
    auto restore=[&] {
        frames::Search search{allowed,job.remembered};
        search.discordMain=true;
        EnumWindows(frames::visit,reinterpret_cast<LPARAM>(&search));
        return frames::restoreFound(job,search);
    };
    if(restore()) {job.method="discord-frame";return true;}
    if(!valid() || handler(t.owner,t.id)!=Handler::Electron) {
        job.method="discord-no-frame";return false;
    }
    // Some clients only open the main interface on a double click.
    // Ask the verified tray host once and check for the resulting window.
    job.stage="discord-request";
    job.nativeSent=dispatch(t.owner,t.pid,t.id,job.point,false,true);
    if(!job.nativeSent) {job.postError=GetLastError();job.method="discord-failed";return false;}
    job.method="discord-unconfirmed";
    for(int i=0;i<20 && !job.cancelled;++i) {
        Sleep(35);
        if(!valid()) return false;
        if(restore()) {job.method="discord-opened";return true;}
    }
    return false;
}
}
