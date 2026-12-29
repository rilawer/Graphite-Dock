#include "ui/PopupRules.h"
#include <cassert>
#include <vector>
#include <iostream>

struct Item { bool enabled,separator; };
int main() {
    using namespace popup;
    const std::vector<Item> rows{{false,true},{true,false},{false,false},{true,false},{false,true}};
    assert(next(rows,-1,1)==1 && next(rows,-1,-1)==3);
    assert(next(rows,3,1)==1 && next(rows,1,-1)==3);
    assert(next(std::vector<Item>{},-1,1)==-1);
    assert(next(std::vector<Item>{{false,false},{true,true}},-1,-1)==-1);
    constexpr Rect screen{0,0,1920,1040},bottom{930,935,990,1000};
    constexpr auto pos=place(screen,bottom,Side::Above,266,220,8);
    static_assert(pos.bottom==927 && (pos.left+pos.right)/2==960);
    static_assert(place(screen,bottom,Side::Below,266,220,8).bottom==927);
    static_assert(place(screen,{10,100,60,150},Side::Left,250,180,8).left==68);
    constexpr Rect app{40,60,100,120};
    static_assert(bridge(app,{-120,-200,340,50},310,54,4));
    static_assert(bridge(app,{-120,130,340,400},-100,127,4));
    static_assert(bridge(app,{-190,10,32,220},34,203,4));
    static_assert(bridge(app,{114,10,264,220},110,21,4));
    static_assert(!bridge(app,{-120,-200,340,50},165,90,4)); // neighbouring icon
    static_assert(!bridge(app,{-120,-200,340,50},380,56,4));
    static_assert(!bridge({},app,20,20,4));
    static_assert(leaveDelay>switchDelay && switchDelay>320);
    static_assert(travel(app,{-120,-200,340,72},310,82,14,false));
    static_assert(travel(app,{-120,110,340,400},-100,97,14,false));
    static_assert(travel(app,{-190,10,52,220},55,203,14,true));
    static_assert(travel(app,{91,10,264,220},90,21,14,true));
    static_assert(!travel(app,{91,10,264,220},28,21,14,true));
    // Below the midpoint, the old travel check missed a stationary pointer.
    static_assert(anchored(app,{-120,-200,340,50},55,118,8,false));
    static_assert(anchored(app,{-120,-200,340,50},310,54,8,false));
    static_assert(!anchored(app,{-120,-200,340,50},126,111,8,false));
    static_assert(anchored(app,{-220,10,32,220},34,203,8,true));
    static_assert(!anchored({},app,0,0,10,true));
    static_assert(nearPoint(102,99,100,100,3) && !nearPoint(107,99,100,100,3));
    int tests=0;
    for(Rect work:{screen,Rect{-1920,-123,-80,930},Rect{500,-1100,1200,-40},Rect{0,0,400,240}}) {
        for(auto side:{Side::Above,Side::Below,Side::Right,Side::Left})
        for(int scale:{75,100,125,150,175,200,250,300})
        for(int x:{work.left-30,work.left,work.right-60,work.right+30})
        for(int y:{work.top-30,work.top,work.bottom-60,work.bottom+30}) {
            auto box=place(work,{x,y,x+60,y+60},side,266*scale/100,300*scale/100,8*scale/100);
            assert(box.left>=work.left && box.top>=work.top);
            assert(box.right<=work.right && box.bottom<=work.bottom);
            assert(box.left<box.right && box.top<box.bottom);
            ++tests;
        }
    }
    static_assert(hover(239,false,false)==Hover::Waiting);
    static_assert(hover(240,false,false)==Hover::Label);
    static_assert(hover(319,true,false)==Hover::Waiting);
    static_assert(hover(320,true,false)==Hover::Preview);
    static_assert(hover(1000,false,true)==Hover::Waiting);
    for(int duration:{fadeIn,fadeOut,hoverMs}) {
        assert(ease(0,duration)==0 && ease(duration,duration)==1);
        for(int i=1;i<=duration;++i) assert(ease(i,duration)>=ease(i-1,duration));
    }
    constexpr prefs::Choice defaults;
    static_assert(defaults.mode==1 && defaults.accent==1);
    assert((prefs::decode("ui1 0 0 0")==prefs::Choice{0,0,false}));
    std::cout<<tests<<" popup positions verified\n";
}
