#pragma once
#include <windows.h>
#include <memory>
#include <atomic>
#include <vector>
#include <string>

namespace tray {
struct Item {
    std::wstring name,image;
    std::shared_ptr<HICON__> icon;
    HWND owner{};
    DWORD pid{};
    UINT id{};
    GUID guid{};
    bool promoted{};
};
struct Job {
    std::atomic<bool> cancelled{},ready{};
    bool action{},context{},success{},twice{};
    HRESULT com=E_PENDING;
    LONG registry=-1;
    unsigned keys{},matches{},probes{};
    size_t original{},accessible{};
    Item target;
    HWND remembered{};
    ULONGLONG started{};
    bool ambiguous{};
    std::vector<Item> items;
};
// A blocked shell extension must never stall painting or taskbar recovery.
void submit(const std::shared_ptr<Job>& job);
}
