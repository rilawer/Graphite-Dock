#pragma once
#include <windows.h>
#include <array>

namespace windowevents {
// Out-of-context callbacks run on the installing UI thread.
inline std::array<HWINEVENTHOOK, 3> hooks{};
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
    for (auto hook : hooks) {
        if (!hook) { stop(); return false; }
    }
    return true;
}
}
