#pragma once
#include "themes/DockTheme.h"
#include <algorithm>
#include <array>
#include <sstream>
#include <string>
#include <cmath>

namespace style {
enum Field { Background, Border, Marker, Divider, Radius, Padding, Stroke, Shade, Tint,
             Shape, Size, Alpha, Separate, Weight, Length, Space, Strength,
             IconSize, Spacing, Opacity, Glass, Count };
struct Range { int low,high,initial; };
constexpr Range rgb{-1,0xffffff,-1};
constexpr Range limits[Count]={rgb,rgb,rgb,{-1,0xffffff,0xb3bfd1},
    {-1,24,-1},{-1,50,-1},{-1,5,-1},{0,200,100},{0,100,60},
    {0,3,0},{2,12,6},{0,100,100},{0,1,1},{1,6,1},{10,95,38},{0,80,25},{0,100,42},
    {32,80,60},{0,40,9},{0,100,0},{0,1,1}};
inline ThemeColor color(int value,ThemeColor fallback={}) {
    if(value<0) return fallback;
    return {static_cast<unsigned char>(value>>16),static_cast<unsigned char>(value>>8),
            static_cast<unsigned char>(value),255};
}
struct Style {
    std::array<int,Count> v{};
    Style(){for(int i=0;i<Count;++i) v[i]=limits[i].initial;}
    int operator[](Field f) const {return v[f];}
    int gap(int size) const {
        return v[Separate] ? std::max({v[Space]==25?8:0,int(std::lround(size*v[Weight]/48.0))+2,
            size*v[Space]/100}) : 0;
    }
    DockThemeConfig apply(DockThemeConfig t) const {
        if(v[Background]>=0) t.fillStartColor=t.fillEndColor=color(v[Background]);
        if(v[Radius]>=0) t.topRoundness=t.bottomRoundness=v[Radius];
        if(v[Padding]>=0) t.horizPadding=v[Padding]/10.;
        if(v[Stroke]>=0 || v[Border]>=0) {
            t.lineWidth=v[Stroke]<0?1:v[Stroke];
            t.outerStrokeColor=color(v[Border],{179,191,209,255});
            t.innerStrokeColor.a=0;
        }
        t.indicatorColor=color(v[Marker],t.indicatorColor);
        return t;
    }
    std::string encode() const {
        std::ostringstream s;
        s<<"GraphiteStyle1";
        for(int x:v) s<<' '<<x;
        return s.str()+"\n";
    }
    bool decode(const std::string& data){
        if(data.size()>1024) return false;
        std::istringstream s(data);
        std::string tag;
        if(!(s>>tag) || (tag!="GraphiteStyle1" && tag!="PlankStyle1")) return false;
        auto next=v;
        for(int i=0;i<Count;++i)
            if(!(s>>next[i]) || next[i]<limits[i].low || next[i]>limits[i].high) return false;
        if(s>>tag) return false;
        v=next;
        return true;
    }
};
}
