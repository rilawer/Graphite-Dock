#pragma once
#include "GraphiteVersion.h"
#include "ui/Theme.h"
#include "Preview.h"
#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

// The same logical grid drives painting and child control placement.
namespace settingsui {
using prefs::width;
using prefs::height;
using prefs::rail;
constexpr int navBase=5700,presetBase=5720,modeId=6300,toneBase=6310,motionId=6320;
constexpr const wchar_t* names[]={L"Оформление",L"Поведение",L"Анимации",L"Музыка",L"Общие",L"Панель",L"Индикаторы",L"Разделитель",L"Профили",L"Интерфейс",L"Трей",L"Наведение",L"Меню ПКМ"};
constexpr const wchar_t* icons[]={L"\uE790",L"\uE7C4",L"\uE768",L"\uE8D6",L"\uE713",L"\uE771",L"\uEA3A",L"\uE8C4",L"\uE8B7",L"\uE706",L"\uE7F4",L"\uE7C9",L"\uE8FD"};
constexpr const wchar_t* hints[]={
    L"Посмотрите, как размер значков и фон меняют вид дока.",
    L"Выберите край экрана и условия, при которых док скрывается.",
    L"Настройте скорость движения и реакцию значков на перетаскивание.",
    L"Управляйте воспроизведением правой кнопкой мыши на значке плеера.",
    L"Автозапуск, файлы и замена панели задач Windows.",
    L"Выберите стиль и настройте его. Изменения сразу видны на доке.",
    L"Метки под значками показывают открытые окна.",
    L"Отделите закреплённые приложения от остальных открытых окон.",
    L"Сохраните варианты оформления или перенесите их на другой компьютер.",
    L"Выберите оформление окна настроек. У дока своя тема.",
    L"Трей работает при замене панели задач Windows. Скрытие независимо от дока.",
    L"Сочетайте движение и подсветку или отключите оба эффекта.",
    L"Оформление меню приложений и свободного места на доке."};
static_assert(std::size(names)==prefs::order.size() && std::size(icons)==prefs::order.size() &&
              std::size(hints)==prefs::order.size());
inline constexpr int closeId=6350, minimizeId=6351;
inline Preview preview;
inline DockBackBuffer surface;
inline HWND hot{};
inline int previousPage=0;
inline ULONGLONG transition{};
inline HWND changing{};
inline ULONGLONG switched{};
inline constexpr UINT_PTR animationId=92;
struct Placement { HWND hwnd; int x,y,w,h; bool combo; };
inline std::vector<Placement> controls;
inline int page=0;
inline float scale=1.f;
inline HFONT body{},bold{},title{},symbol{},smallFont{};

inline int px(int logical) { return static_cast<int>(std::lround(scale*logical)); }
inline RECT box(int x,int y,int w,int h) { return RECT{px(x),px(y),px(x+w),px(y+h)}; }
inline HFONT font(int size,int weight,const wchar_t* family=graphite::face) {
    return CreateFontW(-px(size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,family);
}
inline void releaseFonts() {
    for (HFONT f : {body,bold,title,symbol,smallFont}) if (f) DeleteObject(f);
    body=bold=title=symbol=smallFont=nullptr;
}
inline void release() {
    releaseFonts();
    freeBrushes();
    preview.reset();
    surface.reset();
    changing=hot=nullptr;
    transition=switched=0;
    page=previousPage=0;
    controls.clear();
}
inline void place(const Placement& c) {
    auto r=box(c.x,c.y,c.w,c.h);
    MoveWindow(c.hwnd,r.left,r.top,r.right-r.left,r.bottom-r.top,FALSE);
    SendMessageW(c.hwnd,WM_SETFONT,reinterpret_cast<WPARAM>(body),FALSE);
    if (c.combo) {
        SendMessageW(c.hwnd,CB_SETITEMHEIGHT,static_cast<WPARAM>(-1),px(26));
        SendMessageW(c.hwnd,CB_SETITEMHEIGHT,0,px(28));
    }
}
inline void fit(HWND hwnd,UINT dpi,HMONITOR monitor) {
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(monitor,&mi)) return;
    const auto& work=mi.rcWork;
    RECT outer{};
    AdjustWindowRectExForDpi(&outer,static_cast<DWORD>(GetWindowLongPtrW(hwnd,GWL_STYLE)),
        FALSE,static_cast<DWORD>(GetWindowLongPtrW(hwnd,GWL_EXSTYLE)),dpi);
    const int dx=outer.right-outer.left, dy=outer.bottom-outer.top;
    const int w=work.right-work.left, h=work.bottom-work.top;
    scale=std::max(.5f,std::min({dpi/96.f,(w-dx-20.f)/width,(h-dy-20.f)/height}));
    const int ww=px(width)+dx, hh=px(height)+dy;
    SetWindowPos(hwnd,nullptr,work.left+(w-ww)/2,work.top+(h-hh)/2,ww,hh,SWP_NOACTIVATE|SWP_NOZORDER);
    const auto oldFonts=std::array<HFONT,5>{body,bold,title,symbol,smallFont};
    body=font(15,FW_NORMAL); bold=font(15,FW_SEMIBOLD); title=font(28,FW_SEMIBOLD);
    symbol=font(17,FW_NORMAL,graphite::symbols);
    smallFont=font(12,FW_SEMIBOLD);
    preview.dirty=true;
    for (const auto& c:controls) place(c);
    for (HFONT f:oldFonts) if (f) DeleteObject(f);
    RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}
inline void fill(HDC dc,RECT r,COLORREF color,int radius=0) {
    if (r.right<=r.left || r.bottom<=r.top) return;
    auto brush=static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    const COLORREF before=SetDCBrushColor(dc,color);
    if (!radius) FillRect(dc,&r,brush);
    else {
        const auto oldPen=SelectObject(dc,GetStockObject(NULL_PEN));
        const auto oldBrush=SelectObject(dc,brush);
        RoundRect(dc,r.left,r.top,r.right,r.bottom,px(radius*2),px(radius*2));
        SelectObject(dc,oldBrush); SelectObject(dc,oldPen);
    }
    SetDCBrushColor(dc,before);
}
inline void text(HDC dc,RECT r,const wchar_t* label,HFONT f,COLORREF color,UINT align=DT_LEFT) {
    auto old=SelectObject(dc,f);
    SetBkMode(dc,TRANSPARENT); SetTextColor(dc,color);
    DrawTextW(dc,label,-1,&r,align|DT_NOPREFIX|DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS);
    SelectObject(dc,old);
}
inline void plate(HDC dc,RECT r,COLORREF bg,COLORREF edge,int radius=12) {
    fill(dc,r,edge,radius);
    InflateRect(&r,-1,-1);
    fill(dc,r,bg,radius-1);
}
inline float progress(ULONGLONG since) {
    if(!since || reduced) return 1.f;
    return prefs::ease(static_cast<float>(GetTickCount64()-since)/graphite::duration);
}
inline void animate(HWND parent) {
    if (!reduced && !SetTimer(parent,animationId,16,nullptr)) {
        switched=transition=0;
        changing=nullptr;
    }
}
inline void refreshPreview(HWND hwnd) {
    if(!hwnd || page!=0 || !IsWindowVisible(hwnd)) return;
    preview.dirty=true;
    auto hero=box(248,94,684,123);
    InvalidateRect(hwnd,&hero,FALSE);
}
inline void tick(HWND hwnd) {
    if(transition) {
        if(progress(transition)>=1.f) transition=0;
        auto area=box(0,84,rail,525);
        InvalidateRect(hwnd,&area,FALSE);
        auto header=box(246,10,694,76);
        InvalidateRect(hwnd,&header,FALSE);
        for(int i:{page,previousPage}) {
            if(auto button=GetDlgItem(hwnd,navBase+i)) InvalidateRect(button,nullptr,FALSE);
        }
    }
    if(changing) {
        InvalidateRect(changing,nullptr,FALSE);
        if(progress(switched)>=1.f) { changing=nullptr; switched=0; }
    }
    if(!transition && !changing) KillTimer(hwnd,animationId);
}
inline void switchPage(HWND hwnd,int target) {
    previousPage=page;
    page=target;
    transition=(!reduced && previousPage!=page)?GetTickCount64():0;
    if(transition) animate(hwnd);
}
template<class PaintPreview>
void paint(HWND hwnd,PaintPreview paintPreview) {
    PAINTSTRUCT ps{};
    HDC output=BeginPaint(hwnd,&ps);
    RECT client{}; GetClientRect(hwnd,&client);
    const bool buffered=surface.ensure(client.right,client.bottom);
    HDC dc=buffered?surface.memoryDc:output;
    const int saved=SaveDC(dc);
    IntersectClipRect(dc,ps.rcPaint.left,ps.rcPaint.top,ps.rcPaint.right,ps.rcPaint.bottom);
    fill(dc,client,canvas);
    fill(dc,box(0,0,rail,height),sidebar);
    fill(dc,box(rail-1,0,1,height),line);
    text(dc,box(77,15,139,32),L"Graphite Dock",bold,ink);
    fill(dc,box(20,59,180,1),line);
    text(dc,box(24,69,170,24),L"ДОК",smallFont,muted);
    text(dc,box(24,prefs::navY(6)-29,177,24),L"ВЗАИМОДЕЙСТВИЕ",smallFont,muted);
    text(dc,box(24,prefs::navY(11)-29,177,24),L"ПРИЛОЖЕНИЕ",smallFont,muted);
    const int start=prefs::navY(prefs::rowOf(previousPage)), end=prefs::navY(prefs::rowOf(page));
    const int marker=start+static_cast<int>(std::lround((end-start)*progress(transition)));
    fill(dc,box(6,marker+6,3,20),accent,2);
    fill(dc,box(20,610,180,1),line);
    text(dc,box(24,628,168,28),L"Версия " GRAPHITE_VERSION_W,body,muted);
    const int slide=static_cast<int>(std::lround(7*(1.f-progress(transition))));
    text(dc,box(249+slide,14,680,43),names[page],title,blend(ink,canvas,slide*6));
    text(dc,box(250+slide,55,681,27),hints[page],body,blend(muted,canvas,slide*6));
    if(page==0) {
        auto hero=box(248,94,684,123);
        if(RectVisible(dc,&hero)) {
            const int saveClip=SaveDC(dc);
            auto clip=CreateRoundRectRgn(hero.left,hero.top,hero.right+1,hero.bottom+1,px(28),px(28));
            if(clip) { ExtSelectClipRgn(dc,clip,RGN_AND);DeleteObject(clip); }
            fill(dc,hero,field);
            if(!paintPreview(dc,hero))
                text(dc,hero,L"Предпросмотр недоступен",body,RGB(255,255,255),DT_CENTER);
            RestoreDC(dc,saveClip);
        }
        plate(dc,box(248,225,684,370),card,line);
    } else {
        constexpr int split[]={0,439,312,245,190,0,0,0,410,326,0,279,0};
        static_assert(std::size(split)==prefs::order.size());
        const int boundary=split[page];
        if(boundary) {
            plate(dc,box(248,94,684,boundary-100),card,line);
            plate(dc,box(248,boundary+6,684,589-boundary),card,line);
        } else plate(dc,box(248,94,684,501),card,line);
    }
    fill(dc,box(248,610,684,1),line);
    if(saved) RestoreDC(dc,saved);
    if(buffered) {
        const auto& r=ps.rcPaint;
        BitBlt(output,r.left,r.top,r.right-r.left,r.bottom-r.top,dc,r.left,r.top,SRCCOPY);
    }
    EndPaint(hwnd,&ps);
}
inline bool isSwitch(int id) {
    if(id>=6600 && id<6600+2*style::Count) return style::isSwitch((id-6600)/2);
    return (id>=5620 && id<=5622) || id==motionId || id==6024 || id==5109 || id==5303 || id==5308 || id==5510 || id==5511;
}
inline bool checked(HWND hwnd) { return hwnd && SendMessageW(hwnd,BM_GETCHECK,0,0)==BST_CHECKED; }
inline void check(HWND hwnd,bool on) {
    if (!hwnd) return;
    if (checked(hwnd)==on) return;
    SendMessageW(hwnd,BM_SETCHECK,on?BST_CHECKED:BST_UNCHECKED,0);
    if(IsWindowVisible(hwnd) && !reduced && changing!=hwnd) {
        changing=hwnd;
        switched=GetTickCount64();
        animate(GetParent(hwnd));
    }
    InvalidateRect(hwnd,nullptr,FALSE);
}
inline LRESULT draw(const DRAWITEMSTRUCT& d) {
    HDC dc=d.hDC; RECT r=d.rcItem;
    const int id=static_cast<int>(d.CtlID);
    const bool disabled=(d.itemState&ODS_DISABLED)!=0;
    const bool pressed=(d.itemState&ODS_SELECTED)!=0;
    const auto color=disabled?RGB(114,125,144):ink;
    wchar_t label[512]{};
    if (d.CtlType==ODT_COMBOBOX) {
        if (d.itemID!=static_cast<UINT>(-1) && SendMessageW(d.hwndItem,CB_GETLBTEXTLEN,d.itemID,0)<512)
            SendMessageW(d.hwndItem,CB_GETLBTEXT,d.itemID,reinterpret_cast<LPARAM>(label));
        fill(dc,r,field);
        if(pressed) {
            RECT active=r; InflateRect(&active,-px(3),-px(1));
            fill(dc,active,blend(field,accent,dark?42:19),6);
        }
        const auto picked=SendMessageW(d.hwndItem,CB_GETCURSEL,0,0);
        if(picked!=CB_ERR && static_cast<UINT>(picked)==d.itemID)
            text(dc,{r.left+px(4),r.top,r.left+px(27),r.bottom},L"\uE73E",symbol,ink,DT_CENTER);
        r.left+=px(29); r.right-=px(7); text(dc,r,label,body,color);
        return TRUE;
    }
    GetWindowTextW(d.hwndItem,label,512);
    const bool hover=hot==d.hwndItem;
    if(id==closeId || id==minimizeId) {
        fill(dc,r,sidebar);
        const bool close=id==closeId;
        const int x=r.right/2,y=r.bottom/2,sz=px(7);
        const auto tint=close?RGB(255,95,87):RGB(255,189,46);
        fill(dc,{x-sz,y-sz,x+sz,y+sz},pressed?blend(tint,RGB(0,0,0),24):tint,7);
        if(hover || (d.itemState&ODS_FOCUS))
            text(dc,r,close?L"×":L"−",smallFont,RGB(60,40,25),DT_CENTER);
    } else if (id>=navBase && id<navBase+prefs::pageCount) {
        const int i=id-navBase;
        fill(dc,r,sidebar);
        const float amount=i==page?progress(transition):(i==previousPage?1.f-progress(transition):0.f);
        if(amount>0 || hover || pressed)
            fill(dc,r,blend(sidebar,selected,std::max(static_cast<int>(100*amount),pressed?95:hover?54:0)),9);
        text(dc,box(12,0,24,prefs::navHeight),icons[i],symbol,i==page?ink:muted,DT_CENTER);
        text(dc,box(46,0,143,prefs::navHeight),label,i==page?bold:body,i==page?ink:muted);
    } else if(id>=toneBase && id<toneBase+prefs::accentCount) {
        const int index=id-toneBase;
        fill(dc,r,card);
        const int cx=r.right/2,cy=r.bottom/2;
        auto dot=[&](int size,COLORREF c) {
            const int radius=px(size);
            fill(dc,{cx-radius,cy-radius,cx+radius,cy+radius},c,size);
        };
        if(choice.accent==index || hover) { dot(19,tone(index)); dot(17,card); }
        dot(14,tone(index));
        if(choice.accent==index) text(dc,r,L"\uE73E",symbol,primaryText,DT_CENTER);
    } else if (isSwitch(id)) {
        const bool on=checked(d.hwndItem);
        fill(dc,r,card);
        RECT caption=r; caption.right-=px(60);
        text(dc,caption,label,body,color);
        const int cy=r.bottom/2;
        RECT track{r.right-px(42),cy-px(11),r.right,cy+px(11)};
        const auto t=changing==d.hwndItem?progress(switched):1.f;
        const float amount=on?t:1.f-t;
        fill(dc,track,blend(blend(card,muted,hover?55:39),accent,static_cast<int>(amount*100)),11);
        const int cx=track.left+px(11)+static_cast<int>(std::lround(amount*px(20)));
        fill(dc,RECT{cx-px(9),cy-px(8),cx+px(9),cy+px(10)},blend(card,ink,25),9);
        fill(dc,RECT{cx-px(9),cy-px(9),cx+px(9),cy+px(9)},RGB(255,255,255),9);
    } else {
        const bool primary=id==5902;
        fill(dc,r,id>=5901 && id<=5904?canvas:card);
        bool preset=GetPropW(d.hwndItem,L"CurrentTab")!=nullptr;
        if(id>=presetBase && id<presetBase+3) {
            constexpr int sizes[]={40,48,60},gaps[]={6,12,9};
            const auto parent=GetParent(d.hwndItem);
            preset=SendDlgItemMessageW(parent,5105,TBM_GETPOS,0,0)==sizes[id-presetBase] &&
                   SendDlgItemMessageW(parent,5107,TBM_GETPOS,0,0)==gaps[id-presetBase];
        }
        const auto bg=primary?accent:preset?selected:field;
        plate(dc,r,blend(bg,ink,pressed?16:hover?7:0),preset?accent:primary?accent:line,9);
        if((id>=6000 && id<=6006) || (id>=6600 && id<6600+2*style::Count)) {
            auto swatch=reinterpret_cast<INT_PTR>(GetPropW(d.hwndItem,L"Swatch"));
            if(swatch) fill(dc,box(12,9,18,18),static_cast<COLORREF>(swatch-1),5);
        }
        text(dc,r,label,primary?bold:body,primary?primaryText:preset?accent:color,DT_CENTER);
    }
    if ((d.itemState&ODS_FOCUS) && !(d.itemState&ODS_NOFOCUSRECT)) {
        InflateRect(&r,-2,-2); DrawFocusRect(dc,&r);
    }
    return TRUE;
}
inline LRESULT slider(NMCUSTOMDRAW& d) {
    if (d.dwDrawStage!=CDDS_PREPAINT) return CDRF_DODEFAULT;
    HWND hwnd=d.hdr.hwndFrom;
    RECT r{},thumb{}; GetClientRect(hwnd,&r);
    SendMessageW(hwnd,TBM_GETTHUMBRECT,0,reinterpret_cast<LPARAM>(&thumb));
    const int y=r.bottom/2, x=(thumb.left+thumb.right)/2;
    fill(d.hdc,r,card);
    fill(d.hdc,RECT{px(5),y-px(2),r.right-px(5),y+px(2)},blend(card,muted,40),2);
    if (x>px(5)) fill(d.hdc,RECT{px(5),y-px(2),x,y+px(2)},accent,2);
    const int radius=px(GetFocus()==hwnd || hot==hwnd?9:8);
    const int ring=GetFocus()==hwnd?px(3):1;
    fill(d.hdc,RECT{x-radius-ring,y-radius-ring,x+radius+ring,y+radius+ring},
         GetFocus()==hwnd?blend(card,accent,72):blend(card,muted,45),12);
    fill(d.hdc,RECT{x-radius,y-radius,x+radius,y+radius},RGB(250,250,252),10);
    return CDRF_SKIPDEFAULT;
}

inline LRESULT CALLBACK trackProc(HWND hwnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR) {
    if(msg==WM_ERASEBKGND) return 1;
    if(msg==WM_PAINT || msg==WM_PRINTCLIENT) {
        PAINTSTRUCT ps{};
        NMCUSTOMDRAW d{};
        d.hdr.hwndFrom=hwnd;
        d.dwDrawStage=CDDS_PREPAINT;
        d.hdc=msg==WM_PAINT?BeginPaint(hwnd,&ps):reinterpret_cast<HDC>(w);
        slider(d);
        if(msg==WM_PAINT) EndPaint(hwnd,&ps);
        return 0;
    }
    const auto result=DefSubclassProc(hwnd,msg,w,l);
    if(msg==TBM_SETPOS || msg==WM_SETFOCUS || msg==WM_KILLFOCUS) InvalidateRect(hwnd,nullptr,FALSE);
    return result;
}

inline LRESULT CALLBACK interaction(HWND hwnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR kind) {
    if(msg==WM_MOUSEMOVE && hot!=hwnd) {
        if(hot && IsWindow(hot)) InvalidateRect(hot,nullptr,FALSE);
        hot=hwnd;
        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};
        TrackMouseEvent(&track);
        InvalidateRect(hwnd,nullptr,FALSE);
    }
    if(msg==WM_MOUSELEAVE || msg==WM_NCDESTROY || (msg==WM_SHOWWINDOW && !w)) {
        if(hot==hwnd) hot=nullptr;
        if(changing==hwnd && msg!=WM_MOUSELEAVE) changing=nullptr;
        if(msg==WM_MOUSELEAVE) InvalidateRect(hwnd,nullptr,FALSE);
    }
    if(kind && msg==WM_ERASEBKGND) return 1;
    if(kind && (msg==WM_PAINT || msg==WM_PRINTCLIENT)) {
        PAINTSTRUCT ps{};
        HDC dc=msg==WM_PAINT?BeginPaint(hwnd,&ps):reinterpret_cast<HDC>(w);
        RECT r{};
        GetClientRect(hwnd,&r);
        if(kind==1) {
            wchar_t caption[512]{};
            GetWindowTextW(hwnd,caption,512);
            fill(dc,r,card);
            plate(dc,r,hot==hwnd?blend(field,ink,6):field,GetFocus()==hwnd?accent:line,7);
            RECT arrow{r.right-px(32),0,r.right-px(6),r.bottom};
            const bool open=SendMessageW(hwnd,CB_GETDROPPEDSTATE,0,0)!=0;
            text(dc,arrow,open?L"\uE70E":L"\uE70D",symbol,ink,DT_CENTER);
            r.left+=px(12); r.right-=px(35);
            text(dc,r,caption,body,IsWindowEnabled(hwnd)?ink:muted);
        } else {
            DRAWITEMSTRUCT d{};
            d.hDC=dc; d.rcItem=r; d.hwndItem=hwnd;
            d.CtlID=static_cast<UINT>(GetDlgCtrlID(hwnd));
            d.itemState=GetFocus()==hwnd?ODS_FOCUS:0;
            if(!IsWindowEnabled(hwnd)) d.itemState|=ODS_DISABLED;
            draw(d);
        }
        if(msg==WM_PAINT) EndPaint(hwnd,&ps);
        return 0;
    }
    auto result=DefSubclassProc(hwnd,msg,w,l);
    if(kind && (msg==CB_SETCURSEL || msg==CB_SHOWDROPDOWN || msg==WM_SETFOCUS ||
        msg==WM_KILLFOCUS || msg==WM_ENABLE || msg==BM_SETCHECK || msg==WM_KEYUP ||
        msg==WM_LBUTTONUP || msg==WM_MOUSEWHEEL)) InvalidateRect(hwnd,nullptr,FALSE);
    return result;
}
}
