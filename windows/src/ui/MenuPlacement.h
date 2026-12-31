#pragma once
#include "ui/PopupRules.h"

namespace placement {
using popup::Rect;
using popup::Side;
constexpr bool empty(Rect a) {return a.right<=a.left || a.bottom<=a.top;}
constexpr bool same(Rect a,Rect b) {
    return a.left==b.left && a.top==b.top && a.right==b.right && a.bottom==b.bottom;
}
constexpr bool touches(Rect a,Rect b,int gap) {
    return !empty(a) && !empty(b) && a.left<b.right+gap && b.left<a.right+gap &&
        a.top<b.bottom+gap && b.top<a.bottom+gap;
}
constexpr Rect at(Rect r,int x,int y) {return {x,y,x+r.right-r.left,y+r.bottom-r.top};}

// Translate along the inward normal. Keep the system's alignment and size,
// even on a short screen where the complete gap cannot fit.
constexpr Rect clear(Rect screen,Rect r,Rect obstacle,Side side,int gap) {
    if(!touches(r,obstacle,gap)) return r;
    int x=r.left,y=r.top,w=r.right-x,h=r.bottom-y;
    switch(side) {
    case Side::Above:y=std::max(screen.top,obstacle.top-gap-h);break;
    case Side::Below:y=std::min(screen.bottom-h,obstacle.bottom+gap);break;
    case Side::Left:x=std::max(screen.left,obstacle.left-gap-w);break;
    case Side::Right:x=std::min(screen.right-w,obstacle.right+gap);break;
    }
    return at(r,x,y);
}
constexpr Rect shell(Rect screen,Rect r,Rect dock,Side inward,Rect bar,int gap) {
    if(empty(screen) || empty(r) || r.right-r.left>screen.right-screen.left ||
       r.bottom-r.top>screen.bottom-screen.top || same(r,screen)) return r;
    auto target=clear(screen,r,dock,inward,gap);
    target=clear(screen,target,bar,Side::Above,gap);
    // A tall menu shifted above the tray may now touch a side dock.
    if(inward==Side::Left || inward==Side::Right)
        target=clear(screen,target,dock,inward,gap);
    return target;
}

// App menus are already anchored by their owner on many systems. Preserve
// a nearby native position. Correct overlap without horizontal recentering.
constexpr Rect tray(Rect screen,Rect r,Rect cell,int gap) {
    const int w=r.right-r.left,h=r.bottom-r.top;
    if(empty(cell) || empty(r) || w>screen.right-screen.left || h>screen.bottom-screen.top) return r;
    const bool nearby=r.left<=cell.right+gap && r.right>=cell.left-gap;
    const bool inside=r.left>=screen.left && r.right<=screen.right &&
        r.top>=screen.top && r.bottom<=screen.bottom;
    if(inside && nearby && r.bottom<=cell.top && cell.top-r.bottom<=gap*5) return r;
    int x=nearby?r.left:cell.left+(cell.right-cell.left-w)/2;
    int y=cell.top-gap-h;
    return at(r,std::clamp(x,screen.left,screen.right-w),std::clamp(y,screen.top,screen.bottom-h));
}
}
