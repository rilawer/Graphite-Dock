#ifdef NDEBUG
#undef NDEBUG
#endif
#include "graphics/D2DRenderer.h"
#include "graphics/DockBackBuffer.h"
#include <cassert>
#include <cstring>

static void checkRenderer() {
    DockBackBuffer buffer;
    D2DRenderer renderer;
    assert(SUCCEEDED(renderer.Initialize()));
    DockThemeConfig theme;
    theme.topPadding=0;
    theme.bottomPadding=0;
    theme.horizPadding=2;
    std::vector<DockRenderItem> items(1);
    auto& item=items[0];
    item.startButton=true;
    RECT hit{};
    item.hitRect=&hit;
    const ThemeColor color{10,132,255,255};
    for(int dpi:{96,120,144,168,192}) for(auto edge:{DockEdge::Bottom,DockEdge::Top,DockEdge::Left,DockEdge::Right}) {
        const int size=48*dpi/96,side=6*size;
        const RECT viewport{0,0,side,side};
        assert(buffer.ensure(side,side));
        hover::Options options{hover::Movement::Still};
        hover::Spot spot;
        auto paint=[&] {
            std::memset(buffer.pixels,0,side*side*4);
            renderer.SetHover(options,color,spot,1.f);
            assert(renderer.Draw(buffer.memoryDc,viewport,items,1,size,theme,edge));
            GdiFlush();
            const auto pixels=static_cast<const BYTE*>(buffer.pixels);
            return std::vector<BYTE>(pixels,pixels+side*side*4);
        };
        const auto rest=paint();
        const auto bounds=hit;
        assert(!IsRectEmpty(&bounds));
        const bool vertical=edge==DockEdge::Left || edge==DockEdge::Right;
        spot.axis.x=vertical ? (hit.top+hit.bottom)*.5f : (hit.left+hit.right)*.5f;
        spot.alpha.x=1.f;
        for(auto light:{hover::Light::Glow,hover::Light::Highlight,hover::Light::Ripple,
                        hover::Light::Spotlight,hover::Light::Outline}) {
            options.light=light;
            item.light=1.f;
            item.wave=.5f;
            assert(paint()!=rest);
            assert(EqualRect(&bounds,&hit));
        }
        options.light=hover::Light::Off;
        item.light=0.f;
        item.wave=1.f;
        item.lift=1.f;
        assert(paint()!=rest);
        RECT overlap{};
        assert(IntersectRect(&overlap,&bounds,&hit) && EqualRect(&overlap,&bounds));
        if(edge==DockEdge::Left) assert(hit.right>bounds.right);
        if(edge==DockEdge::Right) assert(hit.left<bounds.left);
        if(edge==DockEdge::Bottom) assert(hit.top<bounds.top);
        if(edge==DockEdge::Top) assert(hit.bottom>bounds.bottom);
        item.lift=0.f;
        item.angle=.8f;
        assert(paint()!=rest);
        item.angle=0.f;
        assert(paint()==rest && EqualRect(&hit,&bounds));
        for(auto preset:{style::Preset::Liquid,style::Preset::Graphite,style::Preset::Aurora}) {
            style::Style surface;
            surface.panelPreset(preset);
            auto draw=[&] {
                renderer.SetStyle(surface);
                renderer.SetLayout({},surface[style::Glass]!=0);
                std::memset(buffer.pixels,0,side*side*4);
                assert(renderer.Draw(buffer.memoryDc,viewport,items,1,size,surface.apply(theme),
                                     edge,surface[style::Opacity]*.01f));
                GdiFlush();
                auto bytes=static_cast<const BYTE*>(buffer.pixels);
                return std::vector<BYTE>(bytes,bytes+side*side*4);
            };
            auto image=draw();
            assert(image!=rest && !IsRectEmpty(&hit));
            surface.v[style::Shine]=100-surface[style::Shine];
            assert(draw()!=image);
            image=draw();
            surface.v[style::Direction]=2;
            assert(draw()!=image);
        }
        renderer.SetStyle(style::Style{});
        renderer.SetLayout({},false);
        assert(paint()==rest);
    }
    renderer.Shutdown();
}

int main() {
    assert(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)));
    checkRenderer();
    CoUninitialize();
}
