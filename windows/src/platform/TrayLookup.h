#pragma once
#include "platform/TraySource.h"
#include "platform/TrayRules.h"
#include "platform/TrayEvents.h"
#include <shellapi.h>
#include <shlobj.h>
#include <map>
#include <cwchar>
#include <cstring>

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
struct ArtRecord {
    std::wstring key,path,label;
    Artwork type;
};
inline HICON decodeIcon(std::vector<BYTE>& bytes) {
    constexpr BYTE header[]{137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82};
    if(bytes.size()<33 || bytes.size()>524288 || std::memcmp(bytes.data(),header,sizeof(header))) return nullptr;
    auto dimension=[&](unsigned pos) {
        return !bytes[pos] && !bytes[pos+1] && (bytes[pos+2] || bytes[pos+3]) &&
            (bytes[pos+2]*256+bytes[pos+3]<=256);
    };
    if(!dimension(16) || !dimension(20)) return nullptr;
    return CreateIconFromResourceEx(bytes.data(),static_cast<DWORD>(bytes.size()),TRUE,0x00030000,0,0,LR_DEFAULTCOLOR);
}
inline HICON cachedIcon(const Key& key) {
    DWORD count{};
    if(RegGetValueW(key.value,nullptr,L"IconSnapshot",RRF_RT_REG_BINARY,nullptr,nullptr,&count) ||
       count<33 || count>524288) return nullptr;
    std::vector<BYTE> bytes(count);
    if(RegGetValueW(key.value,nullptr,L"IconSnapshot",RRF_RT_REG_BINARY,nullptr,bytes.data(),&count)) return nullptr;
    bytes.resize(count);
    return decodeIcon(bytes);
}
inline int artIndex(const std::vector<ArtRecord>& records,const std::wstring& label,
                    const std::wstring& image={}) {
    const auto type=artwork(label);
    int best=0,index=-1;
    for(size_t i=0;i<records.size();++i) {
        auto& r=records[i];
        if(!image.empty() && _wcsicmp(image.c_str(),r.path.c_str())) continue;
        const int score=!label.empty() && !_wcsicmp(label.c_str(),r.label.c_str())?2:
                        type!=Artwork::Generic && type==r.type?1:0;
        if(score>best) {best=score;index=static_cast<int>(i);}
        else if(score==best) index=-1;
    }
    return index;
}
// Never create an item from history. A live UIA button can borrow artwork
// without acquiring a stale PID, GUID, executable path or click handler.
inline void decorate(Item& item,const std::vector<ArtRecord>& records,const Processes& running) {
    if(item.icon && item.source>=IconSource::Snapshot) return;
    auto index=artIndex(records,item.name,item.image);
    if(index>=0) {
        Key key;
        auto path=std::wstring(L"Control Panel\\NotifyIconSettings\\")+records[index].key;
        if(RegOpenKeyExW(HKEY_CURRENT_USER,path.c_str(),0,KEY_READ,&key.value)==ERROR_SUCCESS)
            if(auto h=cachedIcon(key)) {item.takeIcon(h,IconSource::Snapshot);return;}
    }
    if(item.icon) return;
    auto type=artwork(item.name);
    if(type==Artwork::Eject) {
        wchar_t system[MAX_PATH]{};
        auto n=GetSystemDirectoryW(system,MAX_PATH);
        HICON icon{};
        if(n && n<MAX_PATH && ExtractIconExW((std::wstring(system)+L"\\hotplug.dll").c_str(),0,&icon,nullptr,1)==1 && icon) {
            item.takeIcon(icon,IconSource::File);return;
        }
    }
    for(auto& entry:running) {
        const auto& file=entry.second.image;
        if(file.empty() || (index<0 && (type==Artwork::Generic || artwork(file)!=type)) ||
           (index>=0 && _wcsicmp(records[index].path.c_str(),file.c_str()))) continue;
        SHFILEINFOW info{};
        if(SHGetFileInfoW(file.c_str(),0,&info,sizeof(info),SHGFI_ICON|SHGFI_LARGEICON) && info.hIcon) {
            item.takeIcon(info.hIcon,IconSource::File);return;
        }
    }
}
// History alone never qualifies an icon. Require a live process AND a positive
// shell lookup for the exact GUID or owner window / notification ID.
inline void append(Job& job,Processes& running,std::vector<ArtRecord>& records) {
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
        auto label=clean(k.text(L"InitialTooltip"));
        const auto labelType=artwork(label);
        records.push_back({name,path,label,labelType==Artwork::Generic?artwork(path):labelType});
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
            item.name=label;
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
                if(auto icon=cachedIcon(k)) item.takeIcon(icon,IconSource::Snapshot);
                else if(SHGetFileInfoW(app.image.c_str(),0,&info,sizeof(info),SHGFI_ICON|SHGFI_LARGEICON))
                    item.takeIcon(info.hIcon,IconSource::File);
                job.items.push_back(std::move(item));
            }
            break;
        }
    }
    for(auto& item:job.items) bindGuidHost(item,running,job.items);
}
}
