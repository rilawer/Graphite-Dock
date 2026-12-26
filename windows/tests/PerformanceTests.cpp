#include "performance/Policy.h"
#include "diagnostics/Frames.h"
#include <cassert>

int main() {
    using namespace performance;
    using namespace std::chrono_literals;
    static_assert(framePeriod(144,true)==7 && framePeriod(120,true)==8);
    static_assert(framePeriod(144,false)==17 && framePeriod(60,true)==17);
    static_assert(framePeriod(0,true)==17 && framePeriod(240,true)==7);
    static_assert(scanInterval(false)==650 && scanInterval(true)==4000);
    static_assert(behaviorPeriod(false,false,false)==90);
    static_assert(behaviorPeriod(true,false,false)==300);
    static_assert(behaviorPeriod(true,true,false)==900);
    static_assert(behaviorPeriod(true,true,true)==90);
    ScanGate gate;
    assert(gate.schedule());
    for (int i=0; i<10000; ++i) assert(!gate.schedule());
    assert(!gate.consume(true) && gate.deferred);
    assert(gate.schedule() && gate.consume(false) && !gate.deferred);
    diagnostics::Frames stats;
    const auto t=diagnostics::Clock::time_point{};
    assert(stats.percentile95()==0);
    for (int i=1;i<=100;++i) stats.add(true,t,t+i*1ms);
    assert(stats.percentile95()==95);
    stats.add(false,t,t+500ms);
    assert(stats.percentile95()==95);
    for(int i=0;i<1024;++i) stats.add(true,t,t+2ms);
    assert(stats.percentile95()==2 && stats.count==1124);
}
