#include "ContextMenu.h"
#include "TraySystem.h"
#include "TrayGraphics.h"
#include "Graphite.h"
#include "Scale.h"
#include "graphics/DockBackBuffer.h"
#include "graphics/GlassPanel.h"
#include "graphics/GlassLight.h"
#include <windowsx.h>
#include <array>
#include <cmath>

namespace {
using Entries=std::vector<DarkDockMenuEntry>;
constexpr UINT_PTR animation=1,watch=2;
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
    tray::Painter painter;
    GlassPanel blur;
    style::Style look;
    GlassLight light;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> background;
    bool custom{};
    int header() const { return look[style::MenuHeader]?48:7; }
    int rowHeight() const { return look[style::MenuRow]; }
    void backdrop() {
        RECT bounds{};
        if(!label && !offscreen && window && IsWindowVisible(window) && GetWindowRect(window,&bounds))
            blur.sync(window,bounds,look[style::MenuBlur]!=0,px(look[style::MenuRadius]));
    }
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
        int y=header();
        for(int i=0;i<n;++i) y+=rows()[i].separator?9:rowHeight();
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
void menuSurface(State& s,RECT area) {
    auto& g=s.painter;
    const auto& v=s.look;
    const auto b=g.box(area,g.scale*.75f);
    const float radius=v[style::MenuRadius]*g.scale;
    const D2D1_ROUNDED_RECT shape{b,radius,radius};
    if(!s.background) {
        const D2D1_GRADIENT_STOP stops[]={
            {0,D2D1::ColorF(static_cast<UINT32>(v[style::MenuTop]))},
            {1,D2D1::ColorF(static_cast<UINT32>(v[style::MenuBottom]))}};
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> colors;
        if(SUCCEEDED(g.target->CreateGradientStopCollection(stops,2,colors.GetAddressOf())))
            g.target->CreateLinearGradientBrush({{0,0},{0,1}},colors.Get(),s.background.GetAddressOf());
    }
    const float opacity=v[style::MenuOpacity]*.01f;
    if(s.background) {
        s.background->SetStartPoint({0,b.top});
        s.background->SetEndPoint({0,b.bottom});
        s.background->SetOpacity(opacity);
        g.target->FillRoundedRectangle(shape,s.background.Get());
    } else g.target->FillRoundedRectangle(shape,g.color(v[style::MenuTop],opacity));
    s.light.paint(g.target.Get(),b,g.scale,v[style::MenuShine]*.01f,false,nullptr,radius);
    g.target->DrawRoundedRectangle(shape,g.color(v[style::MenuBorder],v[style::MenuBorderAlpha]*.01f),g.scale);
}
void paint(State& s,HDC out) {
    RECT area{};GetClientRect(s.window,&area);
    int w=area.right,h=area.bottom;
    auto px=[&](int v){return s.px(v);};
    auto& g=s.painter;
    if(!s.buffer.ensure(w,h) || !g.begin(s.buffer.memoryDc,area,px(96))) return;
    const auto& v=s.look;
    if(s.custom) menuSurface(s,area);
    else g.surface(area,s.label?10.f:14.f);
    auto rule=[&](int y){
        g.target->DrawLine({float(px(14)),y+.5f},{float(w-px(14)),y+.5f},g.color(v[style::MenuText],v[style::MenuRules]*.01f),std::max(1.f,s.scale));
    };
    if(s.label) {
        InflateRect(&area,-px(9),0);
        g.text(area,s.title,13,true);
    } else {
        const int font=v[style::MenuFont];
        const bool icons=v[style::MenuIcons]!=0;
        if(v[style::MenuHeader]) {
            RECT icon{px(12),0,px(42),px(44)};
            if(icons && !g.icon(icon,s.icon,px(24))) g.text(icon,L"\uE8B7",16,false,v[style::MenuText],false,true);
            g.text({px(icons?49:16),0,w-px(12),px(44)},s.title,font,true,v[style::MenuText],true);
            rule(px(44));
        }
        float amount=s.motion && s.hoverAt?popup::ease(GetTickCount64()-s.hoverAt,popup::hoverMs):1.f;
        for(int i=0;i<int(s.rows().size());++i) {
            const auto& row=s.rows()[i];
            int a=s.rowY(i),b=s.rowY(i+1);
            if(row.separator) {rule((a+b)/2);continue;}
            float light=s.hot==i?amount:s.previous==i?1.f-amount:0.f;
            if(light>0) {
                const float rad=std::min(9,v[style::MenuRadius])*s.scale;
                const float strength=std::min(1.f,v[style::MenuHoverAlpha]*(s.pressed==i?.018f:.01f));
                g.target->FillRoundedRectangle({g.box({px(4),a,w-px(4),b},2*s.scale),rad,rad},
                    g.color(v[style::MenuHover],strength*light));
            }
            const UINT32 ink=row.danger?v[style::MenuDanger]:v[style::MenuText];
            g.opacity=row.enabled?1.f:.55f;
            if(icons && row.glyph) g.text({px(11),a,px(39),b},row.glyph,font+1,false,ink,false,true);
            g.text({px(icons?44:16),a,w-px(row.children.empty()?12:32),b},row.text,font,false,ink,true);
            if(!row.children.empty()) g.text({w-px(32),a,w-px(8),b},L"\uE76C",font,false,ink,false,true);
            g.opacity=1.f;
        }
    }
    if(!g.finish()) {s.light.reset();s.background.Reset();return;}
    if(s.offscreen) {if(out) BitBlt(out,0,0,w,h,s.buffer.memoryDc,0,0,SRCCOPY);return;}
    POINT zero{};SIZE extent{w,h};
    BLENDFUNCTION blend{AC_SRC_OVER,0,static_cast<BYTE>(255*s.opacity),AC_SRC_ALPHA};
    UpdateLayeredWindow(s.window,s.buffer.screenDc,nullptr,&extent,s.buffer.memoryDc,&zero,0,&blend,ULW_ALPHA);
}
void place(State& s) {
    const auto a=s.anchor.area;
    MONITORINFO mi{sizeof(mi)};
    if(!GetMonitorInfoW(MonitorFromRect(&a,MONITOR_DEFAULTTONEAREST),&mi))
        SystemParametersInfoW(SPI_GETWORKAREA,0,&mi.rcWork,0);
    const RECT work=mi.rcWork;
    int width=s.px(s.look[style::MenuWidth]),height=s.rowY(static_cast<int>(s.rows().size()))+s.px(6);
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
    s.backdrop();
    InvalidateRect(s.window,nullptr,FALSE);
}
void alpha(State& s,float value) {
    s.opacity=value;
    paint(s,nullptr);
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
        if(w==watch) {
            POINT pt{};
            RECT bounds{};
            const bool outside=GetCursorPos(&pt) && GetWindowRect(hwnd,&bounds) && !PtInRect(&bounds,pt);
            if(!s.closing && ((GetAsyncKeyState(VK_ESCAPE)&0x8000) ||
               (outside && ((GetAsyncKeyState(VK_LBUTTON)|GetAsyncKeyState(VK_RBUTTON))&0x8000))))
                finish(s,0);
            return 0;
        }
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
        KillTimer(hwnd,watch);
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
    wc.style=0;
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
        // Fit the tallest submenu as well as the root, before mapping mouse hits.
        int rows=static_cast<int>(s.root.size());
        for(const auto& item:s.root) rows=std::max(rows,static_cast<int>(item.children.size())+2);
        const float needed=static_cast<float>(std::max(380,s.header()+rows*s.rowHeight()+24));
        const float width=static_cast<float>(std::max(308,s.look[style::MenuWidth]+16));
        s.scale=std::min({s.scale,(area.right-area.left)/width,(area.bottom-area.top)/needed});
    }
    s.motion=graphite::animations();s.done=false;s.closing=false;
    s.painter.images.clear();s.fonts();place(s);
    if(s.offscreen) { s.motion=false;return true; }
    s.born=GetTickCount64();
    alpha(s,s.motion && SetTimer(window,animation,15,nullptr)?.12f:1.f);
    ShowWindow(window,s.label?SW_SHOWNOACTIVATE:SW_SHOWNORMAL);
    UpdateWindow(window);
    s.backdrop();
    return true;
}
}

