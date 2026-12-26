#ifdef NDEBUG
#undef NDEBUG
#endif
#include "graphics/Motion.h"
#include <cassert>
#include <iostream>
#include <vector>

struct Icon {
    float opacity{1.f}, zoom{1.f}, spread{}, collapse{}, shift{};
};

int main() {
    using namespace motion;
    int cases = 0;
    for (float ratio : {.4f, .57f, .81f, .84f, 1.f}) {
        for (int duration : {120, 300, 390, 600, 1500}) {
            float reference = 0.f;
            for (int hz : {60, 120, 144, 240}) {
                Spring curve(duration, ratio, 1.f/hz);
                float x = 0.f, v = 0.f;
                for (int n=0; n<hz/6; ++n) curve.advance(x,v,1.f);
                if (hz==60) reference = x;
                assert(std::abs(x-reference)<.0002f);
                for (int n=0; n<10*hz; ++n) {
                    if (!curve.advance(x,v,1.f)) break;
                    assert(std::isfinite(x) && x >= 0.f && x < 1.3f);
                }
                assert(x==1.f && v==0.f);
                ++cases;
            }
        }
    }
    assert(magnify(0.f)==.48f && magnify(1.f)==magnify(-1.f) && magnify(2.2f)==0.f);
    assert(travelMs(380,1.f)==380.f && travelMs(380,-.25f)==190.f);
    for (int size : {32,48,80,120,160}) {
        for (int spacing : {0, 12, 40}) {
            for (int count = 2; count<=32; ++count) {
                const int gap = size/4;
                const int step = size + spacing;
                std::vector<Icon> icons(count);
                for (int n=0; n<=100; ++n) {
                    icons.back().opacity=n*.01f;
                    auto layout=arrange(icons,count-1,size,spacing,gap);
                    const float missing = (step+gap)*(1.f-icons.back().opacity);
                    assert(std::abs(layout.extension+.5f*missing)<.001f);
                    assert(std::abs(icons.front().shift-.5f*missing)<.001f);
                    assert(layout.dividerAlpha==icons.back().opacity);
                    ++cases;
                }
                for (int k=0; k<=4*(count-1); ++k) {
                    for (int j=0; j<count; ++j) icons[j].zoom=1.f+magnify(j-k*.25f);
                    auto layout=arrange(icons,1,size,spacing,gap);
                    assert(layout.extension<=size*.59f);
                    for (int j=1; j<count; ++j) {
                        const float separation=step+icons[j].shift-icons[j-1].shift;
                        assert(separation+.001f >= size*(icons[j].zoom+icons[j-1].zoom)*.5f);
                    }
                    ++cases;
                }
                // Start dragging directly from maximum hover. The first
                // frame must retain most of the width, then converge to rest.
                for (int hz : {60, 120, 144}) {
                    for (int j=0; j<count; ++j) icons[j].zoom=1.f+magnify(j-1.f);
                    const auto initial=arrange(icons,1,size,spacing,gap).extension;
                    float last=initial;
                    std::vector<float> v(count);
                    Spring shrink(300,.84f,1.f/hz);
                    for (int frame=0; frame<hz; ++frame) {
                        for (int j=0; j<count; ++j) shrink.advance(icons[j].zoom,v[j],1.f);
                        const auto ext=arrange(icons,1,size,spacing,gap).extension;
                        if (!frame) assert(ext>.90f*initial && ext<initial);
                        assert(std::abs(ext-last)<.2f*initial);
                        last=ext;
                    }
                    assert(last==0.f);
                    ++cases;
                }
            }
        }
    }
    std::cout << cases << " motion and layout checks OK\n";
}
