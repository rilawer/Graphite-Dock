#include "ContextMenu.h"
#include "Graphite.h"
#include "Scale.h"
#include "graphics/DockBackBuffer.h"
#include "graphics/GlassPanel.h"
#include <windowsx.h>
#include <array>
#include <cmath>

namespace {
using Entries=std::vector<DarkDockMenuEntry>;
constexpr UINT_PTR animation=1;
constexpr UINT backId=0xfffe;
constexpr auto className=L"GraphiteDockGraphitePopup";
struct State {
    HWND window{};
    PopupAnchor anchor{};
    std::wstring title;
    HICON icon{};
    Entries root,child;
    int parentIndex=-1,hot=-1,previous=-1,pressed=-1;
    UINT result{};
    bool label{},done{},closing{},motion{},offscreen{};
    ULONGLONG born{},closeAt{},hoverAt{};
    float scale=1.f,opacity{},exitOpacity{};
    HFONT body{},bold{},symbol{};
    DockBackBuffer buffer;
    GlassPanel blur;
    ~State() {
        blur.destroy();
        if(icon) DestroyIcon(icon);
        for(auto f:{body,bold,symbol}) if(f) DeleteObject(f);
    }
    const Entries& rows() const { return parentIndex<0?root:child; }
    int px(int n) const { return static_cast<int>(std::lround(scale*n)); }
    void fonts() {
        for(auto f:{body,bold,symbol}) if(f) DeleteObject(f);
        auto font=[&](int size,int weight,LPCWSTR face){
            return CreateFontW(-px(size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,face);
        };
        body=font(14,FW_NORMAL,graphite::face);
        bold=font(14,FW_SEMIBOLD,graphite::face);
        symbol=font(15,FW_NORMAL,graphite::symbols);
    }
    int rowY(int n) const {
        int y=48;
        for(int i=0;i<n;++i) y+=rows()[i].separator?9:33;
        return px(y);
    }
    int hit(int x,int y) const {
        RECT client{}; GetClientRect(window,&client);
        if(x<px(5) || x>=client.right-px(5)) return -1;
        for(int i=0;i<static_cast<int>(rows().size());++i)
            if(y>=rowY(i) && y<rowY(i+1) && !rows()[i].separator && rows()[i].enabled) return i;
        return -1;
    }
};
State tip;
std::uint64_t tipId{};
bool tracking{};
void fill(HDC dc,RECT r,COLORREF color,int corner=0) {
    const auto b=static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc,color);
    if(corner) {
        auto old=SelectObject(dc,b);
        auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
        RoundRect(dc,r.left,r.top,r.right,r.bottom,corner*2,corner*2);
        SelectObject(dc,pen); SelectObject(dc,old);
    } else FillRect(dc,&r,b);
}
void caption(HDC dc,RECT rect,LPCWSTR text,HFONT font,COLORREF color,bool center=false) {
    const auto old=SelectObject(dc,font);
    SetBkMode(dc,TRANSPARENT); SetTextColor(dc,color);
    DrawTextW(dc,text,-1,&rect,DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS|(center?DT_CENTER:DT_LEFT));
    SelectObject(dc,old);
}
void paint(State& s,HDC out) {
    RECT client{}; GetClientRect(s.window,&client);
    const int w=client.right,h=client.bottom;
    auto px=[&](int v){return s.px(v);};
    HDC dc=s.buffer.ensure(w,h)?s.buffer.memoryDc:out;
    const int saved=SaveDC(dc);
    fill(dc,client,RGB(88,88,92));
    RECT inside=client; InflateRect(&inside,-1,-1);
    fill(dc,inside,graphite::card,px(s.label?9:12));
    if(s.label) {
        InflateRect(&inside,-px(10),0);
        caption(dc,inside,s.title.c_str(),s.bold,graphite::ink,true);
    } else {
        if(s.icon) DrawIconEx(dc,px(14),px(9),s.icon,px(26),px(26),0,nullptr,DI_NORMAL);
        else caption(dc,{px(12),0,px(42),px(44)},L"\uE8B7",s.symbol,graphite::ink,true);
        caption(dc,{px(50),0,w-px(12),px(44)},s.title.c_str(),s.bold,graphite::ink);
        fill(dc,{px(13),px(44),w-px(13),px(44)+1},graphite::rule);
        const float amount=s.motion && s.hoverAt?popup::ease(GetTickCount64()-s.hoverAt,popup::hoverMs):1.f;
        for(int i=0;i<static_cast<int>(s.rows().size());++i) {
            const auto& row=s.rows()[i];
            const int a=s.rowY(i),b=s.rowY(i+1),mid=(a+b)/2;
            if(row.separator) {
                fill(dc,{px(13),mid,w-px(13),mid+1},graphite::rule);
                continue;
            }
            const float light=s.hot==i?amount:s.previous==i?1.f-amount:0.f;
            const auto tone=graphite::colors[graphite::saved.accent];
            const auto highlight=graphite::saved.accent==1?RGB(0,104,219):graphite::mix(graphite::card,tone,48);
            if(light>0) fill(dc,{px(6),a,w-px(6),b},
                graphite::mix(graphite::card,highlight,static_cast<int>(light*100)),px(7));
            const auto color=!row.enabled?graphite::muted:light>.35f?RGB(255,255,255):
                row.danger?graphite::warning:graphite::ink;
            caption(dc,{px(11),a,px(39),b},row.glyph,s.symbol,color,true);
            caption(dc,{px(44),a,w-px(row.children.empty()?12:32),b},row.text.c_str(),s.body,color);
            if(!row.children.empty()) caption(dc,{w-px(32),a,w-px(8),b},L"\uE76C",s.symbol,color,true);
        }
    }
    if(saved) RestoreDC(dc,saved);
    if(dc!=out) BitBlt(out,0,0,w,h,dc,0,0,SRCCOPY);

}
void place(State& s) {
    const auto a=s.anchor.area;
    MONITORINFO mi{sizeof(mi)};
    if(!GetMonitorInfoW(MonitorFromRect(&a,MONITOR_DEFAULTTONEAREST),&mi))
        SystemParametersInfoW(SPI_GETWORKAREA,0,&mi.rcWork,0);
    const RECT work=mi.rcWork;
    int width=s.px(266),height=s.rowY(static_cast<int>(s.rows().size()))+s.px(6);
    if(s.label) {
        HDC dc=GetDC(s.window); auto old=SelectObject(dc,s.bold);
        SIZE size{}; GetTextExtentPoint32W(dc,s.title.c_str(),static_cast<int>(s.title.size()),&size);
        SelectObject(dc,old); ReleaseDC(s.window,dc);
        width=std::clamp(static_cast<int>(size.cx)+s.px(30),s.px(54),s.px(330)); height=s.px(32);
    }
    const int gap=s.px(8);
    auto r=popup::place({work.left,work.top,work.right,work.bottom},
        {a.left,a.top,a.right,a.bottom},s.anchor.side,width,height,gap);
    width=r.right-r.left; height=r.bottom-r.top;
    SetWindowPos(s.window,HWND_TOPMOST,r.left,r.top,width,height,SWP_NOACTIVATE|SWP_NOOWNERZORDER);
    const int corner=s.px(s.label?10:13);
    auto region=CreateRoundRectRgn(0,0,width+1,height+1,corner*2,corner*2);
    if(region && !SetWindowRgn(s.window,region,TRUE)) DeleteObject(region);
    if(!s.label && !s.offscreen) s.blur.sync(s.window,{r.left,r.top,r.right,r.bottom},true,corner);
    InvalidateRect(s.window,nullptr,FALSE);
}
void alpha(State& s,float value) {
    s.opacity=value;
    SetLayeredWindowAttributes(s.window,0,static_cast<BYTE>((s.label?245:230)*value),LWA_ALPHA);
}
void finish(State& s,UINT command) {
    if(s.closing || s.done) return;
    s.result=command;
    s.closing=true;
    s.closeAt=GetTickCount64();
    s.exitOpacity=s.opacity;
    s.blur.hide();
    if(s.motion && SetTimer(s.window,animation,15,nullptr)) return;
    if(s.label) DestroyWindow(s.window);
    else s.done=true;
}
void selectRow(State& s,int index) {
    if(index==s.hot) return;
    s.previous=s.hot;
    s.hot=index;
    s.hoverAt=s.motion && SetTimer(s.window,animation,15,nullptr)?GetTickCount64():0;
    InvalidateRect(s.window,nullptr,FALSE);
}
void invoke(State& s,int index,bool keyboard) {
    if(index<0 || index>=static_cast<int>(s.rows().size())) return;
    const auto& entry=s.rows()[index];
    if(entry.separator || !entry.enabled) return;
    if(entry.command==backId) {
        s.hot=s.parentIndex;
        s.parentIndex=-1;
    } else if(!entry.children.empty()) {
        s.child={{backId,L"Назад",true,false,L"\uE76B"},{0,L"",false,true}};
        s.child.insert(s.child.end(),entry.children.begin(),entry.children.end());
        s.parentIndex=index;
        s.hot=keyboard?popup::next(s.child,0,1):-1;
    } else { finish(s,entry.command); return; }
    s.previous=-1; s.hoverAt=0; s.pressed=-1;
    place(s);
}
LRESULT CALLBACK procedure(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    auto* p=reinterpret_cast<State*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(msg==WM_NCCREATE) {
        p=static_cast<State*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        p->window=hwnd;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(p));
    }
    if(!p) return DefWindowProcW(hwnd,msg,w,l);
    auto& s=*p;
    switch(msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        auto dc=BeginPaint(hwnd,&ps);
        if(dc) paint(s,dc);
        EndPaint(hwnd,&ps);
        return 0;
    }
    case WM_PRINTCLIENT: if(w) paint(s,reinterpret_cast<HDC>(w));return 0;
    case WM_NCHITTEST: if(s.label) return HTTRANSPARENT; break;
    case WM_MOUSEACTIVATE: if(s.label) return MA_NOACTIVATE; break;
    case WM_TIMER: {
        const auto now=GetTickCount64();
        if(s.closing) {
            const float t=popup::ease(now-s.closeAt,popup::fadeOut);
            alpha(s,s.exitOpacity*(1.f-t));
            if(t>=1.f) {
                KillTimer(hwnd,animation);
                if(s.label) DestroyWindow(hwnd);
                else s.done=true;
            }
            return 0;
        }
        const float t=popup::ease(now-s.born,popup::fadeIn);
        if(s.opacity<1.f) alpha(s,t);
        if(s.hoverAt) {
            if(now-s.hoverAt>=popup::hoverMs) { s.hoverAt=0; s.previous=-1; }
            InvalidateRect(hwnd,nullptr,FALSE);
        }
        if(!s.hoverAt && t>=1.f) KillTimer(hwnd,animation);
        return 0;
    }
    case WM_ACTIVATE:
        if(!s.label && LOWORD(w)==WA_INACTIVE) finish(s,0);
        return 0;
    case WM_CANCELMODE: case WM_CLOSE: finish(s,0);return 0;
    case WM_MOUSEMOVE: {
        if(s.label || s.closing) return 0;
        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};TrackMouseEvent(&track);
        selectRow(s,s.hit(GET_X_LPARAM(l),GET_Y_LPARAM(l)));
        return 0;
    }
    case WM_MOUSELEAVE:
        if(!s.closing && !s.label) selectRow(s,-1);
        return 0;
    case WM_LBUTTONDOWN:
        if(!s.closing) s.pressed=s.hit(GET_X_LPARAM(l),GET_Y_LPARAM(l));
        return 0;
    case WM_LBUTTONUP: {
        const int index=s.hit(GET_X_LPARAM(l),GET_Y_LPARAM(l));
        if(!s.closing && s.pressed==index) invoke(s,index,false);
        s.pressed=-1;return 0;
    }
    case WM_RBUTTONUP: finish(s,0);return 0;
    case WM_KEYDOWN:
        if(s.closing || s.label) return 0;
        if(w==VK_ESCAPE || w==VK_LEFT || w==VK_BACK) {
            if(s.parentIndex>=0) invoke(s,0,true);
            else if(w==VK_ESCAPE) finish(s,0);
        } else if(w==VK_UP || w==VK_DOWN || w==VK_HOME || w==VK_END) {
            selectRow(s,popup::next(s.rows(),w==VK_HOME||w==VK_END?-1:s.hot,
                                     w==VK_UP || w==VK_END?-1:1));
        } else if(w==VK_RETURN || w==VK_SPACE || (w==VK_RIGHT && s.hot>=0 &&
                  !s.rows()[s.hot].children.empty())) invoke(s,s.hot,true);
        return 0;
    case WM_NCDESTROY:
        KillTimer(hwnd,animation);
        s.done=true; s.window=nullptr; s.blur.destroy();
        if(s.label) { s.buffer.reset(); tipId=0; for(auto f:{s.body,s.bold,s.symbol}) if(f) DeleteObject(f); s.body=s.bold=s.symbol=nullptr; }
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
        break;
    }
    return DefWindowProcW(hwnd,msg,w,l);
}

