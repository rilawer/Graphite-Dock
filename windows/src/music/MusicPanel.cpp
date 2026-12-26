#include "ui/Graphite.h"
#include "ui/PanelRules.h"
#include "ui/ContextMenu.h"
#include "graphics/DockBackBuffer.h"
#include "MusicPanel.h"
#include "MediaService.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <array>
#include <cmath>

namespace music {
namespace {
using panels::width;
using panels::height;
using Box=panels::Box;
using namespace graphite;
constexpr auto button=graphite::field,disabled=RGB(126,126,133);
enum Button { SourceMenu, ExitPanel, Back, Play, Forward, CloseApp, PinApp, MoreMenu, Count };
constexpr auto& areas=panels::controls;
static_assert(std::size(areas)==Count);

struct Panel {
    DockBackBuffer buffer;
    Options& options;
    float scale;
    std::shared_ptr<const Snapshot> data;
    Action result=Action::Dismiss;
    int hot=-1,focus=-1,pressed=-1;
    ULONGLONG lastSecond{};
    bool menuOpen=false,done=false;
    HFONT body{},bold{},glyph{},timeFont{};

    int px(int value) const {return static_cast<int>(std::lround(scale*value));}
    RECT rect(Box r) const {return {px(r.x),px(r.y),px(r.x+r.w),px(r.y+r.h)};}
    HFONT font(int size,int weight,const wchar_t* name=L"Segoe UI") const {
        return CreateFontW(-px(size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,name);
    }
    Panel(Options& o,float s):options(o),scale(s) {
        body=font(14,FW_NORMAL); bold=font(18,FW_SEMIBOLD);
        glyph=font(19,FW_NORMAL,L"Segoe Fluent Icons"); timeFont=font(12,FW_NORMAL);
    }
    ~Panel() {for(auto f:{body,bold,glyph,timeFont}) if(f) DeleteObject(f);}
    bool enabled(int i) const {
        switch(i) {
        case Back: return data && data->previous;
        case Play: return data && data->toggle;
        case Forward: return data && data->next;
        case CloseApp: return options.hasWindows;
        case PinApp: return options.pinned || options.canPin;
        default: return i>=0 && i<Count;
        }
    }
    int hit(LPARAM l) const {
        POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        for(int i=0;i<Count;++i) {
            RECT r=rect(areas[i]);
            if(PtInRect(&r,p) && enabled(i)) return i;
        }
        return -1;
    }
    void fill(HDC dc,Box b,COLORREF color,int radius=0) const {
        RECT r=rect(b);
        auto brush=static_cast<HBRUSH>(GetStockObject(DC_BRUSH)); SetDCBrushColor(dc,color);
        auto old=SelectObject(dc,brush);
        auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
        if(radius) RoundRect(dc,r.left,r.top,r.right,r.bottom,px(radius*2),px(radius*2));
        else FillRect(dc,&r,brush);
        SelectObject(dc,pen);SelectObject(dc,old);
    }
    void text(HDC dc,Box b,const std::wstring& value,HFONT face,COLORREF color,UINT align=DT_LEFT) const {
        auto r=rect(b);
        auto old=SelectObject(dc,face);
        SetTextColor(dc,color);
        DrawTextW(dc,value.c_str(),-1,&r,align|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
        SelectObject(dc,old);
    }
    void paint(HDC dc) const {
        SetBkMode(dc,TRANSPARENT);
        fill(dc,{0,0,width,height},background);
        const auto& t=options.target;
        const bool linked=data && !data->source.empty();
        const auto source=linked?data->source:t.source;
        std::wstring name=t.name;
        if(!source.empty() && !equalId(name,filename(source))) name+=L"  ·  "+filename(source);
        const auto accent=graphite::colors[graphite::saved.accent];
        fill(dc,{16,54,364,130},card,16);
        for(int i=0;i<Count;++i) {
            const bool active=enabled(i) && (hot==i || pressed==i || focus==i);
            auto bg=i==Play && enabled(i)?accent:card;
            if(active) bg=mix(bg,i==Play?ink:accent,pressed==i?40:23);
            if(active || i==Play || i>=CloseApp) fill(dc,areas[i],bg,i==Play?28:i==Back||i==Forward?24:10);
        }
        text(dc,{24,12,278,32},name,body,ink);
        text(dc,{304,12,30,32},L"\uE70D",glyph,muted,DT_CENTER);
        text(dc,areas[ExitPanel],L"×",bold,muted,DT_CENTER);
        const Box art{29,67,104,104};
        fill(dc,art,button,12);
        if(data && data->cover) {
            BITMAPINFO bmp{};
            auto& header=bmp.bmiHeader;
            header.biSize=sizeof(header); header.biPlanes=1; header.biBitCount=32;
            header.biWidth=Cover::side; header.biHeight=-Cover::side;
            auto r=rect(art);
            int saved=SaveDC(dc);
            auto clip=CreateRoundRectRgn(r.left,r.top,r.right+1,r.bottom+1,px(18),px(18));
            SelectClipRgn(dc,clip); DeleteObject(clip);
            SetStretchBltMode(dc,HALFTONE);
            SetBrushOrgEx(dc,0,0,nullptr);
            StretchDIBits(dc,r.left,r.top,r.right-r.left,r.bottom-r.top,0,0,Cover::side,Cover::side,
                data->cover->pixels.data(),&bmp,DIB_RGB_COLORS,SRCCOPY);
            RestoreDC(dc,saved);
        } else text(dc,art,L"\uE8D6",glyph,accent,DT_CENTER);
        std::wstring title=L"Подключение…",subtitle=L"Ищем плееры Windows";
        if(data) {
            title=linked?(data->title.empty()?t.name:data->title):L"Нет воспроизведения";
            subtitle=linked?(data->artist.empty()?(data->playing?L"Играет":L"Пауза"):data->artist):
                (data->sources.empty()?L"Запустите музыку в приложении":L"Выберите источник вверху");
            if(!data->error.empty()) subtitle=data->error;
        }
        text(dc,{147,65,219,28},title,bold,ink);
        text(dc,{147,94,219,23},subtitle,body,muted);
        if(data && data->duration>0) {
            auto seconds=panels::elapsed(data->position,data->duration,data->playing,data->sampledAt,GetTickCount64());
            int progress=static_cast<int>(219.0*seconds/data->duration);
            fill(dc,{147,133,219,5},button,3);
            if(progress) fill(dc,{147,133,progress,5},accent,3);
            text(dc,{147,143,108,20},timestamp(seconds),timeFont,muted);
            text(dc,{258,143,108,20},timestamp(data->duration),timeFont,muted,DT_RIGHT);
        } else if(linked) {
            text(dc,{147,133,219,26},data->playing?L"Воспроизведение":L"На паузе",body,accent);
        }
        auto label=[&](int i,const wchar_t* caption,HFONT face) {
            text(dc,areas[i],caption,face,!enabled(i)?disabled:i==Play?background:i==CloseApp && hot==i?warning:ink,DT_CENTER);
        };
        label(Back,L"\uE892",glyph);
        label(Play,data && data->playing?L"\uE769":L"\uE768",glyph);
        label(Forward,L"\uE893",glyph);
        fill(dc,{16,255,364,1},rule);
        label(CloseApp,L"Закрыть окна",body);
        label(PinApp,options.pinned?L"Открепить":L"Закрепить",body);
        label(MoreMenu,L"Ещё",body);
    }
    void choose(HWND hwnd) {
        auto& t=options.target;
        std::vector<Source> sources;
        if(data) for(const auto& src:data->sources) {
            if(src.id.empty()) continue;
            auto same=std::find_if(sources.begin(),sources.end(),[&](auto& a){return equalId(a.id,src.id);});
            if(same==sources.end()) sources.push_back(src);
            else same->playing|=src.playing;
        }
        auto anchor=rect(areas[SourceMenu]);
        MapWindowPoints(hwnd,nullptr,reinterpret_cast<POINT*>(&anchor),2);
        menuOpen=true;
        hot=-1;
        size_t first=0;
        for(;;) {
            std::vector<DarkDockMenuEntry> rows{{1,L"Авто для приложения",true,false,t.source.empty()?L"\uE73E":L""}};
            if(first) rows.push_back({2,L"Предыдущая страница",true,false,L"\uE76B"});
            auto end=std::min(first+panels::pageSize,sources.size());
            for(auto i=first;i<end;++i) {
                auto& src=sources[i];
                rows.push_back({static_cast<UINT>(10+i-first),filename(src.id),true,false,
                    equalId(src.id,t.source)?L"\uE73E":src.playing?L"\uE768":L""});
            }
            if(end<sources.size()) rows.push_back({3,L"Следующая страница",true,false,L"\uE76C"});
            if(sources.empty()) rows.push_back({0,L"Нет активных источников",false});
            auto id=TrackDarkDockMenu(hwnd,{anchor,popup::Side::Below},rows,L"Источник музыки");
            if(!IsWindow(hwnd)) {done=true;break;}
            if(id==2 && first) {first-=panels::pageSize;continue;}
            if(id==3 && end<sources.size()) {first=end;continue;}
            if(id==1 || (id>=10 && id-10<end-first)) {
                t.source=id==1?std::wstring{}:sources[first+id-10].id;
                data.reset();
                connect(t);
            }
            break;
        }
        menuOpen=false;
        if(GetForegroundWindow()!=hwnd) done=true;
        else SetFocus(hwnd);
    }
    void invoke(HWND hwnd,int i) {
        if(!enabled(i)) return;
        switch(i) {
        case SourceMenu: choose(hwnd); return;
        case Back: send(Command::Previous); return;
        case Play: send(Command::Toggle); return;
        case Forward: send(Command::Next); return;
        case CloseApp: result=Action::CloseWindows; break;
        case PinApp: result=options.pinned?Action::Unpin:Action::Pin; break;
        case MoreMenu: result=Action::More; break;
        default: break;
        }
        done=true;
    }
};

LRESULT CALLBACK procedure(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    auto* p=reinterpret_cast<Panel*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(msg==WM_NCCREATE) {
        p=static_cast<Panel*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(p));
    }
    if(!p) return DefWindowProcW(hwnd,msg,w,l);
    switch(msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        auto dc=BeginPaint(hwnd,&ps);
        if (dc && p->buffer.ensure(p->px(width),p->px(height))) {
            const auto mem=p->buffer.memoryDc;
            const int state=SaveDC(mem);
            if (state) {
                p->paint(mem);
                RestoreDC(mem,state);
                BitBlt(dc,0,0,p->px(width),p->px(height),mem,0,0,SRCCOPY);
            } else p->paint(dc);
        } else if (dc) p->paint(dc);
        EndPaint(hwnd,&ps);
        return 0;
    }
    case WM_TIMER: {
        auto next=latest();
        const auto second=GetTickCount64()/1000;
        if(next==p->data && (!next || !next->playing || !next->duration || second==p->lastSecond)) return 0;
        p->lastSecond=second;
        p->data=next;
        break;
    }
    case WM_MOUSEMOVE: {
        int i=p->hit(l);
        if(i==p->hot) return 0;
        p->hot=i;
        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};
        TrackMouseEvent(&track);
        break;
    }
    case WM_MOUSELEAVE: p->hot=-1; break;
    case WM_LBUTTONDOWN: p->pressed=p->hit(l); SetCapture(hwnd); break;
    case WM_LBUTTONUP: {
        int i=p->pressed;
        p->pressed=-1;
        ReleaseCapture();
        if(i==p->hit(l)) p->invoke(hwnd,i);
        break;
    }
    case WM_CAPTURECHANGED: p->pressed=-1; break;
    case WM_KEYDOWN:
        if(w==VK_ESCAPE) p->done=true;
        else if(w==VK_TAB || w==VK_LEFT || w==VK_RIGHT) {
            bool reverse=w==VK_LEFT || (w==VK_TAB && GetKeyState(VK_SHIFT)<0);
            if(reverse && p->focus<0) p->focus=0;
            do {p->focus=(p->focus+(reverse?Count-1:1))%Count;} while(!p->enabled(p->focus));
        } else if((w==VK_RETURN || w==VK_SPACE) && !(l&(1LL<<30)))
            p->invoke(hwnd,p->focus<0?Play:p->focus);
        break;
    case WM_ACTIVATE:
        if(LOWORD(w)==WA_INACTIVE && !p->menuOpen) p->done=true;
        return 0;
    case WM_CLOSE: case WM_DESTROY: p->done=true; return 0;
    default: return DefWindowProcW(hwnd,msg,w,l);
    }
    InvalidateRect(hwnd,nullptr,FALSE);
    return 0;
}
}

