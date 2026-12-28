#pragma once
#include <windows.h>
#include <string>
#include <cstdint>

namespace activation {
struct Request {
    std::uint64_t id;
    std::wstring launchPath;
    std::wstring executable;
    HWND previous;
    DWORD previousPid;
    bool newWindow{};
};
enum class Result : LPARAM { Restored, Launched, Failed, Unresponsive };
constexpr UINT completed = WM_APP + 0x47;
bool start(HWND owner) noexcept;
bool enqueue(Request request);
void stop();
}
