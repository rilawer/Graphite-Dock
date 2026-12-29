#include "platform/TraySource.h"
#include "platform/TrayRules.h"
#include "platform/TrayFrames.h"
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
        item.icon.reset(CopyIcon(data->icon),[](HICON h){if(h) DestroyIcon(h);});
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
};
std::vector<Button> buttons() {
    std::vector<Button> result;
    auto shell=process(GetShellWindow());
    if(!shell) return {};
    ComPtr<IUIAutomation> automation;
    if(FAILED(CoCreateInstance(__uuidof(CUIAutomation),nullptr,CLSCTX_INPROC_SERVER,
             IID_PPV_ARGS(automation.GetAddressOf())))) return {};
    auto property=[&](PROPERTYID id,LPCWSTR text) {
        ComPtr<IUIAutomationCondition> condition;
        VARIANT value{};
        value.vt=VT_BSTR;
        value.bstrVal=SysAllocString(text);
        if(value.bstrVal) automation->CreatePropertyCondition(id,value,&condition);
        VariantClear(&value);
        return condition;
    };
    auto byId=property(UIA_AutomationIdPropertyId,L"NotifyItemIcon");
    auto byClass=property(UIA_ClassNamePropertyId,L"SystemTray.NotifyIconView");
    auto shortClass=property(UIA_ClassNamePropertyId,L"NotifyIconView");
    ComPtr<IUIAutomationCondition> both;
    if(byClass && shortClass && SUCCEEDED(automation->CreateOrCondition(byClass.Get(),shortClass.Get(),&both)))
        byClass=both;
    ComPtr<IUIAutomationCondition> match;
    if(!byId || !byClass || FAILED(automation->CreateOrCondition(byId.Get(),byClass.Get(),&match)))
        return {};
    for(auto cls:{L"Shell_TrayWnd",L"TopLevelWindowForOverflowXamlIsland",L"NotifyIconOverflowWindow"}) {
        HWND root=FindWindowW(cls,nullptr);
        if(process(root)!=shell) continue;
        ComPtr<IUIAutomationElement> node;
        if(FAILED(automation->ElementFromHandle(root,&node)) || !node) continue;
        ComPtr<IUIAutomationElementArray> list;
        if(FAILED(node->FindAll(TreeScope_Descendants,match.Get(),&list)) || !list) continue;
        int n{};
        list->get_Length(&n);
        for(int i=0;i<n;++i) {
            ComPtr<IUIAutomationElement> entry;
            if(FAILED(list->GetElement(i,&entry)) || !entry) continue;
            BSTR text{};
            if(FAILED(entry->get_CurrentName(&text)) || !text) continue;
            auto name=clean(text);
            SysFreeString(text);
            if(!name.empty() && name!=L"Graphite Dock")
                result.push_back({std::move(name),std::move(entry)});
        }
    }
    return result;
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
    link->shell=process(GetShellWindow());
    link->name=button.name;
    if(!link->shell || FAILED(CoCreateInstance(CLSID_StdGlobalInterfaceTable,nullptr,CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(link->table.GetAddressOf()))) ||
        FAILED(link->table->RegisterInterfaceInGlobal(button.element.Get(),__uuidof(IUIAutomationElement),
            &link->cookie))) return {};
    return link;
}
ComPtr<IUIAutomationElement> resolve(const Item& item) {
    auto& link=item.endpoint;
    if(!link || process(GetShellWindow())!=link->shell) return {};
    ComPtr<IUIAutomationElement> button;
    if(FAILED(link->table->GetInterfaceFromGlobal(link->cookie,IID_PPV_ARGS(button.GetAddressOf()))) || !button) return {};
    int owner{};
    BSTR name{};
    if(FAILED(button->get_CurrentProcessId(&owner)) || DWORD(owner)!=link->shell ||
       FAILED(button->get_CurrentName(&name)) || !name) return {};
    const auto current=clean(name);
    SysFreeString(name);
    if(current!=link->name) return {};
    return button;
}
void supplement(Job& job,lookup::Processes& running) {
    // The accessible tree sometimes exposes a live icon missing from the
    // notification snapshot. Keep its exact button name for the action.
    auto list=buttons();
    job.accessible=list.size();
    for(const auto& button:list) {
        if(job.cancelled) break;
        if(uniqueIndex(list,button.name)<0) continue;
        const auto brand=product(button.name);
        auto exists=[&](const Item& i){
            return !_wcsicmp(i.name.c_str(),button.name.c_str()) ||
                   (brand!=Product::Unknown && (product(i.name)==brand || product(i.image,true)==brand));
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
            if(pid) {
                item.pid=pid;
                // Qt assigns ID zero to a dedicated message window. Only
                // attach if the shell confirms one unique live notification.
                for(HWND w:running.at(pid).windows) {
                    if(handler(w,0)!=Handler::Qt || !liveOwner(w,pid)) continue;
                    NOTIFYICONIDENTIFIER ref{};
                    ref.cbSize=sizeof(ref);ref.hWnd=w;
                    RECT bounds{};
                    if(FAILED(Shell_NotifyIconGetRect(&ref,&bounds))) continue;
                    if(item.owner) {item.owner=nullptr;break;}
                    item.owner=w;
                }
                item.image=running.at(pid).image;
                SHFILEINFOW info{};
                if(SHGetFileInfoW(item.image.c_str(),0,&info,sizeof(info),SHGFI_ICON|SHGFI_LARGEICON))
                    item.icon.reset(info.hIcon,DestroyIcon);
            }
        }
        job.items.push_back(std::move(item));
    }
}
bool invokeButton(Job& job,ComPtr<IUIAutomationElement> button) {
        if(!button || job.cancelled) return false;
        if(job.context) {
            ComPtr<IUIAutomationElement3> element;
            job.method="context";
            return SUCCEEDED(button.As(&element)) && !job.cancelled && element->ShowContextMenu()==S_OK;
        }
        auto legacy=[&]{
            job.method="default";
            ComPtr<IUIAutomationLegacyIAccessiblePattern> pattern;
            return SUCCEEDED(button->GetCurrentPatternAs(UIA_LegacyIAccessiblePatternId,IID_PPV_ARGS(pattern.GetAddressOf())))
                && pattern && !job.cancelled && pattern->DoDefaultAction()==S_OK;
        };
        if(job.twice && legacy()) return true;
        job.method="invoke";
        ComPtr<IUIAutomationInvokePattern> invoke;
        if(SUCCEEDED(button->GetCurrentPatternAs(UIA_InvokePatternId,IID_PPV_ARGS(invoke.GetAddressOf())))
            && invoke && !job.cancelled && invoke->Invoke()==S_OK) return true;
        if(!job.twice && legacy()) return true;
        return false;
}
// A posted message is not proof of a menu. Wait on the worker, never in
// the dock's message loop. A cancelled gesture must not start another action.
bool observed(Job& job,ULONGLONG wait) {
    if(!job.context || !job.target.pid) return true;
    const auto end=std::min(GetTickCount64()+wait,job.started+1400ULL);
    do {
        if(job.cancelled) return false;
        job.popup=findMenu(job.target.pid,job.point);
        if(job.popup || modalOwner(job.target.pid)) return true;
        if(GetTickCount64()>=end) break;
        Sleep(25);
    } while(true);
    return false;
}

