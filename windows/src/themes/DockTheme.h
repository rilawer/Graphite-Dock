#pragma once

#include <cstdint>
#include <filesystem>

struct ThemeColor {
    std::uint8_t r{};
    std::uint8_t g{};
    std::uint8_t b{};
    std::uint8_t a{ 255 };
};

// Dock theme properties and relative dimensions.
struct DockThemeConfig {
    // DockAppearance
    int topRoundness{ 4 };
    int bottomRoundness{ 0 };
    int lineWidth{ 1 };
    ThemeColor outerStrokeColor{ 42, 42, 42, 255 };
    ThemeColor fillStartColor{ 42, 42, 42, 255 };
    ThemeColor fillEndColor{ 81, 81, 81, 255 };
    ThemeColor innerStrokeColor{ 255, 255, 255, 255 };

    // DockLayout. Dimensional values are stored in the original
    // tenths-of-a-percent-of-icon-size units, not device pixels.
    double horizPadding{ 0.0 };
    double topPadding{ -11.0 };
    double bottomPadding{ 2.5 };
    double itemPadding{ 2.5 };
    double separatorPadding{ -1.0 };
    ThemeColor indicatorColor{ 255, 255, 255, 255 };
    double indicatorSize{ 5.0 };
    int indicatorStyle{ 0 }; // 0 glow/legacy, 1 glow, 2 circle, 3 underline
    double iconShadowSize{ 1.0 };
    double urgentBounceHeight{ 5.0 / 3.0 };
    double launchBounceHeight{ 0.625 };
    double fadeOpacity{ 1.0 };
    int clickTime{ 300 };
    int urgentBounceTime{ 600 };
    int launchBounceTime{ 600 };
    int activeTime{ 300 };
    int slideTime{ 300 };
    int fadeTime{ 250 };
    int hideTime{ 250 };
    int glowSize{ 30 };
    int glowTime{ 10000 };
    int glowPulseTime{ 2000 };
    int urgentHueShift{ 150 };
    int itemMoveTime{ 450 };
    bool cascadeHide{ true };
    ThemeColor badgeColor{ 0, 0, 0, 0 };
    int badgeStyle{ 0 };
    ThemeColor badgeTextColor{ 0, 0, 0, 0 };
    int activeItemStyle{ 0 };
    ThemeColor activeItemColor{ 0, 0, 0, 255 };
};

// Loads dock theme properties. Unknown keys are ignored for compatibility.
bool LoadDockTheme(const std::filesystem::path& file, DockThemeConfig& theme);
