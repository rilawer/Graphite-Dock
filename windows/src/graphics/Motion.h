#pragma once
#include <algorithm>
#include <cmath>

namespace motion {
// Exact damped oscillator for a constant target over one frame.
// Share these four coefficients across all icons at the same refresh rate.
struct Spring {
    float xx, xv, vx, vv;
    Spring(int milliseconds, float ratio, float dt) {
        const float w = 6.283185307f / std::clamp(milliseconds * .001f, .12f, 2.5f);
        const float a = w * std::clamp(ratio, .35f, 1.f);
        const float b = std::sqrt(std::max(0.f, w*w - a*a));
        const float e = std::exp(-a * dt);
        const float c = e * std::cos(b * dt);
        xv = e * (b < .0001f ? dt : std::sin(b * dt) / b);
        xx = c + a*xv;
        vx = -w*w*xv;
        vv = c - a*xv;
    }
    bool advance(float& x, float& v, float target) const noexcept {
        if (x == target && v == 0.f) return false;
        const float d = x - target;
        x = target + xx*d + xv*v;
        v = vx*d + vv*v;
        if (std::abs(x-target) >= .0015f || std::abs(v) >= .012f) return true;
        x = target;
        v = 0.f;
        return false;
    }
};

inline float magnify(float slots) noexcept {
    const float t = std::min(1.f, std::abs(slots)/2.12f);
    const float falloff = 1.f - t*t;
    return .48f * falloff * falloff * falloff;
}
inline float travelMs(int full, float distance) noexcept {
    return std::max(80.f, full * std::sqrt(std::clamp(std::abs(distance), 0.f, 1.f)));
}

struct Layout {
    float extension{};  // signed change per end
    float dividerOffset{};
    float dividerAlpha{};
};

// Every slot contributes its changing width to the same centered strip.
// A drag changes the zoom target, never the current width. Hit testing uses
// the original slots while this strip continues to settle behind the pointer.
template<class Items>
Layout arrange(Items& icons, int pins, int size, int spacing, int gap) {
    Layout layout{};
    const float step = static_cast<float>(size + spacing);
    float stretch = 0.f, missing = 0.f;
    int index = 0;
    for (auto& icon : icons) {
        const float opacity = std::clamp(icon.opacity, 0.f, 1.f);
        if (index++ >= pins) layout.dividerAlpha = std::max(layout.dividerAlpha, opacity);
        icon.spread = std::max(0.f, icon.zoom-1.f)*size*opacity;
        stretch += icon.spread;
        icon.collapse = step*(1.f-opacity);
        missing += icon.collapse;
    }
    const float gapLoss = gap*(1.f-layout.dividerAlpha);
    const float scale = stretch > 0.f ? std::min(1.f, 1.16f*size/stretch) : 1.f;
    float cursor = (missing + gapLoss - stretch*scale)*.5f;
    layout.extension = -cursor;
    index = 0;
    for (auto& icon : icons) {
        if (index++ == pins) {
            layout.dividerOffset = cursor - gapLoss*.5f;
            cursor -= gapLoss;
        }
        const float delta = icon.spread*scale - icon.collapse;
        icon.shift = cursor + delta*.5f;
        cursor += delta;
    }
    return layout;
}
}
