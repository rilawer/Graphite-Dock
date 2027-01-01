#include "DockRules.h"
#include "D2DRenderer.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <unordered_set>

using Microsoft::WRL::ComPtr;

namespace {
constexpr float kBezier = 0.552284749831f;

D2D1_COLOR_F ToD2DColor(ThemeColor color, float alphaMultiplier = 1.0f) noexcept {
    constexpr float scale = 1.0f / 255.0f;
    return D2D1_COLOR_F{
        static_cast<float>(color.r) * scale,
        static_cast<float>(color.g) * scale,
        static_cast<float>(color.b) * scale,
        static_cast<float>(color.a) * scale * alphaMultiplier
    };
}

int ThemePixels(double tenthsOfPercent, int iconSize) {
    return static_cast<int>(std::lround(tenthsOfPercent * static_cast<double>(iconSize) / 10.0));
}
}

HRESULT D2DRenderer::Initialize() {
    HRESULT hr = D2D1CreateFactory(
        D2D1_FACTORY_TYPE_SINGLE_THREADED,
        __uuidof(ID2D1Factory),
        nullptr,
        reinterpret_cast<void**>(m_factory.GetAddressOf()));
    if (FAILED(hr)) return hr;

    hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(m_wicFactory.GetAddressOf()));
    if (FAILED(hr)) return hr;
    return CreateRenderTarget();
}

HRESULT D2DRenderer::CreateRenderTarget() {
    if (!m_factory) return E_UNEXPECTED;
    const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f,
        D2D1_RENDER_TARGET_USAGE_NONE,
        D2D1_FEATURE_LEVEL_DEFAULT);
    return m_factory->CreateDCRenderTarget(&properties, m_target.GetAddressOf());
}

HRESULT D2DRenderer::SetSolidBrushColor(D2D1_COLOR_F color) {
    if (!m_target) return E_UNEXPECTED;
    if (!m_solidBrush) {
        return m_target->CreateSolidColorBrush(color, m_solidBrush.GetAddressOf());
    }
    m_solidBrush->SetColor(color);
    return S_OK;
}

HRESULT D2DRenderer::DrawStartGlyph(const D2D1_RECT_F& bounds, float opacity) {
    if (!m_target) return E_INVALIDARG;
    const float width = bounds.right - bounds.left;
    const float height = bounds.bottom - bounds.top;
    const float size = std::min(width, height);
    if (size < 4.0f) return E_INVALIDARG;
    const float cx = (bounds.left + bounds.right) * 0.5f;
    const float cy = (bounds.top + bounds.bottom) * 0.5f;
    const float alpha = std::clamp(opacity, 0.0f, 1.0f);
    // Mandatory fixed Windows Start button. Use the familiar four-pane
    // Windows mark, rendered natively so it follows DPI and hover scaling.
    const float tile = size * 0.285f;
    const float gap = size * 0.055f;
    const float total = tile * 2.0f + gap;
    const float left = cx - total * 0.5f;
    const float top = cy - total * 0.5f;
    const D2D1_COLOR_F windowsBlue{ 0.0f, 0.56f, 0.98f, alpha };
    if (SUCCEEDED(SetSolidBrushColor(windowsBlue))) {
        for (int row = 0; row < 2; ++row) {
            for (int column = 0; column < 2; ++column) {
                const float x = left + static_cast<float>(column) * (tile + gap);
                const float y = top + static_cast<float>(row) * (tile + gap);
                const D2D1_ROUNDED_RECT pane{
                    D2D1::RectF(x, y, x + tile, y + tile), size * 0.035f, size * 0.035f
                };
                m_target->FillRoundedRectangle(&pane, m_solidBrush.Get());
            }
        }
    }
    return S_OK;
}

HRESULT D2DRenderer::EnsureIndicatorGlowBrush(const ThemeColor& color) {
    if (!m_target) return E_UNEXPECTED;
    const bool colorChanged = !m_hasIndicatorGlowColor ||
        m_indicatorGlowColor.r != color.r || m_indicatorGlowColor.g != color.g ||
        m_indicatorGlowColor.b != color.b || m_indicatorGlowColor.a != color.a;
    if (m_indicatorGlowBrush && !colorChanged) return S_OK;

    m_indicatorGlowBrush.Reset();
    m_indicatorGlowStops.Reset();
    D2D1_GRADIENT_STOP stops[6]{};
    stops[0] = { 0.0f, D2D1_COLOR_F{ 1.0f, 1.0f, 1.0f, 1.0f } };
    stops[1] = { 0.10f, ToD2DColor(color) };
    stops[2] = { 0.20f, ToD2DColor(color, 0.60f) };
    stops[3] = { 0.25f, ToD2DColor(color, 0.25f) };
    stops[4] = { 0.50f, ToD2DColor(color, 0.15f) };
    stops[5] = { 1.0f, ToD2DColor(color, 0.0f) };
    HRESULT hr = m_target->CreateGradientStopCollection(
        stops, ARRAYSIZE(stops), D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
        m_indicatorGlowStops.GetAddressOf());
    if (FAILED(hr)) return hr;

    const D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES radial{
        D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(0.0f, 0.0f), 1.0f, 1.0f
    };
    hr = m_target->CreateRadialGradientBrush(radial, m_indicatorGlowStops.Get(),
                                             m_indicatorGlowBrush.GetAddressOf());
    if (SUCCEEDED(hr)) {
        m_indicatorGlowColor = color;
        m_hasIndicatorGlowColor = true;
    }
    return hr;
}

