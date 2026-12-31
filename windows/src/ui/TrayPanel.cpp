#include "ui/TrayPanel.h"
#include "ui/TrayClock.h"
#include "platform/TraySource.h"
#include "platform/TrayCleanup.h"
#include "platform/TrayRules.h"
#include "platform/TrayEvents.h"
#include "platform/DeviceMenu.h"
#include "ui/ContextMenu.h"
#include "ui/Graphite.h"
#include "graphics/DockBackBuffer.h"
#include "graphics/GlassPanel.h"
#include <windowsx.h>
#include <fstream>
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
std::shared_ptr<HICON__> dockIcon;
constexpr UINT_PTR clickTimer=6;
bool menuActive{};
struct MenuScope {
    MenuScope(){menuActive=true;}
    ~MenuScope(){menuActive=false;}
};
std::map<DWORD,HWND> frames;
std::filesystem::path logs;
std::string previous;
void diagnose(const Job& job,bool initial) try {
    if(logs.empty()) return;
    std::ostringstream line;
    line<<"tray phase="<<(initial?"visible":"hidden")<<" hr=0x"<<std::hex<<job.com<<std::dec
        <<" original="<<job.original<<" registry="<<job.registry<<" keys="<<job.keys
        <<" matches="<<job.matches<<" probes="<<job.probes<<" accessible="<<job.accessible
        <<" filtered="<<job.filtered<<" merged="<<job.merged<<" total="<<job.items.size()<<" success="<<job.success;
    if(job.preparing) line<<" chevron="<<bool(job.chevron)<<" bootstrap="<<job.expansion
        <<" expanded_buttons="<<job.expandedButtons<<" chevron_hr=0x"<<std::hex<<static_cast<unsigned long>(job.chevronResult);
    if(previous==line.str()) return;
    std::filesystem::create_directories(logs);
    std::ofstream out(logs/L"runtime-windows.log",std::ios::app);
    if(out && (out<<line.str()<<std::endl)) previous=line.str();
} catch(...) {}
bool expired(const Item& i) {
    if(i.self || !i.pid) return false;
    if(i.owner) return !liveOwner(i.owner,i.pid);
#ifdef GRAPHITE_TRAY_TEST
    return false; // The shell fixture uses synthetic process IDs.
#else
    HANDLE h=OpenProcess(SYNCHRONIZE,FALSE,i.pid);
    if(!h) return GetLastError()==ERROR_INVALID_PARAMETER;
    const bool ended=WaitForSingleObject(h,0)==WAIT_OBJECT_0;
    CloseHandle(h);
    return ended;
#endif
}
struct Panel {
    HWND window{},dock{};
    RECT avoid{};
    std::vector<Item> items;
    std::vector<Cell> cells;
    std::shared_ptr<Job> scan,action;
    // A name alone is not proof of a restart. Ignore short-lived UIA echoes
    // of an exited owner, but accept a live registration immediately.
    std::map<std::wstring,ULONGLONG> exited;
    bool stale(const Item& item,ULONGLONG now) {
        if(expired(item)) {
            if(!item.name.empty() && item.pid!=explorerPid()) exited[item.name]=now+5000;
            return true;
        }
        if(item.pid) exited.erase(item.name);
        return !item.pid && item.supplemental && exited.contains(item.name);
    }
    std::shared_ptr<Endpoint> chevron;
    ULONGLONG refreshAt{},deadline{};
    int hot=none,down=none,page{},dpi=96;
    bool open{},tip{},initial{};
    DWORD contextPid{};
    HWND contextWindow{};
    bool followingMenu() const {
        return contextPid && (transientMenu(contextWindow,contextPid) || modalOwner(contextPid));
    }
    void endMenu(bool cancel=false) {
        if(!contextPid) return;
        // A no-activate tray click does not always deactivate a native menu.
        // Cancel only its verified menu loop, never close an application frame.
        if(cancel) {
            if(auto owner=modalOwner(contextPid)) PostMessageW(owner,WM_CANCELMODE,0,0);
            else if(transientMenu(contextWindow,contextPid))
                PostMessageW(contextWindow,WM_CANCELMODE,0,0);
        }
        contextPid=0;contextWindow=nullptr;
        if(scan) scan->cancelled=true;
        scan.reset();refreshAt=0;
        keepUntil=GetTickCount64()+350;
    }
    HANDLE frameTimer{}; // UI loop owns the handle for the entire session
    double period=frameInterval(60),due{},fade{},hoverStart{},transition{};
    bool armed{},fallbackTimer{};
    bool moving() const {return fade || hoverStart || transition;}
    void stopFrames() {
        if(fallbackTimer) KillTimer(window,4);
        if(armed && frameTimer) CancelWaitableTimer(frameTimer);
        armed=fallbackTimer=false;due=0;
    }
    bool schedule() {
        if(armed) return true;
        if(frameTimer) {
            double now=frameTime();
            due=nextFrame(due,now,period);
            LARGE_INTEGER delay{};
            delay.QuadPart=-std::max<LONGLONG>(1,static_cast<LONGLONG>((due-now)*10000));
            if(SetWaitableTimer(frameTimer,&delay,0,nullptr,nullptr,FALSE)) {
                armed=true;return true;
            }
        }
        fallbackTimer=SetTimer(window,4,static_cast<UINT>(std::round(period)),nullptr)!=0;
        armed=fallbackTimer;
        return armed;
    }
    bool canAnimate() {
#ifdef GRAPHITE_TRAY_TEST
        return options.duration && frameTimer && schedule();
#else
        return options.duration && graphite::animations() && schedule();
#endif
    }
    void advance() {
        if(!window || !armed) return;
        if(fallbackTimer) KillTimer(window,4);
        armed=fallbackTimer=false;
        const double now=frameTime();
        if(transition) {
            float t=elapsedFraction(now,transition,options.duration);
            visibility=fadeFrom+((concealed?0.f:1.f)-fadeFrom)*(t*(2-t));
            if(t>=1) {transition=0;if(concealed) ShowWindow(window,SW_HIDE);}
        }
        if(fade) {
            float t=elapsedFraction(now,fade,options.duration);
            progress=startProgress+((open?1.f:0.f)-startProgress)*(1-(1-t)*(1-t)*(1-t));
            if(t>=1) {
                fade=0;
                if(closing) {closing=false;layout();} else backdrop();
            }
        }
        if(hoverStart) {
            highlight=elapsedFraction(now,hoverStart,100);
            if(highlight>=1) hoverStart=0;
        }
        if(IsWindowVisible(window) && paint()) ValidateRect(window,nullptr);
        if(!moving()) {due=0;return;}
        if(!schedule()) {
            fade=transition=hoverStart=due=0;
            progress=open?1.f:0.f;highlight=1;visibility=concealed?0.f:1.f;
            closing=false;
            if(concealed) ShowWindow(window,SW_HIDE);
            else {layout();InvalidateRect(window,nullptr,FALSE);}
        }
    }
    int previousHot=none;
    float progress{},startProgress{},highlight=1;
    bool closing{},concealed{};
    ULONGLONG keepUntil{};
    float visibility=1,fadeFrom=1;
    GlassPanel blurBar,blurGrid;
    int pending=none;
    ULONGLONG lastClick{};
    unsigned long long lastKey{};
    bool retryDouble{},lastSucceeded{};
    void cancelClick() {
        if(pending>=0) KillTimer(window,clickTimer);
        pending=none;
    }
    void backdrop() {
#ifndef GRAPHITE_TRAY_TEST
        const bool active=options.blur && options.transparency<100 && !concealed && IsWindowVisible(window);
        RECT a=bar,b=grid;
        MapWindowPoints(window,nullptr,reinterpret_cast<POINT*>(&a),2);
        MapWindowPoints(window,nullptr,reinterpret_cast<POINT*>(&b),2);
        const int cut=px(2);
        InflateRect(&a,-cut,-cut);
        InflateRect(&b,-cut,-cut);
        const int radius=px(std::max(0,options.radius-2));
        blurBar.sync(window,a,active,radius);
        blurGrid.sync(window,b,active && open && !fade,radius);
#endif
    }
    void conceal(bool hide,bool immediate=false) {
        if(concealed==hide && !immediate) return;
        concealed=hide;
        if(hide) {endMenu(true);clearHover();open=closing=false;progress=0;fade=0;}
        fadeFrom=visibility;
        if(hide) {cancelClick();blurBar.hide();blurGrid.hide();}
        transition=frameTime();
        if(immediate || !canAnimate()) {
            transition=0;visibility=hide?0.f:1.f;
        }
        if(!hide) {
            layout();ShowWindow(window,SW_SHOWNOACTIVATE);
            if(!options.topmost) SetWindowPos(window,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
            backdrop();
        }
        if(!transition && hide) ShowWindow(window,SW_HIDE);
        else InvalidateRect(window,nullptr,FALSE);
    }
    RECT bar{},grid{};
#ifdef GRAPHITE_TRAY_TEST
    int testDpi{};
#endif
    void animate(bool show) {
        open=show;
        closing=false;
        fade=0;
        if(canAnimate()) {
            startProgress=progress;
            fade=frameTime();
            closing=!show;
            return;
        }
        progress=show?1.f:0.f;
    }
    void hover(int key) {
        previousHot=hot;
        clearHover();
        hot=key;
        highlight=1;
        if(canAnimate()) {
            hoverStart=frameTime();
            highlight=0;
        }
        InvalidateRect(window,nullptr,FALSE);
    }
    DockBackBuffer buffer;
    Painter painter;
    Status status;
    std::shared_ptr<DeviceTask> devices;
    ULONGLONG deviceAt{};
    int visible{};
    POINT start{};
    bool dragging{};
    int hidden() const {return size()-visible;}
    using Token=unsigned long long;
    std::map<Token,std::pair<int,int>> order;
    static Token token(const Item& item) {
        if(item.self) return 0x4752415048495445ULL;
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
    void injectSelf() {
        std::erase_if(items,[](const Item& i){
            return i.self || i.pid==GetCurrentProcessId() ||
                   (!i.pid && !_wcsicmp(i.name.c_str(),L"Graphite Dock"));
        });
        if(!dockIcon) return;
        Item own{};
        own.name=L"Graphite Dock";own.icon=dockIcon;own.self=true;own.promoted=true;
        own.pid=GetCurrentProcessId();
        items.insert(items.begin(),std::move(own));
    }
    int stride() const {return px(options.icon+options.spacing);}
    int gridStep() const {return std::max(px(40),stride());}
    void arrange() {
        auto sortKey=[&](const Item& item){
            auto it=order.find(token(item));
            bool show=it==order.end()?item.promoted:it->second.first!=0;
            return std::pair{!show,it==order.end()?INT_MAX:it->second.second};
        };
        std::stable_sort(items.begin(),items.end(),[&](const Item& a,const Item& b){return sortKey(a)<sortKey(b);});
        visible=0;
        int limit=std::max(0,(GetSystemMetrics(SM_CXSCREEN)-px(170)-4*px(36))/std::max(1,stride()));
        while(visible<size() && visible<limit && !sortKey(items[visible]).first) ++visible;
    }
    void move(int from,int to,bool pin) {
        cancelClick();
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
    bool contains(POINT p) const {
        return PtInRect(&bar,p) || (open && PtInRect(&grid,p));
    }
    int hit(POINT p) const {
        if(closing && p.y<bar.top) return none;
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
#ifdef GRAPHITE_TRAY_TEST
        if(testDpi) dpi=testDpi;
#endif
        const int unit=px(36),step=gridStep(),pad=px(6),gap=px(3),margin=px(9);
        const int buttonHeight=px(options.height)-2*pad;
        bool expanded=open || closing;
        if(!expanded) page=0;
        page=std::clamp(page,0,pages(hidden())-1);
        const int extra=expanded?count(hidden(),page):0;
        const int footer=pages(hidden())>1 && expanded?step:0;
        const int more=std::max(1,(extra+columns-1)/columns)*step+footer;
        const int slots=3+(status.mic?1:0);
        const int barWidth=2*(margin+pad)+slots*unit+visible*stride()+px(130);
        const int width=expanded?std::max(barWidth,columns*step+px(40)):barWidth;
        const int height=2*(margin+pad)+buttonHeight+(expanded?more+px(32):0);
        const int bottom=height-margin-pad-buttonHeight;
        const int left=(width-columns*step)/2;
        bar={margin+width-barWidth,bottom-pad,width-margin,height-margin};
        grid={left-px(10),margin,width-left+px(10),margin+more+px(20)};
        cells.clear();
        auto cell=[&](int key,int x,int y,int span,int h) {
            cells.push_back({key,{x,y,x+span,y+h}});
        };
        int x=bar.left+pad;
        auto button=[&](int key,int span){cell(key,x,bottom,span,buttonHeight);x+=span;};
        button(expand,unit);
        for(int i=0;i<visible;++i) button(i,stride());
        if(status.mic) button(microphone,unit);
        button(language,px(42));
        button(network,unit);
        button(sound,unit);
        button(calendar,width-margin-pad-x);
        int top=margin+px(10);
        for(int i=0;i<extra;++i)
            cell(visible+first(page)+i,left+(i%columns)*step,top+i/columns*step,step,step);
        if(footer) {
            cell(prev,left,top+more-step,step,step);
            cell(next,left+4*step,top+more-step,step,step);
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
        const bool isTopmost=(GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_TOPMOST)!=0;
        if(!EqualRect(&rect,&old) || isTopmost!=options.topmost || (!concealed && !IsWindowVisible(window))) {
            UINT flags=SWP_NOACTIVATE|SWP_NOOWNERZORDER;
#ifndef GRAPHITE_TRAY_TEST
            if(!concealed) flags|=SWP_SHOWWINDOW;
#endif
            SetWindowPos(window,options.topmost?HWND_TOPMOST:HWND_NOTOPMOST,rect.left,rect.top,width,height,flags);
#ifndef GRAPHITE_TRAY_TEST
            // A new layered window needs its first alpha surface before it is visible.
            if(paint()) ValidateRect(window,nullptr);
#endif
        }
        backdrop();
    }
    void resetLayout() {
        clearHover();
        down=none;
        layout();
        InvalidateRect(window,nullptr,FALSE);
    }
    bool paint(HDC copy=nullptr) {
        RECT area{};
        GetClientRect(window,&area);
        if(!buffer.ensure(area.right,area.bottom) || !painter.begin(buffer.memoryDc,area,dpi)) return false;
        auto& g=painter;
        const float tint=1.f-options.transparency*.01f;
        g.opacity=tint;
        if(tint>0) g.surface(bar,static_cast<float>(options.radius));
        // Preserve the hit surface when the user asks for an invisible background.
        g.opacity=1;
        if(!tint) g.target->FillRectangle(g.box(bar),g.color(0,.004f));
        for(int layer=0;layer<=1;++layer) {
            if(layer) {
                if(!open && !closing) break;
                g.opacity=progress;
                g.target->SetTransform(D2D1::Matrix3x2F::Translation(0,(1-progress)*px(9)));
                g.opacity=progress*tint;
                if(tint>0) g.surface(grid,static_cast<float>(options.radius));
                g.opacity=progress;
                if(!tint) g.target->FillRectangle(g.box(grid),g.color(0,.004f));
                if(hidden()==0) g.text(grid,size()?L"Других значков нет":L"Значки не найдены",13,false,0xd1d1d8);
            }
            for(const auto& c:cells) {
                auto r=c.rect;
                if((r.top<bar.top)!=bool(layer)) continue;
                float alpha=c.key==hot?highlight:c.key==previousHot?1-highlight:0;
                if(c.key==expand) alpha=std::max(alpha,progress*.75f);
                if(alpha>0) g.highlight(r,alpha,c.key==down);
                if(c.key>=0) {
                    const auto& item=items[c.key];
                    if(dragging && c.key==down) g.opacity*=.38f;
                    if(!g.icon(r,item.icon.get(),px(options.icon))) g.fallbackIcon(r,px(options.icon),artwork(item.name));
                    g.opacity=layer?progress:1.f;
                } else if(c.key==calendar) {
                    int mid=(r.top+r.bottom)/2;
                    g.text({r.left,r.top,r.right,mid},status.time,14,true);
                    g.text({r.left,mid,r.right,r.bottom},status.date,12,false,0xcccdd5);
                    float x=r.left+px(2)+.5f;
                    g.target->DrawLine({x,float(r.top+px(7))},{x,float(r.bottom-px(7))},g.color(0xffffff,.15f),g.scale);
                } else if(c.key==language) g.text(r,status.lang,13,true);
                else {
                    g.symbol(r,c.key,status,c.key==prev?-1.5708f:c.key==next?1.5708f:progress*3.141593f);
                    if(c.key==prev) {
                        r.left=r.right;r.right+=3*gridStep();
                        g.text(r,std::to_wstring(page+1)+L" / "+std::to_wstring(pages(hidden())),12,false,0xcccdd5);
                    }
                }
            }
        }
        if(dragging && down>=0 && down<size()) {
            g.target->SetTransform(D2D1::Matrix3x2F::Identity());
            g.opacity=.95f;
            POINT cursor{};GetCursorPos(&cursor);ScreenToClient(window,&cursor);
            int half=px((options.icon+8)/2);
            RECT ghost{cursor.x-half,cursor.y-half,cursor.x+half,cursor.y+half};
            g.surface(ghost,8);
            if(!g.icon(ghost,items[down].icon.get(),px(options.icon)))
                g.fallbackIcon(ghost,px(options.icon),artwork(items[down].name));
        }
        if(!g.finish()) return false;
        if(copy) return BitBlt(copy,0,0,area.right,area.bottom,buffer.memoryDc,0,0,SRCCOPY)!=FALSE;
        POINT zero{};
        SIZE sizePx{area.right,area.bottom};
        BLENDFUNCTION blend{AC_SRC_OVER,0,static_cast<BYTE>(visibility*255),AC_SRC_ALPHA};
        return UpdateLayeredWindow(window,buffer.screenDc,nullptr,&sizePx,buffer.memoryDc,&zero,0,&blend,ULW_ALPHA)!=FALSE;
    }
    void tooltip() {
        if(action || menuActive || followingMenu()) return;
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
    void click(int key,bool right,bool twice=false) {
        if(key==none) return;
        if(key==expand && right) {
            clearHover();
            RECT r{};GetWindowRect(window,&r);
            MenuScope scope;
            if(TrackDarkDockMenu(dock,{r,popup::Side::Above},{{1,L"Показать трей Windows"}},L"Graphite Dock")==1)
                fallback();
            return;
        }
        if(key<=sound) {
            clearHover();
            if(!right && (key==calendar || key==sound || key==network))
                PostMessageW(dock,requestFlyout,0,0);
            systemClick(key,right);
            return;
        }
        if(key==expand) {
            animate(!open);
            if(open) {refreshAt=0;SetTimer(window,leaveTimer,50,nullptr);}
        }
        else if(key==prev || key==next) page=(page+pages(hidden())+(key==prev?-1:1))%pages(hidden());
        else if(key>=0 && key<size() && items[key].self) {
            clearHover();keepUntil=GetTickCount64()+900;
            if(open) {animate(false);resetLayout();}
            PostMessageW(dock,right?requestMenu:requestSettings,0,0);
            return;
        }
        else if(key>=0 && key<size()) {
            // A left-click worker may still be waiting for Steam to surface.
            // A new context click owns its own request and timeout.
            if(right && action && !action->context) {
                action->cancelled=true;action.reset();
                KillTimer(window,resultTimer);
                retryDouble=false;
            }
            if(action) return;
            const bool ambiguous=uniqueIndex(items,items[key].name)!=key;
            action=std::make_shared<Job>();
            action->action=true;
            action->context=right;action->twice=twice;
            action->target=items[key];
            action->chevron=chevron;
            action->menuGap=px(8);
            if(right) for(const auto& cell:cells) if(cell.key==key) {
                action->cell=cell.rect;
                action->cell.top=cell.rect.top<bar.top?grid.top:bar.top;
                MapWindowPoints(window,nullptr,reinterpret_cast<POINT*>(&action->cell),2);
                break;
            }
            if(artwork(items[key].name)==Artwork::Eject) {
                for(const auto& cell:cells) if(cell.key==key) {
                    auto& target=action->device;
                    target.anchor=cell.rect;
                    // Align horizontally with the icon and vertically with
                    // the grid so the menu does not cover neighbouring icons.
                    target.anchor.top=cell.rect.top<bar.top?grid.top:bar.top;
                    MapWindowPoints(window,nullptr,reinterpret_cast<POINT*>(&target.anchor),2);
                    if(auto shell=explorerPid()) target.processes.push_back(shell);
                    if(items[key].pid && liveOwner(items[key].owner,items[key].pid))
                        target.processes.push_back(items[key].pid);
                    probeMenu(target,{},&target.previous);
                    break;
                }
            }
            GetCursorPos(&action->point);
            action->ambiguous=ambiguous;
            const auto brand=identity(action->target);
            action->allowAlias=brand!=Product::Unknown && uniqueProduct(items,brand)==key;
            if(auto it=frames.find(action->target.pid);it!=frames.end()) action->remembered=it->second;
            action->started=GetTickCount64();
            deadline=action->started+(right?Job::menuBudget:1600);
            submit(action);
            SetTimer(window,resultTimer,16,nullptr);
            clearHover();return;
        }
        resetLayout();
    }
    void left(int key,bool twice) {
        if(key<0 || key>=size()) return;
        const auto now=GetTickCount64();
        const auto id=token(items[key]);
        twice=twice && lastKey==id && now-lastClick<=GetDoubleClickTime()+100ULL;
        if(twice && pending==key) {cancelClick();click(key,false,true);return;}
        if(twice) {
            if(action && token(action->target)==id && !action->context) retryDouble=true;
            else if(!lastSucceeded && !items[key].self) click(key,false,true);
            return;
        }
        cancelClick();
        lastKey=id;lastClick=now;lastSucceeded=false;
        // Open a verified main window immediately, suppress duplicate clicks.
        const auto brand=identity(items[key]);
        if(items[key].pid && (brand==Product::Steam || brand==Product::Discord) && uniqueProduct(items,brand)==key) {
            click(key,false);return;
        }
        // A known frame can open immediately. For accessibility-only icons wait
        // for the system's double-click interval so Invoke is never sent twice.
        if(!items[key].self && (!items[key].pid || items[key].endpoint || handler(items[key].owner,items[key].id)!=Handler::Other) && SetTimer(window,clickTimer,GetDoubleClickTime(),nullptr)) {
            pending=key;return;
        }
        click(key,false);
    }
    void pollAction() {
        if(!action) return;
        const auto now=GetTickCount64();
        const bool aborted=action->context && ((GetAsyncKeyState(VK_ESCAPE) |
            GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON))&0x8000);
        const auto ejectRequestedAt=action->deviceRequest.load();
        if(ejectRequestedAt && !aborted && !action->devicePopup && now<deadline) {
            if(auto menu=newDeviceMenu(action->device)) {
                action->devicePopup=menu;
                action->deviceMoved=positionTrayMenu(menu,action->device.anchor,px(8));
            } else if(now<ejectRequestedAt+800) return;
        }
        // ShowContextMenu can stay blocked until the user dismisses the
        // app menu. Track it on the UI timer as well as on the worker.
        HWND observed=action->earlyPopup && transientMenu(action->earlyPopup,action->earlyPid)?
            action->earlyPopup:nullptr;
        if(!observed && !aborted && action->context && action->armed && !action->devicePopup && !action->ready &&
           action->openedFlyout.load() && !IsRectEmpty(&action->cell))
            observed=probeMenu(action->menus,action->point);
        if(!aborted && !action->ready && now<deadline && !action->devicePopup && !observed) return;
        KillTimer(window,resultTimer);
        action->cancelled=true;
        action->dismissFlyout();
        auto completed=std::move(action);
        const bool ready=completed->ready.load();
        // A provider can block inside ShowContextMenu until the menu closes.
        // On timeout inspect the published targets, never the running job's
        // mutable result fields. Do not cover a visible menu with our own.
        HWND popup=ready?completed->popup:observed;
        DWORD pid=ready?completed->menuPid:0;
        bool ok=ready && completed->success;
        if(completed->devicePopup && IsWindowVisible(completed->devicePopup)) {
            popup=completed->devicePopup;
            GetWindowThreadProcessId(popup,&pid);
            ok=true;
        }
        if(observed && !aborted) {
            popup=observed;pid=completed->earlyPopup==observed?completed->earlyPid:0;
            if(!pid) GetWindowThreadProcessId(observed,&pid);
            ok=pid!=0;
        }
        if(!ok && !aborted && completed->context && completed->armed) {
            popup=probeMenu(completed->menus,completed->point);
            if(popup) GetWindowThreadProcessId(popup,&pid);
            if(!pid) for(DWORD candidate:completed->menus.processes) {
                if(modalOwner(candidate)) {pid=candidate;break;}
            }
            ok=pid!=0;
        }
        bool placed=completed->deviceMoved || completed->earlyMoved;
        if(ok && !aborted && completed->context && popup && !completed->devicePopup &&
           !completed->earlyPopup && !IsRectEmpty(&completed->cell) && transientMenu(popup,pid))
            placed=positionTrayMenu(popup,completed->cell,px(8));
        if(!logs.empty()) try {
            std::ofstream out(logs/L"runtime-windows.log",std::ios::app);
            const auto& t=completed->target;
            out<<"tray action="<<(completed->context?"menu":"open")<<" pid="<<t.pid
               <<" app="<<productName(identity(t))<<" handler="<<(ready?completed->route:handlerName(handler(t.owner,t.id)))
               <<" elapsed_ms="<<now-completed->started<<" success="<<(ok && !aborted)
               <<" icon_source="<<static_cast<int>(t.source)
               <<" guid="<<(t.guid!=GUID_NULL)<<" guid_host="<<t.guidHost
               <<" owner="<<bool(t.owner)<<" id="<<t.id<<" cached="<<bool(t.endpoint)
               <<" method="<<(aborted?"cancelled":ok && (!ready || !completed->success)?"observed-on-return":
                                    ready?completed->method:"timeout")
               <<" double="<<completed->twice<<" timeout="<<(!ready && !aborted && !ok)<<" ambiguous="<<completed->ambiguous
               <<" stage="<<completed->stage.load()<<" menu_pid="<<pid
               <<" eject="<<(ejectRequestedAt!=0)<<" positioned="<<placed<<" early_popup="<<bool(completed->earlyPopup);
            if(ready && completed->context) {
                out<<" rebound="<<completed->rebound<<" target_pid="<<completed->resolvedPid
                   <<" target_id="<<completed->resolvedId<<" family="<<completed->menus.processes.size()<<" foreground="<<completed->foregroundGranted
                   <<" posted="<<completed->nativeSent<<" post_error="<<completed->postError
                   <<" cache_call="<<completed->cachedAttempt<<" fresh_call="<<completed->freshAttempt
                   <<" alias="<<completed->aliasMatch<<" rect="<<completed->boundsMatch
                   <<" masked="<<completed->masked<<" hidden_deferred="<<completed->deferredHidden
                   <<" buttons="<<completed->accessible<<" bridges="<<completed->bridges
                   <<" overflow="<<completed->overflowButtons<<" expand="<<completed->expansion
                   <<" expanded_buttons="<<completed->expandedButtons<<" chevron="<<bool(completed->chevron)
                   <<" chevron_hr=0x"<<std::hex<<static_cast<unsigned long>(completed->chevronResult)<<" uia=0x"<<std::hex<<static_cast<unsigned long>(completed->menuResult);
            }
            out<<"\n";
        } catch(...) {}
        if(aborted) {refreshAt=0;return;}
        if(!completed->context) {
            lastSucceeded=ok;
            const bool retry=std::exchange(retryDouble,false);
            if(!ok && retry && !completed->twice && identity(completed->target)!=Product::Discord) {
                for(int i=0;i<size();++i) if(token(items[i])==token(completed->target)) {
                    click(i,false,true);return;
                }
            }
        }
        if(ok) {
            contextPid=(completed->context || completed->devicePopup)?pid:0;
            contextWindow=popup;
            keepUntil=GetTickCount64()+750;
            return;
        }
#ifndef GRAPHITE_TRAY_TEST
        RECT rect{};
        POINT pos{};
        GetWindowRect(window,&rect);
        GetCursorPos(&pos);
        if(completed->context && !expired(completed->target) && PtInRect(&rect,pos) &&
           abs(pos.x-completed->point.x)<=px(16) && abs(pos.y-completed->point.y)<=px(16)) {
            auto id=token(completed->target);
            MenuScope scope;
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
        // Keep list replacement, layout and device reads out of an active fade.
        if(!window || fade || transition) return;
        auto now=GetTickCount64();
        auto old=status;
        status.read();
#ifndef GRAPHITE_TRAY_TEST
        if(devices && devices->ready && down==none && hot==none && pending<0 && !open) {
            status.mic=devices->data.mic;
            status.online=devices->data.online;
            status.volume=devices->data.volume;
            status.mute=devices->data.mute;
            devices.reset();
        }
        if(!devices && now>=deviceAt) {devices=DeviceTask::begin();deviceAt=now+3000;}
#endif
        if(status!=old) InvalidateRect(window,nullptr,FALSE);
        // Hover alone must not indefinitely retain an exited application's icon.
        const bool idle=down==none && pending<0 && !action && !menuActive && !dragging && !followingMenu();
        std::erase_if(exited,[now](const auto& pair){return pair.second<=now;});
        const auto gone=[&](const Item& item){return stale(item,now);};
        if(idle && std::erase_if(items,gone)) {
            painter.images.clear();
            arrange();resetLayout();
            refreshAt=0;
        }
        if(scan && scan->ready && idle) {
            diagnose(*scan,initial);
            initial=false;
            if(scan->success) {
                if(scan->chevron) chevron=scan->chevron;
                auto oldItems=std::move(items);
                items=std::move(scan->items);
                std::erase_if(items,gone);
                injectSelf();arrange();
                bool changed=items.size()!=oldItems.size();
                for(int i=0;i<size();++i) {
                    auto& item=items[i];
                    auto it=std::find_if(oldItems.begin(),oldItems.end(),[&](const Item& oldItem){
                        return (item.pid || item.name==oldItem.name) &&
                            oldItem.pid==item.pid && oldItem.id==item.id && oldItem.owner==item.owner &&
                            oldItem.guid==item.guid && oldItem.self==item.self && oldItem.image==item.image;
                    });
                    if(it==oldItems.end()) {
                        it=std::find_if(oldItems.begin(),oldItems.end(),[&](const Item& previousItem){
                            return sameRegistration(item,previousItem);
                        });
                    }
                    if(it!=oldItems.end() && sameRegistration(item,*it)) item.preferIcon(*it);
                    if(!item.endpoint && it!=oldItems.end() && it->endpoint) {
                        auto brand=identity(item);
                        if(sameLabel(it->name,item.name,brand,uniqueProduct(items,brand)==i))
                            item.endpoint=it->endpoint;
                    }
                    if(it!=oldItems.end() && item.fingerprint && item.fingerprint==it->fingerprint)
                        item.icon=it->icon;
                    if(!changed) {
                        auto& before=oldItems[i];
                        changed=before.icon!=item.icon || before.name!=item.name || before.promoted!=item.promoted;
                    }
                }
                std::erase_if(painter.images,[&](const auto& entry){
                    return std::none_of(items.begin(),items.end(),[&](const Item& i){return i.icon.get()==entry.first;});
                });
                if(changed) resetLayout();
            }
            scan.reset();
        }
        if(!scan && now>=refreshAt && !followingMenu()) {
            scan=std::make_shared<Job>();
            scan->deep=refreshAt==0 || std::any_of(items.begin(),items.end(),[](const Item& i){return i.supplemental;});
            submit(scan);
            refreshAt=now+(open?1500:4500);
        }
        layout();
    }
    void release() {
        stopFrames();
        endMenu(true);cancelClick();lastClick=lastKey=0;retryDouble=lastSucceeded=false;
        blurBar.destroy();blurGrid.destroy();
        clearHover();
        if(scan) scan->cancelled=true;
        if(action) {action->cancelled=true;action->dismissFlyout();}
        chevron.reset();
        action.reset();scan.reset();
        items.clear();cells.clear();exited.clear();
        devices.reset();painter={};buffer.reset();deviceAt=0;visible=0;dragging=false;
        concealed=false;keepUntil=0;transition=0;visibility=1;
        previousHot=none;fade=hoverStart=0;highlight=1;progress=0;closing=false;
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
    case WM_NCHITTEST:
        ScreenToClient(hwnd,&point);
        return p.contains(point)?HTCLIENT:HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND:return 1;
    case WM_PRINTCLIENT:
        if(w) p.paint(reinterpret_cast<HDC>(w));
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd,&ps);
        p.paint();
        EndPaint(hwnd,&ps);
        return 0;
    }
    case WM_MOUSEMOVE: {

        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};
        TrackMouseEvent(&track);
        if(p.down>=0 && (w&MK_LBUTTON) && (abs(point.x-p.start.x)>p.px(5) || abs(point.y-p.start.y)>p.px(5))) {
            p.dragging=true;InvalidateRect(hwnd,nullptr,FALSE);
            SetCursor(LoadCursorW(nullptr,IDC_SIZEALL));
        }
        int hit=p.hit(point);
        if(hit!=p.hot) {
            p.hover(hit);
            if(hit!=none) SetTimer(hwnd,hoverTimer,380,nullptr);
            InvalidateRect(hwnd,nullptr,FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        p.hover(none);

        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_TIMER:
        if(w==clickTimer) {
            const int key=p.pending;
            p.cancelClick();if(key>=0) p.click(key,false);
            return 0;
        }
        if(w==5){KillTimer(hwnd,5);p.clearHover();return 0;}
        if(w==resultTimer) {p.pollAction();return 0;}
        if(w==4) {if(p.fallbackTimer) p.advance();return 0;}
        if(w==leaveTimer && p.open) {
            POINT pos{};
            GetCursorPos(&pos); ScreenToClient(hwnd,&pos);
            if(p.followingMenu()) {
                if(GetAsyncKeyState(VK_ESCAPE)&0x8000) p.endMenu(true);
                return 0;
            }
            if(menuActive || p.action || p.pending>=0 || p.contains(pos) || !((GetAsyncKeyState(VK_LBUTTON)|GetAsyncKeyState(VK_RBUTTON))&0x8000))
                return 0;
        }
        KillTimer(hwnd,w);
        if(w==hoverTimer) p.tooltip();
        if(w==leaveTimer && p.open && p.down==none) {p.animate(false);p.resetLayout();}
        return 0;
    case WM_LBUTTONDBLCLK:
        if(p.hit(point)>=0) {
            p.left(p.hit(point),true);
            return 0;
        }
        [[fallthrough]];
    case WM_LBUTTONDOWN:case WM_RBUTTONDOWN:
        p.endMenu(true);
        p.cancelClick();p.start=point;p.dragging=false;
        p.down=p.hit(point);
        SetCapture(hwnd);
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_CAPTURECHANGED:
        p.down=none;p.dragging=false;
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_LBUTTONUP:case WM_RBUTTONUP: {
        auto key=p.down;
        bool drag=p.dragging;
        p.dragging=false;
        if(GetCapture()==hwnd) ReleaseCapture();
        if(drag && key>=0) {
            int target=p.hit(point);
            if(target>=0 || target==expand || (target==none && p.open && PtInRect(&p.grid,point)))
                p.move(key,target,target>=0?target<p.visible:target==expand?key>=p.visible:false);
            return 0;
        }
        if(p.hit(point)==key) {
            if(key>=0 && msg==WM_LBUTTONUP) {
                p.left(key,false);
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
#ifdef GRAPHITE_TRAY_TEST
bool checkFrames() {
    auto& p=panel;
    p.status={L"17:41",L"28.12.2026",L"RU",true,true,false,65};
    if(!dockIcon) return false;
    // Simulate exit while hovering. Capture must freeze the list until release.
    auto countBefore=p.size();
    Item ghost;
    ghost.owner=CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
    ghost.pid=GetCurrentProcessId();ghost.name=L"Closed tray app";
    if(!ghost.owner || expired(ghost)) return false;
    p.items.push_back(ghost);
    p.down=p.hot=countBefore;
    DestroyWindow(ghost.owner);
    p.update();
    if(p.size()!=countBefore+1) return false;
    p.down=none;
    p.update();
    if(p.size()!=countBefore || p.hot!=none) return false;
    Item echo;
    echo.name=ghost.name;echo.supplemental=true;
    if(!p.stale(echo,GetTickCount64())) return false;
    echo.pid=0xffff0010u;
    if(p.stale(echo,GetTickCount64()) || p.exited.contains(ghost.name)) return false;
    p.injectSelf();p.injectSelf();p.arrange();
    if(std::count_if(p.items.begin(),p.items.end(),[](const Item& item){return item.self;})!=1) return false;
    int fallback=0;
    for(auto& i:p.items) if(!i.self && fallback<4) {
        static constexpr const wchar_t* labels[]{L"Безопасное извлечение устройств и дисков",L"NVIDIA",L"Безопасность Windows",L"Example"};
        i.icon.reset();i.name=labels[fallback++];
    }
    p.animate(true);
    for(int dpi:{96,120,144,192}) {
        p.testDpi=dpi;
        p.layout();
        if(!p.paint()) return false;
        int w=p.buffer.width,h=p.buffer.height;
        auto pixels=static_cast<unsigned char*>(p.buffer.pixels);
        if(!pixels || pixels[3]!=0 || w<250 || h<100 || p.contains({0,0}) ||
           !p.contains({w/2,p.grid.top+8}) || p.contains({w/2,(p.grid.bottom+p.bar.top)/2})) return false;
        int edges=0,ink=0;
        for(int i=0;i<w*h;++i) {
            auto a=pixels[4*i+3];
            if(a>40 && a<220) ++edges;
            if(pixels[4*i]>180 && a>220) ++ink;
        }
        if(edges<50 || ink<100) return false;
        for(auto& c:p.cells) {
            RECT inside{};
            if(!IntersectRect(&inside,&c.rect,c.rect.top<p.bar.top?&p.grid:&p.bar) ||
               !EqualRect(&inside,&c.rect)) return false;
        }
        std::ofstream out("tray-"+std::to_string(w)+"x"+std::to_string(h)+".bgra",std::ios::binary);
        out.write(reinterpret_cast<char*>(pixels),w*h*4);
        if(!out) return false;
    }
    for(auto preset:{Options{16,8,44,0,0,0,false,true,false},Options{32,20,68,100,22,400,false,true,true}}) {
        options=preset;
        p.painter.images.clear();
        for(int dpi:{96,120,144,192}) {
            p.testDpi=dpi;p.layout();
            if(!p.paint() || p.bar.bottom-p.bar.top!=p.px(options.height)) return false;
            for(const auto& c:p.cells) {
                auto bounds=c.rect.top<p.bar.top?p.grid:p.bar;
                RECT clipped{};
                if(!IntersectRect(&clipped,&bounds,&c.rect) || !EqualRect(&clipped,&c.rect)) return false;
                POINT center{(c.rect.left+c.rect.right)/2,(c.rect.top+c.rect.bottom)/2};
                if(p.hit(center)!=c.key) return false;
            }
        }
    }
    options={};
    p.testDpi=0;p.animate(false);p.layout();
    HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                        TIMER_MODIFY_STATE|SYNCHRONIZE);
    if(!timer) return false;
    bindFrameTimer(timer,144);
    for(bool show:{true,false}) {
        p.animate(show);p.resetLayout();
        const auto initial=p.size();
        p.update();
        if(!p.fade || !p.armed || p.size()!=initial) return false;
        int steps=0;
        while(p.armed && ++steps<100) {
            if(WaitForSingleObject(timer,1000)!=WAIT_OBJECT_0) return false;
            const float previousProgress=p.progress;
            advanceFrame();
            if((show && p.progress<previousProgress) || (!show && p.progress>previousProgress) ||
               !p.paint()) return false;
        }
        if(p.moving() || p.armed || p.closing || p.progress!=(show?1.f:0.f) ||
           WaitForSingleObject(timer,20)!=WAIT_TIMEOUT) return false;
    }
    p.animate(true);p.layout();
    if(WaitForSingleObject(timer,1000)!=WAIT_OBJECT_0) return false;
    advanceFrame();
    const float interrupted=p.progress;
    p.animate(false);
    if(p.startProgress!=interrupted) return false;
    p.stopFrames();
    bindFrameTimer(nullptr,60);
    CloseHandle(timer);
    p.animate(false);p.layout();
    return true;
}
#endif
void remember(HWND frame,DWORD pid) {
    if(!pid || GetWindow(frame,GW_OWNER) || (GetWindowLongPtrW(frame,GWL_EXSTYLE)&WS_EX_TOOLWINDOW)) return;
    if(frames.size()>512) frames.clear();
    auto& old=frames[pid];
    if(!IsWindow(old) || !IsWindowVisible(old) || frame==GetForegroundWindow()) old=frame;
}
void prepare(const wchar_t* directory) {
    cancelPreparation();
    logs=std::filesystem::path(directory)/L"diagnostics";
    previous.clear();
    warm=std::make_shared<Job>();
    warm->deep=true;warm->preparing=true;
    submit(warm);
}
bool prepared() {return warm && warm->ready;}
void cancelPreparation() {
    if(warm) warm->cancelled=true;
    warm.reset();
}
bool isFullscreen() {return fullscreen();}
bool corner(POINT p) {
    return p.x>=GetSystemMetrics(SM_CXSCREEN)-panel.px(84) && p.y>=GetSystemMetrics(SM_CYSCREEN)-panel.px(5);
}
void setIcon(HICON source) {
    dockIcon.reset();
    if(source) {
        auto large=static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(101),
                                                 IMAGE_ICON,64,64,LR_DEFAULTCOLOR));
        dockIcon.reset(large?large:CopyIcon(source),DestroyIcon);
    }
    if(panel.window) {
        panel.cancelClick();panel.painter.images.clear();
        panel.injectSelf();panel.arrange();panel.resetLayout();
    }
}
void refresh() {
    if(panel.scan) panel.scan->cancelled=true;
    panel.scan.reset();panel.refreshAt=0;panel.deviceAt=0;
}
void configure(Options value) {
    if(!value.valid()) return;
    options=value;
    if(!panel.window) return;
    panel.cancelClick();panel.painter.images.clear();
    panel.arrange();panel.resetLayout();
    if(!options.automatic && !fullscreen()) panel.conceal(false);
}
void bindFrameTimer(HANDLE timer,unsigned hz) {
    panel.frameTimer=timer;panel.period=frameInterval(hz);
}
void advanceFrame() {
    if(!panel.fallbackTimer) panel.advance();
}
RECT visibleBar() {
    if(!panel.window || panel.concealed || !IsWindowVisible(panel.window)) return {};
    RECT rect=panel.bar;
    MapWindowPoints(panel.window,nullptr,reinterpret_cast<POINT*>(&rect),2);
    return rect;
}
// Called by the out-of-context WinEvent hook on the same thread as the
// panel. Match the first new popup for this click, never its submenus.
bool popupShown(HWND w) {
    const auto job=panel.action;
    if(!job || !job->context || job->earlyPopup || GetTickCount64()>=panel.deadline ||
       ((GetAsyncKeyState(VK_ESCAPE)|GetAsyncKeyState(VK_LBUTTON)|GetAsyncKeyState(VK_RBUTTON))&0x8000))
        return false;
    DWORD pid{};
    GetWindowThreadProcessId(w,&pid);
    if(!matchesNewPopup(*job,w,pid)) return false;
    job->earlyPopup=w;job->earlyPid=pid;
    job->earlyMoved=positionTrayMenu(w,job->cell,job->menuGap);
    return true;
}
void tick(bool full,bool menu) {
    auto& p=panel;
    if(!p.window) return;
    if(full) {if(!p.concealed || p.transition) p.conceal(true,true);return;}
    POINT cursor{};GetCursorPos(&cursor);
    POINT local=cursor;ScreenToClient(p.window,&local);
    auto now=GetTickCount64();
    if(p.contextPid) {
        if(p.followingMenu()) p.keepUntil=now+650;
        else p.endMenu();
    }
    if(corner(cursor) || (!p.concealed && p.contains(local)) || p.down!=none || p.action || p.open || p.pending>=0 || menu || menuActive)
        p.keepUntil=now+650;
    bool covered=false;
    HWND fg=GetForegroundWindow();
    DWORD pid{};
    if(!options.automatic && !options.topmost && fg && !IsIconic(fg) && fg!=GetShellWindow() &&
       GetWindowThreadProcessId(fg,&pid) && pid!=GetCurrentProcessId()) {
        RECT bounds{},area=p.bar,common{};
        MapWindowPoints(p.window,nullptr,reinterpret_cast<POINT*>(&area),2);
        wchar_t cls[64]{};
        GetClassNameW(fg,cls,64);
        covered=wcscmp(cls,L"WorkerW") && wcscmp(cls,L"Progman") &&
            GetWindowRect(fg,&bounds) && IntersectRect(&common,&area,&bounds);
    }
    p.conceal((options.automatic || covered) && now>=p.keepUntil);
}
void close() {
    if(panel.window) DestroyWindow(panel.window);
}
void sync(HWND dock,bool visible,const RECT& dockRect) {
    if(!visible) {close();return;}
#ifndef GRAPHITE_TRAY_TEST
    if(fullscreen()) {if(panel.window && !panel.concealed) panel.conceal(true,true);return;}
#endif
    if(!panel.window) {
        WNDCLASSW cls{};
        cls.style=CS_DBLCLKS;cls.lpfnWndProc=procedure;
        cls.lpszClassName=className;
        cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        cls.hInstance=GetModuleHandleW(nullptr);
        if(!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
        panel.dock=dock;
        panel.window=CreateWindowExW(WS_EX_LAYERED|WS_EX_TOOLWINDOW|(options.topmost?WS_EX_TOPMOST:0)|WS_EX_NOACTIVATE,
            className,L"Graphite Dock · Трей",WS_POPUP,0,0,0,0,nullptr,nullptr,cls.hInstance,nullptr);
        if(!panel.window) return;

        panel.readOrder();panel.injectSelf();panel.arrange();panel.initial=bool(warm);
        if(warm) {
            panel.scan=std::move(warm);
            panel.refreshAt=GetTickCount64()+6000;
        }
    }
    panel.avoid=dockRect;
    panel.update();
}
}
