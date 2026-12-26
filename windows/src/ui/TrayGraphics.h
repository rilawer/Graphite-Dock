#pragma once
#include <d2d1.h>
#include <wincodec.h>
#include <wrl/client.h>
namespace tray {
struct Painter {
    Microsoft::WRL::ComPtr<ID2D1Factory> factory;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> target;
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    COLORREF background{};
    bool bind(HDC dc,RECT area) {
        if(!factory && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,factory.GetAddressOf()))) return false;
        auto props=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
          D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE),96,96);
        if(!target && FAILED(factory->CreateDCRenderTarget(&props,&target))) return false;
        if(FAILED(target->BindDC(dc,&area))) return false;
        target->BeginDraw();
        target->Clear(D2D1::ColorF(GetRValue(background)/255.f,GetGValue(background)/255.f,GetBValue(background)/255.f));
        return true;
    }
    void finish(){if(FAILED(target->EndDraw())) target.Reset();}
    bool icon(HDC dc,RECT r,HICON handle,int size) {
        using Microsoft::WRL::ComPtr;
        if(!wic && FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic)))) return false;
        ComPtr<IWICBitmap> src;
        ComPtr<IWICFormatConverter> convert;
        if(FAILED(wic->CreateBitmapFromHICON(handle,&src)) || FAILED(wic->CreateFormatConverter(&convert)) ||
           FAILED(convert->Initialize(src.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))) return false;
        int x=(r.left+r.right-size)/2,y=(r.top+r.bottom-size)/2;
        if(!bind(dc,{x,y,x+size,y+size})) return false;
        ComPtr<ID2D1Bitmap> bitmap;
        bool ok=SUCCEEDED(target->CreateBitmapFromWicBitmap(convert.Get(),nullptr,&bitmap));
        if(ok) target->DrawBitmap(bitmap.Get(),D2D1::RectF(0,0,float(size),float(size)),1,D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        finish();
        return ok;
    }
    bool arrow(HDC dc,RECT r,bool open) {
        InflateRect(&r,-(r.right-r.left)/5,-(r.bottom-r.top)/5);
        if(!bind(dc,r)) return false;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
        bool ok=SUCCEEDED(target->CreateSolidColorBrush(D2D1::ColorF(0xf5f5f7),&brush));
        if(ok){
            float x=(r.right-r.left)*.5f,y=(r.bottom-r.top)*.5f,d=x*.48f,h=(open?-1:1)*d*.46f;
            for(float side:{-d,d}) target->DrawLine({x+side,y+h},{x,y-h},brush.Get(),x*.15f);
        }
        finish();return ok;
    }
};
}