namespace {
// Render variants are keyed by the requested output edge. Animation uses one
// 2x source bitmap and lets Direct2D interpolate between sizes without asking
// WIC to resample a new image on each zoom step.
UINT IconCacheEdge(int requestedPixelSize) noexcept {
    return static_cast<UINT>(std::clamp(requestedPixelSize, 16, 512));
}


int GlyphSize(int size, bool tiles) noexcept {
    return tiles ? std::max(1, static_cast<int>(std::lround(size * .85f))) : size;
}

int IconResolution(const DockRenderItem& item, int base, bool tiles) noexcept {
    const int size = GlyphSize(base, tiles);
    const bool enlarged = std::lround(base * item.zoom * item.pressScale) > base;
    return enlarged ? size * 2 : size;
}

D2D1_RECT_F GlyphRect(int x, int y, int size, bool tiles, UINT w, UINT h) noexcept {
    const float scale = static_cast<float>(GlyphSize(size, tiles)) / std::max(w, h);
    const float width = std::max(1.f, std::round(w * scale));
    const float height = std::max(1.f, std::round(h * scale));
    const float left = x + std::floor((size-width)*.5f);
    const float top = y + std::floor((size-height)*.5f);
    return D2D1::RectF(left, top, left+width, top+height);
}

void ApplyPanelOpacity(DockThemeConfig& theme, float opacity) noexcept {
    const float factor = std::clamp(opacity, 0.0f, 1.0f);
    auto scale = [factor](ThemeColor& color) {
        color.a = static_cast<std::uint8_t>(std::clamp(
            static_cast<int>(std::lround(static_cast<float>(color.a) * factor)), 0, 255));
    };
    scale(theme.fillStartColor);
    scale(theme.fillEndColor);
    scale(theme.outerStrokeColor);
    scale(theme.innerStrokeColor);
}

bool SameColor(const ThemeColor& a, const ThemeColor& b) noexcept {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

bool SameRect(const D2D1_RECT_F& a, const D2D1_RECT_F& b) noexcept {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

HRESULT MakePbgraSource(IWICImagingFactory* factory,
                        IWICBitmapSource* source,
                        ComPtr<IWICFormatConverter>& converter,
                        UINT& width,
                        UINT& height) {
    if (!factory || !source) return E_INVALIDARG;

    ComPtr<IWICFormatConverter> candidate;
    HRESULT hr = factory->CreateFormatConverter(candidate.GetAddressOf());
    if (FAILED(hr)) return hr;

    hr = candidate->Initialize(source,
                               GUID_WICPixelFormat32bppPBGRA,
                               WICBitmapDitherTypeNone,
                               nullptr,
                               0.0,
                               WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) return hr;

    hr = candidate->GetSize(&width, &height);
    if (FAILED(hr) || width == 0 || height == 0 || width > 4096 || height > 4096) {
        return FAILED(hr) ? hr : E_INVALIDARG;
    }

    // Shell can return a bitmap with a zeroed alpha channel while reporting
    // success. Reject such a source so the HICON fallback can be used.
    const std::uint64_t stride64 = static_cast<std::uint64_t>(width) * 4u;
    const std::uint64_t bytes64 = stride64 * static_cast<std::uint64_t>(height);
    if (stride64 > static_cast<std::uint64_t>(std::numeric_limits<UINT>::max()) ||
        bytes64 > 64u * 1024u * 1024u) return E_OUTOFMEMORY;

    const UINT stride = static_cast<UINT>(stride64);
    std::vector<BYTE> pixels(static_cast<std::size_t>(bytes64));
    hr = candidate->CopyPixels(nullptr, stride, static_cast<UINT>(bytes64), pixels.data());
    if (FAILED(hr)) return hr;

    bool hasVisiblePixel = false;
    for (std::size_t offset = 3; offset < pixels.size(); offset += 4) {
        if (pixels[offset] != 0) {
            hasVisiblePixel = true;
            break;
        }
    }
    if (!hasVisiblePixel) return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

    converter = candidate;
    return S_OK;
}
}

HRESULT D2DRenderer::EnsurePanelResources(CachedPanelResources& cache,
                                                const D2D1_RECT_F& rect,
                                                float topRadius,
                                                float bottomRadius,
                                                int lineWidth,
                                                const DockThemeConfig& theme,
                                                bool horizontalGradient) {
    if (!m_target) return E_UNEXPECTED;
    const bool unchanged = cache.valid && cache.direction==m_style[style::Direction] && SameRect(cache.rect, rect) &&
        cache.topRadius == topRadius && cache.bottomRadius == bottomRadius &&
        cache.lineWidth == lineWidth && cache.horizontalGradient == horizontalGradient &&
        SameColor(cache.fillStart, theme.fillStartColor) &&
        SameColor(cache.fillEnd, theme.fillEndColor) &&
        SameColor(cache.innerStroke, theme.innerStrokeColor);
    if (unchanged) return S_OK;

    CachedPanelResources next{};
    next.rect = rect;
    next.topRadius = topRadius;
    next.bottomRadius = bottomRadius;
    next.lineWidth = lineWidth;
    next.horizontalGradient = horizontalGradient;
    next.direction=m_style[style::Direction];
    next.fillStart = theme.fillStartColor;
    next.fillEnd = theme.fillEndColor;
    next.innerStroke = theme.innerStrokeColor;

    D2D1_GRADIENT_STOP fillStops[2]{
        { 0.0f, ToD2DColor(theme.fillStartColor) },
        { 1.0f, ToD2DColor(theme.fillEndColor) }
    };
    HRESULT hr = m_target->CreateGradientStopCollection(
        fillStops, ARRAYSIZE(fillStops), D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
        next.fillStops.GetAddressOf());
    if (FAILED(hr)) return hr;

    const bool across=next.direction==1?!horizontalGradient:horizontalGradient;
    const auto fillGradient=D2D1::LinearGradientBrushProperties(
        D2D1::Point2F(rect.left,rect.top),
        D2D1::Point2F(across || next.direction==2 ? rect.right:rect.left,
                      !across || next.direction==2 ? rect.bottom:rect.top));
    hr = m_target->CreateLinearGradientBrush(fillGradient, next.fillStops.Get(),
                                              next.fillBrush.GetAddressOf());
    if (FAILED(hr)) return hr;
    hr = CreateRoundedGeometry(rect, topRadius, bottomRadius, next.outerGeometry);
    if (FAILED(hr)) return hr;

    const float panelWidth = rect.right - rect.left;
    const float panelHeight = rect.bottom - rect.top;
    if (lineWidth > 0 && theme.innerStrokeColor.a > 0 &&
        panelWidth > static_cast<float>(lineWidth * 3) &&
        panelHeight > static_cast<float>(lineWidth * 3)) {
        const float inset = std::max(1.0f, static_cast<float>(lineWidth) * 1.5f);
        const D2D1_RECT_F innerRect = D2D1::RectF(
            rect.left + inset, rect.top + inset,
            rect.right - inset, rect.bottom - inset);
        hr = CreateRoundedGeometry(innerRect, std::max(0.0f, topRadius - inset),
                                   std::max(0.0f, bottomRadius - inset), next.innerGeometry);
        if (FAILED(hr)) return hr;

        D2D1_GRADIENT_STOP innerStops[4]{
            { 0.0f, ToD2DColor(theme.innerStrokeColor, 0.50f) },
            { 0.25f, ToD2DColor(theme.innerStrokeColor, 0.12f) },
            { 0.75f, ToD2DColor(theme.innerStrokeColor, 0.08f) },
            { 1.0f, ToD2DColor(theme.innerStrokeColor, 0.19f) }
        };
        hr = m_target->CreateGradientStopCollection(
            innerStops, ARRAYSIZE(innerStops), D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
            next.innerStops.GetAddressOf());
        if (FAILED(hr)) return hr;

        const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES innerGradient = horizontalGradient
            ? D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(innerRect.left, innerRect.top), D2D1::Point2F(innerRect.right, innerRect.top))
            : D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(innerRect.left, innerRect.top), D2D1::Point2F(innerRect.left, innerRect.bottom));
        hr = m_target->CreateLinearGradientBrush(innerGradient, next.innerStops.Get(),
                                                  next.innerBrush.GetAddressOf());
        if (FAILED(hr)) return hr;
    }

    next.valid = true;
    cache = std::move(next);
    return S_OK;
}

HRESULT D2DRenderer::EnsureActiveItemGradient(const ThemeColor& color, int style) {
    if (!m_target) return E_UNEXPECTED;
    const int gradientStyle = (style == 4 || style == 5) ? 4 : 1;
    if (m_hasActiveGradient && gradientStyle == m_activeGradientStyle &&
        SameColor(color, m_activeGradientColor) && m_activeGradientStops &&
        ((gradientStyle == 4 && m_activeRadialBrush) ||
         (gradientStyle == 1 && m_activeLinearBrush))) return S_OK;

    m_activeGradientStops.Reset();
    m_activeLinearBrush.Reset();
    m_activeRadialBrush.Reset();
    D2D1_GRADIENT_STOP stops[2]{
        { 0.0f, ToD2DColor(color, 0.05f) },
        { 1.0f, ToD2DColor(color, gradientStyle == 4 ? 0.55f : 0.40f) }
    };
    HRESULT hr = m_target->CreateGradientStopCollection(
        stops, ARRAYSIZE(stops), D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
        m_activeGradientStops.GetAddressOf());
    if (FAILED(hr)) return hr;

    if (gradientStyle == 4) {
        const D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES radial{
            D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(0.0f, 0.0f), 1.0f, 1.0f
        };
        hr = m_target->CreateRadialGradientBrush(radial, m_activeGradientStops.Get(),
                                                  m_activeRadialBrush.GetAddressOf());
    } else {
        const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES gradient{
            D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(0.0f, 1.0f)
        };
        hr = m_target->CreateLinearGradientBrush(gradient, m_activeGradientStops.Get(),
                                                  m_activeLinearBrush.GetAddressOf());
    }
    if (SUCCEEDED(hr)) {
        m_activeGradientColor = color;
        m_activeGradientStyle = gradientStyle;
        m_hasActiveGradient = true;
    }
    return hr;
}

