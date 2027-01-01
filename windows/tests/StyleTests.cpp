#include "Style.h"
#include <iostream>
#include <cstdlib>

static int checks;
static void check(bool result) {
    ++checks;
    if(!result) { std::cerr<<"style check failed "<<checks<<"\n"; std::exit(1); }
}
int main() {
    using namespace style;
    Style s;
    DockThemeConfig original;
    original.topRoundness=9;
    original.fillStartColor.a=21;
    auto t=s.apply(original);
    check(t.topRoundness==9 && t.fillStartColor.a==21);
    for(int px=16;px<=512;++px) check(s.gap(px)==std::max(8,px/4));
    for(int field=0;field<Count;++field){
        for(int x:{limits[field].low, limits[field].high, limits[field].low-1, limits[field].high+1}){
            Style test,copy;
            test.v[field]=x;
            bool valid=x>=limits[field].low && x<=limits[field].high;
            check(copy.decode(test.encode())==valid);
            check(copy.v==(valid?test.v:s.v));
        }
    }
    check(!s.decode(s.encode()+"more"));
    for(auto header:{"GraphiteStyle1","PlankStyle1"}) {
        std::string legacy=header;
        Style previous;
        previous.v[Background]=0x123456;
        previous.v[Opacity]=53;
        for(int i=0;i<EndColor;++i) legacy+=" "+std::to_string(previous.v[i]);
        Style migrated;
        migrated.menuPreset(Preset::Aurora);
        check(migrated.decode(legacy) && migrated.v==previous.v);
        check(!migrated.decode(legacy+" 1"));
    }
    for(auto panel:{Preset::Theme,Preset::Liquid,Preset::Graphite,Preset::Aurora})
        for(auto menu:{Preset::Theme,Preset::Liquid,Preset::Graphite,Preset::Aurora}) {
            Style next,copy;
            next.v[IconSize]=57; next.v[Marker]=0x123456;
            next.panelPreset(panel);
            auto first=next;
            next.menuPreset(menu);
            for(int i=0;i<MenuTop;++i) check(next.v[i]==first.v[i]);
            check(next[IconSize]==57 && next[Marker]==0x123456);
            check(copy.decode(next.encode()) && copy.v==next.v);
            copy.panelPreset(Preset::Theme);
            for(int i=MenuTop;i<Count;++i) check(next.v[i]==copy.v[i]);
            copy.menuPreset(Preset::Theme);
            check(copy[MenuWidth]==266 && copy[Shine]==0);
        }
    Style glass;
    glass.panelPreset(Preset::Liquid);
    auto colors=glass.apply(original);
    check(colors.fillStartColor.r!=colors.fillEndColor.r && colors.outerStrokeColor.a==110);
    check(!s.decode("GraphiteStyle1 0"));
    check(!s.decode(std::string(2000,' ')));
    check(!s.decode("GraphiteStyle2 1"));
    s.v[Background]=0x123456;
    s.v[Radius]=17;
    s.v[Padding]=30;
    s.v[Border]=0x010203;
    s.v[Stroke]=4;
    s.v[Marker]=0xff0011;
    t=s.apply(original);
    check(t.topRoundness==17 && t.bottomRoundness==17 && t.horizPadding==3);
    check(t.fillStartColor.r==18 && t.fillStartColor.g==52 && t.fillEndColor.b==86 && t.fillEndColor.a==255);
    check(t.lineWidth==4 && !t.innerStrokeColor.a && t.outerStrokeColor.b==3);
    check(t.indicatorColor.r==255 && t.indicatorColor.b==17);
    check(original.fillStartColor.a==21 && original.topRoundness==9);
    s.v[Separate]=0;
    check(s.gap(60)==0);
    std::cout<<checks<<" style checks passed\n";
}
