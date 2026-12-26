#pragma once
#include <algorithm>
#include <cwctype>
#include <string>
#include <vector>

namespace music {
struct Target {
    std::wstring name, appId, exe, source;
};
struct Source {
    std::wstring id;
    bool playing{};
};
inline bool equalId(const std::wstring& a, const std::wstring& b) {
    return !a.empty() && a.size()==b.size() &&
        std::equal(a.begin(),a.end(),b.begin(),[](wchar_t x,wchar_t y){
            return std::towlower(x)==std::towlower(y);
        });
}
inline std::wstring filename(const std::wstring& path) {
    return path.substr(path.find_last_of(L"/\\")+1);
}
// Do not fall back to the system current session. A browser or another
// player may take media focus while this popup is open.
inline int selectSource(const Target& target, const std::vector<Source>& sources) {
    int selected=-1, best=0;
    for(size_t i=0;i<sources.size();++i) {
        const auto& s=sources[i];
        int score=0;
        if(!target.source.empty()) score=equalId(target.source,s.id)?6:0;
        else if(equalId(target.appId,s.id)) score=4;
        else if(equalId(target.exe,filename(s.id))) score=2;
        if(score && s.playing) ++score;
        if(score>best) { best=score; selected=static_cast<int>(i); }
    }
    return selected;
}
struct Bounds { long left,top,right,bottom; };
struct Point { long x,y; };
inline Point place(Bounds work,Bounds icon,bool vertical,int width,int height,int gap) {
    long x=(icon.left+icon.right-width)/2, y=(icon.top+icon.bottom-height)/2;
    if(vertical) {
        x=icon.left-work.left<work.right-icon.right?icon.right+gap:icon.left-gap-width;
    } else {
        y=icon.top-work.top<work.bottom-icon.bottom?icon.bottom+gap:icon.top-gap-height;
    }
    return {std::clamp(x,work.left+4,std::max(work.left+4,work.right-width-4)),
            std::clamp(y,work.top+4,std::max(work.top+4,work.bottom-height-4))};
}

inline std::wstring timestamp(long long seconds) {
    seconds=std::max(0LL,seconds);
    return std::to_wstring(seconds/60)+(seconds%60<10?L":0":L":")+std::to_wstring(seconds%60);
}
}