HRESULT D2DRenderer::EnsureIconBitmap(std::uint64_t cacheKey,
                                      const DockRenderItem& item,
                                      int requestedPixelSize) {
    if (!m_target || !m_wicFactory) return E_UNEXPECTED;
    if (cacheKey == 0) return E_INVALIDARG;

    CachedIcon& cached = m_iconCache[cacheKey];
    if (cached.sourceIcon != item.fallbackIcon ||
        cached.sourceBitmap != item.highResolutionIcon ||
        cached.sourceDecodedPixels != item.decodedPixels ||
        cached.sourceDecodedWidth != item.decodedWidth ||
        cached.sourceDecodedHeight != item.decodedHeight) {
        cached.sourcePixels.Reset();
        cached.sourceWidth = 0;
        cached.sourceHeight = 0;
        cached.variants.clear();
        cached.sourceIcon = item.fallbackIcon;
        cached.sourceBitmap = item.highResolutionIcon;
        cached.sourceDecodedPixels = item.decodedPixels;
        cached.sourceDecodedWidth = item.decodedWidth;
        cached.sourceDecodedHeight = item.decodedHeight;
    }

    // Runtime pixels are already premultiplied. Give them the same bounded
    // two-resolution WIC cache as Shell icons, including the native idle size.
    if (!cached.sourcePixels && item.decodedPixels && item.decodedWidth && item.decodedHeight) {
        const auto limit = std::numeric_limits<UINT>::max();
        if (item.decodedWidth > limit / 4u / item.decodedHeight) return E_INVALIDARG;
        const UINT stride = item.decodedWidth * 4u;
        ComPtr<IWICBitmap> bitmap;
        HRESULT decoded = m_wicFactory->CreateBitmapFromMemory(item.decodedWidth, item.decodedHeight,
            GUID_WICPixelFormat32bppPBGRA, stride, stride * item.decodedHeight,
            const_cast<BYTE*>(item.decodedPixels), bitmap.GetAddressOf());
        if (SUCCEEDED(decoded)) {
            cached.sourcePixels = bitmap;
            cached.sourceWidth = item.decodedWidth;
            cached.sourceHeight = item.decodedHeight;
        }
    }

    // Prepare both candidates once and keep the source with the largest real
    // pixel dimensions. In normal cases the Shell image is 256px while the
    // SHGetFileInfo HICON is the legacy 32px image.
    if (!cached.sourcePixels) {
        ComPtr<IWICFormatConverter> shellPixels;
        ComPtr<IWICFormatConverter> iconPixels;
        UINT shellWidth = 0, shellHeight = 0;
        UINT iconWidth = 0, iconHeight = 0;
        HRESULT shellHr = E_FAIL;
        HRESULT iconHr = E_FAIL;

        if (item.highResolutionIcon) {
            ComPtr<IWICBitmap> shellBitmap;
            shellHr = m_wicFactory->CreateBitmapFromHBITMAP(
                item.highResolutionIcon, nullptr, WICBitmapUseAlpha, shellBitmap.GetAddressOf());
            if (SUCCEEDED(shellHr)) {
                shellHr = MakePbgraSource(m_wicFactory.Get(), shellBitmap.Get(),
                                          shellPixels, shellWidth, shellHeight);
            }
        }

        if (item.fallbackIcon) {
            ComPtr<IWICBitmap> iconBitmap;
            iconHr = m_wicFactory->CreateBitmapFromHICON(item.fallbackIcon, iconBitmap.GetAddressOf());
            if (SUCCEEDED(iconHr)) {
                iconHr = MakePbgraSource(m_wicFactory.Get(), iconBitmap.Get(),
                                         iconPixels, iconWidth, iconHeight);
            }
        }

        const UINT shellEdge = std::max(shellWidth, shellHeight);
        const UINT iconEdge = std::max(iconWidth, iconHeight);
        if (SUCCEEDED(shellHr) && (FAILED(iconHr) || shellEdge >= iconEdge)) {
            cached.sourcePixels = shellPixels;
            cached.sourceWidth = shellWidth;
            cached.sourceHeight = shellHeight;
        } else if (SUCCEEDED(iconHr)) {
            cached.sourcePixels = iconPixels;
            cached.sourceWidth = iconWidth;
            cached.sourceHeight = iconHeight;
        } else {
            return FAILED(shellHr) ? shellHr : iconHr;
        }
    }

    const UINT edge = IconCacheEdge(requestedPixelSize);
    const auto existing = std::find_if(cached.variants.begin(), cached.variants.end(),
        [edge](const CachedVariant& variant) { return variant.edge == edge && variant.bitmap; });
    if (existing != cached.variants.end()) return S_OK;

    if (cached.sourceWidth == 0 || cached.sourceHeight == 0) return E_UNEXPECTED;
    const UINT sourceEdge = std::max(cached.sourceWidth, cached.sourceHeight);
    const double scale = static_cast<double>(edge) / static_cast<double>(sourceEdge);
    const UINT scaledWidth = std::max<UINT>(1, static_cast<UINT>(std::lround(cached.sourceWidth * scale)));
    const UINT scaledHeight = std::max<UINT>(1, static_cast<UINT>(std::lround(cached.sourceHeight * scale)));

    ComPtr<IWICBitmapScaler> scaler;
    HRESULT hr = m_wicFactory->CreateBitmapScaler(scaler.GetAddressOf());
    if (FAILED(hr)) return hr;

    // HighQualityCubic is available on Windows 10 and is especially useful for
    // reducing large multi-resolution icons. Cubic is used when enlarging.
    const WICBitmapInterpolationMode interpolation = edge < sourceEdge
        ? WICBitmapInterpolationModeHighQualityCubic
        : WICBitmapInterpolationModeCubic;
    hr = scaler->Initialize(cached.sourcePixels.Get(), scaledWidth, scaledHeight, interpolation);
    if (FAILED(hr)) return hr;

    CachedVariant variant{};
    variant.edge = edge;
    variant.width = scaledWidth;
    variant.height = scaledHeight;
    hr = m_target->CreateBitmapFromWicBitmap(scaler.Get(), nullptr, variant.bitmap.GetAddressOf());
    if (FAILED(hr)) return hr;

    // Keep the per-item variant cache bounded in case DPI or user scaling
    // changes while the dock remains alive.
    constexpr std::size_t kMaxIconVariants = 2;
    if (cached.variants.size() >= kMaxIconVariants) cached.variants.erase(cached.variants.begin());
    cached.variants.push_back(std::move(variant));
    return S_OK;
}

const D2DRenderer::CachedVariant* D2DRenderer::FindIconVariant(
    std::uint64_t cacheKey, int requestedPixelSize) const noexcept {
    const auto cached = m_iconCache.find(cacheKey);
    if (cached == m_iconCache.end()) return nullptr;
    const UINT edge = IconCacheEdge(requestedPixelSize);
    const auto& variants = cached->second.variants;
    const auto it = std::find_if(variants.begin(), variants.end(),
        [edge](const CachedVariant& variant) { return variant.edge == edge && variant.bitmap; });
    return it == variants.end() ? nullptr : &(*it);
}

HRESULT D2DRenderer::CreateRoundedGeometry(const D2D1_RECT_F& rect,
                                           float topRadius,
                                           float bottomRadius,
                                           ComPtr<ID2D1PathGeometry>& geometry) {
    if (!m_factory) return E_UNEXPECTED;
    const float width = std::max(0.0f, rect.right - rect.left);
    const float height = std::max(0.0f, rect.bottom - rect.top);
    const float maxRadius = std::max(0.0f, std::min(width, height) * 0.5f);
    topRadius = std::clamp(topRadius, 0.0f, maxRadius);
    bottomRadius = std::clamp(bottomRadius, 0.0f, maxRadius);

    HRESULT hr = m_factory->CreatePathGeometry(geometry.GetAddressOf());
    if (FAILED(hr)) return hr;
    ComPtr<ID2D1GeometrySink> sink;
    hr = geometry->Open(sink.GetAddressOf());
    if (FAILED(hr)) return hr;

    const float left = rect.left;
    const float top = rect.top;
    const float right = rect.right;
    const float bottom = rect.bottom;
    sink->BeginFigure(D2D1::Point2F(left + topRadius, top), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(right - topRadius, top));
    if (topRadius > 0.0f) {
        sink->AddBezier(D2D1::BezierSegment(
            D2D1::Point2F(right - topRadius + topRadius * kBezier, top),
            D2D1::Point2F(right, top + topRadius - topRadius * kBezier),
            D2D1::Point2F(right, top + topRadius)));
    }
    sink->AddLine(D2D1::Point2F(right, bottom - bottomRadius));
    if (bottomRadius > 0.0f) {
        sink->AddBezier(D2D1::BezierSegment(
            D2D1::Point2F(right, bottom - bottomRadius + bottomRadius * kBezier),
            D2D1::Point2F(right - bottomRadius + bottomRadius * kBezier, bottom),
            D2D1::Point2F(right - bottomRadius, bottom)));
    }
    sink->AddLine(D2D1::Point2F(left + bottomRadius, bottom));
    if (bottomRadius > 0.0f) {
        sink->AddBezier(D2D1::BezierSegment(
            D2D1::Point2F(left + bottomRadius - bottomRadius * kBezier, bottom),
            D2D1::Point2F(left, bottom - bottomRadius + bottomRadius * kBezier),
            D2D1::Point2F(left, bottom - bottomRadius)));
    }
    sink->AddLine(D2D1::Point2F(left, top + topRadius));
    if (topRadius > 0.0f) {
        sink->AddBezier(D2D1::BezierSegment(
            D2D1::Point2F(left, top + topRadius - topRadius * kBezier),
            D2D1::Point2F(left + topRadius - topRadius * kBezier, top),
            D2D1::Point2F(left + topRadius, top)));
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    return sink->Close();
}

void D2DRenderer::PaintSpot(const D2D1_RECT_F& panel,float radius,float opacity,bool vertical,int iconSize) {
    const float alpha=std::clamp(m_spotAlpha*opacity,0.f,1.f);
    if(alpha<.001f || m_hover.light!=hover::Light::Spotlight) return;
    if(!m_spotBrush || !SameColor(m_spotColor,m_hoverColor)) {
        const D2D1_GRADIENT_STOP stops[]{
            {0.f,ToD2DColor(m_hoverColor,.68f)},
            {.55f,ToD2DColor(m_hoverColor,.31f)},
            {1.f,ToD2DColor(m_hoverColor,0.f)}
        };
        ComPtr<ID2D1GradientStopCollection> colors;
        if(FAILED(m_target->CreateGradientStopCollection(stops,ARRAYSIZE(stops),D2D1_GAMMA_2_2,
                  D2D1_EXTEND_MODE_CLAMP,colors.GetAddressOf()))) return;
        const D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES radial{{0.f,0.f},{0.f,0.f},1.f,1.f};
        if(FAILED(m_target->CreateRadialGradientBrush(radial,colors.Get(),
                  m_spotBrush.ReleaseAndGetAddressOf()))) return;
        m_spotColor=m_hoverColor;
    }
    const float extent=iconSize*(.6f+.011f*m_hover.radius);
    m_spotBrush->SetCenter(vertical ? D2D1::Point2F((panel.left+panel.right)*.5f,m_spotAxis)
                                    : D2D1::Point2F(m_spotAxis,(panel.top+panel.bottom)*.5f));
    m_spotBrush->SetRadiusX(vertical?iconSize:extent);
    m_spotBrush->SetRadiusY(vertical?extent:iconSize);
    m_spotBrush->SetOpacity(alpha);
    m_target->FillRoundedRectangle(D2D1::RoundedRect(panel,radius,radius),m_spotBrush.Get());
}

void D2DRenderer::ApplyHover(const DockRenderItem& item,D2D1_MATRIX_3X2_F matrix,float x,float y,
                             int size,int iconSize,DockEdge edge,float weight) {
    const bool vertical=edge==DockEdge::Left || edge==DockEdge::Right;
    const float sign=edge==DockEdge::Left || edge==DockEdge::Top ? 1.f : -1.f;
    const float offset=sign*iconSize*.19f*std::clamp(item.lift,-.25f,1.3f)*weight;
    if(offset!=0.f) {
        if(vertical) matrix._31+=offset;
        else matrix._32+=offset;
        // Keep both the resting slot and the lifted icon clickable.
        if(auto hit=item.hitRect) {
            const LONG move=std::lround(offset);
            if(vertical) { hit->left+=std::min(0L,move); hit->right+=std::max(0L,move); }
            else { hit->top+=std::min(0L,move); hit->bottom+=std::max(0L,move); }
        }
    }
    if(item.angle!=0.f) {
        const float radians=(vertical?sign:-sign)*.16f*std::clamp(item.angle,-1.f,1.f)*weight;
        const float c=std::cos(radians),s=std::sin(radians);
        // Rotate about the bitmap center before applying jelly and translation.
        const auto m=matrix;
        matrix._11=c*m._11+s*m._21;
        matrix._12=c*m._12+s*m._22;
        matrix._21=c*m._21-s*m._11;
        matrix._22=c*m._22-s*m._12;
        matrix._31+=x*(m._11-matrix._11)+y*(m._21-matrix._21);
        matrix._32+=x*(m._12-matrix._12)+y*(m._22-matrix._22);
    }
    m_target->SetTransform(&matrix);
    const float alpha=std::clamp(weight*item.opacity,0.f,1.f);
    const float light=std::clamp(item.light,0.f,1.f)*alpha;
    if(alpha<=.001f || (light<=.001f && item.wave>=1.f)) return;
    auto plate=[&](float extent) {
        const float r=size*extent;
        return D2D1::RoundedRect(D2D1::RectF(x-r,y-r,x+r,y+r),r*.48f,r*.48f);
    };
    auto color=[&](float a){return SUCCEEDED(SetSolidBrushColor(ToD2DColor(m_hoverColor,a)));};
    switch(m_hover.light) {
    case hover::Light::Glow:
        for(int i=1;i<=7;++i) if(color(light*(8-i)*.024f))
            m_target->FillRoundedRectangle(plate(.51f+i*.03f),m_solidBrush.Get());
        break;
    case hover::Light::Highlight:
        if(color(.36f*light)) m_target->FillRoundedRectangle(plate(.58f),m_solidBrush.Get());
        break;
    case hover::Light::Outline:
        if(color(.94f*light)) m_target->DrawRoundedRectangle(plate(.56f),m_solidBrush.Get(),
                                                           std::max(1.f,iconSize*.036f));
        break;
    case hover::Light::Ripple:
        if(item.wave<1.f && color(alpha*m_hover.strength*.01f*(1.f-item.wave))) {
            const float r=size*(.43f+item.wave*(.21f+.002f*m_hover.radius));
            m_target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x,y),r,r),m_solidBrush.Get(),
                                  std::max(1.f,iconSize*.046f));
        }
        break;
    default: break;
    }
}

