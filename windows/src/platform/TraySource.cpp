#include "platform/TraySource.h"
#include "platform/TrayRules.h"
#include <ole2.h>
#include <dwmapi.h>
#include "platform/TrayLookup.h"
#include <UIAutomation.h>
#include <wrl/client.h>
#include <mutex>
#include <new>
#include <cwchar>

namespace tray {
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
// A stale tooltip must never launch a new process or pick an arbitrary window.
bool restore(const Job& job) {
    auto& t=job.target;
    if(!t.pid || job.cancelled || (!t.owner && t.image.empty())) return false;
    HANDLE h=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,t.pid);
    if(!h) return false;
    wchar_t image[2048]{};
    DWORD len=2048;
    bool valid=QueryFullProcessImageNameW(h,0,image,&len)!=FALSE;
    CloseHandle(h);
    if(!valid || (!t.owner && _wcsicmp(image,t.image.c_str()))) return false;
    const auto leaf=wcsrchr(image,L'\\');
    if(leaf && (!_wcsicmp(leaf+1,L"explorer.exe") || !_wcsicmp(leaf+1,L"ApplicationFrameHost.exe"))) return false;
    struct Search {DWORD pid;HWND remembered;HWND frame{};int best{},ties{};} search{t.pid,job.remembered};
    EnumWindows([](HWND w,LPARAM l)->BOOL {
        auto& m=*reinterpret_cast<Search*>(l);
        if(process(w)!=m.pid || GetWindow(w,GW_OWNER) ||
           (GetWindowLongPtrW(w,GWL_EXSTYLE)&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE))) return TRUE;
        DWORD cloaked{};
        if(SUCCEEDED(DwmGetWindowAttribute(w,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked) return TRUE;
        RECT r{};
        if(!GetWindowRect(w,&r) || (!IsIconic(w) && (r.right-r.left<200 || r.bottom-r.top<120))) return TRUE;
        const bool known=w==m.remembered;
        if(!known && !GetWindowTextLengthW(w)) return TRUE;
        int score=known?4:IsWindowVisible(w)?3:(GetWindowLongPtrW(w,GWL_STYLE)&WS_CAPTION)?2:1;
        if(score>m.best) {m.frame=w;m.best=score;m.ties=1;}
        else if(score==m.best) ++m.ties;
        return TRUE;
    },reinterpret_cast<LPARAM>(&search));
    if(search.ties!=1 || job.cancelled || process(search.frame)!=t.pid) return false;
    ShowWindowAsync(search.frame,IsIconic(search.frame)?SW_RESTORE:SW_SHOW);
    for(int i=0;i<24 && !job.cancelled && process(search.frame)==t.pid;++i) {
        if(IsWindowVisible(search.frame) && !IsIconic(search.frame)) {
            SetForegroundWindow(search.frame);
            return true;
        }
        Sleep(10);
    }
    return false;
}
bool activate(const Job& job) {
    if(job.target.owner && process(job.target.owner)!=job.target.pid) return false;
    if(!job.context && restore(job)) return true;
    if(job.ambiguous || job.cancelled) return false;
    auto list=buttons();
    int index=uniqueIndex(list,job.target.name);
    if(job.cancelled) return false;
    if(index>=0) {
        auto& button=list[index].element;
        if(job.context) {
            ComPtr<IUIAutomationElement3> element;
            return SUCCEEDED(button.As(&element)) && !job.cancelled && element->ShowContextMenu()==S_OK;
        }
        auto legacy=[&]{
            ComPtr<IUIAutomationLegacyIAccessiblePattern> pattern;
            return SUCCEEDED(button->GetCurrentPatternAs(UIA_LegacyIAccessiblePatternId,IID_PPV_ARGS(pattern.GetAddressOf())))
                && pattern && !job.cancelled && pattern->DoDefaultAction()==S_OK;
        };
        if(job.twice && legacy()) return true;
        ComPtr<IUIAutomationInvokePattern> invoke;
        if(SUCCEEDED(button->GetCurrentPatternAs(UIA_InvokePatternId,IID_PPV_ARGS(invoke.GetAddressOf())))
            && invoke && !job.cancelled && invoke->Invoke()==S_OK) return true;
        if(!job.twice && legacy()) return true;
    }
    return false;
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
                if(job.items.empty() && !job.cancelled) lookup::append(job);
                std::stable_partition(job.items.begin(),job.items.end(),[](auto& item){return item.promoted;});
                if(job.items.empty() && !job.cancelled) {
                    for(auto& button:buttons()) {
                        Item item;
                        ++job.accessible;
                        item.name=std::move(button.name);
                        job.items.push_back(std::move(item));
                    }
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
    auto holder=new(std::nothrow) std::shared_ptr<Job>(job);
    if(!holder || !TrySubmitThreadpoolCallback(run,holder,nullptr)) {
        delete holder;
        job->ready=true;
    }
}
}
