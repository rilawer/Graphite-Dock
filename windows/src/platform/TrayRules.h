#pragma once
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace tray {
constexpr int columns=5,rows=4,capacity=columns*rows;
constexpr int pages(int total) {
    return 1+(std::max(0,total-1)/capacity);
}
constexpr int first(int page) { return page*capacity; }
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
inline bool explorerLabel(std::wstring text) {
    text.erase(0,text.find_last_of(L"\\/")+1);
    for(auto& c:text) {
        if(c>=L'A' && c<=L'Z') c+=L'a'-L'A';
        if(c>=L'А' && c<=L'Я') c+=L'а'-L'А';
    }
    return text==L"explorer" || text==L"explorer.exe" || text==L"windows explorer" ||
           text==L"file explorer" || text==L"проводник" || text==L"проводник windows";
}
// Artwork hints never select a process or route a click.
enum class Artwork { Generic, Eject, Nvidia, Security, Music, Bluetooth };
inline Artwork artwork(std::wstring text) {
    for(auto& c:text) {
        if(c>=L'A' && c<=L'Z') c+=L'a'-L'A';
        if(c>=L'А' && c<=L'Я') c+=L'а'-L'А';
    }
    auto has=[&](std::wstring_view part){return text.find(part)!=text.npos;};
    if(has(L"безопасное извлечение") || has(L"безопасное отключение") ||
       has(L"safely remove hardware") || has(L"eject media") || has(L"hotplug.dll")) return Artwork::Eject;
    if(has(L"nvidia") || has(L"nvcontainer.exe") || has(L"nvtray.exe")) return Artwork::Nvidia;
    if(has(L"windows security") || has(L"безопасность windows") ||
       has(L"securityhealthsystray.exe") || has(L"защитник windows")) return Artwork::Security;
    if(has(L"яндекс музыка") || has(L"яндекс.музыка") || has(L"yandex music") ||
       has(L"yandexmusic.exe")) return Artwork::Music;
    if(has(L"bluetooth") || has(L"блютуз")) return Artwork::Bluetooth;
    return Artwork::Generic;
}
// Only match a whole product name, optionally followed by status text.
// Never infer a process from a substring of a tooltip.
enum class Product { Unknown,Telegram,Steam,Discord,Amnezia };
inline Product product(std::wstring text,bool executable=false) {
    if(executable) text.erase(0,text.find_last_of(L"\\/")+1);
    for(auto& c:text) if(c>=L'A' && c<=L'Z') c+=L'a'-L'A';
    // Explorer can expose the executable leaf instead of a tooltip. Only
    // normalize a bare leaf, never extract a product from arbitrary paths.
    if(text.ends_with(L".exe")) text.resize(text.size()-4);
    auto matches=[&](std::wstring_view label){
        if(text==label) return true;
        if(executable || !text.starts_with(label)) return false;
        auto tail=std::wstring_view(text).substr(label.size());
        return tail.starts_with(L" (") || tail.starts_with(L": ") || tail.starts_with(L" - ") ||
               tail.starts_with(L" — ") || tail.starts_with(L" – ") || tail.starts_with(L", ");
    };
    if(matches(L"telegram") || matches(L"telegram desktop")) return Product::Telegram;
    if(matches(L"steam")) return Product::Steam;
    if(matches(L"discord")) return Product::Discord;
    if(matches(L"amneziavpn") || matches(L"amnezia vpn")) return Product::Amnezia;
    return Product::Unknown;
}
template<class Entry>
Product identity(const Entry& entry) {
    if constexpr(requires { entry.image; }) {
        auto executable=product(entry.image,true);
        if(executable!=Product::Unknown) return executable;
    }
    return product(entry.name);
}
inline bool sameLabel(const std::wstring& oldLabel,const std::wstring& current,Product key,bool unique) {
    return oldLabel==current || (unique && key!=Product::Unknown &&
        product(oldLabel)==key && product(current)==key);
}
inline const char* productName(Product key) {
    switch(key) {
    case Product::Steam:return "steam";
    case Product::Discord:return "discord";
    case Product::Telegram:return "telegram";
    case Product::Amnezia:return "amnezia";
    default:return "other";
    }
}
template<class Range>
int uniqueProduct(const Range& list,Product key) {
    if(key==Product::Unknown) return -1;
    int index=-1,i=0;
    for(const auto& item:list) {
        if(identity(item)==key) {
            if(index>=0) return -1;
            index=i;
        }
        ++i;
    }
    return index;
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
