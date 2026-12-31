#pragma once
#include "platform/TraySource.h"
#include "platform/TrayRules.h"

namespace tray {
inline bool shellItem(const Item& item,DWORD shell) {
    return (shell && item.pid==shell) || (!item.pid && item.image.empty()) ||
           explorerLabel(item.image);
}
inline bool sameNotification(const Item& a,const Item& b,DWORD shell) {
    if(a.guid!=GUID_NULL && a.guid==b.guid) return true;
    if(a.owner && a.owner==b.owner && a.pid==b.pid && a.id==b.id &&
       (a.guid==GUID_NULL || b.guid==GUID_NULL) && !a.guidHost && !b.guidHost) return true;
    // Windows exposes the single USB flyout through both a registered icon
    // and a localized accessibility button. Do not combine third-party tools.
    return shellItem(a,shell) && shellItem(b,shell) &&
           artwork(a.name)==Artwork::Eject && artwork(b.name)==Artwork::Eject;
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
        if((!same->owner && item.owner) ||
           (!same->owner && !same->endpoint && item.endpoint && !item.owner))
            std::swap(*same,item);
        same->promoted|=item.promoted;
        if(!same->icon) same->icon=std::move(item.icon);
        if(!same->endpoint) same->endpoint=std::move(item.endpoint);
    }
    job.items=std::move(kept);
}
}
