#ifdef NDEBUG
#undef NDEBUG
#endif
#include "DockRules.h"
#include <cassert>
#include <vector>
#include <iostream>

int main() {
    using namespace dock;
    static_assert(sharedHost(L"applicationframehost.exe") && sharedHost(L"runtimebroker.exe"));
    static_assert(!sharedHost(L"firefox.exe"));
    static_assert(settingsIdentity(L"systemsettings.exe", L""));
    static_assert(settingsIdentity(L"systemsettingsbroker.exe", L""));
    static_assert(settingsIdentity(L"applicationframehost.exe", L"windows.immersivecontrolpanel_cw5n1h2txyewy!app"));
    static_assert(!settingsIdentity(L"settings.exe", L"vendor.settings"));
    static_assert(!settingsIdentity(L"applicationframehost.exe", L"microsoft.windowscalculator!app"));
    int layouts = 0;
    for (int step : {24, 49, 64, 87, 128}) {
        for (int n = 1; n <= 40; ++n) {
            for (int pins = 1; pins <= n; ++pins) {
                Slots slots{83, step, pins, n, pins == n ? 0 : std::max(8, step / 4)};
                ++layouts;
                for (int i = 1; i < pins; ++i)
                    assert(slots.nearest(slots.center(i), 1, pins-1) == i);
                if (pins == n) {
                    assert(!slots.overPins(0));
                    continue;
                }
                int mid = (slots.center(pins-1) + slots.center(pins))/2;
                assert(slots.overPins(mid-1) && !slots.overPins(mid));
                assert(slots.nearest(mid-1, 1, pins) == pins);
                assert(slots.nearest(-1000, 1, pins) == 1);
                for (int i = pins; i < n; ++i)
                    assert(slots.nearest(slots.center(i), pins, n-1) == i);
                assert(slots.nearest(50000, pins, n-1) == n-1);
            }
        }
    }
    for (std::size_t n=1; n<=64; ++n) {
        for (std::size_t drag=0; drag<=n; ++drag) {
            std::vector<bool> seen(n);
            for (std::size_t pass=0; pass<n; ++pass) {
                const auto i = paintIndex(pass, n, drag);
                assert(i < n && !seen[i]);
                seen[i] = true;
                if (drag == n) assert(i == pass);
                else if (pass+1 == n) assert(i == drag);
            }
        }
    }
    std::cout << layouts << " layouts, identity filters and paint order OK\n";
}
