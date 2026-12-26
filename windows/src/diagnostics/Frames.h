#pragma once
#include <array>
#include <algorithm>
#include <chrono>
#include <cstdint>

namespace diagnostics {
using Clock = std::chrono::steady_clock;
struct Frames {
    std::array<Clock::time_point, 1024> recent{};
    std::uint64_t count{}, failures{};
    double milliseconds{};
    std::array<double, 1024> durations{};
    double percentile95() const noexcept {
        if (!count) return 0;
        auto sample = durations;
        const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(count, sample.size()));
        const auto index = (95 * n - 1) / 100;
        std::nth_element(sample.begin(), sample.begin()+index, sample.begin()+n);
        return sample[index];
    }

    void add(bool success, Clock::time_point start, Clock::time_point end) noexcept {
        if (!success) { ++failures; return; }
        recent[count % recent.size()] = end;
        const double ms = std::chrono::duration<double, std::milli>(end - start).count();
        durations[count % durations.size()] = ms;
        milliseconds += ms;
        ++count;
    }
    double mean() const noexcept { return count ? milliseconds / count : 0.0; }
    std::size_t lastSecond(Clock::time_point now) const noexcept {
        std::size_t total = 0;
        for (std::size_t i = 0; i < count && i < recent.size(); ++i)
            if (recent[i] > now - std::chrono::seconds(1) && recent[i] <= now) ++total;
        return total;
    }
};
}
