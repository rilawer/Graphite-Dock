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
             IconSize, Spacing, Opacity, Glass,
             EndColor, Direction, Shine, BorderAlpha, ShadowColor, TintColor,
             MenuTop, MenuBottom, MenuText, MenuHover, MenuDanger, MenuBorder,
             MenuOpacity, MenuShine, MenuBlur, MenuBorderAlpha, MenuHoverAlpha, MenuRules,
             MenuWidth, MenuRow, MenuFont, MenuRadius, MenuIcons, MenuHeader, Count };
struct Range { int low,high,initial; };
constexpr Range flag{0,1,1};
constexpr Range rgb{-1,0xffffff,-1};
constexpr Range limits[Count]={rgb,rgb,rgb,{-1,0xffffff,0xb3bfd1},
    {-1,48,-1},{-1,50,-1},{-1,5,-1},{0,200,100},{0,100,60},
    {0,3,0},{2,12,6},{0,100,100},{0,1,1},{1,6,1},{10,95,38},{0,80,25},{0,100,42},
    {32,80,60},{0,40,9},{0,100,0},flag,
    rgb,{0,2,0},{0,100,0},{0,100,100},{0,0xffffff,0},{0,0xffffff,0x0a0e14},
    {0,0xffffff,0x303036},{0,0xffffff,0x1d1d22},{0,0xffffff,0xf4f4f6},
    {0,0xffffff,0xffffff},{0,0xffffff,0xff8480},{0,0xffffff,0xffffff},
    {15,100,96},{0,100,0},{0,1,0},{0,100,16},{0,100,11},{0,100,13},
    {220,420,266},{26,52,33},{11,20,14},{0,32,14},flag,flag};
enum class Preset { Theme, Liquid, Graphite, Aurora };
inline bool isColor(int f) {
    return f<=Divider || f==EndColor || (f>=ShadowColor && f<=MenuBorder);
}
inline bool isSwitch(int f) {return f==Glass || f==MenuBlur || f==MenuIcons || f==MenuHeader;}

inline ThemeColor color(int value,ThemeColor fallback={}) {
    if(value<0) return fallback;
    return {static_cast<unsigned char>(value>>16),static_cast<unsigned char>(value>>8),
            static_cast<unsigned char>(value),255};
}
struct Style {
    std::array<int,Count> v{};
    Style(){for(int i=0;i<Count;++i) v[i]=limits[i].initial;}
    int operator[](Field f) const {return v[f];}
    void panelPreset(Preset preset) {
        for(auto f:{Background,Border,Radius,Padding,Stroke,Shade,Tint,Opacity,Glass,
                    EndColor,Direction,Shine,BorderAlpha,ShadowColor,TintColor}) v[f]=limits[f].initial;
        if(preset==Preset::Theme) return;
        const bool glass=preset==Preset::Liquid,aurora=preset==Preset::Aurora;
        v[Background]=glass?0xc6eaff:aurora?0x43357f:0x303137;
        v[EndColor]=glass?0x405775:aurora?0x126b78:0x17181c;
        v[Direction]=aurora?1:0;
        v[Border]=aurora?0xb7dcff:0xffffff;
        v[BorderAlpha]=glass?43:aurora?29:12;
        v[Radius]=glass?30:aurora?21:15;
        v[Stroke]=1;
        v[Padding]=glass?22:17;
        v[Opacity]=glass?24:aurora?78:96;
        v[Glass]=glass || aurora;
        v[Tint]=glass?16:37;
        v[Shine]=glass?80:aurora?29:0;
        v[Shade]=glass?145:90;
        if(aurora) v[ShadowColor]=0x201345;
    }
    void menuPreset(Preset preset) {
        for(int i=MenuTop;i<Count;++i) v[i]=limits[i].initial;
        if(preset==Preset::Theme) return;
        const bool glass=preset==Preset::Liquid,aurora=preset==Preset::Aurora;
        v[MenuTop]=glass?0x3c5066:aurora?0x372954:0x26262a;
        v[MenuBottom]=glass?0x172636:aurora?0x113842:0x19191c;
        v[MenuOpacity]=glass?67:aurora?91:100;
        v[MenuShine]=glass?51:aurora?13:0;
        v[MenuBlur]=glass || aurora;
        v[MenuBorderAlpha]=glass?45:aurora?25:10;
        v[MenuHover]=aurora?0x62ffde:glass?0x9bdcff:0xffffff;
        v[MenuHoverAlpha]=glass?26:aurora?19:12;
        v[MenuRadius]=glass?21:aurora?17:11;
        v[MenuRow]=glass?38:aurora?35:31;
        v[MenuWidth]=glass?296:aurora?284:266;
    }
    int gap(int size) const {
        return v[Separate] ? std::max({v[Space]==25?8:0,int(std::lround(size*v[Weight]/48.0))+2,
            size*v[Space]/100}) : 0;
    }
    DockThemeConfig apply(DockThemeConfig t) const {
        if(v[Background]>=0) t.fillStartColor=t.fillEndColor=color(v[Background]);
        if(v[EndColor]>=0) t.fillEndColor=color(v[EndColor]);
        if(v[Radius]>=0) t.topRoundness=t.bottomRoundness=v[Radius];
        if(v[Padding]>=0) t.horizPadding=v[Padding]/10.;
        if(v[Stroke]>=0 || v[Border]>=0) {
            t.lineWidth=v[Stroke]<0?1:v[Stroke];
            t.outerStrokeColor=color(v[Border],{179,191,209,255});
            t.innerStrokeColor.a=0;
        }
        t.outerStrokeColor.a=static_cast<unsigned char>((t.outerStrokeColor.a*v[BorderAlpha]+50)/100);
        t.indicatorColor=color(v[Marker],t.indicatorColor);
        return t;
    }
    std::string encode() const {
        std::ostringstream s;
        s<<"GraphiteStyle2";
        for(int x:v) s<<' '<<x;
        return s.str()+"\n";
    }
    bool decode(const std::string& data){
        if(data.size()>1024) return false;
        std::istringstream s(data);
        std::string tag;
        if(!(s>>tag)) return false;
        const bool legacy=tag=="GraphiteStyle1" || tag=="PlankStyle1";
        if(!legacy && tag!="GraphiteStyle2") return false;
        auto next=Style{}.v;
        for(int i=0;i<(legacy?EndColor:Count);++i)
            if(!(s>>next[i]) || next[i]<limits[i].low || next[i]>limits[i].high) return false;
        if(s>>tag) return false;
        v=next;
        return true;
    }
};
}
