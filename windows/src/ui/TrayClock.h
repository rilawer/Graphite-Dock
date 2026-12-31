#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>

namespace tray {
inline double frameTime() {
    using namespace std::chrono;
    return duration<double,std::milli>(steady_clock::now().time_since_epoch()).count();
}
constexpr double frameInterval(unsigned hz) {
    return 1000.0/((hz>=24 && hz<=480)?hz:60u);
}
inline float elapsedFraction(double now,double start,int duration) {
    return static_cast<float>(std::clamp((now-start)/std::max(duration,1),0.0,1.0));
}
// Advance from the scheduled instant, not the end of painting. Skip missed
// frames instead of accumulating timer drift or rendering catch-up bursts.
inline double nextFrame(double due,double now,double step) {
    if(due<=0 || due>now+step) return now+step;
    return due+std::max(1.0,std::floor((now-due)/step)+1)*step;
}
}
