#include "ui/TrayPanel.h"
#include "platform/TraySource.h"
#include "platform/TrayRules.h"
#include "ui/ContextMenu.h"
#include "ui/Graphite.h"
#include "graphics/DockBackBuffer.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <cstdint>
#include <cwchar>
#include <utility>
#include "ui/TraySystem.h"
#include "ui/TrayGraphics.h"
#include <map>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace tray {
namespace {
constexpr int none=-1,expand=-2,prev=-4,next=-5;
constexpr UINT_PTR hoverTimer=1,leaveTimer=2,resultTimer=3;
constexpr wchar_t className[]=L"GraphiteDock.TrayPanel";
struct Cell {int key; RECT rect;};
std::shared_ptr<Job> warm;
std::filesystem::path logs;
std::string previous;
void diagnose(const Job& job,bool initial) try {
    if(logs.empty()) return;
    std::ostringstream line;
    line<<"tray phase="<<(initial?"visible":"hidden")<<" hr=0x"<<std::hex<<job.com<<std::dec
        <<" original="<<job.original<<" registry="<<job.registry<<" keys="<<job.keys
        <<" matches="<<job.matches<<" probes="<<job.probes<<" accessible="<<job.accessible
        <<" total="<<job.items.size()<<" success="<<job.success;
    if(previous==line.str()) return;
    std::filesystem::create_directories(logs);
    std::ofstream out(logs/L"runtime-windows.log",std::ios::app);
    if(out && (out<<line.str()<<std::endl)) previous=line.str();
} catch(...) {}
struct Panel {
    HWND window{},dock{};
    RECT avoid{};
    std::vector<Item> items;
    std::vector<Cell> cells;
    std::shared_ptr<Job> scan,action;
    ULONGLONG refreshAt{},deadline{};
    int hot=none,down=none,page{},dpi=96;
    bool open{},tip{},initial{};
    ULONGLONG fade{};
    DockBackBuffer buffer;
    Painter painter;
    Status status;
    std::shared_ptr<DeviceTask> devices;
    ULONGLONG deviceAt{};
    int visible{},pending=none;
    POINT start{};
    bool dragging{};
    int hidden() const {return size()-visible;}
    using Token=unsigned long long;
    std::map<Token,std::pair<int,int>> order;
    static Token token(const Item& item) {
        wchar_t guid[40]{};
        StringFromGUID2(item.guid,guid,40);
        auto key=item.guid!=GUID_NULL?std::wstring(guid):
            item.image.empty()?item.name:item.image+L"#"+std::to_wstring(item.id);
        Token value=14695981039346656037ULL;
        for(auto c:key) value=(value^c)*1099511628211ULL;
        return value;
    }
    void readOrder() {
        order.clear();
        if(logs.empty()) return;
        std::ifstream in(logs.parent_path()/L"tray-order.txt");
        Token id; int pin,rank;
        while(in>>id>>pin>>rank && order.size()<2048)
            if((pin==0 || pin==1) && rank>=0) order[id]={pin,rank};
    }
    void arrange() {
        auto sortKey=[&](const Item& item){
            auto it=order.find(token(item));
            bool show=it==order.end()?item.promoted:it->second.first!=0;
            return std::pair{!show,it==order.end()?INT_MAX:it->second.second};
        };
        std::stable_sort(items.begin(),items.end(),[&](const Item& a,const Item& b){return sortKey(a)<sortKey(b);});
        visible=0;
        int limit=std::max(0,(GetSystemMetrics(SM_CXSCREEN)-px(300))/px(34));
        while(visible<size() && visible<limit && !sortKey(items[visible]).first) ++visible;
    }
    void move(int from,int to,bool pin) {
        auto item=std::move(items[from]);
        items.erase(items.begin()+from);
        if(from<visible) --visible;
        if(to<0) to=pin?visible:size();
        to=std::clamp(to,pin?0:visible,pin?visible:size());
        items.insert(items.begin()+to,std::move(item));
        if(pin) ++visible;
        for(int i=0;i<size();++i) order[token(items[i])]={i<visible,i};
        if(!logs.empty()) {
            std::ofstream out(logs.parent_path()/L"tray-order.txt");
            for(auto& [key,pos]:order) out<<key<<" "<<pos.first<<" "<<pos.second<<"\n";
        }
        resetLayout();
    }
    int px(int value) const {return MulDiv(value,dpi,96);}
    int size() const {return static_cast<int>(items.size());}
    int hit(POINT p) const {
        for(auto& c:cells) if(PtInRect(&c.rect,p)) return c.key;
        return none;
    }
    void clearHover() {
        KillTimer(window,hoverTimer);
        if(tip) HideDockLabel(true);
        tip=false;
        hot=none;
    }
    void layout() {
        MONITORINFO m{sizeof(m)};
        if(!GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&m)) return;
        dpi=static_cast<int>(GetDpiForWindow(window));
        if(!dpi) dpi=96;
        const int unit=px(34),pad=px(5),gap=px(10);

