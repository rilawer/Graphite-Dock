#include "settings/Config.h"
#include "platform/Startup.h"
#include <windows.h>
#include <algorithm>
#include <fstream>
#include <cwctype>
namespace fs = std::filesystem;

std::wstring Utf8ToWide(const std::string& value) {
    if (value.empty()) return {};
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                     static_cast<int>(value.size()), nullptr, 0);
    UINT codePage = CP_UTF8;
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (length <= 0) {
        codePage = CP_ACP;
        flags = 0;
        length = MultiByteToWideChar(codePage, flags, value.data(),
                                     static_cast<int>(value.size()), nullptr, 0);
    }
    if (length <= 0) return {};
    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(codePage, flags, value.data(), static_cast<int>(value.size()),
                        result.data(), length);
    return result;
}

std::string WideToUtf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, value.data(),
                                            static_cast<int>(value.size()), nullptr, 0,
                                            nullptr, nullptr);
    if (length <= 0) return {};
    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                        result.data(), length, nullptr, nullptr);
    return result;
}

std::vector<std::wstring> ReadUtf8Lines(const fs::path& file) {
    std::vector<std::wstring> lines;
    std::ifstream input(file, std::ios::binary);
    std::string line;
    bool firstLine = true;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (firstLine && line.size() >= 3 &&
            static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);
        }
        firstLine = false;
        lines.push_back(Utf8ToWide(line));
    }
    return lines;
}

bool WriteSettingsFileAtomically(const fs::path& destination, const std::string& content) {
    const fs::path temporary(destination.wstring() + L"." +
        std::to_wstring(GetCurrentProcessId()) + L".settings.tmp");
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    output.write(content.data(), static_cast<std::streamsize>(content.size()));
    output.flush();
    const bool writeSucceeded = static_cast<bool>(output);
    output.close();
    if (!writeSucceeded || output.fail() ||
        !MoveFileExW(temporary.c_str(), destination.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        return false;
    }
    return true;
}

void InitializeConfig(fs::path& g_resourceRoot, fs::path& g_configRoot, fs::path& g_userIconThemesRoot) {
    const auto executable = CurrentExecutablePath();
    g_resourceRoot = executable.empty() ? fs::current_path() : fs::path(executable).parent_path();
    g_configRoot = g_resourceRoot / L"config";

    DWORD required = GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    if (required > 1) {
        std::vector<wchar_t> localAppData(required, L'\0');
        const DWORD copied = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData.data(), required);
        if (copied > 0 && copied < required) {
            g_configRoot = fs::path(std::wstring(localAppData.data(), copied)) /
                           L"GraphiteDock" / L"config";
        }
    }

    std::error_code error;
    fs::create_directories(g_configRoot, error);
    if (error) {
        // Portable fallback for environments where LOCALAPPDATA is unavailable.
        g_configRoot = g_resourceRoot / L"config";
        error.clear();
        fs::create_directories(g_configRoot, error);
    }

    g_userIconThemesRoot = g_configRoot.parent_path() / L"icon-themes";
    error.clear();
    fs::create_directories(g_userIconThemesRoot, error);

    const fs::path templateDirectory = g_resourceRoot / L"config";
    for (const wchar_t* name : { L"apps.txt", L"theme.txt", L"behavior.txt", L"icon-theme.txt" }) {
        const fs::path destination = g_configRoot / name;
        error.clear();
        if (!fs::exists(destination, error) && !error) {
            const fs::path source = templateDirectory / name;
            error.clear();
            if (fs::exists(source, error) && !error) {
                fs::copy_file(source, destination, fs::copy_options::skip_existing, error);
            }
        }
    }

    const fs::path appsFile = g_configRoot / L"apps.txt";
    error.clear();
    if (!fs::exists(appsFile, error) && !error) {
        std::ofstream output(appsFile, std::ios::binary);
        output << "# One application path per line (.exe, .lnk, .bat, or .cmd). UTF-8 is supported.\r\n";
    }
    const fs::path behaviorFile = g_configRoot / L"behavior.txt";
    error.clear();
    if (!fs::exists(behaviorFile, error) && !error) {
        std::ofstream output(behaviorFile, std::ios::binary);
        output << "# Dock behavior settings. Restart Graphite Dock after editing.\r\n"
                  "mode=always-visible\r\n"
                  "position=bottom\r\n"
                  "edge_margin=0\r\n"
                  "alignment_offset=0\r\n"
                  "hide_delay_ms=550\r\n"
                  "animation_ms=380\r\n"
                  "panel_opacity=0\r\n"
                  "icon_size=48\r\n"
                  "icon_spacing=12\r\n"
                  "layout_profile=whitesur-compact-v1\r\n";
    }
    const fs::path iconThemeFile = g_configRoot / L"icon-theme.txt";
    error.clear();
    if (!fs::exists(iconThemeFile, error) && !error) {
        std::ofstream output(iconThemeFile, std::ios::binary);
        output << "WhiteSur\r\n";
    }
}


