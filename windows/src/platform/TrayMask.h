#pragma once
#include <windows.h>
#include <initializer_list>
#include <cwchar>

// Never change the taskbar, the app menu or an overflow already opened by
// the user. Mark the exact Explorer HWND so the taskbar guard can undo the
// temporary clip even if the dock exits during a blocking UIA request.
namespace tray::mask {
inline constexpr wchar_t marker[]=L"GraphiteDock.OverflowClip.Owner";
inline HANDLE token(DWORD pid) {return reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(pid));}
inline bool valid(HWND w,DWORD shell) {
    DWORD pid{};
    wchar_t cls[96]{};
    return w && shell && GetWindowThreadProcessId(w,&pid) && shell==pid &&
        GetClassNameW(w,cls,96) && (!wcscmp(cls,L"TopLevelWindowForOverflowXamlIsland") ||
                                   !wcscmp(cls,L"NotifyIconOverflowWindow"));
}
inline bool clipped(HWND w) {
    RECT bounds{};
    return GetWindowRgnBox(w,&bounds)==NULLREGION;
}
inline void recover(HWND w,DWORD shell,DWORD dock) {
    if(!valid(w,shell) || GetPropW(w,marker)!=token(dock)) return;
    if(clipped(w)) {
        if(IsWindowVisible(w)) ShowWindow(w,SW_HIDE);
        if(!valid(w,shell) || GetPropW(w,marker)!=token(dock) || !SetWindowRgn(w,nullptr,FALSE)) return;
    }
    RemovePropW(w,marker);
}
inline void recoverShell(DWORD dock) {
    DWORD shell{};
    GetWindowThreadProcessId(GetShellWindow(),&shell);
    for(auto cls:{L"TopLevelWindowForOverflowXamlIsland",L"NotifyIconOverflowWindow"})
        recover(FindWindowW(cls,nullptr),shell,dock);
}

struct Clip {
    HWND window{};
    DWORD shell{};
    HRGN saved{};
    Clip()=default;
    Clip(const Clip&)=delete;
    Clip& operator=(const Clip&)=delete;
    bool apply(HWND w,DWORD pid) {
        if(!valid(w,pid) || IsWindowVisible(w) || GetPropW(w,marker)) return false;
        saved=CreateRectRgn(0,0,0,0);
        if(!saved) return false;
        const int shape=GetWindowRgn(w,saved);
        if(shape==NULLREGION) return false;
        if(shape==ERROR) {DeleteObject(saved);saved=nullptr;}
        if(!valid(w,pid) || IsWindowVisible(w) || !SetPropW(w,marker,token(GetCurrentProcessId()))) return false;
        window=w;shell=pid;
        HRGN empty=CreateRectRgn(0,0,0,0);
        if(!empty) return false;
        if(IsWindowVisible(w) || !SetWindowRgn(w,empty,FALSE)) {
            DeleteObject(empty);
            return false;
        }
        // On success the system owns empty.
        return clipped(w);
    }
    ~Clip() {
        const auto own=[&]{return valid(window,shell) && GetPropW(window,marker)==token(GetCurrentProcessId());};
        if(own()) {
            if(clipped(window)) {
                if(IsWindowVisible(window)) ShowWindow(window,SW_HIDE);
                if(own() && SetWindowRgn(window,saved,FALSE)) saved=nullptr;
            }
            if(own() && !clipped(window)) RemovePropW(window,marker);
        }
        if(saved) DeleteObject(saved);
    }
};
}
