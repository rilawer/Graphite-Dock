#include "platform/Startup.h"
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <fstream>
#include <cwctype>
namespace fs = std::filesystem;

std::wstring CurrentExecutablePath() {
    std::vector<wchar_t> buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || static_cast<std::size_t>(length) >= buffer.size()) return {};
    return std::wstring(buffer.data(), length);
}

bool IsAutoStartEnabled() {
    HKEY key{};
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type{};
    DWORD bytes{};
    const LONG status = RegQueryValueExW(key, L"GraphiteDock", nullptr, &type, nullptr, &bytes);
    RegCloseKey(key);
    return status == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && bytes >= sizeof(wchar_t);
}

bool IsAutoStartPathCurrent() {
    HKEY key{};
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }

    DWORD type{};
    DWORD bytes{};
    LONG status = RegQueryValueExW(key, L"GraphiteDock", nullptr, &type, nullptr, &bytes);
    if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) ||
        bytes < sizeof(wchar_t) || bytes > 64u * 1024u) {
        RegCloseKey(key);
        return false;
    }

    std::vector<wchar_t> raw((bytes / sizeof(wchar_t)) + 2u, L'\0');
    DWORD actualBytes = bytes;
    status = RegQueryValueExW(key, L"GraphiteDock", nullptr, &type,
        reinterpret_cast<LPBYTE>(raw.data()), &actualBytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) return false;

    std::wstring command(raw.data());
    if (command.empty()) return false;
    if (type == REG_EXPAND_SZ) {
        const DWORD required = ExpandEnvironmentStringsW(command.c_str(), nullptr, 0);
        if (required == 0 || required > 32768) return false;
        std::vector<wchar_t> expanded(required, L'\0');
        const DWORD copied = ExpandEnvironmentStringsW(command.c_str(), expanded.data(), required);
        if (copied == 0 || copied > required) return false;
        command.assign(expanded.data());
    }

    int argumentCount = 0;
    LPWSTR* arguments = CommandLineToArgvW(command.c_str(), &argumentCount);
    if (!arguments || argumentCount < 1 || !arguments[0] || !arguments[0][0]) {
        if (arguments) LocalFree(arguments);
        return false;
    }
    const std::wstring registeredExecutable(arguments[0]);
    LocalFree(arguments);

    const std::wstring currentExecutable = CurrentExecutablePath();
    if (registeredExecutable.empty() || currentExecutable.empty()) return false;

    auto normalize = [](const std::wstring& path) {
        std::vector<wchar_t> buffer(32768, L'\0');
        const DWORD length = GetFullPathNameW(path.c_str(),
            static_cast<DWORD>(buffer.size()), buffer.data(), nullptr);
        if (length == 0 || length >= buffer.size()) return path;
        return std::wstring(buffer.data(), length);
    };
    const std::wstring registeredPath = normalize(registeredExecutable);
    const std::wstring currentPath = normalize(currentExecutable);
    return _wcsicmp(registeredPath.c_str(), currentPath.c_str()) == 0;
}

bool SetAutoStartEnabled(bool enabled) {
    HKEY key{};
    [[maybe_unused]] DWORD disposition{};
    const LONG openStatus = RegCreateKeyExW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr,
        REG_OPTION_NON_VOLATILE, KEY_SET_VALUE | KEY_QUERY_VALUE, nullptr, &key, &disposition);
    if (openStatus != ERROR_SUCCESS) return false;

    LONG status = ERROR_SUCCESS;
    if (enabled) {
        const std::wstring executable = CurrentExecutablePath();
        if (executable.empty()) {
            status = ERROR_FILE_NOT_FOUND;
        } else {
            const std::wstring command = L"\"" + executable + L"\"";
            status = RegSetValueExW(key, L"GraphiteDock", 0, REG_SZ,
                reinterpret_cast<const BYTE*>(command.c_str()),
                static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
        }
    } else {
        status = RegDeleteValueW(key, L"GraphiteDock");
        if (status == ERROR_FILE_NOT_FOUND) status = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