void D2DRenderer::ReleaseTargetResources() noexcept {
    // WIC source pixels are independent of the Direct2D target and can remain
    // cached; only target-dependent bitmaps must be released/recreated.
    for (auto& entry : m_iconCache) entry.second.variants.clear();
    m_solidBrush.Reset();
    m_spotBrush.Reset();
    m_light.reset();
    m_indicatorGlowBrush.Reset();
    m_indicatorGlowStops.Reset();
    m_hasIndicatorGlowColor = false;
    m_activeGradientStops.Reset();
    m_activeLinearBrush.Reset();
    m_activeRadialBrush.Reset();
    m_hasActiveGradient = false;
    m_activeGradientStyle = -1;
    m_horizontalPanel = CachedPanelResources{};
    m_verticalPanel = CachedPanelResources{};
    m_target.Reset();
}

void D2DRenderer::Shutdown() noexcept {
    ReleaseTargetResources();
    m_iconCache.clear();
    m_wicFactory.Reset();
    m_factory.Reset();
}

void D2DRenderer::InvalidateIconCache() noexcept {
    // Called after an icon theme is switched. Stable dock item IDs remain the
    // same, so the bitmap cache must be explicitly invalidated even if a moved
    // vector happens to reuse the same memory address and dimensions.
    m_iconCache.clear();
}

void D2DRenderer::PaintMarker(float x,float y,float scale,float alpha,ThemeColor color,bool vertical,UINT count) {
    if(m_style[style::Shape]==3 || FAILED(SetSolidBrushColor(ToD2DColor(color,alpha)))) return;
    const bool bar=m_style[style::Shape]==2 && count==1;
    const float r=m_style[style::Size]*scale*.5f;
    count=bar?1u:std::min(count,static_cast<UINT>(48/(m_style[style::Size]+2)));
    for(UINT i=0;i<count;++i) {
        const float delta=(float(i)-.5f*(count-1))*(2*r+2*scale);
        const float cx=vertical?x:x+delta, cy=vertical?y+delta:y;
        const float a=bar?std::min(17.f*scale,3.f*r):r, b=bar?r*.55f:r;
        const float w=vertical?b:a,h=vertical?a:b;
        const D2D1_ROUNDED_RECT mark{{cx-w,cy-h,cx+w,cy+h},b,b};
        m_target->FillRoundedRectangle(&mark,m_solidBrush.Get());
    }
}

void D2DRenderer::PaintPanelShadow(const D2D1_RECT_F& rect, float radius, float dpi, float opacity) {
    m_bounds = RECT{static_cast<LONG>(std::lround(rect.left)), static_cast<LONG>(std::lround(rect.top)),
                    static_cast<LONG>(std::lround(rect.right)), static_cast<LONG>(std::lround(rect.bottom))};
    // Separate from the theme opacity so transparent themes can use glass.
    if (m_glass && SUCCEEDED(SetSolidBrushColor(ToD2DColor(style::color(m_style[style::TintColor]),m_style[style::Tint]*.01f)))) {
        const D2D1_ROUNDED_RECT tint{rect, m_style[style::Radius]<0?8.f*dpi:radius, m_style[style::Radius]<0?8.f*dpi:radius};
        m_target->FillRoundedRectangle(&tint, m_solidBrush.Get());
    }
    if (opacity <= 0.f) return;
    for (int i = 4; i > 0; --i) {
        const float spread = i * 1.5f * dpi;
        const float alpha = .011f * (5-i) * opacity * m_style[style::Shade] * .01f;
        if (FAILED(SetSolidBrushColor(ToD2DColor(style::color(m_style[style::ShadowColor]),alpha)))) continue;
        const D2D1_ROUNDED_RECT shadow{
            D2D1::RectF(rect.left-spread, rect.top-spread+2.f*dpi,
                        rect.right+spread, rect.bottom+spread+2.f*dpi),
            radius+spread, radius+spread};
        m_target->FillRoundedRectangle(&shadow, m_solidBrush.Get());
    }
}

void D2DRenderer::PaintIconShadow(int x, int y, int size, float extent, float opacity, float lift) {
    if (extent <= 0.f || opacity <= 0.f) return;
    const float height = std::clamp(lift, 0.f, 1.f);
    for (int i = 1; i <= 4; ++i) {
        const float alpha = .016f * (5-i) * opacity * m_style[style::Shade] * .01f * (1.f - height*.55f);
        if (FAILED(SetSolidBrushColor(D2D1_COLOR_F{0.f, 0.f, 0.f, alpha}))) continue;
        const float spread = extent*(.23f*i + height*.45f);
        const auto shadow = D2D1::Ellipse(D2D1::Point2F(x+size*.5f, y+size+spread*.15f),
            size*.31f+spread, std::max(1.f, spread*.36f));
        m_target->FillEllipse(&shadow, m_solidBrush.Get());
    }
}

void D2DRenderer::PrepareIcons(const std::vector<DockRenderItem>& items, int size, bool tiles) {
    std::size_t live = 0;
    for (const auto& item : items) {
        if (item.startButton) continue;
        ++live;
        (void)EnsureIconBitmap(item.cacheKey, item, IconResolution(item, size, tiles));
    }
    // Count after inserting replacements. Start is drawn separately and has no cache entry.
    if (m_iconCache.size() <= live) return;
    std::unordered_set<std::uint64_t> keys;
    keys.reserve(live);
    for (const auto& item : items) if (!item.startButton) keys.insert(item.cacheKey);
    std::erase_if(m_iconCache, [&keys](const auto& entry) { return !keys.contains(entry.first); });
}

