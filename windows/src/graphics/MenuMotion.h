#pragma once
#include "graphics/Motion.h"
#include "ui/MenuPlacement.h"

namespace motion {
// Changes relative to the regular, fully visible dock. The window offset
// accounts for the screen margin, the two edges are in client coordinates.
struct MenuFrame {
    float shift{},drop{},top{},bottom{},iconLoss{},compact{};
    constexpr bool operator==(const MenuFrame&) const = default;
    static MenuFrame from(placement::Fit fit,int height,int inset,int margin,int icon) {
        MenuFrame r{};
        r.shift=float(fit.shift);
        if(fit.height) {
            r.drop=float(margin);
            r.bottom=float(inset-fit.inset);
            r.top=r.bottom+float(height-fit.height);
            r.iconLoss=float(std::max(0,icon-std::max(1,fit.height*3/4)));
            r.compact=1.f;
        }
        return r;
    }
    placement::Rect presented(placement::Rect normal) const {
        const int x=std::lround(shift);
        return {normal.left+x,normal.top+int(std::lround(drop+top)),
                normal.right+x,normal.bottom+int(std::lround(drop+bottom))};
    }
};

struct MenuMotion {
    MenuFrame current{},velocity{},target{};
    bool running{};
    bool retarget(MenuFrame next) {
        if(target==next) return false;
        target=next;
        running=true;
        return true;
    }
    bool advance(float dt) {
        if(!running) return false;
        // Exact critical damping keeps position and speed continuous, even
        // when an open is interrupted by Escape or another shell panel.
        const Spring spring(225,1.f,std::clamp(dt,0.f,.033f));
        bool moving=false;
        for(auto key:{&MenuFrame::shift,&MenuFrame::drop,&MenuFrame::top,
                      &MenuFrame::bottom,&MenuFrame::iconLoss,&MenuFrame::compact}) {
            auto& x=current.*key;
            auto& v=velocity.*key;
            const auto goal=target.*key;
            spring.advance(x,v,goal);
            // Compact is a fraction. The other components are physical pixels.
            const float scale=key==&MenuFrame::compact ? 100.f : 1.f;
            if(std::abs(x-goal)*scale>.05f || std::abs(v)*scale>1.5f) moving=true;
        }
        if(!moving) {current=target;velocity={};}
        running=moving;
        return running;
    }
};
}