bool create(State& s,HWND owner) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance=GetModuleHandleW(nullptr); wc.lpfnWndProc=procedure;
    wc.lpszClassName=className; wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    wc.style=CS_DROPSHADOW;
    if(!RegisterClassExW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    const DWORD flags=WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_LAYERED|
        (s.label?WS_EX_NOACTIVATE|WS_EX_TRANSPARENT:0);
    auto window=CreateWindowExW(flags,className,s.title.c_str(),WS_POPUP,0,0,1,1,
                                  owner,nullptr,wc.hInstance,&s);
    if(!window) return false;
    s.scale=std::clamp(g_dpiScale,.5f,4.f);
    MONITORINFO mi{sizeof(mi)};
    if(GetMonitorInfoW(MonitorFromRect(&s.anchor.area,MONITOR_DEFAULTTONEAREST),&mi)) {
        const auto area=mi.rcWork;
        s.scale=std::min({s.scale,(area.right-area.left)/308.f,(area.bottom-area.top)/380.f});
    }
    s.motion=graphite::animations();s.done=false;s.closing=false;
    s.fonts();place(s);
    if(s.offscreen) { s.motion=false;return true; }
    s.born=GetTickCount64();
    alpha(s,s.motion && SetTimer(window,animation,15,nullptr)?.12f:1.f);
    ShowWindow(window,s.label?SW_SHOWNOACTIVATE:SW_SHOWNORMAL);
    UpdateWindow(window);
    return true;
}
}

