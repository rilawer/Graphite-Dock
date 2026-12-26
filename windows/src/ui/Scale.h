#pragma once
#include <cmath>
inline float g_dpiScale = 1.0f;
inline int ScalePx(float value) {
    return static_cast<int>(std::lround(value * g_dpiScale));
}