UINT TrackDarkDockMenu(HWND owner,PopupAnchor anchor,const Entries& entries,
                       const std::wstring& title,HICON icon,const style::Style* appearance) {
    if(entries.empty() || tracking) return 0;
    HideDockLabel(true);
    State s;
    s.root=entries;s.anchor=anchor;s.title=title;
    if(appearance) {
        s.look=*appearance;
        for(int i=style::MenuTop;i<style::Count;++i)
            if(s.look.v[i]!=style::limits[i].initial) s.custom=true;
    }
    if(icon) s.icon=CopyIcon(icon);
    tracking=true;
    if(!create(s,owner)) { tracking=false;return 0; }
    SetForegroundWindow(s.window);
    SetFocus(s.window);
    SetTimer(s.window,watch,40,nullptr);
    while(!s.done) {
        MSG m{};
        const BOOL status=popup::frames.next(m);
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
#include <fstream>
// Use the production procedure and renderer without activating a desktop window.
bool ExerciseHiddenPopup() {
    State s;
    s.offscreen=true;
    static int cycle{};
    int variant=cycle++%5;
    s.custom=variant!=0;
    if(variant<=3) s.look.menuPreset(static_cast<style::Preset>(variant));
    else {
        s.look.v[style::MenuHeader]=s.look.v[style::MenuIcons]=0;
        s.look.v[style::MenuRow]=52;
        s.look.v[style::MenuFont]=20;
        s.look.v[style::MenuWidth]=420;
    }
    s.root={{0,L"Настройки",true,false,L"\uE713",{{42,L"Оформление"}}},
            {44,L"Открыть в новом окне",true,false,L"\uE8A7"},
            {0,L"",false,true},{43,L"Закрыть",true,false,L"\uE711",{},true}};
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
    static bool saved[5]{};
    auto& exported=saved[variant];
    ok=ok && s.hit(s.px(18),s.rowY(1)+1)==1 && s.hit(s.px(18),s.rowY(2)+1)==-1;
    if(!exported) {
        GdiFlush();
        if(!s.buffer.pixels) { DestroyWindow(hwnd);return false; }
        const int w=s.buffer.width,h=s.buffer.height;
        const std::string prefix=variant?"tray-style"+std::to_string(variant)+"-":"tray-menu-";
        std::ofstream frame(prefix+std::to_string(w)+"x"+std::to_string(h)+".bgra",std::ios::binary);
        frame.write(static_cast<const char*>(s.buffer.pixels),w*h*4);
        exported=frame.good();
        const auto* alpha=static_cast<const unsigned char*>(s.buffer.pixels)+3;
        ok=ok && exported && alpha[0]<32 && alpha[4*((h/2)*w+w/2)]>120;
    }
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
