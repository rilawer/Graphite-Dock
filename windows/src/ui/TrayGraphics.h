#pragma once
#include "platform/TrayRules.h"
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <map>
#include <cmath>

namespace tray {
// Physical pixel coordinates, one premultiplied surface for the entire tray.
// The only raster inputs are icons supplied by applications or the shell.
struct Painter {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID2D1Factory> factory;
    Ptr<ID2D1DCRenderTarget> target;
    Ptr<ID2D1SolidColorBrush> brush;
    Ptr<IDWriteFactory> write;
    Ptr<IWICImagingFactory> wic;
    Ptr<ID2D1StrokeStyle> round;
    std::map<int,Ptr<IDWriteTextFormat>> fonts;
    std::map<HICON,Ptr<ID2D1Bitmap>> images;
    float scale=1,opacity=1;

    bool begin(HDC dc,RECT area,int dpi) {
        if(!factory && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,factory.GetAddressOf()))) return false;
        if(!write && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(write.GetAddressOf())))) return false;
        if(!round) {
            auto style=D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND,D2D1_CAP_STYLE_ROUND,
                D2D1_CAP_STYLE_ROUND,D2D1_LINE_JOIN_ROUND);
            factory->CreateStrokeStyle(style,nullptr,0,&round);
        }
        if(!target) {
            auto props=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
            if(FAILED(factory->CreateDCRenderTarget(&props,&target))) return false;
        }
        if(!brush && FAILED(target->CreateSolidColorBrush(D2D1::ColorF(0xffffff),&brush))) return false;
        if(FAILED(target->BindDC(dc,&area))) return false;
        if(scale!=dpi/96.f) {fonts.clear();images.clear();scale=dpi/96.f;}
        opacity=1;
        target->BeginDraw();
        target->SetTransform(D2D1::Matrix3x2F::Identity());
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        target->Clear(D2D1::ColorF(0,0.f));
        return true;
    }
    bool finish() {
        if(SUCCEEDED(target->EndDraw())) return true;
        images.clear();brush.Reset();target.Reset();return false;
    }
    ID2D1Brush* color(UINT32 rgb,float a=1) {
        brush->SetColor(D2D1::ColorF(rgb,a*opacity));return brush.Get();
    }
    static D2D1_RECT_F box(RECT r,float inset=0) {
        return {r.left+inset,r.top+inset,r.right-inset,r.bottom-inset};
    }
    void surface(RECT r,float radius) {
        const float k=scale;
        for(int i=8;i>0;--i) {
            auto b=box(r,-i*k*.78f);
            b.top+=k*1.6f;b.bottom+=k*1.6f;
            float curve=(radius+i*.78f)*k;
            target->FillRoundedRectangle({b,curve,curve},color(0x000000,.011f+(8-i)*.009f));
        }
        auto b=box(r,.5f*k);
        D2D1_ROUNDED_RECT shape{b,radius*k,radius*k};
        D2D1_GRADIENT_STOP stops[]={{0,D2D1::ColorF(0x303036,.963f*opacity)},
                                     {1,D2D1::ColorF(0x1d1d22,.958f*opacity)}};
        Ptr<ID2D1GradientStopCollection> colors;
        Ptr<ID2D1LinearGradientBrush> fill;
        if(SUCCEEDED(target->CreateGradientStopCollection(stops,2,&colors)) &&
           SUCCEEDED(target->CreateLinearGradientBrush({{0,b.top},{0,b.bottom}},colors.Get(),&fill)))
            target->FillRoundedRectangle(shape,fill.Get());
        else target->FillRoundedRectangle(shape,color(0x252529,.96f));
        target->DrawRoundedRectangle(shape,color(0xffffff,.16f),k);
    }
    void highlight(RECT r,float amount,bool down) {
        float rad=9*scale;
        target->FillRoundedRectangle({box(r,2*scale),rad,rad},color(0xffffff,amount*(down?.20f:.105f)));
    }
    void text(RECT r,const std::wstring& str,int size=13,bool strong=false,UINT32 ink=0xf5f5f7,bool left=false,bool symbolFont=false) {
        auto& f=fonts[size*8+strong+2*left+4*symbolFont];
        if(!f) {
            if(FAILED(write->CreateTextFormat(symbolFont?L"Segoe Fluent Icons":L"Segoe UI",nullptr,strong?DWRITE_FONT_WEIGHT_SEMI_BOLD:DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,size*scale,L"ru-RU",&f))) return;
            f->SetTextAlignment(left?DWRITE_TEXT_ALIGNMENT_LEADING:DWRITE_TEXT_ALIGNMENT_CENTER);
            if(left) {
                Ptr<IDWriteInlineObject> ellipsis;
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
                if(SUCCEEDED(write->CreateEllipsisTrimmingSign(f.Get(),&ellipsis))) f->SetTrimming(&trim,ellipsis.Get());
            }
            f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        target->DrawText(str.c_str(),static_cast<UINT32>(str.size()),f.Get(),box(r),color(ink),D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    bool icon(RECT r,HICON handle,int size) {
        if(!handle) return false;
        auto& bitmap=images[handle];
        if(!bitmap) {
            if(!wic && FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic)))) return false;
            Ptr<IWICBitmap> src;
            Ptr<IWICFormatConverter> convert;
            if(FAILED(wic->CreateBitmapFromHICON(handle,&src)) || FAILED(wic->CreateFormatConverter(&convert)) ||
               FAILED(convert->Initialize(src.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))) return false;
            Ptr<IWICBitmapScaler> scaler;
            UINT w{},h{};
            convert->GetSize(&w,&h);
            IWICBitmapSource* input=convert.Get();
            if(w>UINT(size) && h>UINT(size) && SUCCEEDED(wic->CreateBitmapScaler(&scaler)) &&
               SUCCEEDED(scaler->Initialize(input,size,size,WICBitmapInterpolationModeFant))) input=scaler.Get();
            if(FAILED(target->CreateBitmapFromWicBitmap(input,nullptr,&bitmap))) return false;
        }
        float x=float((r.left+r.right-size)/2),y=float((r.top+r.bottom-size)/2);
        target->DrawBitmap(bitmap.Get(),{x,y,x+size,y+size},opacity,D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        return true;
    }
    void fallbackIcon(RECT r,int size,Artwork art) {
        const float k=size/20.f;
        const float x=(r.left+r.right)*.5f,y=(r.top+r.bottom)*.5f;
        auto pt=[&](float a,float b){return D2D1::Point2F(x+a*k,y+b*k);};
        auto ink=color(art==Artwork::Nvidia?0x93d748:art==Artwork::Bluetooth?0x66b8ff:0xf3f3fa);
        auto line=[&](float a,float b,float c,float d){
            target->DrawLine(pt(a,b),pt(c,d),ink,1.55f*k,round.Get());
        };
        auto rect=[&](float a,float b,float c,float d){
            target->DrawRoundedRectangle({{x+a*k,y+b*k,x+c*k,y+d*k},k,k},ink,1.45f*k);
        };
        if(art==Artwork::Eject) {
            rect(-7,-3,2,8);rect(-5,-8,0,-3);
            line(3,0,5,2);line(5,2,9,-3);
        } else if(art==Artwork::Security) {
            line(-7,-5,0,-8);line(0,-8,7,-5);line(-7,-5,-6,3);line(7,-5,6,3);
            line(-6,3,0,8);line(0,8,6,3);line(0,-8,0,8);
        } else if(art==Artwork::Bluetooth) {
            line(0,-8,0,8);line(0,-8,5,-4);line(5,-4,-5,4);line(-5,-4,5,4);line(5,4,0,8);
        } else if(art==Artwork::Music) {
            line(-3,-5,6,-7);line(-3,-5,-3,5);line(6,-7,6,3);
            target->FillEllipse({pt(-5,5),2.6f*k,2.1f*k},ink);
            target->FillEllipse({pt(4,3),2.6f*k,2.1f*k},ink);
        } else if(art==Artwork::Nvidia) {
            rect(-6,-6,6,6);rect(-2,-2,2,2);
            for(float i:{-3.f,0.f,3.f}) {line(i,-8,i,-6);line(i,6,i,8);line(-8,i,-6,i);line(6,i,8,i);}
        } else {
            for(float i:{-7.f,1.f}) for(float j:{-7.f,1.f}) rect(i,j,i+5.5f,j+5.5f);
        }
    }
    void symbol(RECT r,int key,const Status& status,float angle) {
        float x=(r.left+r.right)*.5f,y=(r.top+r.bottom)*.5f;
        const float k=scale;
        auto pt=[&](float a,float b){return D2D1::Point2F(x+a*k,y+b*k);};
        auto ink=color(key==microphone?0x92c9ff:0xf2f2f6);
        auto line=[&](float a,float b,float c,float d,float width=1.5f){
            target->DrawLine(pt(a,b),pt(c,d),ink,width*k,round.Get());
        };
        auto arc=[&](float cx,float cy,float radius,float from,float to) {
            for(int i=0;i<16;++i){
                float a=from+(to-from)*i/16,b=from+(to-from)*(i+1)/16;
                line(cx+radius*cosf(a),cy+radius*sinf(a),cx+radius*cosf(b),cy+radius*sinf(b),1.35f);
            }
        };
        if(key==network){
            target->DrawRoundedRectangle({{x-8*k,y-6*k,x+8*k,y+4*k},2*k,2*k},ink,1.4f*k);
            line(0,4,0,7);line(-4,7,4,7);
            if(!status.online){line(-2,-3,2,1);line(2,-3,-2,1);}
        } else if(key==sound){
            line(-8,-2.5f,-5,-2.5f);line(-8,2.5f,-5,2.5f);line(-8,-2.5f,-8,2.5f);
            line(-5,-2.5f,-1,-6);line(-5,2.5f,-1,6);line(-1,-6,-1,6);
            if(status.mute || !status.volume){line(3,-2,7,2);line(3,2,7,-2);}
            else {arc(0,0,4,-.78f,.78f);if(status.volume>33) arc(0,0,7.5f,-.79f,.79f);}
        } else if(key==microphone){
            target->FillRoundedRectangle({{x-2.8f*k,y-8*k,x+2.8f*k,y+1.6f*k},2.8f*k,2.8f*k},ink);
            arc(0,-1,5.7f,0,3.141593f);line(0,5,0,8);
        } else {
            auto point=[&](float a,float b){return pt(a*cosf(angle)-b*sinf(angle),a*sinf(angle)+b*cosf(angle));};
            for(float side:{-5.f,5.f}) target->DrawLine(point(side,2.2f),point(0,-2.2f),ink,1.7f*k,round.Get());
        }
    }
};
}
