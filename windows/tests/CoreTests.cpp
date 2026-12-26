#include "settings/Parsing.h"
#include "diagnostics/Frames.h"
#include <cassert>
#ifdef NDEBUG
#error Release tests require active assertions
#endif

int main() {
    using namespace std::chrono_literals;
    assert(TrimConfigText(L" \t dock \r\n") == L"dock");
    assert(TrimConfigText(L"   ").empty());
    assert(ParseBoundedInteger(L"42", 1, 0, 100) == 42);
    assert(ParseBoundedInteger(L"-12", 1, 0, 100) == 0);
    assert(ParseBoundedInteger(L"140", 1, 0, 100) == 100);
    assert(ParseBoundedInteger(L"5px", 1, 0, 100) == 1);
    assert(ParseBoundedInteger(L"99999999999999999999999", 1, 0, 100) == 1);
    diagnostics::Frames stats;
    const auto t = diagnostics::Clock::time_point{};
    assert(stats.mean() == 0 && !stats.lastSecond(t));
    stats.add(false, t, t);
    stats.add(true, t, t+1ms);
    stats.add(true, t, t+3ms);
    assert(stats.mean() == 2 && stats.failures == 1);
    assert(stats.lastSecond(t+1001ms) == 1);
    assert(!stats.lastSecond(t+1003ms));
    for (int i=1; i<=2000; ++i) stats.add(true, t, t+10ms*i);
    assert(stats.lastSecond(t+20s) == 100);
}
