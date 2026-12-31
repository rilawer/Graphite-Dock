#include "ui/PopupRules.h"
#include "ui/MenuPlacement.h"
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
    // Screen-space cases taken from the Start and Quick Link overlap reports.
    constexpr Rect desktop{0,0,1920,1080},dock{700,985,1220,1050},bar{1600,1016,1900,1064};
    constexpr Rect startMenu{530,134,1364,1034};
    constexpr auto lifted=placement::shell(desktop,startMenu,dock,Side::Above,bar,10);
    static_assert(lifted.bottom==975 && lifted.left==530 && lifted.top==75);
    static_assert(placement::same(lifted,placement::shell(desktop,lifted,dock,Side::Above,bar,10)));
    constexpr auto quick=placement::shell({0,0,1280,720},{120,42,464,597},{148,564,572,630},Side::Above,{},10);
    static_assert(quick.top==0 && quick.bottom==555 && quick.left==120);
    static_assert(placement::shell(desktop,{1500,650,1900,1060},dock,Side::Above,bar,10).bottom==975);
    static_assert(placement::same(desktop,placement::shell(desktop,desktop,dock,Side::Above,bar,10)));
    constexpr Rect sideMenu{70,700,460,1030};
    static_assert(placement::shell(desktop,sideMenu,dock,Side::Above,bar,10).bottom==975);
    static_assert(placement::same(sideMenu,placement::shell(desktop,sideMenu,{-800,900,-20,1020},Side::Above,{},10)));
    // A tall Win+X on the reported layout must remain on-screen. Check both
    // a successful move and the case where the shell restores the old bounds.
    constexpr Rect capture{0,0,873,644},original{88,565,560,618},winx{43,32,386,586};
    constexpr auto moved=placement::shell(capture,winx,original,Side::Above,{},10);
    static_assert(moved.left==43 && moved.top==1 && moved.bottom==555);
    static_assert(placement::belowPanels(capture,original,moved,{},96)==placement::Fit{});
    constexpr auto compact=placement::belowPanels(capture,original,winx,{},96);
    constexpr auto presented=placement::fitted(capture,original,compact);
    static_assert(presented.top==591 && presented.bottom==641 && presented.left==original.left);
    static_assert(!placement::touches(presented,winx,5));
    static_assert(placement::same(placement::fitted(capture,original,{}),original));
    static_assert(placement::belowPanels(capture,original,{},bar,96)==placement::Fit{});
    constexpr Rect pinned{0,30,820,1080};
    constexpr auto shifted=placement::belowPanels(desktop,dock,pinned,bar,96);
    static_assert(shifted.shift==125 && shifted.height==0);
    static_assert(!placement::touches(placement::fitted(desktop,dock,shifted),pinned,5));
    static_assert(placement::belowPanels(desktop,dock,pinned,{1300,960,1920,1080},96)==placement::Fit{});
    // A visible native taskbar reduces the usable height for fallback.
    static_assert(placement::fitted(screen,dock,placement::belowPanels(screen,dock,
        {500,130,1300,998},{},96)).bottom==1037);
    constexpr Rect icon{1630,950,1670,990},native{1440,640,1650,942};
    static_assert(placement::same(native,placement::tray(desktop,native,icon,8)));
    constexpr auto corrected=placement::tray(desktop,{1440,680,1650,982},icon,8);
    static_assert(placement::same(native,corrected)); // lift without horizontal jump
    static_assert(placement::same(corrected,placement::tray(desktop,corrected,icon,8)));
    for(int dpi:{96,120,144,168,192,240}) for(int offset:{-1920,0,1920}) {
        const int gap=10*dpi/96;
        const Rect normal{offset+300,960-dpi,offset+800,960-dpi/4};
        const Rect fixed{offset+170,30,offset+530,960-dpi/2};
        const Rect area{offset,-120,offset+1920,960};
        const auto fit=placement::belowPanels(area,normal,fixed,{},dpi);
        const auto row=placement::fitted(area,normal,fit);
        assert(fit.height>0 && row.bottom<area.bottom && row.top>=fixed.bottom+5*dpi/96);
        assert(placement::belowPanels(area,normal,fixed,{},dpi)==fit);
        const Rect display{offset,-120,offset+1920,960};
        const Rect menus[]={{offset+850,400,offset+1150,940},{offset+850,-110,offset+1150,430},
                            {offset+10,100,offset+310,640},{offset+1610,100,offset+1910,640}};
        const Rect docks[]={{offset+500,890,offset+1450,950},{offset+500,-110,offset+1450,-50},
                            {offset+10,50,offset+70,820},{offset+1850,50,offset+1910,820}};
        const Side sides[]={Side::Above,Side::Below,Side::Right,Side::Left};
        for(int i=0;i<4;++i) {
            auto a=placement::shell(display,menus[i],docks[i],sides[i],{},gap);
            assert(!placement::touches(a,docks[i],gap));
            assert(a.right-a.left==300 && a.bottom-a.top==540);
            assert(a.left>=display.left && a.right<=display.right && a.top>=display.top && a.bottom<=display.bottom);
            assert(placement::same(a,placement::shell(display,a,docks[i],sides[i],{},gap)));
        }
    }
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
