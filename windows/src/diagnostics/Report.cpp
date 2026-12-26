#include "Report.h"
#include "GraphiteVersion.h"
#include "settings/Config.h"
#include <commdlg.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <iomanip>
#include <sstream>
#include <atomic>

namespace diagnostics {
namespace {
// Read and updated on the dock UI thread only.
Frames frames;
std::atomic<std::uint64_t> scans{};
bool eventMode{};
struct Baseline {
    double elapsed{}, cpu{};
    std::uint64_t frames{}, scans{};
    DWORD gdi{}, user{};
    bool cpuValid{};
};
Baseline previous;
const auto started = Clock::now();
constexpr auto title = L"Graphite Dock  " GRAPHITE_VERSION_W L"  —  Диагностика";

double seconds(FILETIME value) {
    ULARGE_INTEGER ticks{};
    ticks.LowPart = value.dwLowDateTime;
    ticks.HighPart = value.dwHighDateTime;
    return static_cast<double>(ticks.QuadPart) / 1e7;
}

DWORD threads() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    DWORD result = 0;
    if (Thread32First(snapshot, &entry)) {
        do {
            if (entry.th32OwnerProcessID == GetCurrentProcessId()) ++result;
            entry.dwSize = sizeof(entry);
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return result;
}

std::wstring snapshotText(std::size_t items, std::size_t cached) {
    const auto now = Clock::now();
    const double uptime = std::chrono::duration<double>(now - started).count();
    std::wostringstream out;
    out << title << L"\r\n\r\nВремя работы, с    " << static_cast<long long>(uptime)
        << std::fixed << std::setprecision(2);
    HANDLE process = GetCurrentProcess();
    FILETIME creation{}, exitTime{}, kernel{}, user{};
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    const bool valid = GetProcessTimes(process, &creation, &exitTime, &kernel, &user) != FALSE;
    const Baseline sample{uptime, seconds(kernel)+seconds(user), frames.count,
        scans.load(std::memory_order_relaxed), GetGuiResources(process, GR_GDIOBJECTS),
        GetGuiResources(process, GR_USEROBJECTS), valid};
    if (valid &&
        uptime > 0 && system.dwNumberOfProcessors) {
        out << L"\r\nCPU в среднем с запуска    "
            << 100.0 * (seconds(kernel) + seconds(user)) / (uptime * system.dwNumberOfProcessors) << L"%";
    }
    PROCESS_MEMORY_COUNTERS_EX memory{};
    if (GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory))) {
        out << L"\r\nРабочий набор / пик, МиБ    " << static_cast<double>(memory.WorkingSetSize) / 1048576.0
            << L" / " << static_cast<double>(memory.PeakWorkingSetSize) / 1048576.0
            << L"\r\nЧастная выделенная память, МиБ    " << static_cast<double>(memory.PrivateUsage) / 1048576.0;
    }
    if (const auto n = threads()) out << L"\r\nПотоки    " << n;
    out << L"\r\nОбъекты GDI / USER    " << sample.gdi
        << L" / " << sample.user
        << L"\r\nЭлементы дока / записи кэша иконок    " << items << L" / " << cached
        << L"\r\n\r\nКадры за последнюю секунду    " << frames.lastSecond(now)
        << L"\r\nВсего отрисовано    " << frames.count
        << L"\r\nСреднее время отрисовки, мс    " << frames.mean()
        << L"\r\nОшибки отрисовки и вывода    " << frames.failures
        << L"\r\nВремя отрисовки P95, мс    " << frames.percentile95()
        << L"\r\nСканирования окон    " << sample.scans
        << (eventMode ? L"  (события + резерв)" : L"  (таймер)");
    const double interval = uptime - previous.elapsed;
    if (previous.elapsed > 0 && interval > 0) {
        out << L"\r\n\r\nС прошлого замера, с    " << interval;
        if (valid && previous.cpuValid && system.dwNumberOfProcessors)
            out << L"\r\nCPU за интервал    " << 100.0 * (sample.cpu - previous.cpu)
                / (interval * system.dwNumberOfProcessors) << L"%";
        out << L"\r\nКадры / сканирования за интервал    " << sample.frames - previous.frames
            << L" / " << sample.scans - previous.scans
            << L"\r\nИзменение GDI / USER    " << static_cast<long long>(sample.gdi) - previous.gdi
            << L" / " << static_cast<long long>(sample.user) - previous.user;
    }
    previous = sample;
    return out.str();
}
}

void countScan() noexcept { scans.fetch_add(1, std::memory_order_relaxed); }
void setEventMode(bool active) noexcept { eventMode = active; }

void record(bool ok, Clock::time_point start) noexcept {
    frames.add(ok, start, Clock::now());
}

void show(HWND owner, std::size_t items, std::size_t cached) noexcept {
    try {
        const auto report = snapshotText(items, cached);
        if (MessageBoxW(owner, (report + L"\r\n\r\nСохранить отчёт в TXT?").c_str(),
                        title, MB_YESNO | MB_ICONINFORMATION) != IDYES) return;
        wchar_t path[4096] = L"GraphiteDock-report.txt";
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = owner;
        dialog.lpstrFile = path;
        dialog.nMaxFile = ARRAYSIZE(path);
        dialog.lpstrFilter = L"Текст (*.txt)\0*.txt\0";
        dialog.lpstrDefExt = L"txt";
        dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (GetSaveFileNameW(&dialog)) {
            if (WriteSettingsFileAtomically(path, WideToUtf8(report + L"\r\n"))) return;
        } else if (!CommDlgExtendedError()) return;
    } catch (...) {}
    MessageBoxW(owner, L"Не удалось создать отчёт.", title, MB_OK | MB_ICONERROR);
}
}
