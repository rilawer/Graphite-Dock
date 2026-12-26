#pragma once
#include "graphics/D2DRenderer.h"
#include "graphics/DockBackBuffer.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace settingsui {
// The preview owns its render target. It never writes to the live dock hit rectangles.
struct Preview {
    D2DRenderer renderer;
    DockBackBuffer layer;
    DockBackBuffer wallpaper;
    bool initialized{}, dirty=true;
    void reset() {
        renderer.Shutdown();
        initialized=false;
        layer.reset();
        wallpaper.reset();
        dirty=true;
    }
    void landscape(int w,int h) {
        if(wallpaper.width==w && wallpaper.height==h) return;
        if(!wallpaper.ensure(w,h)) return;
        auto pixels=static_cast<DWORD*>(wallpaper.pixels);
        for(int x=0;x<w;++x) {
            const float u=static_cast<float>(x)/w;
            const float ridge=.60f+.23f*std::sin(u*7.f-1.6f)+.05f*std::sin(16.f*u);
            const float front=.80f+.21f*std::sin(u*6.f+.35f);
            const float sun=std::exp(-11.f*(u-.74f)*(u-.74f));
            for(int y=0;y<h;++y) {
                const float v=static_cast<float>(y)/h;
                const float glow=sun*(.45f+.55f*v);
                float r=45+132*glow+33*v, g=62+48*glow+22*v, b=121+55*glow+52*v;
                if(v>ridge) { r=57+54*glow; g=70+9*glow; b=134+34*glow; }
                if(v>front) { r=26+36*u; g=43+16*u; b=92+28*u; }
                pixels[y*w+x]=0xff000000u|(static_cast<DWORD>(r)<<16)|(static_cast<DWORD>(g)<<8)|static_cast<DWORD>(b);
            }
        }
    }
    template<class Items>
    bool paint(HDC dc, RECT dest, const Items& apps, const DockThemeConfig& theme,
               const style::Style& styleData, bool tiles, int size,int gap,int opacity,bool glass,float factor) {
        const int w=dest.right-dest.left,h=dest.bottom-dest.top;
        landscape(w,h);
        if(wallpaper.memoryDc) BitBlt(dc,dest.left,dest.top,w,h,wallpaper.memoryDc,0,0,SRCCOPY);
        if(!initialized) {
            initialized=SUCCEEDED(renderer.Initialize());
            if(!initialized) { renderer.Shutdown(); return false; }
        }
        if(layer.width!=w || layer.height!=h) dirty=true;
        if(!layer.ensure(w,h)) return false;
        if(dirty) {
            std::vector<DockRenderItem> sample;
            int pins=0;
            for(const auto& item:apps) {
                if(item.removing) continue;
                if(item.pinned) ++pins;
                sample.push_back({item.id,item.icon,item.highResolutionIcon,
                    item.decodedIconPixels.empty()?nullptr:item.decodedIconPixels.data(),
                    item.decodedIconWidth,item.decodedIconHeight,nullptr,item.running,item.active,
                    static_cast<UINT>(item.windows.size()),item.iconAccent,item.fixedPosition});
                if(sample.size()==7) break;
            }
            if(sample.empty()) return false;
            // Reserve room for the renderer's two animation margins and theme padding.
            const float length=static_cast<float>(sample.size())*(size+gap)+size*4.f;
            const float ratio=std::min(factor*.72f,static_cast<float>(w)/length);
            const int edge=std::max(8,static_cast<int>(std::lround(size*ratio)));
            const int spacing=static_cast<int>(std::lround(gap*ratio));
            renderer.SetStyle(styleData);
            renderer.SetLayout({0.f,0.f,1.f},glass);
            const int viewHeight=std::min(h,static_cast<int>(std::lround(edge*1.96f)));
            const int top=(h-viewHeight)/2;
            GdiFlush();
            std::memset(layer.pixels,0,static_cast<std::size_t>(w)*h*4);
            if(!renderer.Draw(layer.memoryDc,RECT{0,top,w,top+viewHeight},sample,pins,edge,
                              theme,DockEdge::Bottom,opacity*.01f,spacing,tiles)) return false;
            dirty=false;
        }
        return AlphaBlend(dc,dest.left,dest.top,w,h,layer.memoryDc,0,0,w,h,
                          BLENDFUNCTION{AC_SRC_OVER,0,255,AC_SRC_ALPHA})!=FALSE;
    }
};
}
