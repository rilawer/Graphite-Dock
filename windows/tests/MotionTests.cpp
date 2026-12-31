#ifdef NDEBUG
#undef NDEBUG
#endif
#include "graphics/MenuMotion.h"
#include <cassert>
#include <iostream>
#include <vector>

struct Icon {
    float opacity{1.f}, zoom{1.f}, spread{}, collapse{}, shift{};
};

static void checkMenuMotion() {
    using namespace motion;
    constexpr placement::Rect screen{0,0,1920,1080},normal{600,985,1320,1050};
    for(int dpi:{96,120,144,168,192}) {
        const int icon=48*dpi/96;
        const placement::Fit fit{36*dpi/96,3*dpi/96,0};
        const auto goal=MenuFrame::from(fit,65,21,9,icon);
        assert(placement::same(goal.presented(normal),placement::fitted(screen,normal,fit)));
        float sample=0;
        for(int hz:{60,120,144,240}) {
            MenuMotion m;
            const auto dt=1.f/hz;
            assert(m.retarget(goal) && !m.retarget(goal));
            assert(m.current==MenuFrame{});
            for(int i=0;i<hz/12;++i) {
                const auto before=m.current;
                assert(m.advance(dt));
                assert(m.current.compact>before.compact && m.current.compact-before.compact<.18f);
                assert(m.current.iconLoss>=before.iconLoss);
            }
            if(hz==60) sample=m.current.top;
            assert(std::abs(sample-m.current.top)<.001f);
            const auto midway=m.current,velocity=m.velocity;
            assert(m.retarget({}) && m.current==midway && m.velocity==velocity);
            for(int i=0;i<hz && m.running;++i) {
                m.advance(dt);
                assert(m.current.compact>=0 && m.current.compact<=1);
            }
            assert(!m.running && m.current==MenuFrame{} && m.velocity==MenuFrame{});
            for(auto target:{goal,MenuFrame::from({0,0,-227},65,21,9,icon),MenuFrame{}}) {
                assert(m.retarget(target));
                for(int i=0;i<hz && m.running;++i) {
                    const auto prev=m.current;
                    m.advance(dt);
                    assert(!m.retarget(target));
                    assert(std::abs(m.current.shift-prev.shift)<42.f);
                    assert(std::abs(m.current.compact-prev.compact)<.18f);
                    assert(!placement::empty(m.current.presented(normal)));
                }
                assert(!m.running && m.current==target);
            }
            m.retarget(goal);
            m.advance(3.f);
            assert(m.current.compact>0.f && m.current.compact<.3f);
            for(int i=0;i<200;++i) {
                m.retarget(i%2?goal:MenuFrame{});
                m.advance(dt);
                assert(m.current.compact>=0.f && m.current.compact<=1.f);
            }
            m.retarget({});
            for(int i=0;i<hz && m.running;++i) m.advance(dt);
            assert(m.current==MenuFrame{} && !m.running);
        }
    }
}

int main() {
    checkMenuMotion();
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
