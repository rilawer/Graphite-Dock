#pragma once
#include <array>
#include <algorithm>
#include <sstream>
#include <string>

namespace prefs {
struct Choice {
    int mode=1; // 0 follows Windows, 1 dark, 2 light
    int accent=1;
    bool animate=true;
    bool operator==(const Choice&) const = default;
};
constexpr int accentCount=6;
inline std::string encode(const Choice& value) {
    return "ui1 "+std::to_string(value.mode)+" "+std::to_string(value.accent)+
           (value.animate?" 1\r\n":" 0\r\n");
}
inline Choice decode(const std::string& line) {
    std::istringstream input(line);
    Choice v;
    std::string tag,extra;
    int motion=0;
    if (!(input>>tag>>v.mode>>v.accent>>motion) || tag!="ui1" || input>>extra ||
        v.mode<0 || v.mode>2 || v.accent<0 || v.accent>=accentCount ||
        (motion!=0 && motion!=1)) return {};
    v.animate=motion!=0;
    return v;
}
inline constexpr int width=960,height=684,rail=220;
inline constexpr std::array<int,13> order{0,5,12,6,7,8,1,2,11,3,10,9,4};
constexpr int pageCount=static_cast<int>(order.size());
constexpr int navHeight=33;
constexpr int navY(int row) { return 96+34*row+(row>=6?34:0)+(row>=11?34:0); }
constexpr int rowOf(int page) {
    for(int i=0;i<pageCount;++i) if(order[i]==page) return i;
    return 0;
}
constexpr int next(int page,int step) { return order[(rowOf(page)+step+pageCount)%pageCount]; }
constexpr int bodyX(int original) { return 272+(original-250)*636/584; }
constexpr int bodyY(int original) { return 116+(original-115)*5/4; }
constexpr int appearanceY(int original) {
    constexpr int old[]={115,164,214,266,314,362,406,460,461};
    for(int i=0;i<9;++i) if(old[i]==original) return 232+44*std::min(i,7);
    return original;
}
constexpr float ease(float time) {
    const auto t=std::clamp(time,0.f,1.f);
    return 1.f-(1.f-t)*(1.f-t)*(1.f-t);
}
}
