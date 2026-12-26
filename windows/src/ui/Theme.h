#pragma once
#include <windows.h>
#include <dwmapi.h>
#include "Graphite.h"

namespace settingsui {
inline prefs::Choice choice;
inline bool dark{}, reduced{};
inline COLORREF canvas{},sidebar{},card{},ink{},muted{},accent{},field{},selected{},line{},primaryText{};
inline HBRUSH cardBrush{},fieldBrush{},canvasBrush{};
inline COLORREF blend(COLORREF a,COLORREF b,int amount) {
    return graphite::mix(a,b,amount);
}
inline COLORREF tone(int index) {
    constexpr COLORREF lightSet[]={RGB(65,84,199),RGB(1,111,173),RGB(4,119,98),RGB(135,63,193),RGB(179,49,105),RGB(175,76,15)};
    return dark?graphite::colors[index]:lightSet[index];
}
inline void freeBrushes() {
    for (auto brush:{cardBrush,fieldBrush,canvasBrush}) if(brush) DeleteObject(brush);
    cardBrush=fieldBrush=canvasBrush=nullptr;
}
inline void applyTheme(HWND hwnd) {
    DWORD light=0,bytes=sizeof(light);
    if(!choice.mode) RegGetValueW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",L"AppsUseLightTheme",
        RRF_RT_REG_DWORD,nullptr,&light,&bytes);
    dark=choice.mode==1 || (!choice.mode && !light);
    canvas=dark?graphite::background:RGB(244,246,251);
    sidebar=dark?graphite::sidebar:RGB(233,237,246);
    card=dark?graphite::card:RGB(255,255,255);
    ink=dark?graphite::ink:RGB(27,34,52);
    muted=dark?graphite::muted:RGB(78,90,116);
    field=dark?graphite::field:RGB(237,241,249);
    line=blend(card,ink,dark?6:9);
    accent=tone(choice.accent);
    selected=blend(sidebar,accent,dark?24:12);
    primaryText=dark && choice.accent!=1?RGB(18,18,19):RGB(255,255,255);
    BOOL effects=TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&effects,0);
    reduced=!choice.animate || !effects;
    const BOOL useDark=dark;
    DwmSetWindowAttribute(hwnd,20,&useDark,sizeof(useDark));
    const COLORREF caption=canvas;
    DwmSetWindowAttribute(hwnd,35,&caption,sizeof(caption));
    const int corners=2;
    DwmSetWindowAttribute(hwnd,33,&corners,sizeof(corners));
    freeBrushes();
    cardBrush=CreateSolidBrush(card);
    fieldBrush=CreateSolidBrush(field);
    canvasBrush=CreateSolidBrush(canvas);
    RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}
}
