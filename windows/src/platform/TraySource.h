#pragma once
#include <windows.h>
#include <cwchar>
#include <memory>
#include <atomic>
#include <vector>
#include <string>

namespace tray {
#ifdef GRAPHITE_SHELL_TEST
inline std::atomic<HWND> testFlyout{},testTaskbar{};
#endif
inline DWORD explorerPid() {
#ifdef GRAPHITE_SHELL_TEST
    return GetCurrentProcessId();
#else
    DWORD pid{};
    if(auto w=GetShellWindow()) GetWindowThreadProcessId(w,&pid);
    return pid;
#endif
}
struct Endpoint;
enum class IconSource { None, File, Snapshot, Live };
struct Item {
    std::shared_ptr<Endpoint> endpoint;
    std::wstring name,image;
    std::shared_ptr<HICON__> icon;
    HWND owner{};
    DWORD pid{};
    UINT id{};
    GUID guid{};
    bool promoted{},self{},supplemental{},guidHost{};
    unsigned long long fingerprint{};
    IconSource source{};
    void takeIcon(HICON h,IconSource from) {
        if(!h) return;
        icon.reset(h,DestroyIcon);source=from;
    }
    void preferIcon(const Item& other) {
        if(!other.icon || (icon && source>=other.source)) return;
        icon=other.icon;source=other.source;fingerprint=other.fingerprint;
    }
};
struct MenuTargets {
    std::vector<DWORD> processes;
    std::vector<HWND> previous;
    RECT anchor{};
};
struct Job {
    std::atomic<bool> cancelled{},ready{};
    bool action{},context{},success{},twice{};
    HRESULT com=E_PENDING;
    LONG registry=-1;
    unsigned keys{},matches{},probes{},filtered{},merged{};
    size_t original{},accessible{};
    Item target;
    std::shared_ptr<Endpoint> chevron;
    size_t bridges{},overflowButtons{},expandedButtons{};
    bool preparing{},masked{};
    RECT cell{};
    int menuGap{};
    // UI thread owns the early match. Worker publishes the actual provider
    // rectangle once, before a potentially blocking ShowContextMenu call.
    HWND earlyPopup{};
    DWORD earlyPid{};
    bool earlyMoved{};
    std::atomic<bool> requested{},providerReady{};
    RECT providerRect{};
    HRESULT chevronResult=E_PENDING;
    const char* expansion="none";
    std::atomic<HWND> openedFlyout{};
    void dismissFlyout() {
        HWND w=openedFlyout.exchange(nullptr);
        if(!w) return;
        DWORD pid{};
        const DWORD shell=explorerPid();
        GetWindowThreadProcessId(w,&pid);
        wchar_t cls[96]{};
        if(shell && shell==pid && GetClassNameW(w,cls,96) &&
           (!wcscmp(cls,L"TopLevelWindowForOverflowXamlIsland") || !wcscmp(cls,L"NotifyIconOverflowWindow")))
            ShowWindowAsync(w,SW_HIDE);
    }
    POINT point{};
    HWND remembered{},popup{};
    DWORD menuPid{},postError{},resolvedPid{};
    UINT resolvedId{};
    const char* route="shell";
    bool rebound{},deferredHidden{};
#ifdef GRAPHITE_SHELL_TEST
    HRESULT (*testContext)(){};
#endif
    MenuTargets menus;
    MenuTargets device;
    std::atomic<ULONGLONG> deviceRequest{};
    // Only the UI thread reads/writes devicePopup and deviceMoved.
    HWND devicePopup{};
    bool deviceMoved{};
    std::atomic<bool> armed{}; // publishes immutable menu targets to the UI timeout path
    HRESULT menuResult=E_PENDING;
    bool foregroundGranted{},nativeSent{},cachedAttempt{},freshAttempt{},aliasMatch{},boundsMatch{};
    std::atomic<const char*> stage{"queued"};
    static constexpr ULONGLONG menuBudget=2400;
    ULONGLONG started{};
    const char* method="unavailable";
    bool ambiguous{},allowAlias{},deep{};
    std::vector<Item> items;
};
// A blocked shell extension must never stall painting or taskbar recovery.
void submit(const std::shared_ptr<Job>& job);
}
