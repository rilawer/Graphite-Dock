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
    auto legacy=s.encode(); legacy.replace(0,14,"PlankStyle1");
    Style migrated; check(migrated.decode(legacy) && migrated.v==s.v);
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
