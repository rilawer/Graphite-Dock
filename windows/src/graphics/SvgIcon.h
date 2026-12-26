#pragma once
#include <d2d1_3.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <vector>
#include <cstring>
#include <shlwapi.h>

// Render only when a file is decoded. No D3D objects are allocated per animation frame.
inline bool DecodeSvgIcon(const wchar_t* file,std::vector<BYTE>& pixels,UINT& width,UINT& height) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IStream> stream;
    if(FAILED(SHCreateStreamOnFileEx(file,STGM_READ|STGM_SHARE_DENY_WRITE,0,FALSE,nullptr,stream.GetAddressOf()))) return false;
    STATSTG stat{};
    if(FAILED(stream->Stat(&stat,STATFLAG_NONAME)) || stat.cbSize.QuadPart>4194304) return false;
    ComPtr<ID3D11Device> d3d;
    if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        nullptr,0,D3D11_SDK_VERSION,d3d.GetAddressOf(),nullptr,nullptr))) return false;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<ID2D1Device> device;
    ComPtr<ID2D1DeviceContext> base;
    ComPtr<ID2D1DeviceContext5> dc;
    if(FAILED(d3d.As(&dxgi)) || FAILED(D2D1CreateDevice(dxgi.Get(),nullptr,device.GetAddressOf())) ||
       FAILED(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,base.GetAddressOf())) ||
       FAILED(base.As(&dc))) return false;
    constexpr UINT edge=256;
    ComPtr<ID2D1SvgDocument> svg;
    if(FAILED(dc->CreateSvgDocument(stream.Get(),{256.f,256.f},svg.GetAddressOf()))) return false;
    ComPtr<ID2D1SvgElement> root;
    svg->GetRoot(root.GetAddressOf());
    if(!root) return false;
    D2D1_SVG_VIEWBOX box{};
    // The Windows SDK exposes viewBox through the explicit POD overload.
    constexpr auto boxType=D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX;
    constexpr UINT32 boxBytes=static_cast<UINT32>(sizeof(box));
    if(FAILED(root->GetAttributeValue(L"viewBox",boxType,&box,boxBytes)) || box.width<=0 || box.height<=0) {
        D2D1_SVG_LENGTH w{},h{};
        if(SUCCEEDED(root->GetAttributeValue(L"width",&w)) && SUCCEEDED(root->GetAttributeValue(L"height",&h)) &&
           w.units==D2D1_SVG_LENGTH_UNITS_NUMBER && h.units==D2D1_SVG_LENGTH_UNITS_NUMBER &&
           w.value>0 && h.value>0) {
            box=D2D1_SVG_VIEWBOX{0,0,w.value,h.value};
            if(FAILED(root->SetAttributeValue(L"viewBox",boxType,&box,boxBytes))) return false;
        }
    }
    root->SetAttributeValue(L"width",D2D1_SVG_LENGTH{256.f,D2D1_SVG_LENGTH_UNITS_NUMBER});
    root->SetAttributeValue(L"height",D2D1_SVG_LENGTH{256.f,D2D1_SVG_LENGTH_UNITS_NUMBER});
    ComPtr<ID2D1Bitmap1> target,read;
    D2D1_BITMAP_PROPERTIES1 props{};
    props.pixelFormat={DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED};
    props.dpiX=props.dpiY=96.f;
    props.bitmapOptions=D2D1_BITMAP_OPTIONS_TARGET;
    if(FAILED(base->CreateBitmap({edge,edge},nullptr,0,&props,target.GetAddressOf()))) return false;
    props.bitmapOptions=static_cast<D2D1_BITMAP_OPTIONS>(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW);
    if(FAILED(base->CreateBitmap({edge,edge},nullptr,0,&props,read.GetAddressOf()))) return false;
    dc->SetTarget(target.Get());
    dc->BeginDraw();
    dc->Clear(nullptr);
    dc->DrawSvgDocument(svg.Get());
    if(FAILED(dc->EndDraw())) return false;
    dc->SetTarget(nullptr);
    if(FAILED(read->CopyFromBitmap(nullptr,target.Get(),nullptr))) return false;
    D2D1_MAPPED_RECT map{};
    std::vector<BYTE> output(edge*edge*4);
    if(FAILED(read->Map(D2D1_MAP_OPTIONS_READ,&map))) return false;
    for(UINT i=0;i<edge;++i) std::memcpy(output.data()+i*edge*4,map.bits+i*map.pitch,edge*4);
    read->Unmap();
    for(size_t i=3;i<output.size();i+=4) if(output[i]) {
        pixels.swap(output);
        width=height=edge;
        return true;
    }
    return false;
}
