#pragma once

#include <windows.h>
#include "MenuMotion.h"
#include "Hover.h"
#include "GlassLight.h"
#include "Style.h"
#include <d2d1.h>
#include <dxgiformat.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cstddef>
#include <cstdint>
#include <vector>
#include <unordered_map>

#include "themes/DockTheme.h"

enum class DockEdge {
    Bottom,
    Top,
    Left,
    Right
};

struct DockRenderItem {
    std::uint64_t cacheKey{};           // Stable dock-item identity; survives reordering.
    HICON fallbackIcon{};
    HBITMAP highResolutionIcon{};
    const BYTE* decodedPixels{};
    UINT decodedWidth{};
    UINT decodedHeight{};
    RECT* hitRect{};
    bool running{};
    bool active{};
    UINT windowCount{};
    ThemeColor iconAccent{ 96, 142, 194, 255 };
    bool startButton{};
    float zoom{ 1.0f };
    float opacity{ 1.0f };
    float pressScale{ 1.0f };
    float bounceOffset{};
    float xOffset{};
    float jellyScaleX{ 1.0f };
    float jellyScaleY{ 1.0f };
    float jellyShear{};
    bool dragged{};
    float indicatorOpacity{1.0f};
    float spread{}, collapse{}, shift{};
    float lift{},angle{},light{},wave{1.f};

};

class D2DRenderer final {
public:
    D2DRenderer() = default;
    D2DRenderer(const D2DRenderer&) = delete;
    D2DRenderer& operator=(const D2DRenderer&) = delete;

    void SetStyle(const style::Style& s) { m_style=s; }
    void SetLayout(motion::Layout value, bool glass) noexcept { m_layout = value; m_glass = glass; }
    void SetMenuFrame(motion::MenuFrame value) noexcept {m_menu=value;}
    void SetHover(const hover::Options& options,ThemeColor color,const hover::Spot& spot,float opacity) {
        m_hover=options;
        m_hoverColor=color;
        m_spotAxis=spot.axis.x;
        m_spotAlpha=spot.alpha.x*opacity;
    }
    RECT PanelBounds() const noexcept { return m_bounds; }
    HRESULT Initialize();
    void Shutdown() noexcept;
    std::size_t iconCount() const noexcept { return m_iconCache.size(); }
    void InvalidateIconCache() noexcept;

    bool Draw(HDC destinationDc,
              const RECT& viewport,
              const std::vector<DockRenderItem>& items,
              int pinnedCount,
              int iconSize,
              const DockThemeConfig& theme,
              DockEdge edge = DockEdge::Bottom,
              float panelOpacity = 0.0f,
              int itemSpacing = 14,
              bool whiteSurStyle = true);

private:
    hover::Options m_hover{};
    ThemeColor m_hoverColor{},m_spotColor{};
    Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> m_spotBrush;
    float m_spotAxis{},m_spotAlpha{};
    void PaintSpot(const D2D1_RECT_F& panel,float radius,float opacity,bool vertical,int iconSize);
    void ApplyHover(const DockRenderItem& item,D2D1_MATRIX_3X2_F matrix,float x,float y,
                    int size,int iconSize,DockEdge edge,float weight);
    motion::Layout m_layout{};
    style::Style m_style;
    GlassLight m_light;
    void PaintMarker(float x,float y,float scale,float alpha,ThemeColor color,bool vertical,UINT count);
    bool m_glass{};
    RECT m_bounds{};
    motion::MenuFrame m_menu{};
    void PaintPanelShadow(const D2D1_RECT_F& rect, float radius, float dpi, float opacity);
    void PaintIconShadow(int x, int y, int size, float extent, float opacity, float lift);

    struct CachedVariant {
        UINT edge{};
        UINT width{};
        UINT height{};
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    };

    struct CachedIcon {
        HICON sourceIcon{};
        HBITMAP sourceBitmap{};
        const BYTE* sourceDecodedPixels{};
        UINT sourceDecodedWidth{};
        UINT sourceDecodedHeight{};
        Microsoft::WRL::ComPtr<IWICBitmapSource> sourcePixels;
        UINT sourceWidth{};
        UINT sourceHeight{};
        std::vector<CachedVariant> variants;
    };

    struct CachedPanelResources {
        bool valid{};
        D2D1_RECT_F rect{};
        float topRadius{};
        float bottomRadius{};
        int lineWidth{};
        bool horizontalGradient{};
        int direction{};
        ThemeColor fillStart{};
        ThemeColor fillEnd{};
        ThemeColor innerStroke{};
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> fillStops;
        Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> fillBrush;
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> outerGeometry;
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> innerStops;
        Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> innerBrush;
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> innerGeometry;
    };

    bool DrawVertical(HDC destinationDc,
                      const RECT& viewport,
                      const std::vector<DockRenderItem>& items,
                      int pinnedCount,
                      int iconSize,
                      const DockThemeConfig& theme,
                      DockEdge edge,
                      float panelOpacity,
                      int itemSpacing,
                      bool whiteSurStyle);

    HRESULT CreateRenderTarget();
    HRESULT SetSolidBrushColor(D2D1_COLOR_F color);
    HRESULT EnsureIndicatorGlowBrush(const ThemeColor& color);
    HRESULT EnsurePanelResources(CachedPanelResources& cache,
                                 const D2D1_RECT_F& rect,
                                 float topRadius,
                                 float bottomRadius,
                                 int lineWidth,
                                 const DockThemeConfig& theme,
                                 bool horizontalGradient);
    HRESULT EnsureActiveItemGradient(const ThemeColor& color, int style);
    void PrepareIcons(const std::vector<DockRenderItem>& items, int size, bool tiles);
    HRESULT EnsureIconBitmap(std::uint64_t cacheKey, const DockRenderItem& item, int requestedPixelSize);
    HRESULT DrawStartGlyph(const D2D1_RECT_F& bounds, float opacity);
    const CachedVariant* FindIconVariant(std::uint64_t cacheKey, int requestedPixelSize) const noexcept;
    HRESULT CreateRoundedGeometry(const D2D1_RECT_F& rect,
                                   float topRadius,
                                   float bottomRadius,
                                   Microsoft::WRL::ComPtr<ID2D1PathGeometry>& geometry);
    void ReleaseTargetResources() noexcept;

    Microsoft::WRL::ComPtr<ID2D1Factory> m_factory;
    Microsoft::WRL::ComPtr<IWICImagingFactory> m_wicFactory;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> m_target;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> m_solidBrush;
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> m_indicatorGlowStops;
    Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> m_indicatorGlowBrush;
    ThemeColor m_indicatorGlowColor{};
    bool m_hasIndicatorGlowColor{};
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> m_activeGradientStops;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> m_activeLinearBrush;
    Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> m_activeRadialBrush;
    ThemeColor m_activeGradientColor{};
    int m_activeGradientStyle{ -1 };
    bool m_hasActiveGradient{};
    CachedPanelResources m_horizontalPanel;
    CachedPanelResources m_verticalPanel;
    // Keyed by stable DockItem::id so dragging/reordering never invalidates WIC data.
    std::unordered_map<std::uint64_t, CachedIcon> m_iconCache;
};
