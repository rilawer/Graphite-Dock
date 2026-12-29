#pragma once
#include "platform/TraySource.h"
#include "platform/TrayRules.h"
#include "platform/TrayEvents.h"
#include <shellapi.h>
#include <shlobj.h>
#include <map>
#include <cwchar>

namespace tray::lookup {
struct Key {
    HKEY value{};
    ~Key(){if(value) RegCloseKey(value);}
    std::wstring text(LPCWSTR name) const {
        wchar_t data[2048]{};
        DWORD bytes=sizeof(data);
        if(RegGetValueW(value,nullptr,name,RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,nullptr,data,&bytes)) return {};
        return data;
    }
    bool number(LPCWSTR name,DWORD& result) const {
        DWORD bytes=sizeof(result);
        return !RegGetValueW(value,nullptr,name,RRF_RT_REG_DWORD,nullptr,&result,&bytes);
    }
};
inline std::wstring resolve(std::wstring path) {
    if(path.size()>38 && path.front()==L'{' && path[38]==L'\\') {
        GUID id{};
        if(SUCCEEDED(CLSIDFromString(path.substr(0,38).c_str(),&id))) {
            PWSTR dir{};
            if(SUCCEEDED(SHGetKnownFolderPath(id,KF_FLAG_DONT_VERIFY,nullptr,&dir)))
                path=std::wstring(dir)+path.substr(38);
            CoTaskMemFree(dir);
        }
    }
    return path;
}
struct Process {
    std::wstring image;
    std::vector<HWND> windows;
};
using Processes=std::map<DWORD,Process>;
inline BOOL CALLBACK collect(HWND hwnd,LPARAM param) {
    DWORD pid{};
    GetWindowThreadProcessId(hwnd,&pid);
    if(!pid || pid==GetCurrentProcessId()) return TRUE;
    try {
        auto [it,added]=reinterpret_cast<Processes*>(param)->try_emplace(pid);
        if(added) {
            HANDLE h=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
            if(h) {
                wchar_t buf[2048];
                DWORD len=2048;
                BOOL ok=QueryFullProcessImageNameW(h,0,buf,&len);
                CloseHandle(h);
                if(ok) it->second.image.assign(buf,len);
            }
        }
        it->second.windows.push_back(hwnd);
        return TRUE;
    } catch(...) {return FALSE;}
}
inline bool iconBounds(const Item& item,RECT& bounds) {
    if(item.guid==GUID_NULL && !liveOwner(item.owner,item.pid)) return false;
    NOTIFYICONIDENTIFIER ref{};
    ref.cbSize=sizeof(ref);
    ref.guidItem=item.guid;
    if(item.guid==GUID_NULL) {ref.hWnd=item.owner;ref.uID=item.id;}
    return SUCCEEDED(Shell_NotifyIconGetRect(&ref,&bounds)) && !IsRectEmpty(&bounds);
}

// A browser may have dozens of processes with the same executable. A
// notification must resolve to one confirmed host; never post to a renderer.
inline bool attachHost(Item& item,const Processes& running,Product brand) {
    if(brand==Product::Unknown || item.owner || item.guid!=GUID_NULL) return false;
    Item candidate;
    for(const auto& [pid,app]:running) {
        if(product(app.image,true)!=brand) continue;
        for(auto w:app.windows) {
            const auto kind=handler(w,0);
            if(kind==Handler::Other || !liveOwner(w,pid)) continue;
            // Electron's first icon is base 2 + sequence 1. This is only
            // a lookup key. Require Explorer to confirm the HWND/ID pair.
            const UINT id=kind==Handler::Qt?0u:3u;
            NOTIFYICONIDENTIFIER ref{};
            ref.cbSize=sizeof(ref);ref.hWnd=w;ref.uID=id;
            RECT r{};
            if(FAILED(Shell_NotifyIconGetRect(&ref,&r))) continue;
            if(candidate.owner) return false;
            candidate.owner=w;candidate.id=id;candidate.pid=pid;candidate.image=app.image;
        }
    }
    if(!candidate.owner) return false;
    item.owner=candidate.owner;item.id=candidate.id;item.pid=candidate.pid;item.image=candidate.image;
    return true;
}
// A GUID lookup verifies the icon, but says nothing about which of the
// matching renderer processes handles it. Bind only a unique framework
// host in this exact executable, and only for one live registration.
inline bool bindGuidHost(Item& item,const Processes& running,const std::vector<Item>& icons) {
    if(item.guid==GUID_NULL || !item.supplemental || item.owner || item.image.empty()) return false;
    if(std::count_if(icons.begin(),icons.end(),[&](const Item& other) {
        return !_wcsicmp(other.image.c_str(),item.image.c_str());
    })!=1) return false;
    HWND host{};
    DWORD ownerPid{};
    Handler kind=Handler::Other;
    for(const auto& [pid,app]:running) {
        if(_wcsicmp(item.image.c_str(),app.image.c_str())) continue;
        for(auto window:app.windows) {
            auto current=handler(window,0);
            if(current==Handler::Other || !liveOwner(window,pid)) continue;
            if(host && host!=window) return false;
            host=window;ownerPid=pid;kind=current;
        }
    }
    if(!host || (kind==Handler::Qt && item.id)) return false;
    // Windows resolves a GUID independently of the numeric callback ID.
    // Use a recorded ID when available. For a single Discord GUID without
    // a UID try Electron's first icon only; other IDs are never enumerated.
    if(kind==Handler::Electron && !item.id) {
        if(product(item.image,true)!=Product::Discord) return false;
        item.id=3;
    }
    item.owner=host;item.pid=ownerPid;item.guidHost=true;
    return true;
}
// History alone never qualifies an icon. Require a live process AND a positive
// shell lookup for the exact GUID or owner window / notification ID.
inline void append(Job& job,Processes& running) {
    Key root;
    job.registry=RegOpenKeyExW(HKEY_CURRENT_USER,L"Control Panel\\NotifyIconSettings",0,KEY_READ,&root.value);
    if(job.registry!=ERROR_SUCCESS) return;
    auto context=reinterpret_cast<LPARAM>(&running);
    EnumWindows(collect,context);
    HWND w=nullptr;
    for(int i=0;i<4096 && (w=FindWindowExW(HWND_MESSAGE,w,nullptr,nullptr));++i) collect(w,context);
    for(DWORD i=0;i<2048 && !job.cancelled;++i) {
        wchar_t name[256];
        DWORD length=256;
        auto code=RegEnumKeyExW(root.value,i,name,&length,nullptr,nullptr,nullptr,nullptr);
        if(code==ERROR_NO_MORE_ITEMS) break;
        Key k;
        if(code || RegOpenKeyExW(root.value,name,0,KEY_READ,&k.value)) continue;
        ++job.keys;
        auto path=resolve(k.text(L"ExecutablePath"));
        if(path.empty()) continue;
        NOTIFYICONIDENTIFIER ref{};
        ref.cbSize=sizeof(ref);
        auto guid=k.text(L"IconGuid");
        if(!guid.empty() && FAILED(CLSIDFromString(guid.c_str(),&ref.guidItem))) ref.guidItem={};
        DWORD uid{};
        if(!k.number(L"UID",uid) && ref.guidItem==GUID_NULL) continue;
        if(ref.guidItem==GUID_NULL) ref.uID=uid;
        for(auto& [pid,app]:running) {
            if(_wcsicmp(path.c_str(),app.image.c_str())) continue;
            if(std::any_of(job.items.begin(),job.items.end(),[&](const Item& old){
                return ref.guidItem!=GUID_NULL?old.guid==ref.guidItem:
                       (old.pid==pid && old.id==ref.uID && old.guid==GUID_NULL);
            })) break;
            ++job.matches;
            RECT bounds{};
            bool found=false;
            for(HWND hwnd:app.windows) {
                if(job.cancelled || job.probes>=512) return;
                ++job.probes;
                if(ref.guidItem==GUID_NULL) ref.hWnd=hwnd;
                if(SUCCEEDED(Shell_NotifyIconGetRect(&ref,&bounds))) {found=true;break;}
                if(ref.guidItem!=GUID_NULL) break;
            }
            if(!found) continue;
            Item item;
            item.name=clean(k.text(L"InitialTooltip"));
            if(item.name.empty()) item.name=path.substr(path.find_last_of(L"\\/")+1);
            item.supplemental=true;
            item.image=app.image;item.guid=ref.guidItem;
            item.owner=ref.hWnd;
            item.id=uid;
            item.pid=pid;
            DWORD flag{};
            item.promoted=k.number(L"IsPromoted",flag) && flag!=0;
            auto same=[&](const Item& old){
                return item.guid!=GUID_NULL?old.guid==item.guid:
                    old.owner==item.owner && old.id==item.id;
            };
            if(std::none_of(job.items.begin(),job.items.end(),same)) {
                SHFILEINFOW info{};
                if(SHGetFileInfoW(app.image.c_str(),0,&info,sizeof(info),SHGFI_ICON|SHGFI_LARGEICON))
                    item.icon.reset(info.hIcon,DestroyIcon);
                job.items.push_back(std::move(item));
            }
            break;
        }
    }
    for(auto& item:job.items) bindGuidHost(item,running,job.items);
}
}
