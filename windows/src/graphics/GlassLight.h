#pragma once
#include <d2d1.h>
#include <wrl/client.h>

// Target-owned brushes. Only their endpoints and opacity change during motion.
class GlassLight {
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> reflection,rim;
    template<size_t N>
    static bool make(ID2D1RenderTarget* target,const D2D1_GRADIENT_STOP (&stops)[N],
                     Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush>& brush) {
        if(brush) return true;
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> colors;
        return SUCCEEDED(target->CreateGradientStopCollection(stops,static_cast<UINT32>(N),colors.GetAddressOf())) &&
            SUCCEEDED(target->CreateLinearGradientBrush({{0,0},{0,1}},colors.Get(),brush.GetAddressOf()));
    }
public:
    void reset() { reflection.Reset(); rim.Reset(); }
    void paint(ID2D1RenderTarget* target,D2D1_RECT_F r,float k,float amount,bool vertical,
               ID2D1Geometry* path,float radius=0.f) {
        if(amount<=0.f) return;
        const D2D1_GRADIENT_STOP light[]={
            {0.f,{1,1,1,.48f}},{.12f,{.88f,.95f,1,.18f}},{.42f,{1,1,1,.02f}},
            {.68f,{.48f,.7f,1,0}},{.94f,{.67f,.84f,1,.085f}},{1.f,{.92f,1,1,.28f}}};
        const D2D1_GRADIENT_STOP edge[]={
            {0.f,{1,1,1,.96f}},{.27f,{.8f,.94f,1,.14f}},{.63f,{1,1,1,.05f}},
            {.91f,{.62f,.85f,1,.69f}},{1.f,{1,1,1,.9f}}};
        if(!make(target,light,reflection) || !make(target,edge,rim)) return;
        reflection->SetStartPoint({r.left,r.top});
        reflection->SetEndPoint(vertical?D2D1::Point2F(r.right,r.top):D2D1::Point2F(r.left,r.bottom));
        reflection->SetOpacity(amount);
        rim->SetStartPoint({r.left,r.top});
        rim->SetEndPoint({r.right,r.bottom});
        rim->SetOpacity(amount);
        if(path) {
            target->FillGeometry(path,reflection.Get());
            target->DrawGeometry(path,rim.Get(),1.4f*k);
        } else {
            const D2D1_ROUNDED_RECT shape{r,radius,radius};
            target->FillRoundedRectangle(shape,reflection.Get());
            target->DrawRoundedRectangle(shape,rim.Get(),1.4f*k);
        }
    }
};