UINT TrackDarkDockMenu(HWND owner,PopupAnchor anchor,const Entries& entries,
                       const std::wstring& title,HICON icon) {
    if(entries.empty() || tracking) return 0;
    HideDockLabel(true);
    State s;
    s.root=entries;s.anchor=anchor;s.title=title;
    if(icon) s.icon=CopyIcon(icon);
    tracking=true;
    if(!create(s,owner)) { tracking=false;return 0; }
    SetForegroundWindow(s.window);
    SetFocus(s.window);
    while(!s.done) {
        MSG m{};
        const BOOL status=GetMessageW(&m,nullptr,0,0);
        if(status<=0) {
            if(!status) PostQuitMessage(static_cast<int>(m.wParam));
            s.result=0;break;
        }
        // Also dismiss on clicks in another non-activating window of this thread.
        if(m.hwnd!=s.window && (m.message==WM_LBUTTONDOWN || m.message==WM_RBUTTONDOWN ||
                                m.message==WM_NCLBUTTONDOWN)) finish(s,0);
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if(s.window) DestroyWindow(s.window);
    tracking=false;
    return s.result;
}
void HideDockLabel(bool immediate) {
    if(!tip.window) return;
    if(immediate) DestroyWindow(tip.window);
    else finish(tip,0);
}
void ShowDockLabel(HWND owner,PopupAnchor anchor,std::uint64_t id,const std::wstring& text) {
    if(tracking || text.empty()) return;
    if(tip.window && tipId==id && !tip.closing) {
        if(!EqualRect(&anchor.area,&tip.anchor.area)) { tip.anchor=anchor;place(tip); }
        return;
    }
    HideDockLabel(true);
    tip.label=true;tip.anchor=anchor;tip.title=text;
    if(create(tip,owner)) tipId=id;
}

#ifdef GRAPHITE_POPUP_TEST
// Use the production procedure and renderer without activating a desktop window.
bool ExerciseHiddenPopup() {
    State s;
    s.offscreen=true;
    s.root={{0,L"Settings",true,false,L"\uE713",{{42,L"Appearance"}}},
            {0,L"",false,true},{43,L"Exit"}};
    s.title=L"Graphite Dock";
    s.icon=CopyIcon(LoadIconW(nullptr,IDI_APPLICATION));
    s.anchor={{100,400,160,460},popup::Side::Above};
    if(!create(s,nullptr)) return false;
    const auto hwnd=s.window;
    DockBackBuffer output;
    bool ok=output.ensure(560,560);
    auto render=[&] {
        SendMessageW(hwnd,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(output.memoryDc),PRF_CLIENT);
    };
    auto key=[&](WPARAM k){SendMessageW(hwnd,WM_KEYDOWN,k,0);};
    render();
    key(VK_DOWN);key(VK_RIGHT);render();
    ok=ok && s.parentIndex==0 && s.hot==2 && s.buffer.bitmap;
    key(VK_ESCAPE);
    ok=ok && s.parentIndex==-1 && !s.done;
    key(VK_RETURN);key(VK_RETURN);
    ok=ok && s.done && s.result==42;
    DestroyWindow(hwnd);
    return ok;
}
#endif