Action show(HWND owner,Options& options) {
    WNDCLASSW cls{};
    cls.hInstance=GetModuleHandleW(nullptr);
    cls.lpfnWndProc=procedure;
    cls.lpszClassName=L"GraphiteDock.Music";
    cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if(!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return Action::More;
    auto r=options.anchor;
    MONITORINFO mi{sizeof(mi)};
    if(!GetMonitorInfoW(MonitorFromRect(&r,MONITOR_DEFAULTTONEAREST),&mi)) return Action::More;
    auto work=mi.rcWork;
    float scale=std::min({GetDpiForWindow(owner)/96.f,(work.right-work.left-16.f)/width,
                          (work.bottom-work.top-16.f)/height});
    Panel panel(options,scale);
    int w=panel.px(width),h=panel.px(height),gap=panel.px(12);
    auto [x,y]=place({work.left,work.top,work.right,work.bottom},
                     {r.left,r.top,r.right,r.bottom},options.vertical,w,h,gap);
    HWND popup=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW,cls.lpszClassName,L"Музыкальный плеер",
        WS_POPUP,x,y,w,h,owner,nullptr,cls.hInstance,&panel);
    if(!popup) return Action::More;
    const BOOL dark=TRUE;
    DwmSetWindowAttribute(popup,20,&dark,sizeof(dark));
    const auto border=graphite::rule;
    DwmSetWindowAttribute(popup,34,&border,sizeof(border));
    const int round=2;
    DwmSetWindowAttribute(popup,33,&round,sizeof(round));
    connect(options.target);
    SetTimer(popup,1,200,nullptr);
    ShowWindow(popup,SW_SHOWNORMAL);
    SetForegroundWindow(popup);
    SetFocus(popup);
    MSG message{};
    while(!panel.done) {
        auto ok=GetMessageW(&message,nullptr,0,0);
        if(ok<=0) {if(!ok) PostQuitMessage(static_cast<int>(message.wParam));break;}
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    disconnect();
    if(IsWindow(popup)) DestroyWindow(popup);
    return panel.result;
}
}
