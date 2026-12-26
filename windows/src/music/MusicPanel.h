#pragma once
#include <windows.h>
#include "MusicRules.h"

namespace music {
enum class Action { Dismiss, CloseWindows, Pin, Unpin, More };
struct Options {
    Target target;
    RECT anchor;
    bool pinned, canPin, hasWindows, vertical;
};
Action show(HWND owner,Options& options);
}