bool activate(Job& job) {
    auto& t=job.target;
    if(t.owner && !liveOwner(t.owner,t.pid)) return false;
    if(job.context && t.pid && !job.cancelled) {
        if(observed(job,0)) {job.method="existing-menu";return true;}
        if(t.owner) AllowSetForegroundWindow(t.pid);
    }
    if(!job.cancelled && t.owner && dispatch(t.owner,t.pid,t.id,job.point,job.context,job.twice)) {
        job.method="native-posted";
        if(!job.context) return true;
        if(observed(job,475)) {job.method="native-menu";return true;}
        job.method="native-unconfirmed";
    }
    if(!job.ambiguous && !job.cancelled) {
        auto attempt=[&](ComPtr<IUIAutomationElement> button) {
            if(job.context && t.pid && observed(job,0)) return true;
            if(!invokeButton(job,button)) return false;
            if(!job.context || !t.pid) return true;
            const bool visible=observed(job,525);
            job.method=visible?"shell-menu":"shell-unconfirmed";
            return visible;
        };
        auto cached=resolve(t);
        if(cached && attempt(cached)) return true;
        // Never repeat a UIA request already accepted by Explorer.
        if(job.context && std::string_view(job.method)=="shell-unconfirmed") return false;
        if(!job.context && !job.twice && frames::restore(job)) return true;
        if(job.cancelled) return false;
        auto list=buttons();
        int index=uniqueIndex(list,t.name);
        if(index<0 && job.allowAlias) index=uniqueProduct(list,product(t.name));
        if(index>=0 && attempt(list[index].element)) return true;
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
            else {
                job.items=snapshot(job.com);
                job.original=job.items.size();
                if(!job.cancelled && (job.original==0 || job.deep)) {
                    lookup::Processes running;
                    lookup::append(job,running);
                    if(!job.cancelled) supplement(job,running);
                }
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
