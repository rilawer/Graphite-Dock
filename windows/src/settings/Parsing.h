#pragma once
#include <algorithm>
#include <string>
#include <cwctype>
inline std::wstring TrimConfigText(std::wstring value) {
    const auto notSpace = [](wchar_t character) { return !std::iswspace(character); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), notSpace));
    value.erase(std::find_if(value.rbegin(), value.rend(), notSpace).base(), value.end());
    return value;
}

inline int ParseBoundedInteger(const std::wstring& value, int fallback, int minimum, int maximum) {
    try {
        std::size_t parsed = 0;
        const long number = std::stol(value, &parsed, 10);
        if (parsed != value.size()) return fallback;
        return static_cast<int>(std::clamp(number, static_cast<long>(minimum), static_cast<long>(maximum)));
    } catch (...) {
        return fallback;
    }
}

