#include "ActivationService.h"
#include "ActivationRules.h"
#include <shellapi.h>
#include <dwmapi.h>
#include <tlhelp32.h>
#include <objbase.h>
#include <condition_variable>
#include <cwchar>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

namespace activation {
namespace {
std::thread worker;
std::mutex guard;
std::condition_variable ready;
std::deque<Request> requests;
bool stopping = true;

bool sameImage(DWORD pid, const std::wstring& expected) {
    std::vector<wchar_t> path(32768);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    DWORD size = static_cast<DWORD>(path.size());
    const BOOL ok = QueryFullProcessImageNameW(process, 0, path.data(), &size);
    CloseHandle(process);
    return ok && CompareStringOrdinal(path.data(), static_cast<int>(size),
        expected.c_str(), -1, TRUE) == CSTR_EQUAL;
}

struct Search {
    const Request& request;
    std::unordered_set<DWORD> pids;
    bool telegram{};
    HWND best{};
    DWORD pid{};
    int rank{};
};

BOOL CALLBACK visit(HWND window, LPARAM data) {
    auto& search = *reinterpret_cast<Search*>(data);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!search.pids.contains(pid) || GetWindow(window, GW_OWNER)) return TRUE;
    const auto style = GetWindowLongPtrW(window, GWL_STYLE);
    const auto ex = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if ((style & WS_CHILD) || (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE))) return TRUE;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
        return TRUE;
    RECT rect{};
    if (!GetWindowRect(window, &rect)) return TRUE;
    const bool minimized = IsIconic(window) != FALSE;
    const bool mainFrame = minimized || (rect.right - rect.left >= 200 && rect.bottom - rect.top >= 120);
    const bool known = search.request.previous == window && search.request.previousPid == pid;
    wchar_t cls[128]{}, title[256]{};
    GetClassNameW(window, cls, 128);
    GetWindowTextW(window, title, 256);
    const bool telegramFrame = search.telegram && _wcsnicmp(cls, L"Qt", 2) == 0 &&
        wcsstr(cls, L"QWindow") && (wcsstr(title, L"Telegram") || (style & WS_THICKFRAME));
    const int rank = priority({true, mainFrame, IsWindowVisible(window) != FALSE || minimized,
                              known, telegramFrame});
    if (rank > search.rank) {
        search.rank = rank;
        search.best = window;
        search.pid = pid;
    }
    return TRUE;
}

bool stillOwned(HWND hwnd, DWORD pid) {
    DWORD owner = 0;
    return GetWindowThreadProcessId(hwnd, &owner) && owner == pid;
}

Result activate(const Request& request) {
    const std::filesystem::path target(request.executable);
    const auto filename = target.filename().wstring();
    const bool telegram = _wcsicmp(filename.c_str(), L"Telegram.exe") == 0;
    if (!request.newWindow && target.is_absolute() && (telegram || request.previous)) {
        Search search{request, {}, telegram};
        if (request.previous && stillOwned(request.previous, request.previousPid) &&
            sameImage(request.previousPid, request.executable)) {
            search.pids.insert(request.previousPid);
            visit(request.previous, reinterpret_cast<LPARAM>(&search));
        }
        // A dock started after Telegram has no previous window to remember.
        if (!search.best && telegram) {
            HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snapshot != INVALID_HANDLE_VALUE) {
                PROCESSENTRY32W entry{};
                entry.dwSize = sizeof(entry);
                if (Process32FirstW(snapshot, &entry)) {
                    do {
                        if (_wcsicmp(entry.szExeFile, filename.c_str()) == 0 &&
                            sameImage(entry.th32ProcessID, request.executable))
                            search.pids.insert(entry.th32ProcessID);
                    } while (Process32NextW(snapshot, &entry));
                }
                CloseHandle(snapshot);
            }
            if (!search.pids.empty()) EnumWindows(visit, reinterpret_cast<LPARAM>(&search));
        }
        HWND window = search.best;
        if (window && stillOwned(window, search.pid) && sameImage(search.pid, request.executable)) {
            ShowWindowAsync(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
            // Wait off the UI thread. A queued show is not proof of visibility.
            for (int i = 0; i < 30 && stillOwned(window, search.pid); ++i) {
                if (IsWindowVisible(window) && !IsIconic(window)) {
                    SetForegroundWindow(window);
                    return Result::Restored;
                }
                Sleep(10);
            }
            if (stillOwned(window, search.pid)) return Result::Unresponsive;
        }
    }
    // Preserve the original shortcut, its arguments and its working directory.
    if (request.launchPath.empty()) return Result::Failed;
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    info.lpVerb = L"open";
    info.lpFile = request.launchPath.c_str();
    if(request.newWindow && target.is_absolute()) {
        if(!_wcsicmp(filename.c_str(),L"firefox.exe")) {
            info.lpFile=request.executable.c_str();info.lpParameters=L"-new-window about:blank";
        } else if(!_wcsicmp(filename.c_str(),L"chrome.exe") || !_wcsicmp(filename.c_str(),L"msedge.exe") ||
                  !_wcsicmp(filename.c_str(),L"brave.exe")) {
            info.lpFile=request.executable.c_str();info.lpParameters=L"--new-window";
        } else if(!_wcsicmp(filename.c_str(),L"explorer.exe")) {
            info.lpFile=request.executable.c_str();info.lpParameters=L"/n";
        }
    }
    info.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&info) ? Result::Launched : Result::Failed;
}

void run(HWND owner) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    for (;;) {
        Request request{};
        {
            std::unique_lock lock(guard);
            ready.wait(lock, [] { return stopping || !requests.empty(); });
            if (stopping) break;
            request = std::move(requests.front());
            requests.pop_front();
        }
        Result result = Result::Failed;
        try { result = activate(request); } catch (...) {}
        std::lock_guard lock(guard);
        if (!stopping) PostMessageW(owner, completed, static_cast<WPARAM>(request.id),
                                    static_cast<LPARAM>(result));
    }
    if (SUCCEEDED(com)) CoUninitialize();
}
}

bool start(HWND owner) noexcept {
    std::lock_guard lock(guard);
    if (worker.joinable()) return true;
    stopping = false;
    try { worker = std::thread(run, owner); }
    catch (...) { stopping = true; return false; }
    return true;
}
bool enqueue(Request request) {
    std::lock_guard lock(guard);
    if (stopping) return false;
    requests.push_back(std::move(request));
    ready.notify_one();
    return true;
}
void stop() {
    {
        std::lock_guard lock(guard);
        stopping = true;
        requests.clear();
    }
    ready.notify_one();
    if (worker.joinable()) worker.join();
}
}
