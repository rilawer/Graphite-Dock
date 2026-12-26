#include "DockTheme.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
std::string Trim(std::string value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

bool ParseDouble(const std::unordered_map<std::string, std::string>& values,
                 const char* key, double& output, double minimum, double maximum) {
    const auto it = values.find(key);
    if (it == values.end()) return true;
    try {
        std::size_t consumed = 0;
        const double parsed = std::stod(it->second, &consumed);
        if (consumed != it->second.size() || !std::isfinite(parsed)) return false;
        output = std::clamp(parsed, minimum, maximum);
        return true;
    } catch (...) {
        return false;
    }
}

bool ParseInt(const std::unordered_map<std::string, std::string>& values,
              const char* key, int& output, int minimum, int maximum) {
    const auto it = values.find(key);
    if (it == values.end()) return true;
    try {
        std::size_t consumed = 0;
        const long parsed = std::stol(it->second, &consumed, 10);
        if (consumed != it->second.size()) return false;
        output = static_cast<int>(std::clamp(parsed, static_cast<long>(minimum), static_cast<long>(maximum)));
        return true;
    } catch (...) {
        return false;
    }
}

bool ParseBool(const std::unordered_map<std::string, std::string>& values,
               const char* key, bool& output) {
    const auto it = values.find(key);
    if (it == values.end()) return true;
    std::string value = it->second;
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (value == "true" || value == "1" || value == "yes") output = true;
    else if (value == "false" || value == "0" || value == "no") output = false;
    else return false;
    return true;
}

bool ParseColor(const std::unordered_map<std::string, std::string>& values,
                const char* key, ThemeColor& output) {
    const auto it = values.find(key);
    if (it == values.end()) return true;

    std::vector<int> channels;
    std::size_t start = 0;
    const std::string& value = it->second;
    while (start <= value.size()) {
        const std::size_t end = value.find(';', start);
        const std::string part = Trim(value.substr(start, end == std::string::npos ? end : end - start));
        if (!part.empty()) {
            try {
                std::size_t consumed = 0;
                const int channel = std::stoi(part, &consumed, 10);
                if (consumed != part.size()) return false;
                channels.push_back(std::clamp(channel, 0, 255));
            } catch (...) {
                return false;
            }
        }
        if (end == std::string::npos) break;
        start = end + 1;
    }
    if (channels.size() != 3 && channels.size() != 4) return false;
    output = ThemeColor{
        static_cast<std::uint8_t>(channels[0]),
        static_cast<std::uint8_t>(channels[1]),
        static_cast<std::uint8_t>(channels[2]),
        static_cast<std::uint8_t>(channels.size() == 4 ? channels[3] : 255)
    };
    return true;
}
}

bool LoadDockTheme(const std::filesystem::path& file, DockThemeConfig& theme) {
    std::ifstream input(file, std::ios::binary);
    if (!input) return false;

    std::unordered_map<std::string, std::string> values;
    std::string line;
    while (std::getline(input, line)) {
        line = Trim(std::move(line));
        if (line.empty() || line[0] == '#' || line[0] == ';' || line.front() == '[') continue;
        const std::size_t separator = line.find('=');
        if (separator == std::string::npos) continue;
        const std::string key = Trim(line.substr(0, separator));
        const std::string value = Trim(line.substr(separator + 1));
        if (!key.empty()) values[key] = value;
    }

    // Geometry and surface properties.
    if (!ParseInt(values, "TopRoundness", theme.topRoundness, 0, 128) ||
        !ParseInt(values, "BottomRoundness", theme.bottomRoundness, 0, 128) ||
        !ParseInt(values, "LineWidth", theme.lineWidth, 0, 16) ||
        !ParseColor(values, "OuterStrokeColor", theme.outerStrokeColor) ||
        !ParseColor(values, "FillStartColor", theme.fillStartColor) ||
        !ParseColor(values, "FillEndColor", theme.fillEndColor) ||
        !ParseColor(values, "InnerStrokeColor", theme.innerStrokeColor)) return false;

    // Dock layout, indicators, animation and badge properties.
    if (!ParseDouble(values, "HorizPadding", theme.horizPadding, -100.0, 100.0) ||
        !ParseDouble(values, "TopPadding", theme.topPadding, -100.0, 100.0) ||
        !ParseDouble(values, "BottomPadding", theme.bottomPadding, -100.0, 100.0) ||
        !ParseDouble(values, "ItemPadding", theme.itemPadding, -100.0, 100.0) ||
        !ParseDouble(values, "SeparatorPadding", theme.separatorPadding, -100.0, 100.0) ||
        !ParseColor(values, "IndicatorColor", theme.indicatorColor) ||
        !ParseDouble(values, "IndicatorSize", theme.indicatorSize, 0.0, 10.0) ||
        !ParseInt(values, "IndicatorStyle", theme.indicatorStyle, 0, 3) ||
        !ParseDouble(values, "IconShadowSize", theme.iconShadowSize, 0.0, 5.0) ||
        !ParseDouble(values, "UrgentBounceHeight", theme.urgentBounceHeight, 0.0, 10.0) ||
        !ParseDouble(values, "LaunchBounceHeight", theme.launchBounceHeight, 0.0, 10.0) ||
        !ParseDouble(values, "FadeOpacity", theme.fadeOpacity, 0.0, 1.0) ||
        !ParseInt(values, "ClickTime", theme.clickTime, 0, 10000) ||
        !ParseInt(values, "UrgentBounceTime", theme.urgentBounceTime, 0, 30000) ||
        !ParseInt(values, "LaunchBounceTime", theme.launchBounceTime, 0, 30000) ||
        !ParseInt(values, "ActiveTime", theme.activeTime, 0, 30000) ||
        !ParseInt(values, "SlideTime", theme.slideTime, 0, 30000) ||
        !ParseInt(values, "FadeTime", theme.fadeTime, 0, 30000) ||
        !ParseInt(values, "HideTime", theme.hideTime, 0, 30000) ||
        !ParseInt(values, "GlowSize", theme.glowSize, 0, 100) ||
        !ParseInt(values, "GlowTime", theme.glowTime, 0, 120000) ||
        !ParseInt(values, "GlowPulseTime", theme.glowPulseTime, 0, 120000) ||
        !ParseInt(values, "UrgentHueShift", theme.urgentHueShift, -180, 180) ||
        !ParseInt(values, "ItemMoveTime", theme.itemMoveTime, 0, 30000) ||
        !ParseBool(values, "CascadeHide", theme.cascadeHide) ||
        !ParseColor(values, "BadgeColor", theme.badgeColor) ||
        !ParseInt(values, "BadgeStyle", theme.badgeStyle, 0, 1) ||
        !ParseColor(values, "BadgeTextColor", theme.badgeTextColor) ||
        !ParseInt(values, "ActiveItemStyle", theme.activeItemStyle, 0, 5) ||
        !ParseColor(values, "ActiveItemColor", theme.activeItemColor)) return false;

    return true;
}
