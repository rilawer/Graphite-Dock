#pragma once
#include <windows.h>
#include <memory>
#include <atomic>
#include <vector>
#include <string>

namespace tray {
struct Endpoint;
struct Item {
    std::shared_ptr<Endpoint> endpoint;
    std::wstring name,image;
    std::shared_ptr<HICON__> icon;
    HWND owner{};
    DWORD pid{};
    UINT id{};
    GUID guid{};
    bool promoted{},self{},supplemental{};
    unsigned long long fingerprint{};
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
    unsigned keys{},matches{},probes{};
    size_t original{},accessible{};
    Item target;
    POINT point{};
    HWND remembered{},popup{};
    DWORD menuPid{},postError{},resolvedPid{};
    UINT resolvedId{};
    const char* route="shell";
    bool rebound{};
    MenuTargets menus;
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
