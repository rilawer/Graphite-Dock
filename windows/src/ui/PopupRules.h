#pragma once
#include "Preferences.h"
#include <algorithm>
#include <cstdint>

namespace popup {
struct Rect { int left,top,right,bottom; };
enum class Side { Above, Below, Left, Right };

constexpr Rect place(Rect work,Rect anchor,Side side,int width,int height,int gap) noexcept {
    const int margin=std::min({gap,(work.right-work.left)/4,(work.bottom-work.top)/4});
    work={work.left+margin,work.top+margin,work.right-margin,work.bottom-margin};
    width=std::min(width,work.right-work.left);
    height=std::min(height,work.bottom-work.top);
    int x=anchor.left+(anchor.right-anchor.left-width)/2;
    int y=anchor.top+(anchor.bottom-anchor.top-height)/2;
    const auto choose=[gap](bool before,int lo,int hi,int start,int end,int extent) {
        const int roomBefore=start-lo-gap,roomAfter=hi-end-gap;
        if(before && roomBefore<extent && roomAfter>roomBefore) before=false;
        else if(!before && roomAfter<extent && roomBefore>roomAfter) before=true;
        return before?start-gap-extent:end+gap;
    };
    if(side==Side::Above || side==Side::Below)
        y=choose(side==Side::Above,work.top,work.bottom,anchor.top,anchor.bottom,height);
    else x=choose(side==Side::Left,work.left,work.right,anchor.left,anchor.right,width);
    x=std::clamp(x,work.left,work.right-width);
    y=std::clamp(y,work.top,work.bottom-height);
    return {x,y,x+width,y+height};
}

// The gap is a hover corridor only. It never captures pointer input.
constexpr bool bridge(Rect icon,Rect cards,int x,int y,int pad) noexcept {
    if(icon.left>=icon.right || icon.top>=icon.bottom) return false;
    auto span=[pad](int p,int a,int b){return p>=a-pad && p<=b+pad;};
    if(cards.bottom<=icon.top || icon.bottom<=cards.top)
        return span(x,std::min(icon.left,cards.left),std::max(icon.right,cards.right)) &&
               span(y,std::min(icon.bottom,cards.bottom),std::max(icon.top,cards.top));
    if(cards.right<=icon.left || icon.right<=cards.left)
        return span(y,std::min(icon.top,cards.top),std::max(icon.bottom,cards.bottom)) &&
               span(x,std::min(icon.right,cards.right),std::max(icon.left,cards.left));
    return false;
}
constexpr bool travel(Rect icon,Rect cards,int x,int y,int pad,bool vertical) {
    if(vertical) return travel({icon.top,icon.left,icon.bottom,icon.right},
        {cards.top,cards.left,cards.bottom,cards.right},y,x,pad,false);
    if(x<std::min(icon.left,cards.left)-pad || x>std::max(icon.right,cards.right)+pad) return false;
    const int mid=(icon.top+icon.bottom)/2;
    return cards.top+cards.bottom<2*mid ? y>=cards.top-pad && y<=mid :
                                          y<=cards.bottom+pad && y>=mid;
}
// The dock can shrink, move or reflow while the pointer is stationary.
// Keep the original target as well as the current icon and the route to the cards.
constexpr bool anchored(Rect icon,Rect cards,int x,int y,int pad,bool vertical) {
    if(icon.left>=icon.right || icon.top>=icon.bottom) return false;
    return (x>=icon.left && x<icon.right && y>=icon.top && y<icon.bottom) ||
           bridge(icon,cards,x,y,pad) || travel(icon,cards,x,y,pad,vertical);
}
constexpr bool nearPoint(int x,int y,int fromX,int fromY,int radius) {
    return x>=fromX-radius && x<=fromX+radius && y>=fromY-radius && y<=fromY+radius;
}
constexpr unsigned switchDelay=360, leaveDelay=460;

template<class Entries>
int next(const Entries& entries,int from,int direction) noexcept {
    const int n=static_cast<int>(entries.size());
    if(from<0 && direction<0) from=0;
    for(int count=0;count<n;++count) {
        from=(from+direction+n)%n;
        if(entries[from].enabled && !entries[from].separator) return from;
    }
    return -1;
}

constexpr int fadeIn=130, fadeOut=95, hoverMs=100;
constexpr float ease(std::uint64_t elapsed,int duration) noexcept {
    return prefs::ease(static_cast<float>(elapsed)/duration);
}
enum class Hover { Waiting, Label, Preview };
constexpr Hover hover(std::uint64_t elapsed,bool running,bool blocked) {
    if(blocked || elapsed<240) return Hover::Waiting;
    if(running) return elapsed>=320?Hover::Preview:Hover::Waiting;
    return Hover::Label;
}
}