bool D2DRenderer::Draw(HDC destinationDc,
                       const RECT& viewport,
                       const std::vector<DockRenderItem>& items,
                       int pinnedCount,
                       int iconSize,
                       const DockThemeConfig& theme,
                       DockEdge edge,
                       float panelOpacity,
                       int itemSpacing,
                       bool whiteSurStyle) {
    if (!destinationDc || viewport.right <= viewport.left || viewport.bottom <= viewport.top || iconSize <= 0) {
        return false;
    }
    if (edge == DockEdge::Left || edge == DockEdge::Right) {
        return DrawVertical(destinationDc, viewport, items, pinnedCount, iconSize, theme, edge, panelOpacity,
                            itemSpacing, whiteSurStyle);
    }
    if (!m_target && FAILED(CreateRenderTarget())) return false;

    HRESULT hr = m_target->BindDC(destinationDc, &viewport);
    if (FAILED(hr)) return false;

    const int width = viewport.right - viewport.left;
    const int height = viewport.bottom - viewport.top;
    const int itemGap = std::max(0, itemSpacing);
    const int safePinnedCount = std::clamp(pinnedCount, 0, static_cast<int>(items.size()));
    const int sectionDividerGap = safePinnedCount > 0 && safePinnedCount < static_cast<int>(items.size())
        ? m_style.gap(iconSize) : 0;
    const int horizontalPadding = std::max(0, ThemePixels(theme.horizPadding, iconSize));
    const int lineWidth = std::max(0, static_cast<int>(std::lround(theme.lineWidth * (iconSize / 48.0))));
    const float dpiScale = static_cast<float>(iconSize) / 48.0f;
    const float shadowExtentForLayout = std::max(0.0f, static_cast<float>(theme.iconShadowSize)) *
                                        static_cast<float>(iconSize) / 10.0f;
    const int visualBleed = static_cast<int>(std::ceil(static_cast<float>(iconSize) * 0.85f +
                                                        shadowExtentForLayout + 16.0f * dpiScale));
    const int contentWidth = static_cast<int>(items.size()) * iconSize +
        std::max(0, static_cast<int>(items.size()) - 1) * itemGap + sectionDividerGap;
    const int panelWidth = contentWidth + horizontalPadding * 2 + lineWidth * 4;
    const int totalWidth = panelWidth + visualBleed * 2;
    const int left = std::max(0, (width - totalWidth) / 2);
    const int panelLeft = left + visualBleed;

    const int topPadding = ThemePixels(theme.topPadding, iconSize);
    const int bottomPadding = ThemePixels(theme.bottomPadding, iconSize);
    const int baseTopInset = std::max(0, static_cast<int>(std::lround(12.0f * iconSize / 48.0f)));
    const int baseBottomInset = std::max(0, static_cast<int>(std::lround(20.0f * iconSize / 48.0f)));
    // main.cpp now gives the layered window extra transparent height above the
    // dock. Shift the dock's drawing region down by exactly that amount so its
    // screen position and dimensions remain unchanged while enlarged/bouncing
    // icons gain real pixels to render into instead of being clipped.
    const int baseViewportHeight = std::max(1, static_cast<int>(std::lround(94.0f * (iconSize / 48.0f))));
    const int animationHeadroom = std::max(0, height - baseViewportHeight);
    const int baseTop = std::clamp(baseTopInset + topPadding, 0,
                                   std::max(0, baseViewportHeight - 2));
    const bool topDock = edge == DockEdge::Top;
    const int normalTop=std::clamp(topDock ? baseTop : animationHeadroom+baseTop,
                                   0,std::max(0,height-2));
    const int normalBottom=topDock
        ? std::clamp(baseTop+baseViewportHeight-baseBottomInset-bottomPadding,normalTop+1,height)
        : std::clamp(height-baseBottomInset-bottomPadding,normalTop+1,height);
    const auto frame=topDock ? motion::MenuFrame{} : m_menu;
    // Keep fractional edges until rasterization. Compensate for the integral
    // window origin so rounding the client and screen offsets cannot fight.
    const float subpixel=frame.drop-std::round(frame.drop);
    const float top=normalTop+frame.top+subpixel;
    const float bottom=normalBottom+frame.bottom+subpixel;
    const float dockWidth = static_cast<float>(std::min(panelWidth, width - panelLeft));
    const float dockHeight = std::max(1.f,bottom-top);
    const float topRadius = static_cast<float>(theme.topRoundness) * dpiScale;
    const float bottomRadius = static_cast<float>(theme.bottomRoundness) * dpiScale;

    DockThemeConfig panelTheme = theme;
    ApplyPanelOpacity(panelTheme, panelOpacity);
    const bool ownBorder = m_style[style::Stroke]>0 || m_style[style::Border]>=0;
    if (ownBorder) panelTheme.outerStrokeColor=theme.outerStrokeColor;

    PrepareIcons(items, iconSize, whiteSurStyle);
    m_target->BeginDraw();
    m_target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    m_target->Clear(D2D1_COLOR_F{ 0.0f, 0.0f, 0.0f, 0.0f });

    const float extension = std::round(m_layout.extension);
    const auto dockRect = D2D1::RectF(panelLeft-extension, static_cast<float>(top),
                                      panelLeft+dockWidth+extension, top+dockHeight);
    PaintPanelShadow(dockRect, topRadius, dpiScale, panelOpacity);
    if ((panelOpacity > 0.f || ownBorder || m_style[style::Shine]>0) && SUCCEEDED(EnsurePanelResources(m_horizontalPanel, dockRect,
            topRadius, bottomRadius, lineWidth, panelTheme, false))) {
        m_target->FillGeometry(m_horizontalPanel.outerGeometry.Get(), m_horizontalPanel.fillBrush.Get());
        m_light.paint(m_target.Get(),dockRect,dpiScale,m_style[style::Shine]*.01f,false,
                      m_horizontalPanel.outerGeometry.Get());
        if (lineWidth > 0 && panelTheme.outerStrokeColor.a > 0 &&
            SUCCEEDED(SetSolidBrushColor(ToD2DColor(panelTheme.outerStrokeColor)))) {
            m_target->DrawGeometry(m_horizontalPanel.outerGeometry.Get(), m_solidBrush.Get(),
                                   static_cast<float>(lineWidth));
        }
        if (m_horizontalPanel.innerGeometry && m_horizontalPanel.innerBrush) {
            m_target->DrawGeometry(m_horizontalPanel.innerGeometry.Get(),
                                   m_horizontalPanel.innerBrush.Get(), static_cast<float>(lineWidth));
        }
    }

    const int iconCenterY=normalTop+(normalBottom-normalTop)/2;
    const float centerOffset=(frame.top+frame.bottom)*.5f+subpixel;
    const float normalWeight=std::clamp(1.f-frame.compact,0.f,1.f);
    PaintSpot(dockRect,topRadius,normalWeight,false,iconSize);
    if (sectionDividerGap > 0 && m_layout.dividerAlpha > 0.f) {
        const float dividerX = static_cast<float>(panelLeft + lineWidth * 2 + horizontalPadding +
            safePinnedCount * (iconSize + itemGap) - itemGap / 2 + sectionDividerGap / 2) + m_layout.dividerOffset;
        if (SUCCEEDED(SetSolidBrushColor(ToD2DColor(style::color(m_style[style::Divider]), m_style[style::Strength]*.01f*m_layout.dividerAlpha)))) {
            m_target->DrawLine(
                D2D1::Point2F(dividerX, static_cast<float>(top) + dockHeight * (.5f-m_style[style::Length]*.005f)),
                D2D1::Point2F(dividerX, static_cast<float>(top) + dockHeight * (.5f+m_style[style::Length]*.005f)),
                m_solidBrush.Get(), std::max(1.0f, dpiScale*m_style[style::Weight]));
        }
    }
    const auto dragIt = std::find_if(items.begin(), items.end(),
        [](const DockRenderItem& entry) { return entry.dragged; });
    const auto dragIndex = static_cast<std::size_t>(dragIt - items.begin());
    for (std::size_t pass = 0; pass < items.size(); ++pass) {
        const auto i = dock::paintIndex(pass, items.size(), dragIndex);
        const DockRenderItem& item = items[i];
        const float opacity = std::clamp(item.opacity, 0.0f, 1.0f);
        const float visualScale = std::clamp(item.zoom * item.pressScale, 0.80f, 2.00f);
        const int scaledIconSize=std::max(1,static_cast<int>(std::lround(iconSize*visualScale)));
        const int centerX = panelLeft + lineWidth * 2 + horizontalPadding +
            static_cast<int>(i) * (iconSize + itemGap) + iconSize / 2 +
            (static_cast<int>(i) >= safePinnedCount ? sectionDividerGap : 0) +
            static_cast<int>(std::lround(item.xOffset));
        const int iconX = centerX - scaledIconSize / 2;
        const int animationDisplacement=static_cast<int>(std::lround((scaledIconSize-iconSize)*.55f))+
            static_cast<int>(std::lround(item.bounceOffset*iconSize));
        const int iconY=iconCenterY-scaledIconSize/2;
        const float dy=centerOffset+(topDock?animationDisplacement:-animationDisplacement)*normalWeight;
        // Scale the tile, shadow and cached bitmap together. Rounding the
        // physical icon edge on every frame would give a one-pixel staircase.
        const float iconEdge=std::max(1.f,iconSize-frame.iconLoss+(scaledIconSize-iconSize)*normalWeight);
        const float scale=iconEdge/scaledIconSize;
        if(item.hitRect) {
            if(frame.compact>.5f) *item.hitRect=RECT{centerX-iconSize/2,std::lround(top),
                centerX+(iconSize+1)/2,std::lround(bottom)};
            else {
                const int pad=static_cast<int>(std::lround((scaledIconSize-iconEdge)*.5f));
                const int y=iconY+static_cast<int>(std::lround(dy));
                *item.hitRect=RECT{iconX+pad-3,y+pad-3,iconX+scaledIconSize-pad+3,y+scaledIconSize-pad+3};
            }
        }
        const float jellyX=scale*std::clamp(item.jellyScaleX,.66f,1.42f);
        const float jellyY=scale*std::clamp(item.jellyScaleY,.66f,1.42f);
        const float jellyShear=scale*std::clamp(item.jellyShear,-.24f,.24f);
        const float jellyCenterX=static_cast<float>(centerX);
        const float jellyCenterY=iconY+scaledIconSize*.5f;
        const D2D1_MATRIX_3X2_F jellyTransform{
            jellyX,jellyShear,jellyShear,jellyY,
            jellyCenterX*(1.f-jellyX)-jellyCenterY*jellyShear,
            jellyCenterY*(1.f-jellyY)-jellyCenterX*jellyShear+dy
        };
        ApplyHover(item,jellyTransform,jellyCenterX,jellyCenterY,scaledIconSize,iconSize,edge,normalWeight);

        // A restrained multi-pass contact shadow follows the original theme's
        // IconShadowSize setting. It is intentionally subtle to avoid making
        // small application glyphs appear muddy.
        PaintIconShadow(iconX, iconY, scaledIconSize, static_cast<float>(theme.iconShadowSize)*iconSize*.1f,
                        opacity, item.bounceOffset + std::max(0.f, item.zoom-1.f));

        // Active item styles follow the original enum family:
        // 0/1 vertical gradient, 2/3 solid, 4/5 centered radial gradient.
        // Icon-average variants (0/2/4) use the theme indicator color as a
        // temporary accent until per-icon color sampling is implemented.
        if (item.active) {
            ThemeColor activeColor = theme.activeItemColor;
            const bool iconAverageStyle = theme.activeItemStyle == 0 ||
                                          theme.activeItemStyle == 2 ||
                                          theme.activeItemStyle == 4;
            if (iconAverageStyle) {
                activeColor = theme.indicatorColor;
                activeColor.a = static_cast<std::uint8_t>(std::min(88, static_cast<int>(activeColor.a)));
            }
            if (activeColor.a > 0 && opacity > 0.001f) {
                const float platePad = std::max(3.0f, 5.0f * dpiScale);
                const D2D1_ROUNDED_RECT plate{
                    D2D1::RectF(static_cast<float>(iconX) - platePad,
                                static_cast<float>(iconY) - platePad,
                                static_cast<float>(iconX + scaledIconSize) + platePad,
                                static_cast<float>(iconY + scaledIconSize) + platePad),
                    9.0f * dpiScale, 9.0f * dpiScale
                };
                if (theme.activeItemStyle == 2 || theme.activeItemStyle == 3) {
                    activeColor.a = static_cast<std::uint8_t>(std::clamp(
                        static_cast<int>(std::lround(static_cast<float>(activeColor.a) * opacity)), 0, 255));
                    if (SUCCEEDED(SetSolidBrushColor(ToD2DColor(activeColor)))) {
                        m_target->FillRoundedRectangle(&plate, m_solidBrush.Get());
                    }
                } else if (SUCCEEDED(EnsureActiveItemGradient(activeColor, theme.activeItemStyle))) {
                    if (theme.activeItemStyle == 4 || theme.activeItemStyle == 5) {
                        m_activeRadialBrush->SetCenter(D2D1::Point2F(
                            static_cast<float>(centerX), static_cast<float>(iconY + scaledIconSize * 0.5f)));
                        m_activeRadialBrush->SetRadiusX(static_cast<float>(scaledIconSize) * 0.72f);
                        m_activeRadialBrush->SetRadiusY(static_cast<float>(scaledIconSize) * 0.72f);
                        m_activeRadialBrush->SetOpacity(opacity);
                        m_target->FillRoundedRectangle(&plate, m_activeRadialBrush.Get());
                    } else {
                        m_activeLinearBrush->SetStartPoint(D2D1::Point2F(
                            static_cast<float>(centerX), static_cast<float>(iconY)));
                        m_activeLinearBrush->SetEndPoint(D2D1::Point2F(
                            static_cast<float>(centerX), static_cast<float>(iconY + scaledIconSize)));
                        m_activeLinearBrush->SetOpacity(opacity);
                        m_target->FillRoundedRectangle(&plate, m_activeLinearBrush.Get());
                    }
                }
            }
        }

        // WhiteSur-inspired presentation: floating rounded icon tiles, subtle
        // contact shadow and a restrained highlight. The source app glyph stays
        // visible, but is inset slightly so each item reads as one consistent icon.
        const float contentInset = whiteSurStyle ? static_cast<float>(scaledIconSize) * 0.075f : 0.0f;
        if (whiteSurStyle) {
            const D2D1_RECT_F tileBounds = D2D1::RectF(
                static_cast<float>(centerX - scaledIconSize / 2), static_cast<float>(iconY),
                static_cast<float>(centerX - scaledIconSize / 2 + scaledIconSize),
                static_cast<float>(iconY + scaledIconSize));
            const float radius = static_cast<float>(scaledIconSize) * 0.235f;
            const D2D1_ROUNDED_RECT shadowTile{
                D2D1::RectF(tileBounds.left + 0.5f, tileBounds.top + 1.8f,
                            tileBounds.right + 0.5f, tileBounds.bottom + 1.8f), radius, radius };
            if (SUCCEEDED(SetSolidBrushColor(D2D1_COLOR_F{ 0.0f, 0.0f, 0.0f, 0.20f * opacity })))
                m_target->FillRoundedRectangle(&shadowTile, m_solidBrush.Get());
            const D2D1_ROUNDED_RECT tile{ tileBounds, radius, radius };
            if (SUCCEEDED(SetSolidBrushColor(ToD2DColor(item.iconAccent, opacity))))
                m_target->FillRoundedRectangle(&tile, m_solidBrush.Get());
            const D2D1_RECT_F glossBounds = D2D1::RectF(
                tileBounds.left + 2.0f, tileBounds.top + 1.5f,
                tileBounds.right - 2.0f, tileBounds.top + std::max(3.0f, static_cast<float>(scaledIconSize) * 0.18f));
            if (SUCCEEDED(SetSolidBrushColor(D2D1_COLOR_F{ 1.0f, 1.0f, 1.0f, 0.09f * opacity }))) {
                const D2D1_ROUNDED_RECT gloss{ glossBounds, radius * 0.65f, radius * 0.65f };
                m_target->FillRoundedRectangle(&gloss, m_solidBrush.Get());
            }
            if (SUCCEEDED(SetSolidBrushColor(D2D1_COLOR_F{ 1.0f, 1.0f, 1.0f, 0.22f * opacity })))
                m_target->DrawRoundedRectangle(&tile, m_solidBrush.Get(), std::max(0.65f, 0.8f * dpiScale));
        }

        // Draw a cached, WIC-resampled image close to its native output size.
        // Preserve the source aspect ratio instead of stretching non-square icons.
        if (item.startButton) {
            const D2D1_RECT_F glyphBounds = D2D1::RectF(
                static_cast<float>(centerX - scaledIconSize / 2) + contentInset,
                static_cast<float>(iconY) + contentInset,
                static_cast<float>(centerX - scaledIconSize / 2 + scaledIconSize) - contentInset,
                static_cast<float>(iconY + scaledIconSize) - contentInset);
            DrawStartGlyph(glyphBounds, opacity);
        } else if (const CachedVariant* iconVariant = FindIconVariant(item.cacheKey, IconResolution(item, iconSize, whiteSurStyle))) {
            const auto iconRect = GlyphRect(iconX, iconY, scaledIconSize, whiteSurStyle,
                                            iconVariant->width, iconVariant->height);
            m_target->DrawBitmap(iconVariant->bitmap.Get(), &iconRect, opacity,
                                 D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }

        // The jelly transform belongs to the icon, never to its status mark.
        const D2D1_MATRIX_3X2_F identityTransform{ 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
        m_target->SetTransform(&identityTransform);
        if (item.running && item.windowCount && m_style[style::Shape]!=0) {
            const float inset=(1.5f+.5f*m_style[style::Size])*dpiScale;
            PaintMarker(float(centerX),topDock?top+inset:top+dockHeight-inset,dpiScale,
                        opacity*item.indicatorOpacity*m_style[style::Alpha]*.01f,theme.indicatorColor,false,item.windowCount);
        } else if (item.running && item.windowCount && theme.indicatorSize > 0.0) {
            const float markerOpacity = opacity * item.indicatorOpacity * m_style[style::Alpha]*.01f;
            const float logicalScale = dpiScale;
            const float indicatorExtent = std::max(2.0f, static_cast<float>(theme.indicatorSize) * iconSize / 10.0f);
            const float indicatorY = static_cast<float>(top + dockHeight - std::max(4.0f, bottomPadding * 0.45f + 3.0f));
            ThemeColor indicatorColor = theme.indicatorColor;
            const float centerRadius = std::max(2.0f, std::min(5.0f * logicalScale, indicatorExtent * 0.32f));

            // Several top-level windows belonging to the same executable are
            // grouped under one dock icon. Show one indicator per window so
            // users can distinguish a single window from a multi-window app.
            if (item.windowCount > 1) {
                if (SUCCEEDED(SetSolidBrushColor(ToD2DColor(indicatorColor, markerOpacity)))) {
                    const UINT visibleDots = std::min(item.windowCount, 5u);
                    const float dotRadius = std::max(1.35f * logicalScale, centerRadius * 0.58f);
                    const float dotSpacing = dotRadius * 2.45f;
                    const float groupWidth = static_cast<float>(visibleDots - 1) * dotSpacing;
                    for (UINT dot = 0; dot < visibleDots; ++dot) {
                        const float dotX = static_cast<float>(centerX) - groupWidth * 0.5f +
                                           static_cast<float>(dot) * dotSpacing;
                        const D2D1_ELLIPSE marker = D2D1::Ellipse(
                            D2D1::Point2F(dotX, indicatorY), dotRadius, dotRadius);
                        m_target->FillEllipse(&marker, m_solidBrush.Get());
                    }
                }
            } else if (theme.indicatorStyle == 3) {
                if (SUCCEEDED(SetSolidBrushColor(ToD2DColor(indicatorColor, markerOpacity)))) {
                    const float lineWidthPx = std::max(2.0f, indicatorExtent * 0.22f);
                    const float halfWidth = iconSize * 0.38f;
                    const D2D1_ROUNDED_RECT line{
                        D2D1::RectF(static_cast<float>(centerX) - halfWidth, indicatorY - lineWidthPx * 0.5f,
                                    static_cast<float>(centerX) + halfWidth, indicatorY + lineWidthPx * 0.5f),
                        lineWidthPx * 0.5f, lineWidthPx * 0.5f
                    };
                    m_target->FillRoundedRectangle(&line, m_solidBrush.Get());
                }
            } else if (theme.indicatorStyle == 2) {
                if (SUCCEEDED(SetSolidBrushColor(ToD2DColor(indicatorColor, markerOpacity)))) {
                    const D2D1_ELLIPSE dot = D2D1::Ellipse(D2D1::Point2F(static_cast<float>(centerX), indicatorY),
                                                           centerRadius, centerRadius);
                    m_target->FillEllipse(&dot, m_solidBrush.Get());
                }
            } else {
                HRESULT glowHr = EnsureIndicatorGlowBrush(indicatorColor);
                if (SUCCEEDED(glowHr)) {
                    m_indicatorGlowBrush->SetCenter(D2D1::Point2F(static_cast<float>(centerX), indicatorY));
                    m_indicatorGlowBrush->SetRadiusX(indicatorExtent * 0.5f);
                    m_indicatorGlowBrush->SetRadiusY(indicatorExtent * 0.5f);
                    m_indicatorGlowBrush->SetOpacity(markerOpacity);
                    const D2D1_ELLIPSE glow = D2D1::Ellipse(D2D1::Point2F(static_cast<float>(centerX), indicatorY),
                                                           indicatorExtent * 0.5f, indicatorExtent * 0.5f);
                    m_target->FillEllipse(&glow, m_indicatorGlowBrush.Get());
                }
            }
        }
    }

    const HRESULT drawResult = m_target->EndDraw();
    if (drawResult == D2DERR_RECREATE_TARGET) {
        ReleaseTargetResources();
        CreateRenderTarget();
        return false;
    }
    // Theme decorations are best-effort. The frame is valid whenever the
    // Direct2D batch itself completed; a failed border/highlight must not make
    // the caller skip UpdateLayeredWindow and leave the previous frame visible.
    return SUCCEEDED(drawResult);
}

bool D2DRenderer::DrawVertical(HDC destinationDc,
                               const RECT& viewport,
                               const std::vector<DockRenderItem>& items,
                               int pinnedCount,
                               int iconSize,
                               const DockThemeConfig& theme,
                               DockEdge edge,
                               float panelOpacity,
                               int itemSpacing,
                               bool whiteSurStyle) {
    if (!destinationDc || viewport.right <= viewport.left || viewport.bottom <= viewport.top || iconSize <= 0) {
        return false;
    }
    if (!m_target && FAILED(CreateRenderTarget())) return false;

    HRESULT hr = m_target->BindDC(destinationDc, &viewport);
    if (FAILED(hr)) return false;

    const int width = viewport.right - viewport.left;
    const int height = viewport.bottom - viewport.top;
    const int itemGap = std::max(0, itemSpacing);
    const int safePinnedCount = std::clamp(pinnedCount, 0, static_cast<int>(items.size()));
    const int sectionDividerGap = safePinnedCount > 0 && safePinnedCount < static_cast<int>(items.size())
        ? m_style.gap(iconSize) : 0;
    const int padding = std::max(0, ThemePixels(theme.horizPadding, iconSize));
    const int lineWidth = std::max(0, static_cast<int>(std::lround(theme.lineWidth * (iconSize / 48.0))));
    const float dpiScale = static_cast<float>(iconSize) / 48.0f;
    const float shadowExtentForLayout = std::max(0.0f, static_cast<float>(theme.iconShadowSize)) *
                                        static_cast<float>(iconSize) / 10.0f;
    const int baseInset = std::max(static_cast<int>(std::lround(12.0f * dpiScale)),
        static_cast<int>(std::ceil(static_cast<float>(iconSize) * 0.85f + shadowExtentForLayout + 16.0f * dpiScale)));
    const int baseThickness = std::max(iconSize + padding * 2 + lineWidth * 4,
                                       static_cast<int>(std::lround(94.0f * iconSize / 48.0f)));
    const int crossHeadroom = std::max(0, width - baseThickness - baseInset * 2);
    // Keep the panel near its screen edge and reserve the transparent headroom
    // toward the desktop interior, where magnified icons expand.
    const int panelLeft = edge == DockEdge::Left ? baseInset : crossHeadroom + baseInset;
    const float endShadowExtent = std::max(0.0f, static_cast<float>(theme.iconShadowSize)) *
                                  static_cast<float>(iconSize) / 10.0f;
    const int panelTop = std::max(static_cast<int>(std::lround(64.0f * dpiScale)),
        static_cast<int>(std::ceil(static_cast<float>(iconSize) * 0.55f + endShadowExtent + 14.0f * dpiScale)));
    const int panelHeight = std::max(1, height - panelTop * 2);
    const float topRadius = static_cast<float>(theme.topRoundness) * dpiScale;
    const float bottomRadius = static_cast<float>(theme.bottomRoundness) * dpiScale;
    const float panelWidth = static_cast<float>(std::min(baseThickness, width - panelLeft));
    const float extension = std::round(m_layout.extension);
    const auto panelRect = D2D1::RectF(static_cast<float>(panelLeft), panelTop-extension,
                                       panelLeft+panelWidth, panelTop+panelHeight+extension);

    DockThemeConfig panelTheme = theme;
    ApplyPanelOpacity(panelTheme, panelOpacity);
    const bool ownBorder = m_style[style::Stroke]>0 || m_style[style::Border]>=0;
    if (ownBorder) panelTheme.outerStrokeColor=theme.outerStrokeColor;

    PrepareIcons(items, iconSize, whiteSurStyle);
    m_target->BeginDraw();
    m_target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    m_target->Clear(D2D1_COLOR_F{ 0.0f, 0.0f, 0.0f, 0.0f });

    PaintPanelShadow(panelRect, topRadius, dpiScale, panelOpacity);
    if ((panelOpacity > 0.f || ownBorder || m_style[style::Shine]>0) && SUCCEEDED(EnsurePanelResources(m_verticalPanel, panelRect,
            topRadius, bottomRadius, lineWidth, panelTheme, true))) {
        m_target->FillGeometry(m_verticalPanel.outerGeometry.Get(), m_verticalPanel.fillBrush.Get());
        m_light.paint(m_target.Get(),panelRect,dpiScale,m_style[style::Shine]*.01f,true,
                      m_verticalPanel.outerGeometry.Get());
        if (lineWidth > 0 && panelTheme.outerStrokeColor.a > 0 &&
            SUCCEEDED(SetSolidBrushColor(ToD2DColor(panelTheme.outerStrokeColor)))) {
            m_target->DrawGeometry(m_verticalPanel.outerGeometry.Get(), m_solidBrush.Get(),
                                   static_cast<float>(lineWidth));
        }
        if (m_verticalPanel.innerGeometry && m_verticalPanel.innerBrush) {
            m_target->DrawGeometry(m_verticalPanel.innerGeometry.Get(),
                                   m_verticalPanel.innerBrush.Get(), static_cast<float>(lineWidth));
        }
    }

    const int centerX = panelLeft + static_cast<int>(panelWidth * 0.5f);
    PaintSpot(panelRect,topRadius,1.f,true,iconSize);
    const int firstCenterY = panelTop + lineWidth * 2 + padding + iconSize / 2;
    if (sectionDividerGap > 0 && m_layout.dividerAlpha > 0.f) {
        const float dividerY = static_cast<float>(firstCenterY +
            (safePinnedCount - 1) * (iconSize + itemGap) + iconSize / 2 +
            (itemGap + sectionDividerGap) / 2) + m_layout.dividerOffset;
        if (SUCCEEDED(SetSolidBrushColor(ToD2DColor(style::color(m_style[style::Divider]), m_style[style::Strength]*.01f*m_layout.dividerAlpha)))) {
            m_target->DrawLine(
                D2D1::Point2F(static_cast<float>(panelLeft) + panelWidth * (.5f-m_style[style::Length]*.005f), dividerY),
                D2D1::Point2F(static_cast<float>(panelLeft) + panelWidth * (.5f+m_style[style::Length]*.005f), dividerY),
                m_solidBrush.Get(), std::max(1.0f, dpiScale*m_style[style::Weight]));
        }
    }
    const auto dragIt = std::find_if(items.begin(), items.end(),
        [](const DockRenderItem& entry) { return entry.dragged; });
    const auto dragIndex = static_cast<std::size_t>(dragIt - items.begin());
    for (std::size_t pass = 0; pass < items.size(); ++pass) {
        const auto i = dock::paintIndex(pass, items.size(), dragIndex);
        const DockRenderItem& item = items[i];
        const float opacity = std::clamp(item.opacity, 0.0f, 1.0f);
        const float visualScale = std::clamp(item.zoom * item.pressScale, 0.80f, 2.00f);
        const int scaledIconSize = std::max(1, static_cast<int>(std::lround(iconSize * visualScale)));
        const int extra = scaledIconSize - iconSize;
        const int itemCenterY = firstCenterY + static_cast<int>(i) * (iconSize + itemGap) +
            (static_cast<int>(i) >= safePinnedCount ? sectionDividerGap : 0) +
            static_cast<int>(std::lround(item.xOffset));
        // On side docks, magnification and launch bounce expand inward toward
        // the usable desktop area rather than being clipped beyond the monitor.
        const int inwardShift = static_cast<int>(std::lround(static_cast<float>(extra) * 0.55f));
        const int inwardBounce = static_cast<int>(std::lround(item.bounceOffset * iconSize));
        const int direction = edge == DockEdge::Left ? 1 : -1;
        const int iconX = centerX - scaledIconSize / 2 + direction * (inwardShift + inwardBounce);
        const int iconY = itemCenterY - scaledIconSize / 2;
        if (item.hitRect) {
            *item.hitRect = RECT{ iconX - 3, iconY - 3, iconX + scaledIconSize + 3, iconY + scaledIconSize + 3 };
        }

        const float jellyX = std::clamp(item.jellyScaleX, 0.66f, 1.42f);
        const float jellyY = std::clamp(item.jellyScaleY, 0.66f, 1.42f);
        const float jellyShear = std::clamp(item.jellyShear, -0.24f, 0.24f);
        const float jellyCenterX = static_cast<float>(iconX) + static_cast<float>(scaledIconSize) * 0.5f;
        const float jellyCenterY = static_cast<float>(iconY) + static_cast<float>(scaledIconSize) * 0.5f;
        const D2D1_MATRIX_3X2_F jellyTransform{
            jellyX, jellyShear, jellyShear, jellyY,
            jellyCenterX * (1.0f - jellyX) - jellyCenterY * jellyShear,
            jellyCenterY * (1.0f - jellyY) - jellyCenterX * jellyShear
        };
        ApplyHover(item,jellyTransform,jellyCenterX,jellyCenterY,scaledIconSize,iconSize,edge,1.f);

        PaintIconShadow(iconX, iconY, scaledIconSize, static_cast<float>(theme.iconShadowSize)*iconSize*.1f,
                        opacity, item.bounceOffset + std::max(0.f, item.zoom-1.f));

        if (item.active) {
            ThemeColor activeColor = theme.activeItemColor;
            if (activeColor.a == 0) activeColor = theme.indicatorColor;
            activeColor.a = static_cast<std::uint8_t>(std::clamp(
                static_cast<int>(std::lround(static_cast<float>(activeColor.a) * opacity)), 0, 255));
            if (activeColor.a > 0 && SUCCEEDED(SetSolidBrushColor(ToD2DColor(activeColor)))) {
                const D2D1_ROUNDED_RECT activeRect{
                    D2D1::RectF(static_cast<float>(iconX) - 5.0f * dpiScale,
                                static_cast<float>(iconY) - 5.0f * dpiScale,
                                static_cast<float>(iconX + scaledIconSize) + 5.0f * dpiScale,
                                static_cast<float>(iconY + scaledIconSize) + 5.0f * dpiScale),
                    9.0f * dpiScale, 9.0f * dpiScale
                };
                m_target->FillRoundedRectangle(&activeRect, m_solidBrush.Get());
            }
        }

        const float contentInset = whiteSurStyle ? static_cast<float>(scaledIconSize) * 0.075f : 0.0f;
        if (whiteSurStyle) {
            const D2D1_RECT_F tileBounds = D2D1::RectF(
                static_cast<float>(iconX), static_cast<float>(iconY),
                static_cast<float>(iconX + scaledIconSize), static_cast<float>(iconY + scaledIconSize));
            const float radius = static_cast<float>(scaledIconSize) * 0.235f;
            const D2D1_ROUNDED_RECT shadowTile{
                D2D1::RectF(tileBounds.left + 0.5f, tileBounds.top + 1.8f,
                            tileBounds.right + 0.5f, tileBounds.bottom + 1.8f), radius, radius };
            if (SUCCEEDED(SetSolidBrushColor(D2D1_COLOR_F{ 0.0f, 0.0f, 0.0f, 0.20f * opacity })))
                m_target->FillRoundedRectangle(&shadowTile, m_solidBrush.Get());
            const D2D1_ROUNDED_RECT tile{ tileBounds, radius, radius };
            if (SUCCEEDED(SetSolidBrushColor(ToD2DColor(item.iconAccent, opacity))))
                m_target->FillRoundedRectangle(&tile, m_solidBrush.Get());
            const D2D1_RECT_F glossBounds = D2D1::RectF(
                tileBounds.left + 2.0f, tileBounds.top + 1.5f,
                tileBounds.right - 2.0f, tileBounds.top + std::max(3.0f, static_cast<float>(scaledIconSize) * 0.18f));
            if (SUCCEEDED(SetSolidBrushColor(D2D1_COLOR_F{ 1.0f, 1.0f, 1.0f, 0.09f * opacity }))) {
                const D2D1_ROUNDED_RECT gloss{ glossBounds, radius * 0.65f, radius * 0.65f };
                m_target->FillRoundedRectangle(&gloss, m_solidBrush.Get());
            }
            if (SUCCEEDED(SetSolidBrushColor(D2D1_COLOR_F{ 1.0f, 1.0f, 1.0f, 0.22f * opacity })))
                m_target->DrawRoundedRectangle(&tile, m_solidBrush.Get(), std::max(0.65f, 0.8f * dpiScale));
        }

        if (item.startButton) {
            const D2D1_RECT_F glyphBounds = D2D1::RectF(
                static_cast<float>(iconX) + contentInset, static_cast<float>(iconY) + contentInset,
                static_cast<float>(iconX + scaledIconSize) - contentInset,
                static_cast<float>(iconY + scaledIconSize) - contentInset);
            DrawStartGlyph(glyphBounds, opacity);
        } else if (const CachedVariant* iconVariant = FindIconVariant(item.cacheKey, IconResolution(item, iconSize, whiteSurStyle))) {
            const auto iconRect = GlyphRect(iconX, iconY, scaledIconSize, whiteSurStyle,
                                            iconVariant->width, iconVariant->height);
            m_target->DrawBitmap(iconVariant->bitmap.Get(), &iconRect, opacity,
                                 D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }

        // The jelly transform belongs to the icon, never to its status mark.
        const D2D1_MATRIX_3X2_F identityTransform{ 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
        m_target->SetTransform(&identityTransform);
        if (item.running && item.windowCount && m_style[style::Shape]!=0) {
            const float inset=(1.5f+.5f*m_style[style::Size])*dpiScale;
            PaintMarker(edge==DockEdge::Left?panelLeft+inset:panelLeft+panelWidth-inset,float(itemCenterY),dpiScale,
                        opacity*item.indicatorOpacity*m_style[style::Alpha]*.01f,theme.indicatorColor,true,item.windowCount);
        } else if (item.running && item.windowCount && theme.indicatorSize > 0.0) {
            const float markerOpacity = opacity * item.indicatorOpacity * m_style[style::Alpha]*.01f;
            const float indicatorExtent = std::max(2.0f, static_cast<float>(theme.indicatorSize) * iconSize / 10.0f);
            const float radius = std::max(1.5f, indicatorExtent * 0.30f);
            const float markerX = edge == DockEdge::Left
                ? static_cast<float>(panelLeft) + radius + 3.0f
                : static_cast<float>(panelLeft) + panelWidth - radius - 3.0f;
            ThemeColor indicatorColor = theme.indicatorColor;
            if (SUCCEEDED(SetSolidBrushColor(ToD2DColor(indicatorColor, markerOpacity)))) {
                const UINT count = std::min(std::max(1u, item.windowCount), 5u);
                const float dotGap = radius * 2.2f;
                const float firstY = static_cast<float>(itemCenterY) - static_cast<float>(count - 1) * dotGap * 0.5f;
                for (UINT dot = 0; dot < count; ++dot) {
                    const D2D1_ELLIPSE marker = D2D1::Ellipse(
                        D2D1::Point2F(markerX, firstY + static_cast<float>(dot) * dotGap), radius, radius);
                    m_target->FillEllipse(&marker, m_solidBrush.Get());
                }
            }
        }
    }

    const HRESULT drawResult = m_target->EndDraw();
    if (drawResult == D2DERR_RECREATE_TARGET) {
        ReleaseTargetResources();
        CreateRenderTarget();
        return false;
    }
    return SUCCEEDED(drawResult);
}

