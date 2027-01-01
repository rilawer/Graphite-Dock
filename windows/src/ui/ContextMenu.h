#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include "PopupRules.h"
#include "Style.h"

struct DarkDockMenuEntry {
    UINT command{};
    std::wstring text;
    bool enabled{true};
    bool separator{};
    const wchar_t* glyph=L"";
    std::vector<DarkDockMenuEntry> children{};
    bool danger{};
};
struct PopupAnchor {
    RECT area{};
    popup::Side side=popup::Side::Above;
};
UINT TrackDarkDockMenu(HWND owner,PopupAnchor anchor,const std::vector<DarkDockMenuEntry>& entries,
                       const std::wstring& title,HICON icon=nullptr,const style::Style* appearance=nullptr);
void ShowDockLabel(HWND owner,PopupAnchor anchor,std::uint64_t id,const std::wstring& text);
void HideDockLabel(bool immediate=false);

// The popup and dock live on the same thread. A nested GetMessage loop
// alone cannot service a waitable timer. The caller retains handle ownership.
namespace popup {
struct FramePump {
    HANDLE timer{};
    void (*draw)(){};
    int next(MSG& msg) const {
        if(!timer || !draw) return GetMessageW(&msg,nullptr,0,0);
        for(;;) {
            // Input and a frame can both be ready. Service a pending
            // auto-reset signal before dispatch, just once per iteration.
            DWORD ready=WaitForSingleObject(timer,0);
            if(ready==WAIT_TIMEOUT)
                ready=MsgWaitForMultipleObjectsEx(1,&timer,INFINITE,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
            if(ready==WAIT_FAILED) return -1;
            if(ready==WAIT_OBJECT_0 || WaitForSingleObject(timer,0)==WAIT_OBJECT_0) draw();
            if(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) return msg.message!=WM_QUIT;
        }
    }
};
inline thread_local FramePump frames{};
}
