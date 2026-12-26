#pragma once
#include <cstdint>

namespace activation {
// Never expose an arbitrary hidden helper just because it has the same path.
struct Candidate {
    bool exactOwner;
    bool mainFrame;
    bool visible;
    bool remembered;
    bool telegramFrame;
};
constexpr int priority(Candidate c) noexcept {
    if (!c.exactOwner || !c.mainFrame || !(c.remembered || c.telegramFrame)) return 0;
    if (c.visible) return 3;
    if (c.remembered) return 2;
    return c.telegramFrame ? 1 : 0;
}
constexpr bool acceptClick(bool inFlight, std::uint64_t now, std::uint64_t retryAt) noexcept {
    return !inFlight && now >= retryAt;
}
}

namespace activation {
enum class CloseAction { Wait, Finish, Restore, Focus };
constexpr CloseAction afterClose(bool targetVisible, bool anyWindow, bool clicked,
                                 std::uint64_t now, std::uint64_t deadline) noexcept {
    if (targetVisible && now < deadline) return CloseAction::Wait;
    if (!clicked) return CloseAction::Finish;
    return anyWindow ? CloseAction::Focus : CloseAction::Restore;
}
}
