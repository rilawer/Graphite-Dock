#pragma once
#include "platform/TraySource.h"
#include "platform/TrayRules.h"
#include <dwmapi.h>
#include <tlhelp32.h>
#include <map>
#include <cwchar>

namespace tray::frames {
inline DWORD pidOf(HWND w) {
    DWORD pid{};
    if(w) GetWindowThreadProcessId(w,&pid);
    return pid;
}
inline std::wstring pathOf(DWORD pid) {
    HANDLE h=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if(!h) return {};
    wchar_t text[4096]{};
    DWORD len=4096;
    const bool ok=QueryFullProcessImageNameW(h,0,text,&len)!=FALSE;
    CloseHandle(h);
    return ok?std::wstring(text,len):std::wstring{};
}
// A remembered HWND may be owned by a renderer. Validate the running
// process tree and install directory again before using that window.
inline std::map<DWORD,std::wstring> family(const Item& item,const std::wstring& image) {
    std::map<DWORD,std::wstring> allowed{{item.pid,image}};
    auto brand=product(image,true);
    if(brand==Product::Unknown) return allowed;
    HANDLE snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if(snapshot==INVALID_HANDLE_VALUE) return allowed;
    struct Close { HANDLE h; ~Close(){CloseHandle(h);} } close{snapshot};
    PROCESSENTRY32W e{sizeof(e)};
    std::map<DWORD,DWORD> parents;
    if(Process32FirstW(snapshot,&e)) do {
        if(product(e.szExeFile,true)==brand ||
           (brand==Product::Steam && !_wcsicmp(e.szExeFile,L"steamwebhelper.exe")))
            parents[e.th32ProcessID]=e.th32ParentProcessID;
    } while(Process32NextW(snapshot,&e));
    const auto dir=image.substr(0,image.find_last_of(L"\\/")+1);
    for(const auto& [pid,parent]:parents) {
        if(pid==item.pid) continue;
        DWORD ancestor=parent;
        for(int hops=0;hops<10 && ancestor!=item.pid && parents.contains(ancestor);++hops)
            ancestor=parents.at(ancestor);
        if(ancestor!=item.pid) continue;
        auto candidate=pathOf(pid);
        if(!candidate.empty() && (!_wcsicmp(candidate.c_str(),image.c_str()) ||
           (brand==Product::Steam && !dir.empty() && !_wcsnicmp(dir.c_str(),candidate.c_str(),dir.size()) &&
            !_wcsicmp(candidate.substr(candidate.find_last_of(L"\\/")+1).c_str(),L"steamwebhelper.exe"))))
            allowed[pid]=std::move(candidate);
    }
    return allowed;
}
struct Search {
    const std::map<DWORD,std::wstring>& allowed;
    HWND remembered{};
    HWND frame{};
    DWORD pid{};
    int best{},ties{};
    bool steamMain{},discordMain{};
};
inline BOOL CALLBACK visit(HWND w,LPARAM param) {
    auto& m=*reinterpret_cast<Search*>(param);
    const auto pid=pidOf(w);
    if(!m.allowed.contains(pid)) return TRUE;
    const bool known=w==m.remembered;
    const auto ex=GetWindowLongPtrW(w,GWL_EXSTYLE);
    const auto style=GetWindowLongPtrW(w,GWL_STYLE);
    if((style&WS_CHILD) || (ex&WS_EX_NOACTIVATE) ||
       (!known && !(ex&WS_EX_APPWINDOW) && (GetWindow(w,GW_OWNER) || (ex&WS_EX_TOOLWINDOW)))) return TRUE;
    DWORD cloaked{};
    if(SUCCEEDED(DwmGetWindowAttribute(w,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked) return TRUE;
    RECT r{};
    if(!GetWindowRect(w,&r) || (!IsIconic(w) && (r.right-r.left<160 || r.bottom-r.top<96))) return TRUE;
    wchar_t title[512]{},cls[128]{};
    GetWindowTextW(w,title,512);
    GetClassNameW(w,cls,128);
    if(m.steamMain && (!IsWindowVisible(w) || _wcsicmp(title,L"Steam"))) return TRUE;
    if(m.discordMain) {
        if(wcscmp(cls,L"Chrome_WidgetWin_1") || GetWindow(w,GW_OWNER) ||
           (ex&WS_EX_TOOLWINDOW) || (!(style&WS_THICKFRAME) && !(ex&WS_EX_APPWINDOW) && !known))
            return TRUE;
        if(!known && !wcsstr(title,L"Discord") && !wcsstr(title,L"discord")) return TRUE;
    }
    if(!known && !title[0]) return TRUE;
    // Exclude the invisible tool hosts used by browsers and frameworks.
    if(!known && (!(style&(WS_CAPTION|WS_THICKFRAME)) && !(ex&WS_EX_APPWINDOW) &&
        !wcsstr(cls,L"QWindow") && !wcsstr(cls,L"Chrome_WidgetWin"))) return TRUE;
    const bool mainFrame=(ex&WS_EX_APPWINDOW) || (style&WS_THICKFRAME);
    const int score=(known?32:0)+(IsWindowVisible(w)?8:0)+(mainFrame?4:0)+
        (IsIconic(w)?2:0)+(title[0]?1:0);
    if(score>m.best) {m.frame=w;m.pid=pid;m.best=score;m.ties=1;}
    else if(score==m.best) ++m.ties;
    return TRUE;
}
inline bool restoreFound(Job& job,const Search& search) {
    const auto& t=job.target;
    const auto& allowed=search.allowed;
    const HWND w=search.frame;
    if(search.ties!=1 || job.cancelled || pidOf(w)!=search.pid || (t.owner && pidOf(t.owner)!=t.pid) ||
       _wcsicmp(pathOf(search.pid).c_str(),allowed.at(search.pid).c_str())) return false;
    if(IsIconic(w) || !IsWindowVisible(w)) ShowWindowAsync(w,IsIconic(w)?SW_RESTORE:SW_SHOW);
    for(int i=0;i<35 && !job.cancelled && pidOf(w)==search.pid;++i) {
        if(IsWindowVisible(w) && !IsIconic(w)) {
            const auto popup=GetLastActivePopup(w);
            const auto target=popup && IsWindowVisible(popup) && pidOf(popup)==search.pid?popup:w;
            // Do not invoke a second action that might toggle a restored window back into the tray.
            const bool focused=SetForegroundWindow(target) || GetForegroundWindow()==target;
            job.method=focused?(search.pid==t.pid?"frame":"child-frame"):"visible-no-focus";
            if(!focused) {
                FLASHWINFO flash{sizeof(flash),target,FLASHW_CAPTION,2,0};
                FlashWindowEx(&flash);
            }
            return true;
        }
        Sleep(10);
    }
    return false;
}
inline bool restore(Job& job) {
    const auto& t=job.target;
    if(!t.pid || job.cancelled || (!t.owner && t.image.empty())) return false;
    const auto image=pathOf(t.pid);
    if(image.empty() || (!t.owner && _wcsicmp(image.c_str(),t.image.c_str()))) return false;
    const auto leaf=image.substr(image.find_last_of(L"\\/")+1);
    if(!_wcsicmp(leaf.c_str(),L"explorer.exe") || !_wcsicmp(leaf.c_str(),L"ApplicationFrameHost.exe")) return false;
    const auto allowed=family(t,image);
    Search search{allowed,job.remembered};
    EnumWindows(visit,reinterpret_cast<LPARAM>(&search));
    return restoreFound(job,search);
}
}
