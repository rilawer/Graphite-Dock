#pragma once
#include <windows.h>
#include "Preferences.h"
namespace graphite {
inline constexpr COLORREF background=RGB(28,28,30), sidebar=RGB(37,37,39),
    card=RGB(44,44,46), field=RGB(58,58,60), ink=RGB(245,245,247),
    muted=RGB(173,173,179), blue=RGB(10,132,255), rule=RGB(71,71,74),
    warning=RGB(255,117,112);
inline constexpr COLORREF colors[]={RGB(159,174,255),blue,RGB(81,212,171),
    RGB(194,145,255),RGB(255,136,177),RGB(255,170,86)};
inline prefs::Choice saved;
inline bool animations() {
    BOOL enabled=TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&enabled,0);
    return enabled && saved.animate;
}
inline COLORREF mix(COLORREF a,COLORREF b,int amount) {
    auto part=[&](int x,int y){return (x*(100-amount)+y*amount+50)/100;};
    return RGB(part(GetRValue(a),GetRValue(b)),part(GetGValue(a),GetGValue(b)),part(GetBValue(a),GetBValue(b)));
}
inline constexpr int duration=165;
inline constexpr auto face=L"Segoe UI";
inline constexpr auto symbols=L"Segoe Fluent Icons";
}
