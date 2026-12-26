#pragma once
#include <algorithm>
#include <string>
#include <vector>

namespace tray {
constexpr int pinned=3,columns=5,rows=4,capacity=columns*rows;
constexpr int pages(int total) {
    return 1+(std::max(0,total-pinned-1)/capacity);
}
constexpr int first(int page) { return pinned+page*capacity; }
constexpr int count(int total,int page) {
    return std::clamp(total-first(page),0,capacity);
}
inline std::wstring clean(const std::wstring& value) {
    std::wstring result;
    bool gap=false;
    for(auto c:value) {
        if(c<=32 || c==160) {gap=!result.empty();continue;}
        if(gap) result+=L' ';
        gap=false;
        result+=c;
    }
    return result;
}
// Accessible names are not IDs. Never choose between duplicate matches.
template<typename Range>
int uniqueIndex(const Range& items,const std::wstring& name) {
    int index=-1,i=0;
    if(name.empty()) return -1;
    for(const auto& item:items) {
        if(item.name==name) {
            if(index>=0) return -1;
            index=i;
        }
        ++i;
    }
    return index;
}
}
