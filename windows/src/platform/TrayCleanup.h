#pragma once
#include "platform/TraySource.h"
#include "platform/TrayRules.h"

namespace tray {
inline bool shellItem(const Item& item,DWORD shell) {
    return (shell && item.pid==shell) || (!item.pid && item.image.empty()) ||
           explorerLabel(item.image);
}
inline bool sameNotification(const Item& a,const Item& b,DWORD shell) {
    if(a.guid!=GUID{} && a.guid==b.guid) return true;
    if(a.owner && a.owner==b.owner && a.pid==b.pid && a.id==b.id &&
       (a.guid==GUID{} || b.guid==GUID{}) && !a.guidHost && !b.guidHost) return true;
    // Windows exposes the single USB flyout through both a registered icon
    // and a localized accessibility button. Do not combine third-party tools.
    return shellItem(a,shell) && shellItem(b,shell) &&
           artwork(a.name)==Artwork::Eject && artwork(b.name)==Artwork::Eject;
}
// Only carry artwork across scans for the same live registration.
// A label or application name alone is not a stable notification identity.
inline bool sameRegistration(const Item& a,const Item& b) {
    if(!a.pid || a.pid!=b.pid || a.self || b.self) return false;
    if(!a.image.empty() && !b.image.empty() && _wcsicmp(a.image.c_str(),b.image.c_str())) return false;
    if(a.guid!=GUID{} && b.guid!=GUID{}) return a.guid==b.guid;
    return a.owner && a.owner==b.owner && a.id==b.id && !a.guidHost && !b.guidHost;
}
inline void cleanNotifications(Job& job,DWORD shell) {
    std::vector<Item> kept;
    kept.reserve(job.items.size());
    for(auto& item:job.items) {
        if(explorerLabel(item.name) && shellItem(item,shell)) {
            ++job.filtered;
            continue;
        }
        auto same=std::find_if(kept.begin(),kept.end(),[&](const Item& old){
            return sameNotification(old,item,shell);
        });
        if(same==kept.end()) {kept.push_back(std::move(item));continue;}
        ++job.merged;
        // Keep a registered callback together with its original identity.
        // Prefer a usable shell button over a registry-only USB record.
        auto rank=[](const Item& value) {
            if(value.owner && !value.supplemental) return 4;
            if(value.owner && !value.guidHost) return 3;
            if(value.owner) return 2;
            return value.endpoint?1:0;
        };
        if(rank(item)>rank(*same)) std::swap(*same,item);
        same->promoted|=item.promoted;
        same->preferIcon(item);
        if(!same->endpoint) same->endpoint=std::move(item.endpoint);
    }
    job.items=std::move(kept);
}
}