        if(!open) page=0;
        page=std::clamp(page,0,pages(hidden())-1);
        const int extra=open?count(hidden(),page):0;
        const int footer=pages(hidden())>1 && open?unit:0;
        const int more=std::max(1,(extra+columns-1)/columns)*unit+footer;
        const int slots=visible+3+(status.mic?1:0);
        const int width=2*pad+slots*unit+px(126);
        const int height=pad*2+unit+(open?more+4*pad:0);
        const int bottom=height-pad-unit;
        cells.clear();
        auto cell=[&](int key,int x,int y,int span) {
            cells.push_back({key,{x,y,x+span,y+unit}});
        };
        int x=pad;
        cell(expand,x,bottom,unit);x+=unit;
        for(int i=0;i<visible;++i,x+=unit) cell(i,x,bottom,unit);
        if(status.mic){cell(microphone,x,bottom,unit);x+=unit;}
        cell(language,x,bottom,px(40));x+=px(40);
        cell(network,x,bottom,unit);x+=unit;
        cell(sound,x,bottom,unit);x+=unit;
        cell(calendar,x,bottom,width-pad-x);
        const int left=(width-columns*unit)/2;
        for(int i=0;i<extra;++i)
            cell(visible+first(page)+i,left+(i%columns)*unit,pad+i/columns*unit,unit);
        if(footer) {
            cell(prev,left,pad+more-unit,unit);
            cell(next,left+4*unit,pad+more-unit,unit);
        }
        int right=m.rcMonitor.right-gap,low=m.rcMonitor.bottom-gap;
        RECT rect{right-width,low-height,right,low},overlap{};
        if(IntersectRect(&overlap,&rect,&avoid)) {
            if(avoid.bottom-avoid.top>avoid.right-avoid.left)
                OffsetRect(&rect,avoid.left-gap-right,0);
            else OffsetRect(&rect,0,avoid.top-gap-low);
        }
        RECT old{};
        GetWindowRect(window,&old);
        if(!EqualRect(&rect,&old) || !IsWindowVisible(window)) {
            if(open) {
                const int radius=px(24);
                const int gridWidth=columns*unit+2*pad;
                const int gridLeft=(width-gridWidth)/2;
                HRGN region=CreateRoundRectRgn(0,bottom-pad,width+1,height+1,radius,radius);
                HRGN grid=CreateRoundRectRgn(gridLeft,0,gridLeft+gridWidth+1,more+2*pad+1,radius,radius);
                if(region && grid) {
                    CombineRgn(region,region,grid,RGN_OR);
                    if(!SetWindowRgn(window,region,FALSE)) DeleteObject(region);
                } else if(region) DeleteObject(region);
                if(grid) DeleteObject(grid);
            } else SetWindowRgn(window,nullptr,FALSE);
            UINT flags=SWP_NOACTIVATE|SWP_NOOWNERZORDER;
#ifndef GRAPHITE_TRAY_TEST
            flags|=SWP_SHOWWINDOW;
#endif
            SetWindowPos(window,HWND_TOPMOST,rect.left,rect.top,width,height,flags);
        }
    }
    void resetLayout() {
        clearHover();
        down=none;
        layout();
        InvalidateRect(window,nullptr,FALSE);
    }
    void paint(HDC target) {
        RECT area{};
        GetClientRect(window,&area);
        if(!buffer.ensure(area.right,area.bottom)) return;
        auto dc=buffer.memoryDc;
        SetBkMode(dc,TRANSPARENT);
        SetDCBrushColor(dc,graphite::sidebar);
        FillRect(dc,&area,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        auto font=[&](int height,const wchar_t* face) {
            return CreateFontW(-px(height),0,0,0,FW_MEDIUM,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,face);
        };
        auto symbols=font(16,graphite::symbols),label=font(12,graphite::face);
        auto oldFont=SelectObject(dc,label);
        auto brush=SelectObject(dc,GetStockObject(DC_BRUSH));
        auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
        auto text=[&](RECT r,const std::wstring& s,HFONT f,COLORREF color){
            SelectObject(dc,f);
            SetTextColor(dc,color);
            DrawTextW(dc,s.c_str(),-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS);
        };
        for(auto& c:cells) {
            auto r=c.rect;
            painter.background=graphite::sidebar;
            if(c.key==hot || (c.key==expand && open)) {
                painter.background=c.key==down?graphite::rule:graphite::field;
                SetDCBrushColor(dc,painter.background);
                RoundRect(dc,r.left,r.top,r.right,r.bottom,px(14),px(14));
            }
            if(c.key>=0) {
                auto& item=items[c.key];
                int s=px(16);
                if(!item.icon || (!painter.icon(dc,r,item.icon.get(),s) && !DrawIconEx(dc,(r.left+r.right-s)/2,(r.top+r.bottom-s)/2,
                       item.icon.get(),s,s,0,nullptr,DI_NORMAL)))
                    text(r,item.name.substr(0,1),label,graphite::ink);

            } else {
                if(c.key==expand && painter.arrow(dc,r,open)) continue;
                if(c.key==calendar) {
                    int mid=(r.bottom+r.top)/2;
                    text({r.left,r.top,r.right,mid},status.time,label,graphite::ink);
                    text({r.left,mid,r.right,r.bottom},status.date,label,graphite::muted);
                    continue;
                }
                if(c.key==language){text(r,status.lang,label,graphite::ink);continue;}
                auto glyph=c.key==network?(status.online?L"\uE839":L"\uF384"):
                    c.key==sound?(status.mute || !status.volume?L"\uE74F":L"\uE767"):
                    c.key==microphone?L"\uE720":c.key==prev?L"\uE76B":c.key==next?L"\uE76C":
                           open?L"\uE70D":L"\uE70E";
                text(r,glyph,symbols,graphite::ink);
                if(c.key==prev) {
                    r.left=r.right;r.right=r.left+3*px(34);
                    text(r,std::to_wstring(page+1)+L" / "+std::to_wstring(pages(hidden())),label,graphite::muted);
                }
            }
        }
        if(open) {
            if(hidden()==0) {
                RECT empty{px(4),px(5),area.right-px(4),px(39)};
                text(empty,size()?L"Других значков нет":L"Значки не найдены",label,graphite::muted);
            }
        }
        SelectObject(dc,oldFont);
        SelectObject(dc,pen);
        SelectObject(dc,brush);
        DeleteObject(label);
        DeleteObject(symbols);
        BitBlt(target,0,0,area.right,area.bottom,dc,0,0,SRCCOPY);
    }
    void tooltip() {
        for(auto& c:cells) if(c.key==hot) {
            RECT r=c.rect;
            MapWindowPoints(window,nullptr,reinterpret_cast<POINT*>(&r),2);
            std::wstring name=hot>=0?items[hot].name:hot==sound?(status.mute?std::wstring(L"Звук выключен"):status.volume<0?std::wstring(L"Звук"):L"Громкость "+std::to_wstring(status.volume)+L"%"):
                hot==network?(status.online?L"Сеть подключена":L"Нет подключения"):
                hot==calendar?L"Календарь и уведомления":hot==language?L"Переключить раскладку":
                hot==microphone?L"Микрофон используется":
                hot==prev?L"Предыдущая страница":hot==next?L"Следующая страница":
                open?L"Свернуть":L"Остальные значки";
            ShowDockLabel(window,{r,popup::Side::Above},0x31000000ULL+static_cast<unsigned>(hot+5),name.substr(0,120));
            tip=true;
            break;
        }
    }
    void fallback() {PostMessageW(dock,requestNative,0,0);}
    void unavailable() {
#ifndef GRAPHITE_TRAY_TEST
        RECT rect{};GetWindowRect(window,&rect);
        ShowDockLabel(window,{rect,popup::Side::Above},0x3111,L"Действие недоступно · Ctrl+Alt+T для трея Windows");
        tip=true;
        SetTimer(window,5,2800,nullptr);
#endif
    }
    void cancelClick() {
        KillTimer(window,6);
        pending=none;
    }
    void click(int key,bool right,bool twice=false) {
        cancelClick();
        if(key==none) return;
        if(key==expand && right) {
            clearHover();
            RECT r{};GetWindowRect(window,&r);
            if(TrackDarkDockMenu(dock,{r,popup::Side::Above},{{1,L"Показать трей Windows"}},L"Graphite Dock")==1)
                fallback();
            return;
        }
        if(key<=sound) {systemClick(key,right);return;}
        if(key==expand) {
            open=!open;
            if(open) {
                SetTimer(window,leaveTimer,50,nullptr);
#ifndef GRAPHITE_TRAY_TEST
                if(graphite::animations()) {
                    fade=GetTickCount64();
                    SetLayeredWindowAttributes(window,0,125,LWA_ALPHA);
                    SetTimer(window,4,16,nullptr);
                }
#endif
            }
        }
        else if(key==prev || key==next) page=(page+pages(hidden())+(key==prev?-1:1))%pages(hidden());
        else if(key>=0 && !action) {
            if(uniqueIndex(items,items[key].name)!=key) {unavailable();return;}
            action=std::make_shared<Job>();
            action->action=true;
            action->context=right;action->twice=twice;
            action->target=items[key];
            deadline=GetTickCount64()+2200;
            submit(action);
            SetTimer(window,resultTimer,50,nullptr);
            clearHover();return;
        }
        resetLayout();
    }
    void pollAction() {
        if(!action) return;
        if(!action->ready && GetTickCount64()<deadline) return;
        KillTimer(window,resultTimer);
        action->cancelled=true;
        auto completed=std::move(action);
        if(completed->ready && completed->success) return;
#ifndef GRAPHITE_TRAY_TEST
        RECT rect{};
        POINT pos{};
        GetWindowRect(window,&rect);
        GetCursorPos(&pos);
        if(completed->context && PtInRect(&rect,pos)) {
            auto id=token(completed->target);
            auto choice=TrackDarkDockMenu(dock,{rect,popup::Side::Above},
                {{1,L"Открыть окно"},{2,L"Переместить значок"},{3,L"Показать трей Windows"}},
                completed->target.name,completed->target.icon.get());
            if(!window) return;
            if(choice==3) {fallback();return;}
            int i=uniqueIndex(items,completed->target.name);
            if(i>=0 && token(items[i])==id) {
                if(choice==1) click(i,false);
                if(choice==2) move(i,-1,i>=visible);
            }
            return;
        }
#endif
        unavailable();
    }
    void update() {
        pollAction();
        auto now=GetTickCount64();
        auto old=status;
        status.read();
#ifndef GRAPHITE_TRAY_TEST
        if(devices && devices->ready && down==none && hot==none) {
            status.mic=devices->data.mic;
            status.online=devices->data.online;
            status.volume=devices->data.volume;
            status.mute=devices->data.mute;
            devices.reset();
        }
        if(!devices && now>=deviceAt) {devices=DeviceTask::begin();deviceAt=now+3000;}
#endif
        if(status!=old) InvalidateRect(window,nullptr,FALSE);
        // Keep the target under the pointer stable until the gesture ends.
        if(scan && scan->ready && pending==none && down==none && hot<0) {
            diagnose(*scan,initial);
            initial=false;
            if(scan->success && (!scan->items.empty() || items.empty() || items.front().pid)) {
                items=std::move(scan->items);arrange();
                resetLayout();
            }
            scan.reset();
        }
        if(!scan && now>=refreshAt) {
            scan=std::make_shared<Job>();
            submit(scan);
            refreshAt=now+6000;
        }
        layout();
    }
    void release() {
        clearHover();
        if(scan) scan->cancelled=true;
        if(action) action->cancelled=true;
        action.reset();scan.reset();
        items.clear();cells.clear();
        devices.reset();pending=none;painter={};buffer.reset();deviceAt=0;visible=0;dragging=false;
        open=false;page=0;refreshAt=0;down=none;
        window=dock=nullptr;
    }
};
Panel panel;
bool fullscreen() {
    HWND fg=GetForegroundWindow();
    if(!fg || fg==GetShellWindow() || fg==GetDesktopWindow() || IsIconic(fg)) return false;
    wchar_t kind[64]{};
    GetClassNameW(fg,kind,64);
    if(!wcscmp(kind,L"WorkerW") || !wcscmp(kind,L"Progman")) return false;
    RECT bounds{};
    MONITORINFO m{sizeof(m)};
    return GetWindowRect(fg,&bounds) &&
           GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&m) &&
           EqualRect(&bounds,&m.rcMonitor) && !(GetWindowLongPtrW(fg,GWL_STYLE)&WS_CAPTION);
}
LRESULT CALLBACK procedure(HWND hwnd,UINT msg,WPARAM w,LPARAM l) {
    auto& p=panel;
    POINT point{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
    switch(msg) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND:return 1;
    case WM_PRINTCLIENT:
        if(w) p.paint(reinterpret_cast<HDC>(w));
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        auto dc=BeginPaint(hwnd,&ps);
        p.paint(dc);
        EndPaint(hwnd,&ps);
        return 0;
    }
    case WM_MOUSEMOVE: {

        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};
        TrackMouseEvent(&track);
        if(p.down>=0 && (w&MK_LBUTTON) && (abs(point.x-p.start.x)>p.px(5) || abs(point.y-p.start.y)>p.px(5))) {
            p.dragging=true;
            SetCursor(LoadCursorW(nullptr,IDC_SIZEALL));
        }
        int hit=p.hit(point);
        if(hit!=p.hot) {
            p.clearHover();
            p.hot=hit;
            if(hit!=none) SetTimer(hwnd,hoverTimer,380,nullptr);
            InvalidateRect(hwnd,nullptr,FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        p.clearHover();

        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_TIMER:
        if(w==6) {
            if(p.pending>=0) p.click(p.pending,false);
            return 0;
        }
        if(w==5){KillTimer(hwnd,5);p.clearHover();return 0;}
        if(w==resultTimer) {p.pollAction();return 0;}
        if(w==4) {
            auto elapsed=GetTickCount64()-p.fade;
            if(elapsed>=150) KillTimer(hwnd,4);
            SetLayeredWindowAttributes(hwnd,0,static_cast<BYTE>(elapsed>=150?255:125+130*elapsed/150),LWA_ALPHA);
            return 0;
        }
        if(w==leaveTimer && p.open) {
            POINT pos{}; RECT rect{};
            GetCursorPos(&pos); GetWindowRect(hwnd,&rect);
            if(PtInRect(&rect,pos) || !((GetAsyncKeyState(VK_LBUTTON)|GetAsyncKeyState(VK_RBUTTON))&0x8000))
                return 0;
        }
        KillTimer(hwnd,w);
        if(w==hoverTimer) p.tooltip();
        if(w==leaveTimer && p.open && p.down==none) {p.open=false;p.resetLayout();}
        return 0;
    case WM_LBUTTONDBLCLK:
        if(p.hit(point)>=0) {
            if(p.action && p.action->ready) p.pollAction();
            p.click(p.hit(point),false,true);
            return 0;
        }
        [[fallthrough]];
    case WM_LBUTTONDOWN:case WM_RBUTTONDOWN:
        p.cancelClick();p.start=point;p.dragging=false;
        p.down=p.hit(point);
        SetCapture(hwnd);
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_CAPTURECHANGED:
        p.down=none;
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_LBUTTONUP:case WM_RBUTTONUP: {
        auto key=p.down;
        bool drag=p.dragging;
        p.dragging=false;
        if(GetCapture()==hwnd) ReleaseCapture();
        if(drag && key>=0) {
            int target=p.hit(point);
            if(target>=0 || target==expand || (target==none && p.open))
                p.move(key,target,target>=0?target<p.visible:target==expand?key>=p.visible:false);
            return 0;
        }
        if(p.hit(point)==key) {
            if(key>=0 && msg==WM_LBUTTONUP) {
                p.pending=key;
                if(!SetTimer(hwnd,6,GetDoubleClickTime(),nullptr)) p.click(key,false);
            } else p.click(key,msg==WM_RBUTTONUP);
        }
        return 0;
    }
    case WM_MOUSEWHEEL:
        ScreenToClient(hwnd,&point);
        if(p.hit(point)==sound) shortcut(GET_WHEEL_DELTA_WPARAM(w)>0?VK_VOLUME_UP:VK_VOLUME_DOWN,false);
        else if(p.open && pages(p.hidden())>1) p.click(GET_WHEEL_DELTA_WPARAM(w)>0?prev:next,false);
        return 0;
    case WM_DPICHANGED: p.resetLayout();return 0;
    case WM_DESTROY: p.release();return 0;
    }
    return DefWindowProcW(hwnd,msg,w,l);
}
} // namespace
void prepare(const wchar_t* directory) {
    cancelPreparation();
    logs=std::filesystem::path(directory)/L"diagnostics";
    previous.clear();
    warm=std::make_shared<Job>();
    submit(warm);
}
bool prepared() {return warm && warm->ready;}
void cancelPreparation() {
    if(warm) warm->cancelled=true;
    warm.reset();
}
void close() {
    if(panel.window) DestroyWindow(panel.window);
}
void sync(HWND dock,bool visible,const RECT& dockRect) {
    if(!visible) {close();return;}
#ifndef GRAPHITE_TRAY_TEST
    if(fullscreen()) {
        if(panel.window && IsWindowVisible(panel.window)) {
            panel.clearHover();
            panel.open=false;
            ShowWindow(panel.window,SW_HIDE);
        }
        return;
    }
#endif
    if(!panel.window) {
        WNDCLASSW cls{};
        cls.style=CS_DBLCLKS;cls.lpfnWndProc=procedure;
        cls.lpszClassName=className;
        cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        cls.hInstance=GetModuleHandleW(nullptr);
        if(!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
        panel.dock=dock;
        panel.window=CreateWindowExW(WS_EX_LAYERED|WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE,
            className,L"Graphite Dock · Трей",WS_POPUP,0,0,0,0,nullptr,nullptr,cls.hInstance,nullptr);
        if(!panel.window) return;
        SetLayeredWindowAttributes(panel.window,0,255,LWA_ALPHA);
        panel.readOrder();panel.initial=bool(warm);
        if(warm) {
            panel.scan=std::move(warm);
            panel.refreshAt=GetTickCount64()+6000;
        }
        DWORD corners=2;
        COLORREF stroke=graphite::rule;
        DwmSetWindowAttribute(panel.window,33,&corners,sizeof(corners));
        DwmSetWindowAttribute(panel.window,34,&stroke,sizeof(stroke));
    }
    panel.avoid=dockRect;
    panel.update();
}
}
