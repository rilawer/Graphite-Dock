#pragma once
#include <sstream>
#include <string>

namespace tray {
struct Options {
    int icon=20,spacing=16,height=48,transparency=8,radius=15,duration=165;
    bool blur=false,topmost=true,automatic=false;
    bool operator==(const Options&) const = default;
    bool valid() const {
        return icon>=16 && icon<=32 && spacing>=8 && spacing<=20 && height>=44 && height<=68 &&
               transparency>=0 && transparency<=100 && radius>=0 && radius<=22 &&
               duration>=0 && duration<=400;
    }
};
inline std::string encode(const Options& v) {
    std::ostringstream s;
    s<<"tray1 "<<v.icon<<' '<<v.spacing<<' '<<v.height<<' '<<v.transparency<<' '
     <<v.radius<<' '<<v.duration<<' '<<v.blur<<' '<<v.topmost<<' '<<v.automatic<<"\r\n";
    return s.str();
}
inline Options decode(const std::string& line) {
    std::istringstream s(line);
    Options v;
    std::string tag,extra;
    if(!(s>>tag>>v.icon>>v.spacing>>v.height>>v.transparency>>v.radius>>v.duration
            >>v.blur>>v.topmost>>v.automatic) || tag!="tray1" || s>>extra || !v.valid()) return {};
    return v;
}
inline Options options;
}
