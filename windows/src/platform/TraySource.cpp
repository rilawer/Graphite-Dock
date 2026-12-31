#include "platform/TraySource.h"
#include "platform/TrayMask.h"
#include "platform/TrayDiscord.h"
#include "platform/TrayRules.h"
#include "platform/TrayFrames.h"
#include "platform/TrayCleanup.h"
#include "platform/TraySteam.h"
#include <ole2.h>
#include <dwmapi.h>
#include "platform/TrayLookup.h"
#include <UIAutomation.h>
#include "platform/TrayEvents.h"
#include <wrl/client.h>
#include <mutex>
#include <new>
#include <cwchar>

namespace tray {
// Retain the Explorer button found before the taskbar was hidden. Worker
// callbacks may run in different apartments, so marshal via the COM GIT.
struct Endpoint {
    Microsoft::WRL::ComPtr<IGlobalInterfaceTable> table;
    DWORD cookie{},shell{};
    bool overflow{};
    std::wstring name;
    ~Endpoint(){if(table && cookie) table->RevokeInterfaceFromGlobal(cookie);}
};
namespace {
using Microsoft::WRL::ComPtr;
DWORD process(HWND window) {
    DWORD pid{};
    if(window) GetWindowThreadProcessId(window,&pid);
    return pid;
}

// Optional, undocumented Explorer interface. Only the two subscription slots
// are used. No preference writes, cross-process memory or simulated input.
struct Notification {
    LPCWSTR image,tooltip;
    HICON icon;
    HWND window;
    DWORD preference;
    UINT id;
    GUID guid;
};
struct __declspec(uuid("D782CCBA-AFB0-43F1-94DB-FDA3779EACCB")) Listener : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Notify(ULONG,Notification*)=0;
};
struct __declspec(uuid("D133CE13-3537-48BA-93A7-AFCD5D2053B4")) Notifications : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Subscribe(Listener*,ULONGLONG*)=0;
    virtual HRESULT STDMETHODCALLTYPE Unsubscribe(ULONGLONG)=0;
};
struct __declspec(uuid("25DEAD04-1EAC-4911-9E3A-AD0A4AB560FD")) TrayServer;
class Snapshot final : public Listener {
    std::atomic<ULONG> refs{1};
    std::mutex lock;
    bool closed{};
    std::vector<Item> entries;
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** out) override {
        if(!out) return E_POINTER;
        *out=nullptr;
        if(iid!=IID_IUnknown && iid!=__uuidof(Listener)) return E_NOINTERFACE;
        *out=static_cast<Listener*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {return ++refs;}
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG left=--refs;
        if(!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE Notify(ULONG event,Notification* data) override try {
        if(!data || !data->window) return S_OK; // history entries have no owner
        const DWORD pid=process(data->window);
        if(!pid || pid==GetCurrentProcessId()) return S_OK;
        std::lock_guard guard(lock);
        if(closed) return S_OK;
        auto found=std::find_if(entries.begin(),entries.end(),[&](const Item& i){
            return i.owner==data->window && i.id==data->id && i.guid==data->guid;
        });
        if(event==2) {
            if(found!=entries.end()) entries.erase(found);
            return S_OK;
        }
        if(!data->icon) return S_OK;
        Item item;
        item.name=clean(data->tooltip?data->tooltip:L"");
        if(item.name.empty() && data->image) {
            const auto leaf=wcsrchr(data->image,L'\\');
            item.name=leaf?leaf+1:data->image;
        }
        if(item.name.empty()) return S_OK;
        item.takeIcon(CopyIcon(data->icon),IconSource::Live);
        if(data->image) item.image=data->image;
        item.owner=data->window;
        item.pid=pid;
        item.id=data->id;
        item.guid=data->guid;
        item.promoted=data->preference==2;
        if(found!=entries.end()) *found=std::move(item);
        else entries.push_back(std::move(item));
        return S_OK;
    } catch(...) {return E_OUTOFMEMORY;}
    std::vector<Item> finish() {
        std::lock_guard guard(lock);
        closed=true;
        return std::move(entries);
    }
};
std::vector<Item> snapshot(HRESULT& result) {
    ComPtr<Notifications> server;
    if(FAILED(result=CoCreateInstance(__uuidof(TrayServer),nullptr,CLSCTX_ALL,
              IID_PPV_ARGS(server.GetAddressOf())))) return {};
    ComPtr<Snapshot> sink;
    sink.Attach(new Snapshot);
    ULONGLONG token{};
    if(FAILED(result=server->Subscribe(sink.Get(),&token))) return {};
    server->Unsubscribe(token);
    auto items=sink->finish();
    std::stable_partition(items.begin(),items.end(),[](const Item& i){return i.promoted;});
    return items;
}

struct Button {
    std::wstring name;
    ComPtr<IUIAutomationElement> element;
    bool overflow{};
};
std::shared_ptr<Endpoint> retain(const Button& button);

// Some XAML providers expose only a generic button and its localized
// accessibility label. Never treat a partial match or an app title as a command.
constexpr const wchar_t* chevronLabels[]={
    L"Show hidden icons",L"Hidden icons",L"Hidden icon menu",L"Show hidden icons menu",
    L"Показать скрытые значки",L"Отображать скрытые значки",L"Скрытые значки",
    L"Меню скрытых значков",L"Показать скрытые значки в области уведомлений"
};
bool chevronLabel(BSTR label) {
    if(label) for(auto text:chevronLabels) if(!_wcsicmp(label,text)) return true;
    return false;
}
bool isChevron(IUIAutomationElement* element) {
    BSTR cls{},id{};
    element->get_CurrentClassName(&cls);
    element->get_CurrentAutomationId(&id);
    const std::wstring_view c=cls?cls:L"",a=id?id:L"";
    bool match=c==L"SystemTray.ChevronIconView" || c==L"ChevronIconView" ||
        a==L"SystemTrayChevron" || a==L"ChevronButton" || a==L"SystemTrayChevronIcon";
    if(!match && (c==L"Button" || c==L"ToggleButton" || c==L"SystemTray.NormalButton" ||
                  c==L"SystemTray.Button" || c.empty()) && a!=L"NotifyItemIcon") {
        CONTROLTYPEID type{};
        if(SUCCEEDED(element->get_CurrentControlType(&type)) && type==UIA_ButtonControlTypeId) {
            BSTR name{},help{};
            element->get_CurrentName(&name);
            if(!chevronLabel(name)) element->get_CurrentHelpText(&help);
            match=chevronLabel(name) || chevronLabel(help);
            SysFreeString(name);SysFreeString(help);
        }
    }
    SysFreeString(cls);SysFreeString(id);
    return match;
}
HWND overflowWindow(DWORD shell) {
#ifdef GRAPHITE_SHELL_TEST
    HWND w=testFlyout.load();
    return process(w)==shell?w:nullptr;
#else
    for(auto cls:{L"TopLevelWindowForOverflowXamlIsland",L"NotifyIconOverflowWindow"}) {
        HWND w=FindWindowW(cls,nullptr);
        if(shell && process(w)==shell) return w;
    }
    return nullptr;
#endif
}
std::vector<Button> buttons(Job& job,bool overflowOnly=false) {
    std::vector<Button> result;
    const auto shell=explorerPid();
    if(!shell || job.cancelled) return {};
    ComPtr<IUIAutomation> automation;
    if(FAILED(CoCreateInstance(__uuidof(CUIAutomation),nullptr,CLSCTX_INPROC_SERVER,
             IID_PPV_ARGS(automation.GetAddressOf())))) return {};
    using Condition=ComPtr<IUIAutomationCondition>;
    auto add=[&](Condition& condition,PROPERTYID id,LPCWSTR text) {
        VARIANT value{};
        if(text) {value.vt=VT_BSTR;value.bstrVal=SysAllocString(text);}
        else {value.vt=VT_I4;value.lVal=UIA_ButtonControlTypeId;}
        Condition one,both;
        const auto hr=automation->CreatePropertyCondition(id,value,&one);
        VariantClear(&value);
        if(FAILED(hr) || !one) return;
        if(!condition) condition=one;
        else if(SUCCEEDED(automation->CreateOrCondition(condition.Get(),one.Get(),&both))) condition=both;
    };
    Condition icons;
    add(icons,UIA_AutomationIdPropertyId,L"NotifyItemIcon");
    for(auto c:{L"SystemTray.NotifyIconView",L"NotifyIconView",L"SystemTray.NotificationIconView"})
        add(icons,UIA_ClassNamePropertyId,c);
    Condition overflow=icons,bar=icons;
    add(overflow,UIA_ControlTypePropertyId,nullptr);
    for(auto c:{L"SystemTray.ChevronIconView",L"ChevronIconView"}) add(bar,UIA_ClassNamePropertyId,c);
    for(auto id:{L"SystemTrayChevron",L"ChevronButton",L"SystemTrayChevronIcon"})
        add(bar,UIA_AutomationIdPropertyId,id);
    Condition labels;
    if(!overflowOnly && (job.preparing || job.context) && !overflowWindow(shell)) {
        for(auto text:chevronLabels) {
            add(labels,UIA_NamePropertyId,text);
            add(labels,UIA_HelpTextPropertyId,text);
        }
    }
    bool freshChevron=false;
    if(!bar || !overflow) return {};
    auto collect=[&](HWND window,bool flyout,bool bridge) {
        if(job.cancelled || process(window)!=shell) return;
        ComPtr<IUIAutomationElement> node;
        if(FAILED(automation->ElementFromHandle(window,&node)) || !node) return;
        if(bridge) ++job.bridges;
        auto read=[&](TreeScope scope,IUIAutomationCondition* condition,bool chevronOnly=false) {
            ComPtr<IUIAutomationElementArray> list;
            if(FAILED(node->FindAll(scope,condition,&list)) || !list) return;
            int n{};
            list->get_Length(&n);
            for(int i=0;i<n && !job.cancelled;++i) {
                ComPtr<IUIAutomationElement> entry;
                if(FAILED(list->GetElement(i,&entry)) || !entry) continue;
                int owner{};
                if(FAILED(entry->get_CurrentProcessId(&owner)) || DWORD(owner)!=shell) continue;
                if(!flyout && isChevron(entry.Get())) {
                    if(!freshChevron) {
                        if(auto live=retain({L"",entry})) {
                            job.chevron=std::move(live);
                            freshChevron=true;
                        }
                    }
                    continue;
                }
                if(chevronOnly) continue;
                BSTR text{};
                entry->get_CurrentName(&text);
                if(flyout && (!text || !*text)) {
                    SysFreeString(text);text=nullptr;
                    entry->get_CurrentHelpText(&text);
                }
                if(!text) continue;
                auto name=clean(text);
                SysFreeString(text);
                if(name.empty() || name==L"Graphite Dock" || explorerLabel(name)) continue;
                bool duplicate=std::any_of(result.begin(),result.end(),[&](const Button& old) {
                    BOOL same{};
                    return old.name==name && SUCCEEDED(automation->CompareElements(
                        old.element.Get(),entry.Get(),&same)) && same;
                });
                if(duplicate) continue;
                if(flyout) ++job.overflowButtons;
                result.push_back({std::move(name),std::move(entry),flyout});
            }
        };
        auto before=result.size();
        read(TreeScope_Descendants,flyout?overflow.Get():bar.Get());
        if(!flyout && labels && !freshChevron)
            read(TreeScope_Descendants,labels.Get(),true);
        if(flyout && bridge && result.size()==before && before==0) {
            Condition all;
            if(SUCCEEDED(automation->CreateTrueCondition(&all)) && all)
                read(TreeScope_Children,all.Get());
        }
    };
    // A hidden XAML island can have an empty accessibility tree at its
    // top-level HWND but still expose controls through its content bridge.
    auto visit=[&](HWND root,bool flyout) {
        if(!root || process(root)!=shell) return;
        std::vector<HWND> bridges;
        EnumChildWindows(root,[](HWND child,LPARAM param)->BOOL {
            wchar_t name[128]{};
            GetClassNameW(child,name,128);
            if(!wcscmp(name,L"Windows.UI.Composition.DesktopWindowContentBridge") ||
               !wcscmp(name,L"Windows.UI.Input.InputSite.WindowClass") ||
               !wcscmp(name,L"DesktopWindowXamlSource")) {
                try {reinterpret_cast<std::vector<HWND>*>(param)->push_back(child);}
                catch(...) {return FALSE;}
            }
            return TRUE;
        },reinterpret_cast<LPARAM>(&bridges));
        auto before=result.size();
        for(HWND w:bridges) collect(w,flyout,true);
        if(result.size()==before || (!flyout && !freshChevron)) collect(root,flyout,false);
    };
    visit(overflowWindow(shell),true);
#ifdef GRAPHITE_SHELL_TEST
    if(!overflowOnly) visit(testTaskbar.load(),false);
#else
    if(!overflowOnly) visit(FindWindowW(L"Shell_TrayWnd",nullptr),false);
#endif
    return result;
}
// Only prepare before hiding the bar or service an explicit context click.
// Leave an already open flyout alone. Never reveal Shell_TrayWnd.
struct FlyoutSession {
    Job& job;
    mask::Clip clip;
    ~FlyoutSession() {job.dismissFlyout();}
    bool open() {
        const DWORD shell=explorerPid();
        if(!shell || job.cancelled) return false;
        HWND w=overflowWindow(shell);
        if(w && IsWindowVisible(w)) {job.expansion="already-visible";return true;}
        // An uncreated HWND cannot be clipped before its first frame. Only
        // the startup preparation, while the bar is visible, may invoke the arrow.
        if(!w && !job.preparing) {job.expansion="no-flyout";return false;}
        if(!w && job.chevron && job.chevron->shell==shell) {
            job.expansion="stale-chevron";
            auto& link=job.chevron;
            ComPtr<IUIAutomationElement> element;
            int pid{};
            if(SUCCEEDED(link->table->GetInterfaceFromGlobal(link->cookie,IID_PPV_ARGS(element.GetAddressOf()))) &&
               element && SUCCEEDED(element->get_CurrentProcessId(&pid)) && DWORD(pid)==shell && isChevron(element.Get())) {
                ComPtr<IUIAutomationInvokePattern> invoke;
                ComPtr<IUIAutomationTogglePattern> toggle;
                ComPtr<IUIAutomationLegacyIAccessiblePattern> legacy;
                auto& hr=job.chevronResult;
                hr=E_NOINTERFACE;
                if(SUCCEEDED(element->GetCurrentPatternAs(UIA_InvokePatternId,IID_PPV_ARGS(invoke.GetAddressOf()))) &&
                   invoke && !job.cancelled) hr=invoke->Invoke();
                else if(SUCCEEDED(element->GetCurrentPatternAs(UIA_TogglePatternId,IID_PPV_ARGS(toggle.GetAddressOf()))) &&
                        toggle && !job.cancelled) hr=toggle->Toggle();
                else if(SUCCEEDED(element->GetCurrentPatternAs(UIA_LegacyIAccessiblePatternId,
                        IID_PPV_ARGS(legacy.GetAddressOf()))) && legacy && !job.cancelled) hr=legacy->DoDefaultAction();
                if(SUCCEEDED(hr)) {
                    job.expansion="chevron";
                    // Do not race XAML by showing a half-created window.
                    for(int i=0;i<32;++i) {
                        Sleep(15);
                        w=overflowWindow(shell);
                        if(w && IsWindowVisible(w)) break;
                    }
                    if(w) job.openedFlyout=w;
                    else job.expansion="chevron-timeout";
                } else job.expansion="chevron-failed";
            }
        }
        if(!w) {if(!job.chevron || job.chevron->shell!=shell) job.expansion="no-flyout";return false;}
        if(job.cancelled) return false;
        if(!IsWindowVisible(w)) {
            if(job.context) {
                job.stage="clip";
                if(!clip.apply(w,shell)) {job.expansion="clip-failed";return false;}
                job.masked=true;
            }
            if(job.cancelled || !liveOwner(w,shell) || !ShowWindowAsync(w,SW_SHOWNOACTIVATE)) {
                job.expansion="show-failed";return false;
            }
            job.openedFlyout=w;
            job.expansion=job.masked?"masked":"show";
        }
        return !job.cancelled;
    }
};
// On a fresh Explorer session the overflow HWND may not exist yet. After
// hiding the taskbar its accessibility tree can be empty, so cache the
// chevron and collect the first grid while the bar is still accessible.
std::vector<Button> prepareButtons(Job& job) {
    auto list=buttons(job);
    job.accessible=list.size();
    if(job.cancelled || overflowWindow(explorerPid())) {
        job.expansion="existing";
        return list;
    }
    FlyoutSession session{job};
    if(session.open()) {
        for(int pass=0;pass<5 && !job.cancelled;++pass) {
            Sleep(pass?45:25);
            if(!IsWindowVisible(overflowWindow(explorerPid()))) continue;
            auto grid=buttons(job,true);
            job.expandedButtons=grid.size();
            if(grid.empty()) continue;
            for(auto& button:grid) list.push_back(std::move(button));
            break;
        }
    }
    return list;
}
// Hash the actual imagery in the worker, not the transient HICON value.
// Reuse the texture when Explorer replaces a handle with identical pixels.
unsigned long long fingerprint(HICON icon) {
    ICONINFO info{};
    if(!icon || !GetIconInfo(icon,&info)) return 0;
    unsigned long long result=14695981039346656037ULL;
    for(HBITMAP bitmap:{info.hbmColor,info.hbmMask}) {
        if(!bitmap) continue;
        BITMAP bm{};
        unsigned char bytes[65536];
        if(!GetObjectW(bitmap,sizeof(bm),&bm) || bm.bmHeight<=0 || bm.bmWidthBytes<=0 ||
           bm.bmHeight>65536/bm.bmWidthBytes) result=0;
        else if(result) {
            const LONG len=bm.bmHeight*bm.bmWidthBytes;
            if(GetBitmapBits(bitmap,len,bytes)!=len) result=0;
            else {
                result=(result^bm.bmWidth)*1099511628211ULL;
                for(LONG n=0;n<len;++n) result=(result^bytes[n])*1099511628211ULL;
            }
        }
        DeleteObject(bitmap);
    }
    return result;
}
std::shared_ptr<Endpoint> retain(const Button& button) {
    auto link=std::make_shared<Endpoint>();
    link->shell=explorerPid();
    link->name=button.name;link->overflow=button.overflow;
    if(!link->shell || FAILED(CoCreateInstance(CLSID_StdGlobalInterfaceTable,nullptr,CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(link->table.GetAddressOf()))) ||
        FAILED(link->table->RegisterInterfaceInGlobal(button.element.Get(),__uuidof(IUIAutomationElement),
            &link->cookie))) return {};
    return link;
}
ComPtr<IUIAutomationElement> resolve(const Item& item,bool unique) {
    auto& link=item.endpoint;
    if(!link || explorerPid()!=link->shell) return {};
    ComPtr<IUIAutomationElement> button;
    if(FAILED(link->table->GetInterfaceFromGlobal(link->cookie,IID_PPV_ARGS(button.GetAddressOf()))) || !button) return {};
    int owner{};
    BSTR name{};
    if(FAILED(button->get_CurrentProcessId(&owner)) || DWORD(owner)!=link->shell ||
       FAILED(button->get_CurrentName(&name)) || !name) return {};
    const auto current=clean(name);
    SysFreeString(name);
    if(!sameLabel(link->name,current,identity(item),unique)) return {};
    return button;
}
void supplement(Job& job,lookup::Processes& running,const std::vector<Button>& list) {
    // The accessible tree sometimes exposes a live icon missing from the
    // notification snapshot. Keep its exact button name for the action.
    job.accessible=list.size();
    for(const auto& button:list) {
        if(job.cancelled) break;
        if(uniqueIndex(list,button.name)<0) continue;
        const auto brand=product(button.name);
        auto exists=[&](const Item& i){
            return !_wcsicmp(i.name.c_str(),button.name.c_str()) ||
                   (brand!=Product::Unknown && identity(i)==brand);
        };
        auto match=std::find_if(job.items.begin(),job.items.end(),exists);
        if(match!=job.items.end()) {
            if(std::count_if(job.items.begin(),job.items.end(),exists)==1 &&
               (brand==Product::Unknown || uniqueProduct(list,brand)>=0))
                match->endpoint=retain(button);
            continue;
        }
        Item item{};
        item.endpoint=retain(button);
        item.name=button.name;
        item.supplemental=true;
        // Only link a unique accessible product to a unique matching running
        // executable. Several instances remain accessibility-only.
        if(brand!=Product::Unknown && uniqueProduct(list,brand)>=0) {
            if(running.empty()) EnumWindows(lookup::collect,reinterpret_cast<LPARAM>(&running));
            DWORD pid{};
            bool matched=false;
            for(const auto& [id,processInfo]:running) {
                if(product(processInfo.image,true)!=brand) continue;
                matched=true;
                if(pid) {pid=0;break;}
                pid=id;
            }
            // Explorer may keep a named button after a process has exited.
            if(!matched && !running.empty()) continue;
            if(!lookup::attachHost(item,running,brand) && pid) {
                item.pid=pid;
                item.image=running.at(pid).image;
            }
            if(item.pid) {
                SHFILEINFOW info{};
                if(SHGetFileInfoW(item.image.c_str(),0,&info,sizeof(info),SHGFI_ICON|SHGFI_LARGEICON))
                    item.takeIcon(info.hIcon,IconSource::File);
            }
        }
        job.items.push_back(std::move(item));
    }
}
bool invokeButton(Job& job,ComPtr<IUIAutomationElement> button) {
        if(!button || job.cancelled) return false;
        auto signalDevice=[&] {
            if(!job.device.processes.empty()) job.deviceRequest=GetTickCount64();
            return !job.cancelled;
        };
        if(job.context) {
            ComPtr<IUIAutomationElement3> element;
            job.method="context";
            job.menuResult=button.As(&element);
            if(FAILED(job.menuResult) || job.cancelled) return false;
            job.stage="shell-request";
            if(!signalDevice()) return false;
            job.requested=true;
#ifdef GRAPHITE_SHELL_TEST
            if(job.testContext) job.menuResult=job.testContext();
            else
#endif
            job.menuResult=element->ShowContextMenu();
            return job.menuResult==S_OK;
        }
        auto legacy=[&]{
            job.method="default";
            ComPtr<IUIAutomationLegacyIAccessiblePattern> pattern;
            return SUCCEEDED(button->GetCurrentPatternAs(UIA_LegacyIAccessiblePatternId,IID_PPV_ARGS(pattern.GetAddressOf())))
                && pattern && signalDevice() && pattern->DoDefaultAction()==S_OK;
        };
        if(job.twice && legacy()) return true;
        job.method="invoke";
        ComPtr<IUIAutomationInvokePattern> invoke;
        if(SUCCEEDED(button->GetCurrentPatternAs(UIA_InvokePatternId,IID_PPV_ARGS(invoke.GetAddressOf())))
            && invoke && signalDevice() && invoke->Invoke()==S_OK) return true;
        if(!job.twice && legacy()) return true;
        return false;
}
// GUID-based registry entries do not contain the callback window. Reconcile
// with a new shell snapshot on demand, without changing the UI's item in place.
Item registration(Job& job) {
    const auto& original=job.target;
    if(!job.context || original.owner || !original.supplemental || job.cancelled) return original;
    job.stage="registration";
    auto live=snapshot(job.com);
    const auto brand=identity(original);
    const Item* result=nullptr;
    for(const auto& item:live) {
        if(!liveOwner(item.owner,item.pid)) continue;
        if(original.guid!=GUID_NULL) {
            if(original.guid!=item.guid) continue;
        } else {
            if(!job.allowAlias || identity(item)!=brand || job.ambiguous) continue;
            if(original.pid && original.pid!=item.pid) continue;
        }
        if(!original.image.empty() && _wcsicmp(original.image.c_str(),frames::pathOf(item.pid).c_str())) continue;
        if(result) return original;
        result=&item;
    }
    if(!result) return original;
    job.rebound=true;
    return *result;
}

// A context menu can belong to a renderer (for example steamwebhelper).
// Only include descendants with a matching installation path. Recheck the
// image before accepting a child HWND, since Windows can reuse process IDs.
struct MenuWatch {
    Job& job;
    std::map<DWORD,std::wstring> allowed;
    RECT anchor{};
    bool anchored{};
    MenuWatch(Job& request,const Item& t):job(request) {
        if(!job.context || !t.pid) return;
        job.stage="identify";
        const auto image=frames::pathOf(t.pid);
        if(!image.empty()) allowed=frames::family(t,image);
        else allowed.emplace(t.pid,image);
        for(const auto& entry:allowed) job.menus.processes.push_back(entry.first);
        anchored=lookup::iconBounds(t,anchor);
        if(anchored) job.menus.anchor=anchor;
        probeMenu(job.menus,job.point,&job.menus.previous);
        job.armed=true;
    }
    bool observed(ULONGLONG wait) {
        if(!job.context || allowed.empty()) return false;
        const auto end=std::min(GetTickCount64()+wait,job.started+Job::menuBudget-100);
        do {
            if(job.cancelled) return false;
            HWND w=probeMenu(job.menus,job.point);
            if(!w && anchored && !EqualRect(&anchor,&job.menus.anchor)) {
                auto updated=job.menus;
                updated.anchor=anchor;
                w=probeMenu(updated,job.point);
            }
            DWORD pid=process(w);
            if(!pid) {
                GUITHREADINFO info{sizeof(info)};
                if(GetGUIThreadInfo(0,&info) && (info.flags&GUI_INMENUMODE))
                    pid=process(info.hwndMenuOwner);
            }
            if(pid && allowed.contains(pid) && (pid==job.resolvedPid ||
               !_wcsicmp(frames::pathOf(pid).c_str(),allowed.at(pid).c_str()))) {
                job.popup=w;job.menuPid=pid;
                return true;
            }
            if(GetTickCount64()>=end) break;
            Sleep(35);
        } while(true);
        return false;
    }
};

// A label can change between scans. Use the actual Explorer icon rectangle
// only when it points to one shell button and does not contradict its product.
int matchButton(Job& job,const std::vector<Button>& list,const MenuWatch& watch) {
    auto key=identity(job.target);
    int index=uniqueIndex(list,job.target.name);
    if(index>=0) return index;
    if(job.allowAlias) {
        index=uniqueProduct(list,key);
        if(index>=0) {job.aliasMatch=true;return index;}
    }
    if(!watch.anchored) return -1;
    const RECT& r=watch.anchor;
    POINT center{r.left+(r.right-r.left)/2,r.top+(r.bottom-r.top)/2};
    for(int i=0;i<static_cast<int>(list.size());++i) {
        RECT bounds{};
        const auto label=product(list[i].name);
        if(key!=Product::Unknown && label!=Product::Unknown && label!=key) continue;
        if(FAILED(list[i].element->get_CurrentBoundingRectangle(&bounds)) ||
           !PtInRect(&bounds,center) || bounds.right-bounds.left>4*(r.right-r.left) ||
           bounds.bottom-bounds.top>4*(r.bottom-r.top)) continue;
        if(index>=0) return -1;
        index=i;
    }
    job.boundsMatch=index>=0;
    return index;
}

bool activate(Job& job) {
    const auto t=registration(job);
    job.resolvedPid=t.pid;job.resolvedId=t.id;job.route=handlerName(handler(t.owner,t.id));
    if(t.owner && !liveOwner(t.owner,t.pid)) {job.method="owner-changed";return false;}
    if(!job.context && steam::open(job)) return true;
    if(!job.context && identity(t)==Product::Discord && t.pid && !job.ambiguous && job.allowAlias) {
        auto image=frames::pathOf(t.pid);
        if(discord::eligible(job,image)) return discord::open(job,frames::family(t,image));
    }
    MenuWatch watch(job,t);
    auto stopped=[&] {
        return job.cancelled || (job.context && GetTickCount64()>=job.started+Job::menuBudget-100) ||
               (t.owner && !liveOwner(t.owner,t.pid));
    };
    if(stopped()) return false;
    if(watch.observed(0)) {job.method="existing-menu";return true;}
    if(t.owner && handler(t.owner,t.id)!=Handler::Other) {
        job.stage="native";
        if(job.context) job.foregroundGranted=AllowSetForegroundWindow(t.pid)!=FALSE;
        auto origin=contextPoint(job,handler(t.owner,t.id));
        if(job.context) job.requested=true;
        job.nativeSent=dispatch(t.owner,t.pid,t.id,origin,job.context,job.twice);
        if(!job.nativeSent) job.postError=GetLastError();
        else {
            job.method="native-posted";
            if(!job.context) return true;
            job.stage="wait-native";
            if(watch.observed(850)) {job.method="native-menu";return true;}
            job.method="native-unconfirmed";
        }
    }
    if(!job.ambiguous && !stopped()) {
        auto attempt=[&](ComPtr<IUIAutomationElement> button,bool cached,bool overflow) {
            if(stopped()) return false;
            // A hidden XAML button can accept ShowContextMenu without showing
            // anything. Resolve it again once its actual flyout is visible.
            if(job.context && overflow && !IsWindowVisible(overflowWindow(explorerPid()))) {
                job.deferredHidden=true;
                return false;
            }
            if(job.context) {
                RECT buttonRect{};
                if(SUCCEEDED(button->get_CurrentBoundingRectangle(&buttonRect)) && !IsRectEmpty(&buttonRect)) {
                    watch.anchor=buttonRect;
                    watch.anchored=true;
                    if(!job.providerReady) {
                        job.providerRect=buttonRect;
                        job.providerReady=true;
                    }
                }
            }
            if(watch.observed(0)) {job.method="late-menu";return true;}
            if(cached) job.cachedAttempt=true;
            else job.freshAttempt=true;
            if(!invokeButton(job,button)) return false;
            if(!job.context) return true;
            if(!t.pid) {
                // With no process to observe, let Explorer dispatch the request
                // before releasing a flyout opened by this job.
                if(job.openedFlyout.load()) Sleep(120);
                return true;
            }
            job.stage="wait-shell";
            const bool visible=watch.observed(1050);
            job.method=visible?"shell-menu":"shell-unconfirmed";
            return visible;
        };
        // Steam's button may have been recreated since the last scan.
        // Prefer live UIA for its menu, leaving the left-click route alone.
        const bool freshFirst=job.context && identity(t)==Product::Steam;
        auto useCache=[&] {
            auto link=job.target.endpoint;
            if(!link || stopped()) return false;
            job.stage="cache";
            if(job.context && link->overflow && !IsWindowVisible(overflowWindow(explorerPid()))) {
                job.deferredHidden=true;return false;
            }
            auto cached=resolve(job.target,job.allowAlias);
            return cached && attempt(cached,true,link->overflow);
        };
        if(!freshFirst && useCache()) return true;
        // Never repeat a UIA request already accepted by Explorer.
        if(job.context && job.menuResult==S_OK) return false;
        if(!job.context && !job.twice && frames::restore(job)) return true;
        if(stopped()) return false;
        job.stage="search";
        auto list=buttons(job);
        job.accessible=list.size();
        if(stopped()) return false;
        int index=matchButton(job,list,watch);
        if(index>=0 && attempt(list[index].element,false,list[index].overflow)) return true;
        if(freshFirst && index<0 && useCache()) return true;
        // A GUID-only Electron host may have recreated its icon with a new
        // numeric ID. Fall back to the real shell button, never probe IDs.
        if(job.context && !stopped() && job.menuResult!=S_OK && (!job.nativeSent || t.guidHost || job.deferredHidden)) {
            if(watch.observed(0)) {job.method="late-menu";return true;}
            job.stage="overflow";
            FlyoutSession flyout{job};
            if(flyout.open()) {
                for(int pass=0;pass<5 && !stopped();++pass) {
                    Sleep(pass?55:25);
                    if(stopped()) break;
                    if(!IsWindowVisible(overflowWindow(explorerPid()))) continue;
                    if(job.masked && !mask::clipped(flyout.clip.window)) {
                        job.expansion="clip-lost";break;
                    }
                    auto expanded=buttons(job,true);
                    job.expandedButtons=expanded.size();
                    // A hidden icon can have an empty or stale rectangle until
                    // the grid is laid out. Refresh the worker's local copy.
                    RECT current{};
                    if(!expanded.empty() && lookup::iconBounds(t,current)) {
                        watch.anchor=current;
                        watch.anchored=true;
                    }
                    int slot=matchButton(job,expanded,watch);
                    if(slot<0) continue;
                    // Keep the temporary flyout alive until the provider has
                    // produced its popup. The session only hides our own flyout.
                    if(attempt(expanded[slot].element,false,true)) {
                        if(job.menuResult==S_OK) job.method="overflow-menu";
                        return true;
                    }
                    if(job.menuResult==S_OK) {job.method="overflow-unconfirmed";return false;}
                    if(job.freshAttempt) break;
                }
            }
        }
        if(index<0 && !job.nativeSent && !job.cachedAttempt && !job.freshAttempt) job.method="no-button";
        if(!job.twice) return false;
    }
    return !job.context && !job.cancelled && frames::restore(job);
}
void CALLBACK run(PTP_CALLBACK_INSTANCE,void* context) {
    std::unique_ptr<std::shared_ptr<Job>> holder(static_cast<std::shared_ptr<Job>*>(context));
    auto& job=**holder;
    if(SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))) {
        try {
            if(job.action) job.success=activate(job);
#ifdef GRAPHITE_SHELL_TEST
            else if(job.preparing) {
                job.accessible=prepareButtons(job).size();
                job.success=true;
            }
#endif
            else {
                std::vector<Button> prepared;
                if(job.preparing) prepared=prepareButtons(job);
                job.items=snapshot(job.com);
                job.original=job.items.size();
                if(!job.cancelled && (job.original==0 || job.deep)) {
                    lookup::Processes running;
                    std::vector<lookup::ArtRecord> art;
                    lookup::append(job,running,art);
                    // Resolve duplicates before counting matching UIA buttons.
                    cleanNotifications(job,explorerPid());
                    if(!job.cancelled) {
                        if(prepared.empty()) prepared=buttons(job);
                        supplement(job,running,prepared);
                    }
                    cleanNotifications(job,explorerPid());
                    for(auto& item:job.items) {
                        if(job.cancelled) break;
                        lookup::decorate(item,art,running);
                    }
                }
                else if(!job.cancelled) cleanNotifications(job,explorerPid());
                std::stable_partition(job.items.begin(),job.items.end(),[](auto& item){return item.promoted;});
                for(auto& item:job.items) {
                    if(job.cancelled) break;
                    item.fingerprint=fingerprint(item.icon.get());
                }
                job.success=true;
            }
        } catch(...) { job.success=false; }
        CoUninitialize();
    }
    job.ready=true;
}
} // namespace
void submit(const std::shared_ptr<Job>& job) {
    if(!job->started) job->started=GetTickCount64();
    auto holder=new(std::nothrow) std::shared_ptr<Job>(job);
    if(!holder || !TrySubmitThreadpoolCallback(run,holder,nullptr)) {
        delete holder;
        job->ready=true;
    }
}
}
