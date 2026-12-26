#pragma once
#include <algorithm>
#include <cstdint>

namespace performance {
constexpr int scanInterval(bool subscribed) noexcept { return subscribed ? 4000 : 650; }
constexpr int framePeriod(unsigned hz, bool fast) noexcept {
    if (hz < 24 || hz > 1000) hz = 60;
    const unsigned target = std::min(hz, fast ? 144u : 60u);
    return static_cast<int>((1000u + target / 2) / target);
}
constexpr unsigned behaviorPeriod(bool alwaysVisible, bool manuallyHidden, bool interacting) noexcept {
    if (interacting) return 90;
    if (manuallyHidden) return 900;
    return alwaysVisible ? 300 : 90;
}
struct ScanGate {
    bool queued{}, deferred{};
    bool schedule() noexcept {
        if (queued) return false;
        queued = true;
        return true;
    }
    bool consume(bool busy) noexcept {
        queued = false;
        deferred = busy;
        return !busy;
    }
};
}
