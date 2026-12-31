#pragma once
#include <windows.h>
#include <array>

namespace windowevents {
// Out-of-context callbacks run on the installing UI thread.
inline std::array<HWINEVENTHOOK, 5> hooks{};
inline void stop() noexcept {
    for (auto& hook : hooks) {
        if (hook) UnhookWinEvent(hook);
        hook = nullptr;
    }
}
inline bool start(WINEVENTPROC callback) noexcept {
    const auto watch = [callback](DWORD first, DWORD last) {
        return SetWinEventHook(first, last, nullptr, callback, 0, 0,
                               WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    };
    hooks[0] = watch(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND);
    hooks[1] = watch(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND);
    hooks[2] = watch(EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE);
    if (!hooks[0] || !hooks[1] || !hooks[2]) { stop(); return false; }
    // Optional accelerators. Existing show and foreground hooks still work
    // if a provider does not publish popup or cloak notifications.
    hooks[3] = watch(EVENT_SYSTEM_MENUPOPUPSTART, EVENT_SYSTEM_MENUPOPUPSTART);
    hooks[4] = watch(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED);
    return true;
}
}
