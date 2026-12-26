#pragma once
#include <algorithm>
#include <cstdint>
namespace panels {
constexpr int width=396,height=316;
struct Box { int x,y,w,h; };
constexpr Box controls[]={{16,12,324,32},{348,12,32,32},{98,195,48,48},{170,191,56,56},
    {250,195,48,48},{16,264,128,36},{152,264,140,36},{300,264,80,36}};
constexpr int pageSize=6;
constexpr long long elapsed(long long position,long long duration,bool playing,
                            std::uint64_t sample,std::uint64_t now) {
    if(duration<=0) return 0;
    position=std::clamp(position,0LL,duration);
    auto delta=playing && sample && now>sample?static_cast<long long>((now-sample)/1000):0LL;
    return position+std::min(delta,duration-position);
}
constexpr int offset(int start,int extent,int anchor,int distance,int low,int high) {
    return std::clamp(start+(anchor>=start+extent/2?distance:-distance),low,high);
}
constexpr bool accept(int down,int up) {return down>=0 && down==up;}
}
