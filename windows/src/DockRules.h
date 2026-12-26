#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string_view>

namespace dock {
constexpr bool sharedHost(std::wstring_view lowerName) noexcept {
    return lowerName == L"applicationframehost.exe" || lowerName == L"runtimebroker.exe";
}

constexpr bool settingsIdentity(std::wstring_view lowerName, std::wstring_view lowerId) noexcept {
    return lowerName == L"systemsettings.exe" || lowerName == L"systemsettingsbroker.exe" ||
           lowerId.find(L"immersivecontrolpanel") != std::wstring_view::npos;
}

// All coordinates are along the dock, independent of edge and zoom.
struct Slots {
    int origin, step, pinned, count, gap;
    int center(int i) const noexcept {
        return origin + i * step + (i >= pinned ? gap : 0);
    }
    bool overPins(int axis) const noexcept {
        return pinned > 0 && pinned < count && axis < (center(pinned-1) + center(pinned)) / 2;
    }
    int nearest(int axis, int first, int last) const noexcept {
        if (last <= first) return first;
        const double offset = static_cast<double>(axis - center(first)) / step;
        return std::clamp(first + static_cast<int>(std::floor(offset + 0.5)), first, last);
    }
};

constexpr std::size_t paintIndex(std::size_t pass, std::size_t count, std::size_t dragged) noexcept {
    if (pass < dragged) return pass;
    return pass + 1 == count ? dragged : pass + 1;
}
}
