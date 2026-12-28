#pragma once
#include "platform/TraySource.h"
#include "platform/TrayRules.h"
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
        if(ref.guidItem==GUID_NULL && !k.number(L"UID",uid)) continue;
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
            item.id=ref.uID;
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
}
}
