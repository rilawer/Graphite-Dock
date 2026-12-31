#pragma once
#include "Motion.h"
#include <sstream>
#include <string>

namespace hover {
enum class Movement { Still, Magnify, Lift, Tilt, Elastic };
enum class Light { Off, Glow, Highlight, Ripple, Spotlight, Outline };

struct Options {
    Movement movement{Movement::Magnify};
    Light light{};
    int color{1}, strength{100}, speed{100}, smoothing{50}, radius{100};
    bool operator==(const Options&) const = default;
    bool enabled() const {
        return strength && (movement!=Movement::Still || light!=Light::Off);
    }
};

inline std::string encode(const Options& o) {
    return "v1 "+std::to_string(static_cast<int>(o.movement))+" "+
        std::to_string(static_cast<int>(o.light))+" "+std::to_string(o.color)+" "+
        std::to_string(o.strength)+" "+std::to_string(o.speed)+" "+
        std::to_string(o.smoothing)+" "+std::to_string(o.radius);
}

inline Options decode(const std::wstring& text) {
    std::wistringstream in(text);
    std::wstring tag,extra;
    int movement,light;
    Options o;
    if(!(in>>tag>>movement>>light>>o.color>>o.strength>>o.speed>>o.smoothing>>o.radius)
        || tag!=L"v1" || in>>extra || movement<0 || movement>4 || light<0 || light>5
        || o.color<0 || o.color>6 || o.strength<0 || o.strength>100
        || o.speed<50 || o.speed>200 || o.smoothing<0 || o.smoothing>100
        || o.radius<25 || o.radius>125) return {};
    o.movement=static_cast<Movement>(movement);
    o.light=static_cast<Light>(light);
    return o;
}

struct Value { float x{},v{}; };
struct Icon {
    Value lift,angle,light;
    float wave{1.f};
    bool inside{};
};
struct Spot { Value axis,alpha; };

// Share spring coefficients between all slots. Distances are measured from
// their resting centers, independent of animated offsets along the dock.
struct Frame {
    const Options& o;
    motion::Spring spring, movementSpring;
    float waveStep;
    Frame(const Options& options,int slideMs,bool hiding,float dt)
        : o(options),spring(hiding ? std::clamp(slideMs,120,150) :
              std::clamp(slideMs,120,420)*100/o.speed,
              hiding ? 1.f : .84f+.0032f*(o.smoothing-50),dt),
          movementSpring(!hiding && o.movement==Movement::Elastic
              ? motion::Spring(std::clamp(slideMs,120,420)*100/o.speed,.35f+.002f*o.smoothing,dt)
              : spring),
          waveStep(dt*o.speed/42.f) {}

    bool advance(Icon& icon,bool over,float slots,float& zoomTarget) const {
        const float d=slots*(100.f/o.radius);
        const float strength=o.strength*.01f;
        const float amount=over ? motion::magnify(d)*strength : 0.f;
        const float weight=over ? motion::magnify(d*1.65f)*strength/.48f : 0.f;
        float lift=0.f,angle=0.f;
        switch(o.movement) {
        case Movement::Magnify:
            // Keep the total spread within the existing layout budget at wide radii.
            zoomTarget+=amount*std::min(1.f,110.f/o.radius);
            break;
        case Movement::Lift: lift=weight; break;
        case Movement::Tilt: angle=weight*std::clamp(2.f*slots,-1.f,1.f); break;
        case Movement::Elastic:
            lift=weight*.8f;
            angle=weight*.65f;
            break;
        default: break;
        }
        bool moving=movementSpring.advance(icon.lift.x,icon.lift.v,lift);
        if(movementSpring.advance(icon.angle.x,icon.angle.v,angle)) moving=true;
        const bool lit=o.light==Light::Glow || o.light==Light::Highlight || o.light==Light::Outline;
        if(spring.advance(icon.light.x,icon.light.v,lit?weight:0.f)) moving=true;

        // A single pulse per entry, with a small dead band at slot boundaries.
        const bool pulse=over && o.light==Light::Ripple && o.strength>0;
        const bool inside=pulse && std::abs(slots)<(icon.inside?.54f:.5f);
        if(inside && !icon.inside) icon.wave=0.f;
        icon.inside=inside;
        icon.wave=pulse ? std::min(1.f,icon.wave+waveStep) : 1.f;
        return moving || icon.wave<1.f;
    }

    bool advance(Spot& spot,bool over,float axis) const {
        const bool active=over && o.light==Light::Spotlight && o.strength>0;
        if(spot.alpha.x==0.f && spot.alpha.v==0.f) {
            if(!active) return false;
            spot.axis={axis,0.f};
        }
        const bool moving=active && spring.advance(spot.axis.x,spot.axis.v,axis);
        if(!active) spot.axis.v=0.f;
        // Pixel coordinates on wide desktops can be too large for the
        // normalized spring's subpixel tolerance at high refresh rates.
        if(active && std::abs(spot.axis.x-axis)<.05f && std::abs(spot.axis.v)<1.f)
            spot.axis={axis,0.f};
        return spring.advance(spot.alpha.x,spot.alpha.v,active?o.strength*.01f:0.f) || (moving && (spot.axis.x!=axis || spot.axis.v!=0.f));
    }
};
}
