#include "platform/Taskbar.h"
#include "ui/TrayPanel.h"
#include "ui/TraySystem.h"
#include "ui/TrayGraphics.h"
#include "ui/PanelRules.h"
#include "performance/Policy.h"
#include "platform/WindowEvents.h"
#include "platform/ShellPanels.h"
#include "ui/Scale.h"
#include "ui/Graphite.h"
#include "ui/ContextMenu.h"
#include "settings/Config.h"
#include "settings/Parsing.h"
#include "platform/Startup.h"
#include "graphics/DockBackBuffer.h"
#include "diagnostics/Report.h"
#include <windows.h>
#include <commdlg.h>
#include "graphics/SvgIcon.h"
#include "DockRules.h"
#include "music/MusicPanel.h"
#include "activation/ActivationService.h"
#include "activation/ActivationRules.h"
#include "activation/WindowLifecycle.h"
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <winreg.h>
#include <tlhelp32.h>
#include <appmodel.h>
#include <propkey.h>
#include <propsys.h>
#include "graphics/D2DRenderer.h"
#include <dwmapi.h>
#include "graphics/GlassPanel.h"
#include "settings/SettingsView.h"
#include <mmsystem.h>
#include <algorithm>
#include <array>
#include <functional>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

struct DockItem {
    std::uint64_t id{};
    bool pinned{ true };
    bool fixedPosition{};          // System item that cannot be removed or reordered.
    std::wstring runtimeKey;
    std::wstring path;          // Path used to launch the pinned item (.exe or .lnk).
    std::wstring processPath;   // Executable path used to match running windows.
    std::wstring appUserModelId; // Shell identity used by packaged and brokered applications.
    std::wstring themedIconPath; // Optional PNG/ICO override selected by the active icon theme.
    ThemeColor iconAccent{ 96, 142, 194, 255 };
    HICON icon{};
    HBITMAP highResolutionIcon{};
    std::vector<BYTE> decodedIconPixels; // PBGRA pixels prepared asynchronously for transient apps.
    UINT decodedIconWidth{};
    UINT decodedIconHeight{};
    RECT hit{};
    bool running{};
    bool active{};
    std::vector<HWND> windows;      // Visible top-level windows grouped by application identity.
    HWND lastMainWindow{};
    DWORD lastMainPid{};
    std::vector<HWND> closingWindows;
    ULONGLONG closeDeadline{};
    bool reopenAfterClose{};
    float indicatorProgress{};
    bool activationPending{};
    ULONGLONG retryActivationAt{};
    HWND activeWindow{};            // Foreground window, or the last active window retained for restore.
    int visualShift{};
    float zoom{ 1.0f };
    float zoomVelocity{};
    hover::Icon hoverState{};
    float bounceOffset{};       // Vertical displacement in icon-size units.
    float bounceVelocity{};
    float opacity{ 1.0f };
    float opacityVelocity{};
    float pressScale{ 1.0f };
    float pressVelocity{};
    float jellyScaleX{ 1.0f };  // Subtle horizontal stretch during drag.
    float jellyScaleY{ 1.0f };  // Vertical squash during drag.
    float jellyVelocityX{};
    float jellyVelocityY{};
    float jellyShear{};          // Diagonal shear aligns the icon's stretch with pointer motion.
    float jellyShearVelocity{};
    float xOffset{};            // Animated displacement along the dock axis in device pixels.
    float xVelocity{};
    bool removing{};
};

static D2DRenderer g_renderer;
static GlassPanel g_glass;

// Reuse the layered-window DIB/DC across animation frames. Creating and
// destroying these GDI objects at 60 Hz was a major source of drag/animation
// stalls on Windows.
static DockBackBuffer g_backBuffer{};
static std::vector<DockRenderItem> g_renderItems;
static HWND g_hwnd{};
static std::vector<DockItem> g_items;
static std::uint64_t g_nextDockItemId{ 1 };
static int g_pressedIndex = -1;
static int g_dragIndex = -1;
static std::uint64_t g_dragItemId{};
static bool g_dragging{};
static bool g_mouseInside{};
static hover::Spot g_spot{};
static int g_mouseX{}; // Active axis: X for horizontal docks, Y for vertical docks.
static POINT g_dragStart{};
static int g_dragGrabOffset{};
static POINT g_lastDragSamplePoint{};
static ULONGLONG g_lastDragSampleAt{};
static float g_dragVelocityX{}; // Client-space pixels per second, filtered for jelly response.
static float g_dragVelocityY{};
static float g_dragDirectionX{ 1.0f };
static float g_dragDirectionY{};
static float g_previousDragSpeed{};
static bool g_dragStopImpulseApplied{};
static RECT g_pressedHit{};
static bool g_animationTimerRunning{};
static bool g_animationTimerUsesWaitable{};
static bool g_animationWaitableTimerHighResolution{};
static bool g_animationTimerResolutionActive{};
static HANDLE g_animationWaitableTimer{};
static LARGE_INTEGER g_animationFrequency{};
static LARGE_INTEGER g_lastAnimationCounter{};
// Keep the visible dock at its original screen position while adding transparent
// drawing space above it for magnification and launch-bounce animations.
static constexpr int kLogicalDockWindowBaseHeight = 94;
static constexpr int kLogicalAnimationHeadroom = 112;
static constexpr UINT_PTR kWindowPreviewTimerId = 3;
static constexpr UINT_PTR kDockBehaviorTimerId = 4;
static constexpr int kDockRevealStripLogical = 12;
static constexpr int kDockMinimumEndHeadroomLogical = 64;

enum class DockDisplayMode {
    AlwaysVisible,
    AutoHide,
    HideOnOverlap, Overlay, Reserve
};

struct DockBehaviorSettings {
    DockDisplayMode mode{ DockDisplayMode::AlwaysVisible };
    DockEdge edge{ DockEdge::Bottom };
    int edgeMargin{};
    int alignmentOffset{};
    int hideDelayMs{ 550 };
    int animationMs{ 380 };
    int panelOpacityPercent{ 0 }; // 0 = fully transparent dock surface.
    int iconSize{ 48 };           // Logical icon edge in DIPs.
    int iconSpacing{ 12 };        // Free space between icon slots in DIPs.
    bool fastAnimation{};
    bool glassEnabled{};
    bool jellyEnabled{ true };
    int jellyStrengthPercent{ 65 }; // Noticeable but restrained vertical squash/stretch amount.
    hover::Options hoverOptions{};
    int jellyInertiaPercent{ 65 };  // Higher values allow a little more rebound.
};

static DockBehaviorSettings g_behavior{};
static std::wstring g_iconThemeName{ L"WhiteSur" };
static fs::path g_userIconThemesRoot;
static RECT g_dockVisibleWindowRect{};
static RECT g_dockHiddenWindowRect{};
static RECT g_dockVisualRect{};
static MONITORINFO g_dockMonitorInfo{ sizeof(MONITORINFO) };
static float g_dockVisibilityProgress{}; // 0 = visible, 1 = hidden.
static float g_dockVisibilityStartProgress{};
static float g_dockVisibilityTargetProgress{};
static LARGE_INTEGER g_dockVisibilityStartTime{};
static float g_travelMs{380.f};
static ULONGLONG g_lastDockPointerAt{};
static bool g_dockVisibilityAnimating{};

static RECT g_previewAnchor{};
static POINT g_pickerOrigin{},g_dismissPoint{};
static bool g_waitForPointerMove{};
static bool g_pickerPinned{};

struct WindowPreviewCard {
    HWND sourceWindow{};
    HTHUMBNAIL thumbnail{};
    RECT cardRect{};
    RECT thumbnailBounds{};
    RECT thumbnailRect{};
    RECT closeRect{};
    std::wstring title;
};

static std::vector<WindowPreviewCard> g_previewCards;
static HWND g_previewHwnd{};
static DockBackBuffer g_cardBuffer;
static int g_cardHot=-1,g_cardDown=-1;
static int PreviewTarget(POINT point) {
    for(int i=0;i<static_cast<int>(g_previewCards.size());++i) {
        const auto& c=g_previewCards[i];
        if(PtInRect(&c.cardRect,point)) return 2*i+(PtInRect(&c.closeRect,point)?1:0);
    }
    return -1;
}
static std::uint64_t g_previewItemId{};

static std::uint64_t g_hoveredPreviewItemId{};
static ULONGLONG g_hoverStartedAt{};
static ULONGLONG g_previewCloseStartedAt{};
static bool g_windowPreviewTimerActive{};
static bool g_dockContextMenuOpen{};
static bool g_startMenuRequested{};
static ULONGLONG g_startMenuRequestedAt{};
static ULONGLONG g_lastStartMenuProbeAt{};
static bool g_startMenuVisibleCache{};
static ULONGLONG g_overlapHideCandidateAt{};
static std::wstring g_musicKey;
static std::wstring g_musicSource;
static int g_previewAnimationStartX{};
static int g_previewAnimationTargetX{};
static int g_previewAnimationStartY{};
static int g_previewAnimationTargetY{};
static ULONGLONG g_previewAnimationStartedAt{};
static bool g_previewAnimationRunning{};

// Runtime-discovered applications are inserted immediately with a lightweight
// placeholder. Shell icon extraction runs on a worker thread so launching a
// new application never blocks the dock's input/animation thread.
static constexpr UINT kRuntimeIconReadyMessage = WM_APP + 0x43;
struct RuntimeIconTask {
    std::uint64_t itemId{};
    std::wstring displayPath;
    std::wstring processPath;
    HWND sourceWindow{};
    std::wstring themedIconPath;
};
struct RuntimeIconResult {
    std::wstring source;
    std::uint64_t itemId{};
    HICON icon{};
    HBITMAP highResolutionIcon{};
    std::vector<BYTE> decodedPixels;
    UINT pixelWidth{};
    UINT pixelHeight{};
};
static std::mutex g_runtimeIconMutex;
static std::condition_variable g_runtimeIconCondition;
static std::deque<RuntimeIconTask> g_runtimeIconTasks;
static std::thread g_runtimeIconWorker;
static HWND g_runtimeIconTargetWindow{};
static bool g_runtimeIconWorkerStarted{};
static bool g_runtimeIconWorkerStopping{};

static void BeginAnimationTimerResolution() noexcept {
    if (g_animationTimerResolutionActive) return;
    g_animationTimerResolutionActive = timeBeginPeriod(1) == TIMERR_NOERROR;
}

static void EndAnimationTimerResolution() noexcept {
    if (!g_animationTimerResolutionActive) return;
    timeEndPeriod(1);
    g_animationTimerResolutionActive = false;
}

static unsigned g_refreshHz = 60;
static HANDLE g_trayFrameTimer{};
static void UpdateRefreshRate() {
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    g_refreshHz = EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode)
        ? mode.dmDisplayFrequency : 60;
    tray::bindFrameTimer(g_trayFrameTimer,g_refreshHz);
}

static UINT g_behaviorPeriod{};
static void SetBehaviorPeriod(HWND hwnd, UINT interval) {
    if (hwnd && interval != g_behaviorPeriod &&
        SetTimer(hwnd, kDockBehaviorTimerId, interval, nullptr)) g_behaviorPeriod = interval;
}

static void StartAnimation(HWND hwnd) {
    if (g_animationTimerRunning) return;
    if (g_animationFrequency.QuadPart == 0) {
        QueryPerformanceFrequency(&g_animationFrequency);
    }
    QueryPerformanceCounter(&g_lastAnimationCounter);

    // A waitable timer is signaled independently of the WM_MOUSEMOVE queue.
    // WM_TIMER is a low-priority message and can be starved by high-polling-rate
    // mice, which made hover and drag animations appear to run at a low FPS.
    if (g_animationWaitableTimer) {
        LARGE_INTEGER dueTime{};
        const LONG interval = performance::framePeriod(g_refreshHz, g_behavior.fastAnimation);
        dueTime.QuadPart = -10000LL * interval;
        if (SetWaitableTimer(g_animationWaitableTimer, &dueTime, interval, nullptr, nullptr, FALSE)) {
            g_animationTimerRunning = true;
            g_animationTimerUsesWaitable = true;
            // High-resolution waitable timers do not need a process-wide timer
            // resolution request. Keep the 1 ms request only for the legacy
            // waitable-timer fallback, and only while animation is active.
            if (!g_animationWaitableTimerHighResolution) BeginAnimationTimerResolution();
            return;
        }
    }

    const UINT_PTR timer = SetTimer(hwnd, 1, performance::framePeriod(g_refreshHz, g_behavior.fastAnimation), nullptr);
    if (timer != 0) {
        g_animationTimerRunning = true;
        g_animationTimerUsesWaitable = false;
        BeginAnimationTimerResolution();
    } else {
        EndAnimationTimerResolution();
    }
}

static float SmootherStep(float value) noexcept {
    const float t = std::clamp(value, 0.0f, 1.0f);
    // Quintic smootherstep: zero velocity and acceleration at both ends.
    return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}


static fs::path g_resourceRoot;
static fs::path g_configRoot;
static bool g_comInitialized{};
static UINT g_taskbarCreatedMessage{};
static constexpr UINT kTrayCallbackMessage = WM_APP + 0x45;
static constexpr UINT kRestoreTaskbarMessage = WM_APP + 0x48;
static constexpr UINT kActivateExistingInstanceMessage = WM_APP + 0x46;
static constexpr UINT_PTR kShellRecoveryTimerId = 5;
static constexpr UINT kTrayIconId = 1;
static constexpr wchar_t kSingleInstanceMutexName[] = L"Local\\GraphiteDock.Windows11.Dock.Singleton";
static NOTIFYICONDATAW g_trayNotifyData{};
static HICON g_trayIcon{};
static bool g_trayIconAdded{};
static bool g_restartRequested{};
static bool g_trayDockManuallyHidden{};

static HWND g_settingsHwnd{};
static DockBehaviorSettings g_savedBehavior{};
static DockThemeConfig g_savedTheme{};
static bool g_settingsReady{};
static bool g_previewChanged{};
static constexpr wchar_t kSettingsWindowClass[] = L"GraphiteDockSettingsCenter";

enum SettingsPage : int { SettingsAppearance = 0, SettingsBehavior = 1,
                           SettingsAnimations = 2, SettingsMusic = 3,
                           SettingsGeneral = 4, SettingsPanel, SettingsMarkers, SettingsDivider, SettingsProfiles, SettingsInterface, SettingsTray, SettingsHover, SettingsMenu, SettingsPageCount };

enum SettingsControlId : int {
    SettingsThemeComboId = 5101,
    SettingsOpacityTrackId = 5102,
    SettingsOpacityValueId = 5103,
    SettingsIconThemeComboId = 5104,
    SettingsIconSizeTrackId = 5105,
    SettingsIconSizeValueId = 5106,
    SettingsIconSpacingTrackId = 5107,
    SettingsIconSpacingValueId = 5108,
    SettingsGlassId = 5109,
    SettingsModeComboId = 5201,
    SettingsEdgeComboId = 5202,
    SettingsMarginEditId = 5203,
    SettingsAlignmentEditId = 5204,
    SettingsHideDelayTrackId = 5205,
    SettingsHideDelayValueId = 5206,
    SettingsAnimationTrackId = 5301,
    SettingsAnimationValueId = 5302,
    SettingsFastAnimationId = 5308,
    SettingsJellyEnabledId = 5303,
    SettingsJellyStrengthTrackId = 5304,
    SettingsJellyStrengthValueId = 5305,
    SettingsJellyInertiaTrackId = 5306,
    SettingsJellyInertiaValueId = 5307,
    SettingsMusicAppId = 5401,
    SettingsRefreshAppsId = 5402,
    SettingsOpenConfigId = 5501,
    SettingsOpenAppsId = 5502,
    SettingsOpenIconThemesId = 5504,
    SettingsAutoStartId = 5510,
    SettingsReplaceId = 5511,
    SettingsApplyId = 5901,
    SettingsSaveCloseId = 5902,
    SettingsCancelId = 5903,
    SettingsStatusId = 5904
};

struct SettingsCenterControls {
    HWND nav[SettingsPageCount]{};
    std::vector<HWND> surfaces[5];
    int panelTab{},menuTab{2};
    HWND themeCombo{};
    std::vector<std::wstring> themeValues;
    HWND iconThemeCombo{};
    std::vector<std::wstring> iconThemeValues;
    HWND iconSizeTrack{};
    HWND iconSizeValue{};
    HWND iconSpacingTrack{};
    HWND iconSpacingValue{};
    HWND glassCheck{};
    HWND opacityTrack{};
    HWND opacityValue{};
    HWND modeCombo{};
    HWND edgeCombo{};
    HWND marginEdit{};
    HWND alignmentEdit{};
    HWND hideDelayTrack{};
    HWND hideDelayValue{};
    HWND animationTrack{};
    HWND animationValue{};
    HWND fastAnimationCheck{};
    HWND jellyEnabledCheck{};
    HWND jellyStrengthTrack{};
    HWND jellyStrengthValue{};
    HWND jellyInertiaTrack{};
    HWND jellyInertiaValue{};
    HWND hoverMotion{},hoverLight{},hoverColor{};
    HWND hoverTracks[4]{},hoverValues[4]{};
    HWND musicApp{};
    std::vector<std::wstring> musicKeys;
    HWND traySliders[6]{},trayValues[6]{},trayBlur{},trayTop{},trayAuto{};
    HWND autoStartCheck{}, replaceCheck{};
    HWND status{};
    std::vector<HWND> pageControls[SettingsPageCount];
};
static SettingsCenterControls g_settingsControls{};

static constexpr wchar_t kAppsFolderPrefix[] = L"shell:AppsFolder\\";

static std::wstring LowercaseIdentity(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](wchar_t character) { return static_cast<wchar_t>(std::towlower(character)); });
    return value;
}

static bool IsAppsFolderPath(const std::wstring& path) {
    return path.size() >= ARRAYSIZE(kAppsFolderPrefix) - 1 &&
           _wcsnicmp(path.c_str(), kAppsFolderPrefix, ARRAYSIZE(kAppsFolderPrefix) - 1) == 0;
}

static std::wstring ExecutableFileName(const std::wstring& path);

static std::wstring MakeRuntimeKey(const std::wstring& processPath,
                                   const std::wstring& appUserModelId) {
    // For ordinary desktop software, use the resolved executable as the group
    // identity. AUMIDs can differ between a main process and helper windows
    // (notably Chromium/Electron helpers and Steam's web helper), which would
    // otherwise create duplicate transient icons for one application.
    // Packaged applications hosted by Windows brokers must retain their AUMID,
    // since several unrelated apps can share ApplicationFrameHost/RuntimeBroker.
    const std::wstring executableName = LowercaseIdentity(ExecutableFileName(processPath));
    const bool brokerHosted = dock::sharedHost(executableName);
    if (!processPath.empty() && !brokerHosted) {
        return L"PATH:" + LowercaseIdentity(processPath);
    }
    if (!appUserModelId.empty()) return L"APPID:" + LowercaseIdentity(appUserModelId);
    // A shared broker without an app ID is not a launchable application.
    return {};
}

static void DrawDock();
static void LayoutWindow();
static int HitTestItem(POINT point);

static fs::path ConfigFile(const wchar_t* name) {
    return g_configRoot / name;
}

static bool g_taskbarHidden=false;
static shellpanels::Controller g_shellPanels;
static placement::Fit g_menuFit{};
static motion::MenuMotion g_menuMotion;
static void ResetMenuFit() {
    g_menuFit={};
    g_menuMotion={};
}
static RECT DockFitArea() {
    return g_taskbarHidden ? g_dockMonitorInfo.rcMonitor : g_dockMonitorInfo.rcWork;
}
static RECT PresentedDockRect() {
    auto r=g_menuMotion.current.presented(shellpanels::box(g_dockVisualRect));
    return {r.left,r.top,r.right,r.bottom};
}
static shellpanels::Layout ShellPanelLayout() {
    const auto side=g_behavior.edge==DockEdge::Top?popup::Side::Below:
        g_behavior.edge==DockEdge::Left?popup::Side::Right:
        g_behavior.edge==DockEdge::Right?popup::Side::Left:popup::Side::Above;
    return {g_dockVisualRect,tray::visibleBar(),side,ScalePx(10.f)};
}
static void ReportShellPanels() noexcept {
    const auto now=GetTickCount64();
    if(g_shellPanels.missed) {
        g_shellPanels.missed=false;
        try {
            std::ofstream out(g_configRoot/L"diagnostics"/L"runtime-windows.log",std::ios::app);
            const auto request=g_shellPanels.expected;
            out<<"shell_panel=unmatched requested="<<(request==shellpanels::Kind::QuickLink?"winx":
                request==shellpanels::Kind::Start?"start":"controls")<<"\n";
        } catch(...) {}
    }
    for(auto& panel:g_shellPanels.panels) {
        if(!panel.window || panel.reported || now-panel.since<620) continue;
        panel.reported=true;
        RECT rect{};
        if(!shellpanels::visible(panel.window,panel.pid) || !GetWindowRect(panel.window,&rect)) continue;
        try {
            const auto layout=ShellPanelLayout();
            const auto kind=panel.kind;
            std::ofstream out(g_configRoot/L"diagnostics"/L"runtime-windows.log",std::ios::app);
            out<<"shell_panel="<<(kind==shellpanels::Kind::Start?"start":kind==shellpanels::Kind::Search?"search":
                kind==shellpanels::Kind::QuickLink?"winx":"controls")
               <<" eligible="<<panel.recognized<<" move_requests="<<panel.moves
               <<" error="<<panel.error<<" bottom="<<rect.bottom<<" dock_top="<<PresentedDockRect().top
               <<" fit_height="<<g_menuFit.height<<" shift="<<g_menuFit.shift
               <<" overlap_dock="<<placement::touches(shellpanels::box(rect),shellpanels::box(PresentedDockRect()),0)
               <<" overlap_tray="<<placement::touches(shellpanels::box(rect),shellpanels::box(layout.bar),0)<<"\n";
        } catch(...) {}
    }
}
static DockDisplayMode DisplayMode() {
    if(g_behavior.mode==DockDisplayMode::AlwaysVisible && g_taskbarHidden) return DockDisplayMode::HideOnOverlap;
    if(g_behavior.mode==DockDisplayMode::Overlay || g_behavior.mode==DockDisplayMode::Reserve)
        return DockDisplayMode::AlwaysVisible;
    return g_behavior.mode;
}
static ULONGLONG g_prepareUntil{};
static bool EnableReplacement() {
    if(!taskbar::enable(g_hwnd,true)) return false;
    tray::prepare(g_configRoot.c_str());
    g_prepareUntil=GetTickCount64()+2000;
    return true;
}
static void SetDockVisibleFromTray(HWND hwnd,bool visible);
static void RefreshTaskbarLayout() {
    if(!taskbar::enabled() || g_trayDockManuallyHidden) {
        g_prepareUntil=0;
        tray::cancelPreparation();
    }
    if(g_prepareUntil && (tray::prepared() || GetTickCount64()>=g_prepareUntil)) {
        g_prepareUntil=0;
        taskbar::reveal(false);
    }
    const bool now=taskbar::hidden();
    if(now!=g_taskbarHidden) {
        g_taskbarHidden=now;
        g_shellPanels.reset(g_hwnd);
        ResetMenuFit();
        LayoutWindow();
        DrawDock();
    }
    tray::sync(g_hwnd,now && !g_trayDockManuallyHidden,g_dockVisualRect);
}
static void ToggleNativeTray() {
    if(!taskbar::enabled()) return;
    if(g_trayDockManuallyHidden) SetDockVisibleFromTray(g_hwnd,true);
    if(g_prepareUntil) {
        g_prepareUntil=0;
        tray::cancelPreparation();
    } else if(taskbar::revealed()) {
        tray::prepare(g_configRoot.c_str());
        g_prepareUntil=GetTickCount64()+2000;
    } else taskbar::reveal(true);
    RefreshTaskbarLayout();
}
static bool SaveTaskbarMode(bool replace) {
    return WriteSettingsFileAtomically(ConfigFile(L"taskbar.txt"),replace?"replace\r\n":"dock\r\n");
}
static void StopReplacement(DWORD reason) {
    taskbar::disable();
    const bool saved=SaveTaskbarMode(false);
    RefreshTaskbarLayout();
    if(g_settingsReady && g_settingsControls.replaceCheck)
        settingsui::check(g_settingsControls.replaceCheck,false);
    if(!saved) {
        MessageBoxW(g_settingsHwnd,L"Проверьте доступ к taskbar.txt. Отключение режима не сохранено.",
                    L"Graphite Dock",MB_ICONWARNING);
    } else if(reason!=taskbar::emergency) {
        MessageBoxW(g_settingsHwnd,reason==3?
            L"Ctrl+Alt+F11 уже используется. Режим замены отключён.":
            L"Не удалось управлять панелью задач Windows. Режим замены отключён.",
            L"Graphite Dock",MB_ICONWARNING);
    }
}
static bool ApplyTaskbarMode(HWND owner,bool replace) {
    if(replace==taskbar::enabled()) return true;
    if(replace) {
        if(g_trayDockManuallyHidden) SetDockVisibleFromTray(g_hwnd,true);
        if(!EnableReplacement()) {
            MessageBoxW(owner,L"Не удалось запустить защиту панели задач. Проверьте, свободно ли Ctrl+Alt+T.",
                        L"Graphite Dock",MB_ICONWARNING);
            return false;
        }
    } else taskbar::disable();
    if(!SaveTaskbarMode(replace)) {
        taskbar::disable();
        RefreshTaskbarLayout();
        MessageBoxW(owner,L"Не удалось сохранить режим панели задач в taskbar.txt.",L"Graphite Dock",MB_ICONWARNING);
        return false;
    }
    RefreshTaskbarLayout();
    return true;
}

static void LoadBehaviorSettings() {
    g_behavior = DockBehaviorSettings{};
    bool compactLayoutProfileFound = false;
    for (const std::wstring& rawLine : ReadUtf8Lines(ConfigFile(L"behavior.txt"))) {
        const std::wstring line = TrimConfigText(rawLine);
        if (line.empty() || line.front() == L'#') continue;
        const std::size_t separator = line.find(L'=');
        if (separator == std::wstring::npos) continue;
        const std::wstring key = LowercaseIdentity(TrimConfigText(line.substr(0, separator)));
        const std::wstring value = LowercaseIdentity(TrimConfigText(line.substr(separator + 1)));
        if (key == L"mode") {
            if (value == L"auto-hide" || value == L"autohide") g_behavior.mode = DockDisplayMode::AutoHide;
            else if (value == L"hide-on-overlap" || value == L"overlap") g_behavior.mode = DockDisplayMode::HideOnOverlap;
            else if(value==L"overlay") g_behavior.mode=DockDisplayMode::Overlay;
            else if(value==L"reserve") g_behavior.mode=DockDisplayMode::Reserve;
            else g_behavior.mode = DockDisplayMode::AlwaysVisible;
        } else if (key == L"position" || key == L"edge") {
            if (value == L"top") g_behavior.edge = DockEdge::Top;
            else if (value == L"left") g_behavior.edge = DockEdge::Left;
            else if (value == L"right") g_behavior.edge = DockEdge::Right;
            else g_behavior.edge = DockEdge::Bottom;
        } else if (key == L"edge_margin") {
            g_behavior.edgeMargin = ParseBoundedInteger(value, 0, 0, 256);
        } else if (key == L"alignment_offset") {
            g_behavior.alignmentOffset = ParseBoundedInteger(value, 0, -4096, 4096);
        } else if (key == L"hide_delay_ms") {
            g_behavior.hideDelayMs = ParseBoundedInteger(value, 550, 100, 5000);
        } else if (key == L"animation_ms") {
            g_behavior.animationMs = ParseBoundedInteger(value, 380, 320, 1500);
            // Existing 0.10.x installations used a short linear-feeling slide.
            // Move those legacy values to a more deliberate transition duration.
            if (g_behavior.animationMs < 360) g_behavior.animationMs = 380;
        } else if (key == L"panel_opacity") {
            g_behavior.panelOpacityPercent = ParseBoundedInteger(value, 0, 0, 100);
        } else if (key == L"icon_size") {
            g_behavior.iconSize = ParseBoundedInteger(value, 48, 32, 80);
        } else if (key == L"icon_spacing") {
            g_behavior.iconSpacing = ParseBoundedInteger(value, 12, 0, 40);
        } else if (key == L"fast_animation") {
            g_behavior.fastAnimation = value == L"1" || value == L"true" || value == L"yes";
        } else if (key == L"glass_enabled") {
            g_behavior.glassEnabled = value == L"1" || value == L"true" || value == L"yes";
        } else if (key == L"jelly_enabled") {
            g_behavior.jellyEnabled = value == L"1" || value == L"true" || value == L"yes";
        } else if (key == L"jelly_strength") {
            g_behavior.jellyStrengthPercent = ParseBoundedInteger(value, 65, 0, 100);
        } else if (key == L"jelly_inertia") {
            g_behavior.jellyInertiaPercent = ParseBoundedInteger(value, 65, 0, 100);
        } else if (key == L"hover") {
            g_behavior.hoverOptions=hover::decode(value);
        } else if (key == L"layout_profile") {
            compactLayoutProfileFound = value == L"whitesur-compact-v1";
        }
    }
    if (!compactLayoutProfileFound) {
        // 0.13.2 introduces the compact layout.
        // Migrate once so old 0.13.1 installations receive the new defaults,
        // while future user-selected values are preserved on later launches.
        g_behavior.iconSize = 48;
        g_behavior.iconSpacing = 12;
        std::ofstream migration(ConfigFile(L"behavior.txt"), std::ios::binary | std::ios::app);
        if (migration) migration << "\r\n# 0.13.2 compact icon layout migration\r\n"
                                  "layout_profile=whitesur-compact-v1\r\n";
    }
}

static bool IsVerticalDock() {
    return g_behavior.edge == DockEdge::Left || g_behavior.edge == DockEdge::Right;
}

static DockThemeConfig g_theme{},g_baseTheme{},g_savedBase{};
static style::Style g_style,g_savedStyle;

static int CurrentAnimationHeadroom() {
    // Reserve enough transparent pixels for the largest hover scale, the full
    // launch bounce and its shadow. The old fixed 112-DIP reserve was too small
    // for 64-80 DIP icons, which clipped their upper edge during animation.
    const int iconSize = std::max(1, ScalePx(static_cast<float>(g_behavior.iconSize)));
    const float logicalScale = static_cast<float>(iconSize) / 48.0f;
    const float bounceHeight = std::clamp(static_cast<float>(g_theme.launchBounceHeight), 0.0f, 10.0f);
    const float shadowExtent = std::max(0.0f, static_cast<float>(g_theme.iconShadowSize)) *
                               static_cast<float>(iconSize) / 10.0f;
    const float magnificationAllowance = static_cast<float>(iconSize) * 0.55f +
                                         shadowExtent + 14.0f * logicalScale;
    const int bounceAllowance = static_cast<int>(std::ceil(
        static_cast<float>(iconSize) * bounceHeight + magnificationAllowance + 24.0f * logicalScale));
    const int desired = std::max(ScalePx(static_cast<float>(kLogicalAnimationHeadroom)), bounceAllowance);

    HMONITOR monitor = MonitorFromPoint(
        { GetSystemMetrics(SM_CXSCREEN) / 2, GetSystemMetrics(SM_CYSCREEN) - 2 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO monitorInfo{ sizeof(monitorInfo) };
    if (GetMonitorInfoW(monitor, &monitorInfo)) {
        const bool vertical = IsVerticalDock();
        const int availableExtent = vertical
            ? monitorInfo.rcWork.right - monitorInfo.rcWork.left
            : monitorInfo.rcWork.bottom - monitorInfo.rcWork.top;
        const int edgeMargins = vertical ? 2 * ScalePx(static_cast<float>(g_behavior.edgeMargin)) : 0;
        const int baseHeight = static_cast<int>(std::lround(94.0f * logicalScale));
        const int fixedExtent = baseHeight + ScalePx(24.0f) + edgeMargins;
        const int maxHeadroom = std::max(0, availableExtent - fixedExtent);
        return std::min(desired, maxHeadroom);
    }
    return desired;
}

static int CurrentDockWindowHeight() {
    const int iconSize = std::max(1, ScalePx(static_cast<float>(g_behavior.iconSize)));
    const int baseHeight = static_cast<int>(std::lround(94.0f * static_cast<float>(iconSize) / 48.0f));
    return baseHeight + CurrentAnimationHeadroom();
}

static void LoadTheme() {
    std::wstring themeName = L"Default";
    const auto selection = ReadUtf8Lines(ConfigFile(L"theme.txt"));
    if (!selection.empty() && !selection.front().empty()) {
        themeName = selection.front();
    }

    // Theme names are directory names, never arbitrary paths.
    if (themeName.find_first_of(L"/\\:") != std::wstring::npos ||
        themeName == L"." || themeName == L"..") {
        themeName = L"Default";
    }

    DockThemeConfig loadedTheme{};
    std::error_code error;
    fs::path themeFile = g_resourceRoot / L"assets-themes" / themeName / L"dock.theme";
    if (!fs::is_regular_file(themeFile, error) || error || !LoadDockTheme(themeFile, loadedTheme)) {
        themeName = L"Default";
        loadedTheme = DockThemeConfig{};
        themeFile = g_resourceRoot / L"assets-themes" / themeName / L"dock.theme";
        LoadDockTheme(themeFile, loadedTheme);
    }

    g_baseTheme=loadedTheme;
    g_theme=g_style.apply(g_baseTheme);
}

// Convert a theme percentage against the already DPI-scaled icon size.
// This mirrors D2DRenderer's helper and avoids applying the DPI scale twice.
static int ThemePixels(double tenthsOfPercent, int iconSize) {
    return static_cast<int>(std::lround(
        tenthsOfPercent * static_cast<double>(iconSize) / 10.0));
}

static int CurrentIconSizePx() {
    return std::max(1, ScalePx(static_cast<float>(g_behavior.iconSize)));
}

static int CurrentItemGap() {
    return std::max(0, ScalePx(static_cast<float>(g_behavior.iconSpacing)));
}

static int CurrentIconVisualBleed() {
    const int iconSize = CurrentIconSizePx();
    const float logicalScale = static_cast<float>(iconSize) / 48.0f;
    const float shadowExtent = std::max(0.0f, static_cast<float>(g_theme.iconShadowSize)) *
                               static_cast<float>(iconSize) / 10.0f;
    // Hover scale is capped at 2x; include the larger contact shadow and
    // antialias fringe so the first/last item is never clipped by the HWND.
    return static_cast<int>(std::ceil(static_cast<float>(iconSize) * 0.85f +
                                      shadowExtent + 16.0f * logicalScale));
}

static int CurrentDockEndHeadroom() {
    const int iconSize = CurrentIconSizePx();
    const float logicalScale = static_cast<float>(iconSize) / 48.0f;
    const float shadowExtent = std::max(0.0f, static_cast<float>(g_theme.iconShadowSize)) *
                               static_cast<float>(iconSize) / 10.0f;
    const int required = static_cast<int>(std::ceil(static_cast<float>(iconSize) * 0.55f +
                                                     shadowExtent + 14.0f * logicalScale));
    // iconSize already includes the current monitor DPI. Scale this logical
    // minimum by iconSize/48 directly; wrapping it in ScalePx would apply DPI twice.
    return std::max(static_cast<int>(std::lround(
                        static_cast<float>(kDockMinimumEndHeadroomLogical) * logicalScale)),
                    required);
}

static int CurrentHorizontalPadding() {
    return std::max(0, ThemePixels(g_theme.horizPadding, CurrentIconSizePx())) + CurrentIconVisualBleed();
}

static bool IsSafeIconThemeName(const std::wstring& name) {
    return !name.empty() && name != L"." && name != L".." &&
           name.find_first_of(L"/\\:") == std::wstring::npos;
}

static fs::path FindIconThemeDirectory(const std::wstring& name) {
    if (!IsSafeIconThemeName(name) || _wcsicmp(name.c_str(), L"System") == 0) return {};
    std::error_code error;
    const fs::path user = g_userIconThemesRoot / name;
    if (fs::is_directory(user, error) && !error) return user;
    error.clear();
    const fs::path builtIn = g_resourceRoot / L"assets-icon-themes" / name;
    if (fs::is_directory(builtIn, error) && !error) return builtIn;
    return {};
}

static void LoadIconThemeSetting() {
    g_iconThemeName = L"WhiteSur";
    const auto lines = ReadUtf8Lines(ConfigFile(L"icon-theme.txt"));
    for (const auto& raw : lines) {
        const std::wstring candidate = TrimConfigText(raw);
        if (candidate.empty() || candidate.front() == L'#') continue;
        if (_wcsicmp(candidate.c_str(), L"System") == 0 ||
            (IsSafeIconThemeName(candidate) && !FindIconThemeDirectory(candidate).empty())) {
            g_iconThemeName = candidate;
        }
        break;
    }
}

static fs::path PickAsset(HWND hwnd,bool save,bool icon) {
    std::vector<wchar_t> path(32768);
    OPENFILENAMEW dialog{};
    dialog.lStructSize=sizeof(dialog);
    dialog.hwndOwner=hwnd;
    dialog.lpstrFile=path.data();
    dialog.nMaxFile=static_cast<DWORD>(path.size());
    dialog.lpstrFilter=icon?L"Значки (*.png, *.ico, *.svg)\0*.png;*.ico;*.svg\0":L"Graphite Dock (*.graphitestyle)\0*.graphitestyle\0Совместимые профили (*.plankstyle)\0*.plankstyle\0";
    if(!icon) dialog.lpstrDefExt=L"graphitestyle";
    dialog.Flags=OFN_EXPLORER|OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|(save?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);
    if(!(save?GetSaveFileNameW(&dialog):GetOpenFileNameW(&dialog))) return {};
    return fs::path(path.data());
}
static fs::path PersonalIcon(const std::wstring& launch,const std::wstring& process,const std::wstring& app) {
    auto key=MakeRuntimeKey(process,app);
    if(key.empty()) key=LowercaseIdentity(launch);
    std::uint64_t id=14695981039346656037ull;
    for(auto ch:key) id=(id^static_cast<unsigned short>(ch))*1099511628211ull;
    return g_configRoot/L"custom-icons"/(std::to_wstring(id)+L".picon");
}

static fs::path ResolveIconThemeFile(const std::wstring& launchPath,
                                     const std::wstring& processPath,
                                     const std::wstring& appUserModelId) {
    const auto custom=PersonalIcon(launchPath,processPath,appUserModelId);
    std::error_code iconError;
    if(fs::is_regular_file(custom,iconError)) return custom;
    if (_wcsicmp(g_iconThemeName.c_str(), L"System") == 0) return {};
    const fs::path root = FindIconThemeDirectory(g_iconThemeName);
    if (root.empty()) return {};

    std::vector<std::wstring> keys;
    if (!appUserModelId.empty()) keys.push_back(L"appid:" + LowercaseIdentity(appUserModelId));
    const std::wstring processName = LowercaseIdentity(ExecutableFileName(processPath));
    if (!processName.empty()) keys.push_back(L"exe:" + processName);
    const std::wstring launchName = LowercaseIdentity(ExecutableFileName(launchPath));
    if (!launchName.empty() && launchName != processName) keys.push_back(L"exe:" + launchName);

    const auto safeAsset = [&root](const std::wstring& relative) -> fs::path {
        if (relative.empty()) return {};
        const fs::path rel(relative);
        if (rel.has_root_path() || relative.find(L':')!=std::wstring::npos) return {};
        for (const auto& part : rel) if (part == L"..") return {};
        const std::wstring extension = LowercaseIdentity(rel.extension().wstring());
        if (extension != L".svg" && extension != L".png" && extension != L".ico" && extension != L".bmp" && extension != L".jpg" && extension != L".jpeg") return {};
        const fs::path candidate = root / rel;
        std::error_code error;
        return fs::is_regular_file(candidate, error) && !error ? candidate : fs::path{};
    };

    // Explicit mappings let users map any Windows process/AUMID to a converted
    // WhiteSur PNG/ICO, including apps whose executable name differs from the
    // desktop-file icon name used by imported packs.
    const fs::path mappings = root / L"mappings.txt";
    for (const std::wstring& raw : ReadUtf8Lines(mappings)) {
        const std::wstring line = TrimConfigText(raw);
        if (line.empty() || line.front() == L'#') continue;
        const std::size_t separator = line.find(L'=');
        if (separator == std::wstring::npos) continue;
        const std::wstring key = LowercaseIdentity(TrimConfigText(line.substr(0, separator)));
        if (std::find(keys.begin(), keys.end(), key) != keys.end()) {
            const fs::path mapped = safeAsset(TrimConfigText(line.substr(separator + 1)));
            if (!mapped.empty()) return mapped;
        }
    }

    std::vector<std::wstring> stems;
    if (!processName.empty()) stems.push_back(fs::path(processName).stem().wstring());
    if (!launchName.empty()) stems.push_back(fs::path(launchName).stem().wstring());
    if (!appUserModelId.empty()) {
        std::wstring appStem = appUserModelId;
        std::replace(appStem.begin(), appStem.end(), L'!', L'-');
        std::replace(appStem.begin(), appStem.end(), L'\\', L'-');
        stems.push_back(appStem);
    }
    const wchar_t* folders[] = { L"icons", L"apps/scalable", L"apps/256", L"apps/128", L"" };
    const wchar_t* extensions[] = { L".png", L".ico", L".svg", L".bmp", L".jpg", L".jpeg" };
    for (const auto& stem : stems) {
        if (stem.empty()) continue;
        for (const wchar_t* folder : folders) {
            for (const wchar_t* extension : extensions) {
                fs::path relative;
                if (*folder) relative = fs::path(folder) / (stem + extension);
                else relative = stem + extension;
                const fs::path found = safeAsset(relative.wstring());
                if (!found.empty()) return found;
            }
        }
    }
    return {};
}

static ThemeColor IconAccentForPath(const std::wstring& path, bool startButton = false) {
    if (startButton) return { 37, 116, 210, 255 };

    const std::wstring exe = LowercaseIdentity(ExecutableFileName(path));
    if (exe == L"firefox.exe") return { 133, 82, 185, 255 };
    if (exe == L"telegram.exe") return { 47, 150, 214, 255 };
    if (exe == L"steam.exe" || exe == L"steamwebhelper.exe") return { 54, 79, 116, 255 };
    if (exe == L"discord.exe") return { 91, 102, 194, 255 };
    if (exe == L"explorer.exe") return { 81, 145, 208, 255 };
    if (exe == L"cmd.exe" || exe == L"windowsterminal.exe" || exe == L"wt.exe") return { 55, 62, 75, 255 };
    if (exe == L"systemsettings.exe" || exe == L"control.exe") return { 116, 133, 153, 255 };
    static constexpr std::array<ThemeColor, 8> palette = {{
        { 82, 128, 191, 255 }, { 126, 91, 170, 255 }, { 58, 148, 151, 255 },
        { 183, 117, 80, 255 }, { 95, 119, 160, 255 }, { 119, 139, 109, 255 },
        { 157, 105, 130, 255 }, { 92, 113, 143, 255 }
    }};
    const std::size_t index = std::hash<std::wstring>{}(exe.empty() ? path : exe) % palette.size();
    return palette[index];
}

static std::wstring NormalizeExecutablePath(const std::wstring& inputPath) {
    if (inputPath.empty()) return {};

    std::wstring path = inputPath;
    if (path.size() >= 2 && path.front() == L'"' && path.back() == L'"') {
        path = path.substr(1, path.size() - 2);
    }
    std::replace(path.begin(), path.end(), L'/', L'\\');

    std::vector<wchar_t> fullPath(32768, L'\0');
    const DWORD fullLength = GetFullPathNameW(path.c_str(),
                                               static_cast<DWORD>(fullPath.size()),
                                               fullPath.data(), nullptr);
    if (fullLength > 0 && fullLength < fullPath.size()) {
        path.assign(fullPath.data(), fullLength);
    }

    // Resolve shortcuts, junctions and other path aliases to the final DOS path
    // whenever the executable file is accessible. Keep the full-path fallback
    // for paths that do not currently exist or cannot be opened.
    HANDLE file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        std::vector<wchar_t> finalPath(32768, L'\0');
        const DWORD finalLength = GetFinalPathNameByHandleW(
            file, finalPath.data(), static_cast<DWORD>(finalPath.size()),
            FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (finalLength > 0 && finalLength < finalPath.size()) {
            path.assign(finalPath.data(), finalLength);
        }
        CloseHandle(file);
    }

    constexpr wchar_t uncPrefix[] = L"\\\\?\\UNC\\";
    if (path.size() >= ARRAYSIZE(uncPrefix) - 1 &&
        _wcsnicmp(path.c_str(), uncPrefix, ARRAYSIZE(uncPrefix) - 1) == 0) {
        path = L"\\\\" + path.substr(ARRAYSIZE(uncPrefix) - 1);
    } else if (path.size() >= 4 && path.compare(0, 4, L"\\\\?\\") == 0) {
        path.erase(0, 4);
    }

    return path;
}

static std::wstring ExecutableFileName(const std::wstring& path) {
    if (path.empty()) return {};
    return fs::path(path).filename().wstring();
}

static std::wstring ReadAppUserModelId(IPropertyStore* propertyStore) {
    if (!propertyStore) return {};

    PROPVARIANT value{};
    PropVariantInit(&value);
    std::wstring appUserModelId;
    if (SUCCEEDED(propertyStore->GetValue(PKEY_AppUserModel_ID, &value))) {
        if (value.vt == VT_LPWSTR && value.pwszVal) {
            appUserModelId = value.pwszVal;
        } else if (value.vt == VT_BSTR && value.bstrVal) {
            appUserModelId = value.bstrVal;
        }
    }
    PropVariantClear(&value);
    return appUserModelId;
}

static std::wstring ShellPathAppUserModelId(const std::wstring& path) {
    if (path.empty()) return {};
    IPropertyStore* propertyStore = nullptr;
    const HRESULT result = SHGetPropertyStoreFromParsingName(
        path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&propertyStore));
    if (FAILED(result) || !propertyStore) return {};

    std::wstring appUserModelId = ReadAppUserModelId(propertyStore);
    propertyStore->Release();
    return appUserModelId;
}

static std::wstring WindowAppUserModelId(HWND window) {
    if (!window || !IsWindow(window)) return {};
    IPropertyStore* propertyStore = nullptr;
    const HRESULT result = SHGetPropertyStoreForWindow(
        window, IID_PPV_ARGS(&propertyStore));
    if (FAILED(result) || !propertyStore) return {};

    std::wstring appUserModelId = ReadAppUserModelId(propertyStore);
    propertyStore->Release();
    return appUserModelId;
}

static std::wstring ProcessAppUserModelId(DWORD processId) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) return {};

    UINT32 length = 0;
    LONG result = GetApplicationUserModelId(process, &length, nullptr);
    if (result != ERROR_INSUFFICIENT_BUFFER || length == 0 || length > 1024) {
        CloseHandle(process);
        return {};
    }

    std::vector<wchar_t> buffer(static_cast<std::size_t>(length) + 1, L'\0');
    result = GetApplicationUserModelId(process, &length, buffer.data());
    CloseHandle(process);
    return result == ERROR_SUCCESS ? std::wstring(buffer.data()) : std::wstring{};
}

static std::wstring ResolveShortcutTarget(const std::wstring& path) {
    if (_wcsicmp(fs::path(path).extension().c_str(), L".lnk") != 0) return path;

    IShellLinkW* shellLink = nullptr;
    HRESULT result = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&shellLink));
    if (FAILED(result) || !shellLink) return {};

    IPersistFile* persistFile = nullptr;
    result = shellLink->QueryInterface(IID_PPV_ARGS(&persistFile));
    if (SUCCEEDED(result) && persistFile) {
        result = persistFile->Load(path.c_str(), STGM_READ);
        persistFile->Release();
    }

    std::wstring target;
    if (SUCCEEDED(result)) {
        wchar_t buffer[MAX_PATH]{};
        WIN32_FIND_DATAW findData{};
        if (SUCCEEDED(shellLink->GetPath(buffer, ARRAYSIZE(buffer), &findData, 0)) && buffer[0] != L'\0') {
            target = buffer;
        }
    }
    shellLink->Release();
    return target;
}

// Ask the Windows Shell directly for a high-resolution bitmap. This path
// avoids a dependency on the optional COM image-list interface declaration,
// which differs across Windows SDK header combinations.
static HBITMAP LoadHighResolutionShellIcon(const std::wstring& path) {
    IShellItemImageFactory* imageFactory = nullptr;
    const HRESULT createResult = SHCreateItemFromParsingName(
        path.c_str(), nullptr, IID_PPV_ARGS(&imageFactory));
    if (FAILED(createResult) || !imageFactory) return nullptr;

    HBITMAP bitmap = nullptr;
    const SIZE requestedSize{ 256, 256 };
    // Icon extraction happens when a pin is loaded/added, not inside the render
    // loop. Allow Shell to generate an uncached large icon when possible.
    // BIGGERSIZEOK lets the dock perform its own high-quality WIC scaling.
    // RESIZETOFIT is zero-valued and would not add any useful behavior here.
    const SIIGBF flags = static_cast<SIIGBF>(SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK);
    const HRESULT imageResult = imageFactory->GetImage(requestedSize, flags, &bitmap);
    imageFactory->Release();
    return SUCCEEDED(imageResult) ? bitmap : nullptr;
}

// Convert Shell-returned GDI icon handles to premultiplied BGRA on the worker
// thread. The UI thread then only uploads the already decoded pixels to D2D.
static bool DecodeIconPixelsOnWorker(IWICImagingFactory* factory,
                                     HBITMAP bitmap, HICON icon,
                                     std::vector<BYTE>& pixels,
                                     UINT& width, UINT& height) {
    pixels.clear();
    width = 0;
    height = 0;

    if (!factory) return false;
    Microsoft::WRL::ComPtr<IWICBitmap> sourceBitmap;
    HRESULT hr = S_OK;
    if (bitmap) {
        hr = factory->CreateBitmapFromHBITMAP(bitmap, nullptr, WICBitmapUseAlpha,
                                               sourceBitmap.GetAddressOf());
    } else if (icon) {
        hr = factory->CreateBitmapFromHICON(icon, sourceBitmap.GetAddressOf());
    } else {
        return false;
    }
    if (FAILED(hr) || !sourceBitmap) return false;

    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    hr = factory->CreateFormatConverter(converter.GetAddressOf());
    if (FAILED(hr)) return false;
    hr = converter->Initialize(sourceBitmap.Get(), GUID_WICPixelFormat32bppPBGRA,
                               WICBitmapDitherTypeNone, nullptr, 0.0,
                               WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) return false;
    hr = converter->GetSize(&width, &height);
    if (FAILED(hr) || width == 0 || height == 0 || width > 2048 || height > 2048) {
        width = height = 0;
        return false;
    }

    const std::uint64_t stride64 = static_cast<std::uint64_t>(width) * 4u;
    const std::uint64_t byteCount64 = stride64 * static_cast<std::uint64_t>(height);
    if (stride64 > std::numeric_limits<UINT>::max() ||
        byteCount64 == 0 || byteCount64 > 16u * 1024u * 1024u ||
        byteCount64 > std::numeric_limits<UINT>::max()) {
        width = height = 0;
        return false;
    }

    try {
        pixels.resize(static_cast<std::size_t>(byteCount64));
    } catch (...) {
        width = height = 0;
        return false;
    }
    hr = converter->CopyPixels(nullptr, static_cast<UINT>(stride64),
                               static_cast<UINT>(byteCount64), pixels.data());
    if (FAILED(hr)) {
        pixels.clear();
        width = height = 0;
        return false;
    }

    bool hasVisiblePixel = false;
    for (std::size_t i = 3; i < pixels.size(); i += 4) {
        if (pixels[i] != 0) {
            hasVisiblePixel = true;
            break;
        }
    }
    if (!hasVisiblePixel) {
        pixels.clear();
        width = height = 0;
        return false;
    }
    return true;
}

static bool DecodeImageFileOnWorker(IWICImagingFactory* factory,
                                    const std::wstring& filePath,
                                    std::vector<BYTE>& pixels,
                                    UINT& width, UINT& height) {
    pixels.clear();
    width = height = 0;
    if (!factory || filePath.empty()) return false;
    const auto ext=LowercaseIdentity(fs::path(filePath).extension().wstring());
    if(ext==L".svg") return DecodeSvgIcon(filePath.c_str(),pixels,width,height);
    if(ext==L".picon") {
        std::ifstream in(fs::path(filePath),std::ios::binary);
        UINT w{},h{};
        if(!in.read(reinterpret_cast<char*>(&w),sizeof(w)) || !in.read(reinterpret_cast<char*>(&h),sizeof(h)) ||
           !w || !h || static_cast<std::uint64_t>(w)*h>4194304) return false;
        std::vector<BYTE> buffer(w*h*4);
        if(!in.read(reinterpret_cast<char*>(buffer.data()),buffer.size())) return false;
        pixels.swap(buffer); width=w; height=h;
        return true;
    }

    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    HRESULT hr = factory->CreateDecoderFromFilename(filePath.c_str(), nullptr, GENERIC_READ,
        WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf());
    if (FAILED(hr) || !decoder) return false;
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, frame.GetAddressOf());
    if (FAILED(hr) || !frame) return false;
    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    hr = factory->CreateFormatConverter(converter.GetAddressOf());
    if (FAILED(hr) || !converter) return false;
    hr = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
        WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) return false;
    hr = converter->GetSize(&width, &height);
    if (FAILED(hr) || width == 0 || height == 0 || width > 2048 || height > 2048) {
        width = height = 0;
        return false;
    }
    const std::uint64_t stride = static_cast<std::uint64_t>(width) * 4u;
    const std::uint64_t bytes = stride * static_cast<std::uint64_t>(height);
    if (stride > std::numeric_limits<UINT>::max() || bytes == 0 ||
        bytes > 16u * 1024u * 1024u || bytes > std::numeric_limits<UINT>::max()) {
        width = height = 0;
        return false;
    }
    try { pixels.resize(static_cast<std::size_t>(bytes)); }
    catch (...) { width = height = 0; return false; }
    hr = converter->CopyPixels(nullptr, static_cast<UINT>(stride), static_cast<UINT>(bytes), pixels.data());
    if (FAILED(hr)) { pixels.clear(); width = height = 0; return false; }
    return true;
}

static bool LoadThemeIconPixels(const fs::path& path, std::vector<BYTE>& pixels,
                                UINT& width, UINT& height) {
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninitializeCom = SUCCEEDED(comResult);
    if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE) return false;
    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
    const HRESULT factoryResult = CoCreateInstance(CLSID_WICImagingFactory, nullptr,
        CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.GetAddressOf()));
    const bool loaded = SUCCEEDED(factoryResult) &&
        DecodeImageFileOnWorker(factory.Get(), path.wstring(), pixels, width, height);
    if (uninitializeCom) CoUninitialize();
    return loaded;
}

static void ApplyIconThemeOverride(DockItem& item) {
    item.themedIconPath.clear();
    item.decodedIconPixels.clear();
    item.decodedIconWidth = item.decodedIconHeight = 0;
    const fs::path themedFile = ResolveIconThemeFile(item.path, item.processPath, item.appUserModelId);
    if (themedFile.empty()) return;
    std::vector<BYTE> pixels;
    UINT width = 0, height = 0;
    if (LoadThemeIconPixels(themedFile, pixels, width, height)) {
        item.themedIconPath = themedFile.wstring();
        item.decodedIconPixels = std::move(pixels);
        item.decodedIconWidth = width;
        item.decodedIconHeight = height;
    }
}

static bool IsSupportedApplicationPath(const fs::path& path) {
    const std::wstring extension = path.extension().wstring();
    return _wcsicmp(extension.c_str(), L".exe") == 0 ||
           _wcsicmp(extension.c_str(), L".lnk") == 0 ||
           _wcsicmp(extension.c_str(), L".bat") == 0 ||
           _wcsicmp(extension.c_str(), L".cmd") == 0;
}

static bool AddItem(const std::wstring& inputPath, bool animateAppearance = false, bool pinned = true) {
    if (inputPath.empty() || inputPath.front() == L'#') return false;

    std::error_code error;
    const bool appsFolderItem = IsAppsFolderPath(inputPath);
    fs::path itemPath(inputPath);
    if (!appsFolderItem && !itemPath.is_absolute()) {
        const fs::path absolutePath = fs::absolute(itemPath, error);
        if (!error) itemPath = absolutePath;
    }
    if (!appsFolderItem) itemPath = itemPath.lexically_normal();
    const std::wstring path = itemPath.wstring();

    if (pinned) {
        for (const auto& item : g_items) {
            if (item.pinned && _wcsicmp(item.path.c_str(), path.c_str()) == 0) return false;
        }
    }

    if (!appsFolderItem) {
        const DWORD attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    }

    std::wstring processPath = appsFolderItem ? std::wstring{} : ResolveShortcutTarget(path);
    if (processPath.empty() && !appsFolderItem) processPath = path;
    const std::wstring normalizedProcessPath = NormalizeExecutablePath(processPath);
    if (!normalizedProcessPath.empty()) processPath = normalizedProcessPath;
    if (pinned && (_wcsicmp(ExecutableFileName(processPath).c_str(), L"GraphiteDock.exe") == 0 ||
        (appsFolderItem && _wcsicmp(path.substr(ARRAYSIZE(kAppsFolderPrefix) - 1).c_str(),
                                    L"GraphiteDock.Windows11.Dock") == 0))) {
        return false; // Drop stale self-pins left by earlier builds.
    }

    // Try the shortcut first so a custom .lnk icon is preserved, then try the
    // resolved executable as a fallback (common for shortcuts without an icon).
    HBITMAP highResolutionIcon = LoadHighResolutionShellIcon(path);
    if (!highResolutionIcon && _wcsicmp(path.c_str(), processPath.c_str()) != 0) {
        highResolutionIcon = LoadHighResolutionShellIcon(processPath);
    }

    // The high-resolution bitmap is preferred by the Direct2D renderer.
    // Use HICON only as a compatibility fallback when Shell bitmap extraction
    // is unavailable for this item.
    HICON bestIcon = nullptr;
    if (!bestIcon) {
        SHFILEINFOW info{};
        if (SHGetFileInfoW(path.c_str(), 0, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON)) {
            bestIcon = info.hIcon;
        }
        if (!bestIcon && _wcsicmp(path.c_str(), processPath.c_str()) != 0) {
            SHFILEINFOW targetInfo{};
            if (SHGetFileInfoW(processPath.c_str(), 0, &targetInfo, sizeof(targetInfo),
                               SHGFI_ICON | SHGFI_LARGEICON)) {
                bestIcon = targetInfo.hIcon;
            }
        }
    }

    // Last-resort extraction directly from the target executable. This covers
    // shortcuts whose .lnk metadata does not expose an icon through the Shell.
    if (!bestIcon && !processPath.empty()) {
        HICON executableIcon = nullptr;
        if (ExtractIconExW(processPath.c_str(), 0, &executableIcon, nullptr, 1) > 0) {
            bestIcon = executableIcon;
        }
    }
    if (appsFolderItem && !bestIcon) {
        bestIcon = CopyIcon(LoadIconW(nullptr, IDI_APPLICATION));
    }
    if (!highResolutionIcon && !bestIcon) return false;

    DockItem item{};
    item.id = g_nextDockItemId++;
    item.pinned = pinned;
    item.path = path;
    item.processPath = std::move(processPath);
    // Shortcuts created by Windows (especially AppsFolder shortcuts) often
    // carry the identity that the visible window exposes, even when the
    // window is hosted by ApplicationFrameHost or another broker process.
    item.appUserModelId = appsFolderItem
        ? path.substr(ARRAYSIZE(kAppsFolderPrefix) - 1)
        : ShellPathAppUserModelId(path);
    if (item.appUserModelId.empty()) {
        item.appUserModelId = ShellPathAppUserModelId(item.processPath);
    }
    item.runtimeKey = MakeRuntimeKey(item.processPath, item.appUserModelId);
    item.iconAccent = IconAccentForPath(item.processPath.empty() ? item.path : item.processPath);
    item.icon = bestIcon;
    item.highResolutionIcon = highResolutionIcon;
    ApplyIconThemeOverride(item);
    item.opacity = animateAppearance ? 0.0f : 1.0f;
    if (item.pinned) {
        const auto firstTransient = std::find_if(g_items.begin(), g_items.end(),
            [](const DockItem& candidate) { return !candidate.pinned; });
        g_items.insert(firstTransient, std::move(item));
    } else {
        g_items.push_back(std::move(item));
    }
    return true;
}

static void LoadItems() {
    for (const auto& line : ReadUtf8Lines(ConfigFile(L"apps.txt"))) {
        if (!line.empty() && line.front() != L'#') AddItem(line);
    }

    if (g_items.empty()) {
        wchar_t windowsDirectory[MAX_PATH]{};
        const UINT length = GetWindowsDirectoryW(windowsDirectory, ARRAYSIZE(windowsDirectory));
        if (length > 0 && length < ARRAYSIZE(windowsDirectory)) {
            AddItem((fs::path(windowsDirectory) / L"explorer.exe").wstring());
        }
        AddItem(L"C:\\Windows\\System32\\notepad.exe");
    }
}

static void InsertWindowsStartButton() {
    DockItem start{};
    start.id = g_nextDockItemId++;
    start.fixedPosition = true;
    start.iconAccent = IconAccentForPath(L"", true);
    start.runtimeKey = start.path = L"docklet:windows-start";
    start.opacity = 1.f;
    g_items.insert(g_items.begin(), std::move(start));
}

static void SendWindowsStartKey() {
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_LWIN;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = VK_LWIN;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    const UINT inputCount = static_cast<UINT>(ARRAYSIZE(inputs));
    if (SendInput(inputCount, inputs, sizeof(INPUT)) == inputCount) {
        g_shellPanels.request(g_hwnd,shellpanels::Kind::Start);
        g_startMenuRequested = true;
        g_startMenuRequestedAt = GetTickCount64();
        g_lastStartMenuProbeAt = 0;
        g_startMenuVisibleCache = false;
        g_lastDockPointerAt = g_startMenuRequestedAt;
    }
}

static void SendWindowsShortcut(WORD key, bool control = false) {
    INPUT inputs[6]{};
    UINT count = 0;
    auto keyInput = [](WORD vk, bool keyUp) {
        INPUT input{};
        input.type = INPUT_KEYBOARD;
        input.ki.wVk = vk;
        input.ki.dwFlags = keyUp ? KEYEVENTF_KEYUP : 0;
        return input;
    };
    inputs[count++] = keyInput(VK_LWIN, false);
    if (control) inputs[count++] = keyInput(VK_CONTROL, false);
    inputs[count++] = keyInput(key, false);
    inputs[count++] = keyInput(key, true);
    if (control) inputs[count++] = keyInput(VK_CONTROL, true);
    inputs[count++] = keyInput(VK_LWIN, true);
    if(SendInput(count, inputs, sizeof(INPUT))==count && key=='X')
        g_shellPanels.request(g_hwnd,shellpanels::Kind::QuickLink);
}

static bool SaveAllItems() {
    const fs::path destination = ConfigFile(L"apps.txt");
    const fs::path temporary(destination.wstring() + L"." +
                             std::to_wstring(GetCurrentProcessId()) + L".tmp");

    // Write beside the destination, then atomically replace it. A crash or a
    // disk-full condition must not leave the user's only saved dock list empty.
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) return false;

    output << "# One application path per line (.exe, .lnk, .bat, or .cmd). UTF-8 is supported.\r\n";
    for (const auto& item : g_items) {
        if (!item.pinned || item.fixedPosition) continue;
        const std::string utf8 = WideToUtf8(item.path);
        if (!utf8.empty()) output.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
        output << "\r\n";
        if (!output) break;
    }
    output.flush();
    const bool writeSucceeded = static_cast<bool>(output);
    output.close();
    if (!writeSucceeded || output.fail()) {
        DeleteFileW(temporary.c_str());
        return false;
    }

    if (!MoveFileExW(temporary.c_str(), destination.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        return false;
    }
    return true;
}

static void ShowSaveFailure(HWND owner) {
    MessageBoxW(owner,
                L"Не удалось сохранить список приложений. Проверьте доступ к папке настроек и свободное место на диске.",
                L"Graphite Dock",
                MB_OK | MB_ICONWARNING);
}

enum DockMenuCommand : UINT {
    DockMenuAddApplication = 1001,
    DockMenuRemove = 1004,
    DockMenuCloseAllWindows = 1009,
    DockMenuPinRunningApplication = 1012,
    DockMenuOpenSettings = 1013,
    DockMenuMusic = 1101,
    DockMenuDisableMusic = 1102
};


static constexpr wchar_t kGraphiteAppUserModelId[] = L"GraphiteDock.Windows11.Dock";

static std::wstring ProcessImagePath(DWORD processId);
static std::wstring ProcessAppUserModelId(DWORD processId);
static std::wstring WindowAppUserModelId(HWND window);
static bool ProcessMatchesDockItem(const DockItem& item, const std::wstring& actualPath);
static bool RuntimeIdentityMatchesDockItem(const DockItem& item,
                                           const std::wstring& actualPath,
                                           const std::wstring& actualAppUserModelId,
                                           const std::wstring& actualRuntimeKey);
static bool RefreshRunningState();
static bool IsWindowOwnedByItem(HWND window, const DockItem& item);
static bool ActivateDockItemWindow(DockItem& item);
static void ShowSettingsCenter(HWND owner);

static bool SelectApplicationPath(HWND owner, std::wstring& selectedPath) {
    IFileOpenDialog* dialog = nullptr;
    HRESULT result = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&dialog));
    if (FAILED(result) || !dialog) return false;

    const COMDLG_FILTERSPEC filters[] = {
        { L"Приложения и ярлыки", L"*.exe;*.lnk;*.bat;*.cmd" }
    };

    FILEOPENDIALOGOPTIONS options{};
    if (SUCCEEDED(dialog->GetOptions(&options))) {
        const auto desiredOptions = static_cast<FILEOPENDIALOGOPTIONS>(
            static_cast<DWORD>(options) | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST |
            FOS_NOCHANGEDIR | FOS_FORCEFILESYSTEM);
        dialog->SetOptions(desiredOptions);
    }
    dialog->SetTitle(L"Добавить приложение в Graphite Dock");
    dialog->SetFileTypes(static_cast<UINT>(ARRAYSIZE(filters)), filters);
    dialog->SetFileTypeIndex(1);

    result = dialog->Show(owner);
    if (SUCCEEDED(result)) {
        IShellItem* item = nullptr;
        result = dialog->GetResult(&item);
        if (SUCCEEDED(result) && item) {
            PWSTR path = nullptr;
            result = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
            if (SUCCEEDED(result) && path) {
                selectedPath = path;
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }

    dialog->Release();
    return SUCCEEDED(result) && !selectedPath.empty() &&
           IsSupportedApplicationPath(fs::path(selectedPath));
}

static void AddApplicationFromDialog(HWND hwnd) {
    std::wstring path;
    if (!SelectApplicationPath(hwnd, path)) return;

    if (!AddItem(path, true)) {
        MessageBoxW(hwnd,
                    L"Не удалось добавить файл. Поддерживаются .exe, .lnk, .bat и .cmd; файл должен существовать и ещё не быть закреплённым.",
                    L"Graphite Dock",
                    MB_OK | MB_ICONINFORMATION);
        return;
    }

    if (!SaveAllItems()) ShowSaveFailure(hwnd);
    LayoutWindow();
    DrawDock();
    StartAnimation(hwnd);
}

static void LaunchDockItem(HWND hwnd, DockItem& item) {
    if (!activation::acceptClick(item.activationPending, GetTickCount64(), item.retryActivationAt)) return;
    item.activationPending = activation::enqueue({item.id, item.path, item.processPath,
                                                  item.lastMainWindow, item.lastMainPid});
    if (!item.activationPending) {
        MessageBoxW(hwnd, L"Не удалось запустить фоновый обработчик приложений.",
                    L"Graphite Dock", MB_OK | MB_ICONWARNING);
    }
}

static void OpenDockItemLocation(HWND hwnd, const DockItem& item) {
    const std::wstring parameters = L"/select,\"" + item.path + L"\"";
    ShellExecuteW(hwnd, L"open", L"explorer.exe", parameters.c_str(), nullptr, SW_SHOWNORMAL);
}

static std::wstring GetWindowCaption(HWND window) {
    const int length = GetWindowTextLengthW(window);
    if (length <= 0) return L"(Без названия)";
    const int capacity = std::min(length + 1, 1024);
    std::vector<wchar_t> title(static_cast<std::size_t>(capacity), L'\0');
    const int copied = GetWindowTextW(window, title.data(), capacity);
    if (copied <= 0) return L"(Без названия)";
    std::wstring result(title.data(), static_cast<std::size_t>(copied));
    constexpr std::size_t maxVisibleCharacters = 72;
    if (result.size() > maxVisibleCharacters) {
        result.resize(maxVisibleCharacters - 1);
        result += L"…";
    }
    return result;
}

static void PruneItemWindows(DockItem& item) {
    item.windows.erase(
        std::remove_if(item.windows.begin(), item.windows.end(),
                       [&item](HWND window) {
                           return !activation::hasDockWindow(window) ||
                                  !IsWindowOwnedByItem(window, item);
                       }),
        item.windows.end());
    item.running = !item.windows.empty();
    if (!item.running) item.indicatorProgress = 0.0f;
    if (std::find(item.windows.begin(), item.windows.end(), item.activeWindow) == item.windows.end()) {
        item.activeWindow = nullptr;
        item.active = false;
    }
}

static bool ActivateWindowForItem(DockItem& item, HWND target) {
    if (!IsWindowOwnedByItem(target, item)) return false;
    if (IsIconic(target)) ShowWindowAsync(target, SW_RESTORE);
    else if (!IsWindowVisible(target)) ShowWindowAsync(target, SW_SHOW);
    SetForegroundWindow(target);
    item.activeWindow = target;
    item.active = true;
    return true;
}

static bool CycleDockItemWindow(DockItem& item, int direction) {
    PruneItemWindows(item);
    if (item.windows.empty()) return false;

    HWND foreground = GetForegroundWindow();
    HWND foregroundRoot = foreground ? GetAncestor(foreground, GA_ROOT) : nullptr;
    if (!foregroundRoot) foregroundRoot = foreground;

    auto current = std::find(item.windows.begin(), item.windows.end(), foreground);
    if (current == item.windows.end()) {
        current = std::find(item.windows.begin(), item.windows.end(), foregroundRoot);
    }
    if (current == item.windows.end() && item.activeWindow) {
        current = std::find(item.windows.begin(), item.windows.end(), item.activeWindow);
    }

    std::size_t targetIndex = 0;
    if (current != item.windows.end()) {
        const auto currentIndex = static_cast<std::ptrdiff_t>(
            std::distance(item.windows.begin(), current));
        const auto count = static_cast<std::ptrdiff_t>(item.windows.size());
        const auto nextIndex = (currentIndex + (direction >= 0 ? 1 : -1) + count) % count;
        targetIndex = static_cast<std::size_t>(nextIndex);
    }
    return ActivateWindowForItem(item, item.windows[targetIndex]);
}

static void MinimizeItemWindows(DockItem& item) {
    PruneItemWindows(item);
    const auto windows = item.windows;
    for (HWND window : windows) {
        if (IsWindowOwnedByItem(window, item) && !IsIconic(window)) {
            ShowWindowAsync(window, SW_MINIMIZE);
        }
    }
    // Keep activeWindow as the most-recent restore target; `active` alone
    // controls the foreground highlight and becomes false while minimized.
    item.active = false;
}

static void RestoreItemWindows(DockItem& item) {
    PruneItemWindows(item);
    const auto windows = item.windows;
    for (HWND window : windows) {
        if (IsWindowOwnedByItem(window, item) && IsIconic(window)) {
            // Restore without stealing focus from the user's current window.
            ShowWindowAsync(window, SW_SHOWNOACTIVATE);
        }
    }
}

static void RequestWindowScan();

static bool RequestItemClose(DockItem& item, HWND window) {
    auto& targets = item.closingWindows;
    if (std::find(targets.begin(), targets.end(), window) != targets.end() ||
        !IsWindowOwnedByItem(window, item) || !activation::requestClose(window)) return false;
    targets.push_back(window);
    SetBehaviorPeriod(g_hwnd, 90);
    item.closeDeadline = GetTickCount64() + 540;
    item.retryActivationAt = 0;
    g_hoveredPreviewItemId = 0;
    g_hoverStartedAt = 0;
    return true;
}

static void CloseItemWindows(DockItem& item) {
    PruneItemWindows(item);
    for (HWND window : item.windows) RequestItemClose(item, window);
}

// Called on the dock's existing 90 ms timer, only while a close is pending.
// A save dialog or a rejected close must not erase a still-visible window.
static void CheckClosingWindows(HWND hwnd) {
    const auto now = GetTickCount64();
    for (auto& item : g_items) {
        if (item.closingWindows.empty()) continue;
        const auto before = item.windows.size();
        PruneItemWindows(item);
        auto& pending = item.closingWindows;
        std::erase_if(pending, [&item](HWND target) {
            return !activation::hasDockWindow(target) || !IsWindowOwnedByItem(target, item);
        });
        if (before != item.windows.size()) StartAnimation(hwnd);
        const auto action = activation::afterClose(!pending.empty(), !item.windows.empty(),
                                                   item.reopenAfterClose, now, item.closeDeadline);
        if (action == activation::CloseAction::Wait) continue;
        pending.clear();
        item.reopenAfterClose = false;
        item.retryActivationAt = 0;
        RequestWindowScan();
        StartAnimation(hwnd);
        if (action == activation::CloseAction::Restore && item.pinned && !item.removing) {
            LaunchDockItem(hwnd, item);
        } else if (action == activation::CloseAction::Focus && !item.removing) {
            ActivateWindowForItem(item, item.activeWindow ? item.activeWindow : item.windows.front());
        }
    }
}

static void UnregisterWindowPreviewThumbnails() noexcept {
    for (auto& card : g_previewCards) {
        if (card.thumbnail) {
            DwmUnregisterThumbnail(card.thumbnail);
            card.thumbnail = nullptr;
        }
    }
    g_previewCards.clear();
    g_cardHot=g_cardDown=-1;
}

static void HideWindowPreview() noexcept {
    HideDockLabel(true);
    g_previewAnimationRunning = false;
    UnregisterWindowPreviewThumbnails();
    if (g_previewHwnd && IsWindow(g_previewHwnd)) {
        HWND preview = g_previewHwnd;
        g_previewHwnd = nullptr;
        DestroyWindow(preview);
    } else {
        g_previewHwnd = nullptr;
    }
    g_pickerPinned=false;
    g_previewItemId = 0;
    g_previewCloseStartedAt = 0;
}

static RECT FitThumbnailRect(HWND sourceWindow, const RECT& bounds,HTHUMBNAIL thumb=nullptr) {
    RECT result = bounds;
    const int width = bounds.right - bounds.left;
    const int height = bounds.bottom - bounds.top;
    if (width <= 0 || height <= 0) return result;

    RECT sourceRect{};
    SIZE original{};
    WINDOWPLACEMENT wp{sizeof(wp)};
    if(thumb && SUCCEEDED(DwmQueryThumbnailSourceSize(thumb,&original)) && original.cx>0 && original.cy>0)
        sourceRect={0,0,original.cx,original.cy};
    else if(IsIconic(sourceWindow) && GetWindowPlacement(sourceWindow,&wp)) sourceRect=wp.rcNormalPosition;
    else if(!GetWindowRect(sourceWindow,&sourceRect)) return result;
    {
        // RECT coordinates are Win32 LONG values. Keep both std::max operands
        // as LONG, then convert the validated dimensions to the layout's int type.
        const int sourceWidth = static_cast<int>(
            std::max<LONG>(1L, sourceRect.right - sourceRect.left));
        const int sourceHeight = static_cast<int>(
            std::max<LONG>(1L, sourceRect.bottom - sourceRect.top));
        const double scale = std::min(static_cast<double>(width) / sourceWidth,
                                      static_cast<double>(height) / sourceHeight);
        const int fittedWidth = std::max(1, static_cast<int>(std::lround(sourceWidth * scale)));
        const int fittedHeight = std::max(1, static_cast<int>(std::lround(sourceHeight * scale)));
        const int offsetX = (width - fittedWidth) / 2;
        const int offsetY = (height - fittedHeight) / 2;
        result = RECT{ bounds.left + offsetX, bounds.top + offsetY,
                       bounds.left + offsetX + fittedWidth, bounds.top + offsetY + fittedHeight };
    }
    return result;
}

static bool SameRect(const RECT& left, const RECT& right) noexcept {
    return left.left == right.left && left.top == right.top &&
           left.right == right.right && left.bottom == right.bottom;
}

static std::vector<HWND> CollectPreviewableWindows(const DockItem& item);

static bool UpdatePreviewThumbnailProperties(WindowPreviewCard& card) {
    if (!card.thumbnail) return false;
    DWM_THUMBNAIL_PROPERTIES properties{};
    properties.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE |
                         DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
    card.thumbnailRect=FitThumbnailRect(card.sourceWindow,card.thumbnailBounds,card.thumbnail);
    properties.rcDestination = card.thumbnailRect;
    properties.opacity = 255;
    properties.fVisible = TRUE;
    properties.fSourceClientAreaOnly = FALSE;
    return SUCCEEDED(DwmUpdateThumbnailProperties(card.thumbnail, &properties));
}

static bool PreviewCardsMatch(const DockItem& item) {
    const std::vector<HWND> previewWindows = CollectPreviewableWindows(item);
    if (!g_previewHwnd || g_previewItemId != item.id || g_previewCards.size() != previewWindows.size()) {
        return false;
    }
    for (std::size_t i = 0; i < previewWindows.size(); ++i) {
        const auto source=g_previewCards[i].sourceWindow;
        if(!IsWindow(source) || std::find(previewWindows.begin(),previewWindows.end(),source)==previewWindows.end())
            return false;
    }
    return true;
}

static void BuildWindowPreview(DockItem& item) {
    PruneItemWindows(item);
    const std::vector<HWND> previewWindows = CollectPreviewableWindows(item);
    if (previewWindows.empty()) {
        HideWindowPreview();
        return;
    }

    const int margin = ScalePx(10.0f);
    const int gap = ScalePx(8.0f);
    const int desiredCardHeight = ScalePx(198.0f);
    const int thumbnailInset = ScalePx(7.0f);
    const int captionHeight = ScalePx(34.0f);

    // Convert the hovered icon's hit rectangle from dock-client coordinates
    // into screen coordinates. The preview is anchored to this rectangle rather
    // than being centered on the monitor or positioned from the dock window.
    RECT anchorRect{};
    bool hasAnchor = false;
    if (g_hwnd && item.hit.right > item.hit.left && item.hit.bottom > item.hit.top) {
        POINT anchorTopLeft{ item.hit.left, item.hit.top };
        POINT anchorBottomRight{ item.hit.right, item.hit.bottom };
        if (ClientToScreen(g_hwnd, &anchorTopLeft) &&
            ClientToScreen(g_hwnd, &anchorBottomRight)) {
            anchorRect = RECT{ anchorTopLeft.x, anchorTopLeft.y,
                               anchorBottomRight.x, anchorBottomRight.y };
            hasAnchor = true;
        }
    }

    HMONITOR monitor = hasAnchor
        ? MonitorFromRect(&anchorRect, MONITOR_DEFAULTTONEAREST)
        : MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{ sizeof(monitorInfo) };
    if (!GetMonitorInfoW(monitor, &monitorInfo)) return;

    const int workLeft = static_cast<int>(monitorInfo.rcWork.left);
    const int workTop = static_cast<int>(monitorInfo.rcWork.top);
    const int workRight = static_cast<int>(monitorInfo.rcWork.right);
    const int workBottom = static_cast<int>(monitorInfo.rcWork.bottom);
    const int workWidth = workRight - workLeft;
    const int workHeight = workBottom - workTop;
    const int maxCardWidth = std::max(ScalePx(96.0f), workWidth - margin * 4);
    const int cardWidth = std::min(ScalePx(288.0f), maxCardWidth);
    const int maxColumnsByWidth = std::max(1, (workWidth - margin * 4 + gap) /
                                               std::max(1, cardWidth + gap));
    const int columns = std::max(1, std::min<int>(
        static_cast<int>(previewWindows.size()), std::min(5, maxColumnsByWidth)));
    const int rows = static_cast<int>((previewWindows.size() + static_cast<std::size_t>(columns) - 1) /
                                      static_cast<std::size_t>(columns));
    const int availableCardHeight = std::max(ScalePx(84.0f),
        (workHeight - margin * 4 - std::max(0, rows - 1) * gap) / std::max(1, rows));
    const int cardHeight = std::min(desiredCardHeight, availableCardHeight);
    const int previewWidth = margin * 2 + columns * cardWidth + std::max(0, columns - 1) * gap;
    const int previewHeight = margin * 2 + rows * cardHeight + std::max(0, rows - 1) * gap;

    const int anchorCenterX = hasAnchor
        ? (static_cast<int>(anchorRect.left) + static_cast<int>(anchorRect.right)) / 2
        : workLeft + workWidth / 2;
    const int previewMinX = workLeft + margin;
    const int previewMaxX = std::max(previewMinX, workRight - previewWidth - margin);
    const int previewMinY = workTop + margin;
    const int previewMaxY = std::max(previewMinY, workBottom - previewHeight - margin);
    const int anchorTop = hasAnchor
        ? static_cast<int>(anchorRect.top)
        : workBottom - CurrentDockWindowHeight();
    const int anchorBottom = hasAnchor
        ? static_cast<int>(anchorRect.bottom)
        : workBottom;
    const int aboveY = anchorTop - previewHeight - gap;
    const int belowY = anchorBottom + gap;
    int preferredY = aboveY >= previewMinY
        ? aboveY
        : (belowY <= previewMaxY ? belowY : aboveY);
    int x = std::clamp(anchorCenterX - previewWidth / 2, previewMinX, previewMaxX);
    if (g_behavior.edge == DockEdge::Left || g_behavior.edge == DockEdge::Right) {
        const int anchorCenterY = hasAnchor
            ? (static_cast<int>(anchorRect.top) + static_cast<int>(anchorRect.bottom)) / 2
            : workTop + workHeight / 2;
        preferredY = anchorCenterY - previewHeight / 2;
        // Reuse the preview bounds calculated above. Redeclaring the same
        // names in this nested scope triggers MSVC C4456 shadow warnings.
        preferredY = std::clamp(preferredY, previewMinY, previewMaxY);
        if (g_behavior.edge == DockEdge::Left) {
            const int rightX = static_cast<int>(anchorRect.right) + gap;
            const int leftX = static_cast<int>(anchorRect.left) - previewWidth - gap;
            x = rightX + previewWidth <= workRight - margin
                ? rightX : leftX;
        } else {
            const int leftX = static_cast<int>(anchorRect.left) - previewWidth - gap;
            const int rightX = static_cast<int>(anchorRect.right) + gap;
            x = leftX >= workLeft + margin ? leftX : rightX;
        }
        x = std::clamp(x, previewMinX, previewMaxX);
    }
    const int y = std::clamp(preferredY, previewMinY, previewMaxY);

    // The preview starts slightly offset from its final position so it appears
    // to emerge from the edge nearest the hovered dock icon. Bottom/top docks
    // animate vertically; left/right docks animate horizontally.
    const int distance=graphite::animations()?ScalePx(12.f):0;
    const bool sideDock=g_behavior.edge==DockEdge::Left || g_behavior.edge==DockEdge::Right;
    const int animationStartX=sideDock && hasAnchor?
        panels::offset(x,previewWidth,(anchorRect.left+anchorRect.right)/2,distance,previewMinX,previewMaxX):x;
    const int animationStartY=sideDock?y:
        panels::offset(y,previewHeight,(anchorTop+anchorBottom)/2,distance,previewMinY,previewMaxY);
    if (!g_previewHwnd) {
        g_previewHwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
            L"GraphiteDockWindowPreview", L"Window Preview", WS_POPUP,
            animationStartX, animationStartY, previewWidth, previewHeight, nullptr, nullptr,
            GetModuleHandleW(nullptr), nullptr);
        if (!g_previewHwnd) return;
        const BOOL dark=TRUE;
        const int round=2;
        DwmSetWindowAttribute(g_previewHwnd,20,&dark,sizeof(dark));
        DwmSetWindowAttribute(g_previewHwnd,33,&round,sizeof(round));
        DwmSetWindowAttribute(g_previewHwnd,34,&graphite::rule,sizeof(graphite::rule));
    } else {
        UnregisterWindowPreviewThumbnails();
        SetWindowPos(g_previewHwnd, HWND_TOPMOST, animationStartX, animationStartY, previewWidth, previewHeight,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    if(g_previewItemId!=item.id) GetCursorPos(&g_pickerOrigin);
    g_previewItemId = item.id;
    g_previewAnchor = anchorRect;
    g_previewCards.reserve(previewWindows.size());
    for (std::size_t i = 0; i < previewWindows.size(); ++i) {
        const int row = static_cast<int>(i / static_cast<std::size_t>(columns));
        const int column = static_cast<int>(i % static_cast<std::size_t>(columns));
        const int left = margin + column * (cardWidth + gap);
        const int top = margin + row * (cardHeight + gap);
        WindowPreviewCard card{};
        card.sourceWindow = previewWindows[i];
        card.cardRect = RECT{ left, top, left + cardWidth, top + cardHeight };
        card.thumbnailBounds = RECT{
            left + thumbnailInset,
            top + thumbnailInset,
            left + cardWidth - thumbnailInset,
            top + cardHeight - captionHeight - thumbnailInset
        };
        card.thumbnailRect = card.thumbnailBounds;
        card.closeRect = RECT{
            card.cardRect.right - ScalePx(31.0f),
            card.cardRect.bottom - captionHeight + ScalePx(4.0f),
            card.cardRect.right - ScalePx(5.0f),
            card.cardRect.bottom - ScalePx(4.0f)
        };
        card.title = GetWindowCaption(card.sourceWindow);
        card.thumbnailRect = FitThumbnailRect(card.sourceWindow, card.thumbnailBounds,card.thumbnail);
        if (IsWindow(card.sourceWindow)) {
            // Keep the card even when DWM refuses a thumbnail. Otherwise the
            // card count never matches the source-window list and the preview
            // is rebuilt on every tracking tick. WM_PAINT shows a neutral
            // unavailable placeholder instead of a misleading black window.
            if (SUCCEEDED(DwmRegisterThumbnail(g_previewHwnd, card.sourceWindow, &card.thumbnail))) {
                if (!UpdatePreviewThumbnailProperties(card)) {
                    DwmUnregisterThumbnail(card.thumbnail);
                    card.thumbnail = nullptr;
                }
            } else {
                card.thumbnail = nullptr;
            }
            g_previewCards.push_back(std::move(card));
        }
    }
    if (g_previewCards.empty()) {
        HideWindowPreview();
        return;
    }

    ShowWindow(g_previewHwnd, SW_SHOWNOACTIVATE);
    g_previewAnimationStartX = animationStartX;
    g_previewAnimationTargetX = x;
    g_previewAnimationStartY = animationStartY;
    g_previewAnimationTargetY = y;
    g_previewAnimationStartedAt = GetTickCount64();
    g_previewAnimationRunning = animationStartX!=x || animationStartY!=y;
    SetWindowPos(g_previewHwnd, HWND_TOPMOST, animationStartX, animationStartY, previewWidth, previewHeight,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_previewHwnd, nullptr, TRUE);
    if (g_hwnd && g_previewAnimationRunning) StartAnimation(g_hwnd);
}

static bool AdvanceWindowPreviewAnimation() {
    if (!g_previewAnimationRunning) return false;
    if (!g_previewHwnd || !IsWindow(g_previewHwnd)) {
        g_previewAnimationRunning = false;
        return false;
    }
    const float elapsed = static_cast<float>(GetTickCount64() - g_previewAnimationStartedAt) / graphite::duration;
    const float progress = std::clamp(elapsed, 0.0f, 1.0f);
    const float eased = prefs::ease(progress);
    const int currentX = g_previewAnimationStartX + static_cast<int>(std::lround(
        static_cast<float>(g_previewAnimationTargetX - g_previewAnimationStartX) * eased));
    const int currentY = g_previewAnimationStartY + static_cast<int>(std::lround(
        static_cast<float>(g_previewAnimationTargetY - g_previewAnimationStartY) * eased));
    SetWindowPos(g_previewHwnd, HWND_TOPMOST, currentX, currentY, 0, 0,
                 SWP_NOSIZE | SWP_NOACTIVATE);
    if (progress >= 1.0f) g_previewAnimationRunning = false;
    return g_previewAnimationRunning;
}

static void RefreshPreviewSurfaces() {
    bool visualContentChanged = false;
    for (auto& card : g_previewCards) {
        const std::wstring currentTitle = GetWindowCaption(card.sourceWindow);
        if (currentTitle != card.title) {
            card.title = currentTitle;
            visualContentChanged = true;
        }
        const RECT fittedThumbnail = FitThumbnailRect(card.sourceWindow, card.thumbnailBounds,card.thumbnail);
        if (!SameRect(fittedThumbnail, card.thumbnailRect)) {
            card.thumbnailRect = fittedThumbnail;
            if (!UpdatePreviewThumbnailProperties(card) && card.thumbnail) {
                DwmUnregisterThumbnail(card.thumbnail);
                card.thumbnail = nullptr;
            }
            visualContentChanged = true;
        }
    }
    if (!IsWindowVisible(g_previewHwnd)) ShowWindow(g_previewHwnd, SW_SHOWNOACTIVATE);
    if (visualContentChanged) InvalidateRect(g_previewHwnd, nullptr, TRUE);
}

static void ShowWindowPreviewForItem(DockItem& item) {
    PruneItemWindows(item);
    if (item.windows.empty()) {
        HideWindowPreview();
        return;
    }
    if (PreviewCardsMatch(item)) {
        RefreshPreviewSurfaces();
        return;
    }
    BuildWindowPreview(item);
}

static LRESULT CALLBACK WindowPreviewWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        const int next=PreviewTarget({GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)});
        if(next!=g_cardHot) {
            g_cardHot=next;
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};
            TrackMouseEvent(&track);
            InvalidateRect(hwnd,nullptr,FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_cardHot=-1;
        InvalidateRect(hwnd,nullptr,FALSE);
        return 0;
    case WM_CAPTURECHANGED: g_cardDown=-1;return 0;
    case WM_LBUTTONDOWN:
        g_cardDown=PreviewTarget({GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)});
        if(g_cardDown>=0) SetCapture(hwnd);
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC out=BeginPaint(hwnd,&paint);
        RECT client{};
        GetClientRect(hwnd,&client);
        auto dc=g_cardBuffer.ensure(client.right,client.bottom)?g_cardBuffer.memoryDc:out;
        static tray::Painter g;
        if(g.begin(dc,client,GetDpiForWindow(hwnd))) {
            g.target->Clear(D2D1::ColorF(0x1e1e22));
            auto tile=[&](RECT r,UINT32 color,float corner) {
                float radius=g.scale*corner;
                g.target->FillRoundedRectangle({g.box(r),radius,radius},g.color(color));
            };
            int index=0;
            for(const auto& card:g_previewCards) {
                bool hot=g_cardHot>=0 && g_cardHot/2==index;
                bool closeHot=g_cardHot==index*2+1;
                ++index;
                tile(card.cardRect,hot?0x3c3c43:0x2b2b30,12);
                tile(card.thumbnailBounds,0x18181b,7);
                if(!card.thumbnail) g.text(card.thumbnailBounds,IsIconic(card.sourceWindow)?
                    L"Окно свёрнуто":L"Миниатюра недоступна",13,false,0xb7b7bf);
                RECT title{card.cardRect.left+ScalePx(11.f),card.closeRect.top,
                           card.closeRect.left-ScalePx(5.f),card.closeRect.bottom};
                g.text(title,card.title.empty()?L"Окно":card.title,13,false,0xf2f2f5,true);
                auto r=card.closeRect;
                InflateRect(&r,-ScalePx(2.f),-ScalePx(2.f));
                if(closeHot) tile(r,0xd64443,12);
                float x=(r.left+r.right)*.5f,y=(r.top+r.bottom)*.5f,d=4*g.scale;
                for(float dx:{d,-d}) g.target->DrawLine({x-dx,y-d},{x+dx,y+d},
                    g.color(closeHot?0xffffff:0xc2c2ca),1.4f*g.scale,g.round.Get());
            }
            if(g.finish() && dc!=out) BitBlt(out,0,0,client.right,client.bottom,dc,0,0,SRCCOPY);
        }
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_LBUTTONUP: {
        if(GetCapture()!=hwnd) return 0;
        const int down=g_cardDown;
        ReleaseCapture();
        const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        if(!panels::accept(down,PreviewTarget(point))) return 0;
        for (const auto& card : g_previewCards) {
            if (PtInRect(&card.closeRect, point)) {
                auto item = std::find_if(g_items.begin(), g_items.end(), [](const DockItem& candidate) {
                    return candidate.id == g_previewItemId;
                });
                if (item != g_items.end() && RequestItemClose(*item, card.sourceWindow)) {
                    HideWindowPreview();
                    StartAnimation(g_hwnd);
                }
                return 0;
            }
            if (PtInRect(&card.cardRect, point)) {
                auto item = std::find_if(g_items.begin(), g_items.end(), [](const DockItem& candidate) {
                    return candidate.id == g_previewItemId;
                });
                if (item != g_items.end() && IsWindowOwnedByItem(card.sourceWindow, *item)) {
                    ActivateWindowForItem(*item, card.sourceWindow);
                    HideWindowPreview();
                    DrawDock();
                }
                return 0;
            }
        }
        return 0;
    }
    case WM_DESTROY:
        g_cardBuffer.reset();
        KillTimer(hwnd, 1);
        return 0;
    case WM_NCDESTROY:
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static bool IsStartMenuExperienceVisible();

static PopupAnchor DockPopupAnchor(HWND hwnd,const DockItem* item,POINT fallback) {
    RECT area{fallback.x,fallback.y,fallback.x,fallback.y};
    if(item && !IsRectEmpty(&item->hit)) {
        area=item->hit;
        MapWindowPoints(hwnd,nullptr,reinterpret_cast<POINT*>(&area),2);
    }
    switch(g_behavior.edge) {
    case DockEdge::Top: area.bottom=std::max(area.bottom,g_dockVisualRect.bottom);return {area,popup::Side::Below};
    case DockEdge::Left: area.right=std::max(area.right,g_dockVisualRect.right);return {area,popup::Side::Right};
    case DockEdge::Right: area.left=std::min(area.left,g_dockVisualRect.left);return {area,popup::Side::Left};
    default: area.top=std::min(area.top,std::min(PresentedDockRect().top,g_dockVisualRect.top));return {area,popup::Side::Above};
    }
}

static std::wstring AppCaption(const DockItem& item) {
    if(item.fixedPosition) return L"Пуск";
    auto name=fs::path(item.path).stem().wstring();
    if(IsAppsFolderPath(item.path) || name.empty()) {
        name=fs::path(item.processPath).stem().wstring();
        if(name.empty() || !_wcsicmp(name.c_str(),L"ApplicationFrameHost")) {
            name=item.appUserModelId;
            const auto cut=name.find_first_of(L"_!");
            if(cut!=std::wstring::npos) name.resize(cut);
            const auto dot=name.find_last_of(L'.');
            if(dot!=std::wstring::npos && dot+1<name.size()) name.erase(0,dot+1);
        }
    }
    if(!name.empty()) name.front()=static_cast<wchar_t>(std::towupper(name.front()));
    return name.empty()?L"Приложение":name;
}

static bool InPreviewCorridor(POINT cursor,const RECT& cards) {
    auto item=std::find_if(g_items.begin(),g_items.end(),[](const DockItem& i){return i.id==g_previewItemId;});
    auto holds=[&](RECT r) {
        return popup::anchored({r.left,r.top,r.right,r.bottom},
            {cards.left,cards.top,cards.right,cards.bottom},cursor.x,cursor.y,ScalePx(10.f),
            g_behavior.edge==DockEdge::Left || g_behavior.edge==DockEdge::Right);
    };
    if(holds(g_previewAnchor) || popup::nearPoint(cursor.x,cursor.y,
            g_pickerOrigin.x,g_pickerOrigin.y,ScalePx(4.f))) return true;
    if(item==g_items.end() || item->removing) return false;
    RECT anchor=item->hit;
    MapWindowPoints(g_hwnd,nullptr,reinterpret_cast<POINT*>(&anchor),2);
    return holds(anchor);
}

static void UpdateWindowPreviewTracking(HWND dockWindow) {
    // Context menus and Settings Center are interactive overlays. Never create
    // a thumbnail popup over them; close any preview that was already visible.
    if (g_dockContextMenuOpen || (g_settingsHwnd && IsWindowVisible(g_settingsHwnd) && !IsIconic(g_settingsHwnd)) ||
        g_trayDockManuallyHidden || g_dragging || g_dragItemId || g_pressedIndex>=0 ||
        g_dockVisibilityTargetProgress>.5f || g_shellPanels.blocksHover() || g_menuMotion.running ||
        IsStartMenuExperienceVisible()) {
        HideWindowPreview();
        g_hoveredPreviewItemId=0;
        g_hoverStartedAt=0;
        KillTimer(dockWindow,kWindowPreviewTimerId);
        g_windowPreviewTimerActive=false;
        return;
    }
    POINT cursor{};
    if (!GetCursorPos(&cursor)) return;
    const ULONGLONG now = GetTickCount64();
    RECT dockRect{};
    GetWindowRect(dockWindow, &dockRect);
    const bool overDock = PtInRect(&dockRect, cursor) != FALSE;
    if(g_waitForPointerMove && !g_previewHwnd && overDock &&
        popup::nearPoint(cursor.x,cursor.y,g_dismissPoint.x,g_dismissPoint.y,ScalePx(3.f))) return;
    g_waitForPointerMove=false;
    RECT previewRect{};
    const bool overPreview = g_previewHwnd && IsWindow(g_previewHwnd) &&
                             GetWindowRect(g_previewHwnd, &previewRect) &&
                             PtInRect(&previewRect, cursor) != FALSE;

    // The preview popup overlaps the dock's expanded transparent drawing
    // bounds. Treat it as its own hover surface before hit-testing the dock
    // underneath, otherwise a card can accidentally change the hover target.
    if(g_previewHwnd && !GetCapture()) {
        const bool outside=!overPreview && ((GetAsyncKeyState(VK_LBUTTON)|GetAsyncKeyState(VK_RBUTTON))&0x8000);
        const bool stale=std::none_of(g_previewCards.begin(),g_previewCards.end(),
            [](const auto& c){return IsWindowVisible(c.sourceWindow)!=FALSE;});
        if(outside || stale || (GetAsyncKeyState(VK_ESCAPE)&0x8000)) {
            g_waitForPointerMove=true;
            g_dismissPoint=cursor;
            HideWindowPreview();
            g_hoveredPreviewItemId=0;
            KillTimer(dockWindow,kWindowPreviewTimerId);
            g_windowPreviewTimerActive=false;
            return;
        }
        // Preserve the live DWM thumbnails across transient shell scans. Only
        // rebuild an open group if a source really disappeared.
        if(std::any_of(g_previewCards.begin(),g_previewCards.end(),
            [](const auto& c){return !IsWindowVisible(c.sourceWindow);})) {
            auto group=std::find_if(g_items.begin(),g_items.end(),
                [](const DockItem& i){return i.id==g_previewItemId;});
            if(group!=g_items.end() && !CollectPreviewableWindows(*group).empty()) {
                ShowWindowPreviewForItem(*group);
                return;
            }
        } else {
            // Titles and source aspect ratios may change even while pinned.
            static ULONGLONG refreshed{};
            if(now-refreshed>=500) {
                refreshed=now;
                RefreshPreviewSurfaces();
            }
        }
        if(g_pickerPinned) return;
    }
    if (overPreview || (g_previewHwnd && (GetCapture()==g_previewHwnd ||
                       (!IsRectEmpty(&previewRect) && InPreviewCorridor(cursor,previewRect))))) {
        // A brief trip over another icon must not mature into a switch in the gap.
        g_hoveredPreviewItemId=g_previewItemId;
        g_hoverStartedAt=now-400;
        g_previewCloseStartedAt = 0;
        return;
    }

    bool keepLabel=false;
    int index=-1;
    if(overDock) {
        POINT clientPoint=cursor;
        ScreenToClient(dockWindow,&clientPoint);
        index=HitTestItem(clientPoint);
    }
    if(index>=0 && index<static_cast<int>(g_items.size())) {
        auto& item=g_items[static_cast<std::size_t>(index)];
        if(g_hoveredPreviewItemId!=item.id) {
            g_hoveredPreviewItemId=item.id;
            g_hoverStartedAt=now;
            g_previewCloseStartedAt=0;
        }
        if(g_previewHwnd && g_previewItemId==item.id) {
            g_previewCloseStartedAt=0;
            return;
        }
        if(g_previewHwnd && g_previewItemId!=item.id && now-g_hoverStartedAt<popup::switchDelay)
            return;
        const auto action=popup::hover(now-g_hoverStartedAt,item.running && !item.windows.empty(),
                                       item.removing || !item.closingWindows.empty());
        if(action==popup::Hover::Preview) {
            HideDockLabel(true);
            ShowWindowPreviewForItem(item);
            g_previewCloseStartedAt=0;
            return;
        }
        if(action==popup::Hover::Label) {
            if(g_previewHwnd) HideWindowPreview();
            ShowDockLabel(dockWindow,DockPopupAnchor(dockWindow,&item,cursor),item.id,AppCaption(item));
            keepLabel=true;
        }
    } else {
        g_hoveredPreviewItemId=0;
        g_hoverStartedAt=0;
    }
    if(!keepLabel) HideDockLabel();

    if (g_previewHwnd) {
        if (g_previewCloseStartedAt == 0) g_previewCloseStartedAt = now;
        if (now - g_previewCloseStartedAt >= popup::leaveDelay) {
            HideWindowPreview();
            if (!overDock) {
                g_hoveredPreviewItemId = 0;
                g_hoverStartedAt = 0;
            }
        }
    }

    if (!overDock && !g_previewHwnd) {
        g_hoveredPreviewItemId = 0;
        g_hoverStartedAt = 0;
        KillTimer(dockWindow, kWindowPreviewTimerId);
        g_windowPreviewTimerActive = false;
    }
}

static void EnsureWindowPreviewTimer(HWND hwnd) {
    if(g_shellPanels.blocksHover() || g_menuMotion.running) return;
    if (g_dockContextMenuOpen || (g_settingsHwnd && IsWindowVisible(g_settingsHwnd) && !IsIconic(g_settingsHwnd))) return;
    if (!g_windowPreviewTimerActive) {
        if (SetTimer(hwnd, kWindowPreviewTimerId, 60, nullptr) != 0) {
            g_windowPreviewTimerActive = true;
        }
    }
}

static bool CanPinRuntimeItem(const DockItem& item);
static bool PinRuntimeItemAt(int from, int to);
static void UnpinItemAt(int from);
static int PinnedItemCount() noexcept;

static void QueueRuntimeIconTask(RuntimeIconTask task);
static bool ChangeDockIcon(HWND owner,std::uint64_t id,bool reset) {
    fs::path file;
    if(!reset) {
        file=PickAsset(owner,false,true);
        if(file.empty()) return true;
    }
    // Dialogs run a nested message loop. Reacquire the item by identity afterwards.
    auto it=std::find_if(g_items.begin(),g_items.end(),[id](const DockItem& item){return item.id==id;});
    if(it==g_items.end()) return false;
    auto dest=PersonalIcon(it->path,it->processPath,it->appUserModelId);
    std::error_code ec;
    if(reset) {
        fs::remove(dest,ec);
        if(ec) return false;
    } else {
        std::vector<BYTE> pixels;
        UINT w=0,h=0;
        if(!LoadThemeIconPixels(file,pixels,w,h)) return false;
        fs::create_directories(dest.parent_path(),ec);
        if(ec) return false;
        std::string data(reinterpret_cast<const char*>(&w),sizeof(w));
        data.append(reinterpret_cast<const char*>(&h),sizeof(h));
        data.append(reinterpret_cast<const char*>(pixels.data()),pixels.size());
        if(!WriteSettingsFileAtomically(dest,data)) return false;
    }
    for(auto& item:g_items) {
        if(item.fixedPosition || PersonalIcon(item.path,item.processPath,item.appUserModelId)!=dest) continue;
        ApplyIconThemeOverride(item);
        if(item.decodedIconPixels.empty() && !item.pinned)
            QueueRuntimeIconTask({item.id,item.path,item.processPath,item.windows.empty()?nullptr:item.windows.front(),item.themedIconPath});
    }
    g_renderer.InvalidateIconCache();
    StartAnimation(owner);
    return true;
}

static std::wstring PlayerKey(const DockItem& item) {
    if (!item.appUserModelId.empty() && IsAppsFolderPath(item.path))
        return L"APPID:" + LowercaseIdentity(item.appUserModelId);
    if (!item.runtimeKey.empty()) return item.runtimeKey;
    return L"PATH:" + LowercaseIdentity(item.path);
}

static std::wstring PlayerName(const DockItem& item) {
    if (IsAppsFolderPath(item.path)) return item.appUserModelId;
    return fs::path(item.path).stem().wstring();
}

static void PopulatePlayers(const std::wstring& selected);

static bool SavePlayer(HWND owner, const std::wstring& key, const std::wstring& source) {
    if (key==g_musicKey && source==g_musicSource) return true;
    if (key.find_first_of(L"\r\n")!=std::wstring::npos ||
        source.find_first_of(L"\r\n")!=std::wstring::npos ||
        !WriteSettingsFileAtomically(ConfigFile(L"music.txt"),WideToUtf8(key+L"\n"+source+L"\n"))) {
        MessageBoxW(owner,L"Не удалось сохранить выбор плеера.",L"Graphite Dock",MB_ICONWARNING);
        return false;
    }
    const bool changed=g_musicKey!=key;
    g_musicKey=key;
    g_musicSource=source;
    if(changed && g_settingsReady && owner==g_hwnd) PopulatePlayers(key);
    return true;
}

static void SetSettingsPage(int page);
static constexpr UINT menuPage=7200,menuDiagnostics=7240,menuTray=7241;
static DarkDockMenuEntry NativeTrayEntry() {
    return {menuTray,taskbar::revealed()?L"Скрыть панель Windows":L"Показать трей Windows",true,false,L"\uE7F4"};
}
static DarkDockMenuEntry PageChoices() {
    return {0,L"Перейти к разделу",true,false,L"\uE8FD",{
        {menuPage+SettingsAppearance,L"Оформление",true,false,L"\uE790"},
        {menuPage+SettingsBehavior,L"Поведение",true,false,L"\uE7C4"},
        {menuPage+SettingsAnimations,L"Анимации",true,false,L"\uE768"},
        {menuPage+SettingsMenu,L"Меню ПКМ",true,false,L"\uE8FD"},
        {menuPage+SettingsHover,L"Наведение",true,false,L"\uE7C9"},
        {menuPage+SettingsMusic,L"Музыка",true,false,L"\uE8D6"},
        {menuPage+SettingsTray,L"Трей",true,false,L"\uE7F4"},
        {menuPage+SettingsProfiles,L"Профили",true,false,L"\uE8B7"},
        {menuPage+SettingsInterface,L"Интерфейс",true,false,L"\uE706"}
    }};
}
static bool RouteMenuShortcut(HWND hwnd,UINT command) {
    if(command==menuTray) {ToggleNativeTray();return true;}
    if(command==menuDiagnostics) {
        diagnostics::show(hwnd,g_items.size(),g_renderer.iconCount());
        return true;
    }
    if(command<menuPage || command>=menuPage+SettingsPageCount) return false;
    ShowSettingsCenter(hwnd);
    if(g_settingsHwnd) {
        const auto page=static_cast<int>(command-menuPage);
        SetSettingsPage(page);
        SetFocus(g_settingsControls.nav[page]);
    }
    return true;
}
static void ShowDockContextMenu(HWND hwnd, POINT clientPoint) {
    if (g_dockContextMenuOpen) return;
    g_dockContextMenuOpen = true;
    // Release magnification while the popup is open, including a stationary
    // pointer that won't generate another WM_MOUSEMOVE.
    if(g_mouseInside) {
        g_mouseInside=false;g_mouseX=0;
        StartAnimation(hwnd);
    }
    HideWindowPreview();
    g_hoveredPreviewItemId = 0;
    g_hoverStartedAt = 0;
    g_previewCloseStartedAt = 0;
    KillTimer(hwnd, kWindowPreviewTimerId);
    g_windowPreviewTimerActive = false;
    g_lastDockPointerAt = GetTickCount64();

    const int itemIndex = HitTestItem(clientPoint);
    const std::uint64_t itemId =
        itemIndex >= 0 && itemIndex < static_cast<int>(g_items.size())
            ? g_items[static_cast<std::size_t>(itemIndex)].id : 0;

    bool isStart = false;
    bool selectedItemPinned = true;
    bool canPin = false;
    bool hasWindowsToClose = false;
    if (itemId != 0) {
        auto item = std::find_if(g_items.begin(), g_items.end(),
            [itemId](const DockItem& candidate) { return candidate.id == itemId; });
        if (item != g_items.end()) {
            PruneItemWindows(*item);
            isStart = item->fixedPosition;
            selectedItemPinned = item->pinned;
            canPin = CanPinRuntimeItem(*item);
            hasWindowsToClose = !item->windows.empty();
        }
    }

    std::vector<DarkDockMenuEntry> entries;
    if (itemId != 0 && isStart) {
        // Normally handled in WM_CONTEXTMENU before this function. Keep a safe
        // fallback in case another caller routes the fixed button here.
        SendWindowsShortcut('X');
        g_dockContextMenuOpen = false;
        return;
    }

    const bool player=itemId && PlayerKey(g_items[itemIndex])==g_musicKey;
    if (itemId != 0) {
        entries.push_back({player?DockMenuDisableMusic:DockMenuMusic,
            player?L"Отключить плеер":L"Сделать плеером",true,false,L"\uE8D6"});
        entries.push_back({6303,L"Открыть в новом окне",!g_items[itemIndex].path.empty(),false,L"\uE8A7"});
        if(selectedItemPinned) entries.push_back({DockMenuRemove,L"Открепить от дока",true,false,L"\uE77A"});
        else if(canPin) entries.push_back({DockMenuPinRunningApplication,L"Закрепить в доке",true,false,L"\uE718"});
        entries.push_back({6301,L"Заменить значок…",true,false,L"\uEB9F"});
        if(fs::path(g_items[itemIndex].themedIconPath).extension()==L".picon")
            entries.push_back({6302,L"Вернуть значок темы",true,false,L"\uE7A7"});
        if(hasWindowsToClose) {
            entries.push_back({0,L"",false,true});
            entries.push_back({DockMenuCloseAllWindows,L"Закрыть",true,false,L"\uE711",{},true});
        }
    } else {
        entries={
            {DockMenuAddApplication,L"Добавить приложение…",true,false,L"\uE710"},
            {0,L"",false,true},
            {DockMenuOpenSettings,L"Настройки…",true,false,L"\uE713"},
            PageChoices(),
            {menuDiagnostics,L"Диагностика…",true,false,L"\uE9D9"}
        };
    }

    POINT screenPoint=clientPoint;
    ClientToScreen(hwnd,&screenPoint);
    if(taskbar::enabled()) entries.push_back(NativeTrayEntry());
    const auto showActions=[&]() -> UINT {
        const auto it=std::find_if(g_items.begin(),g_items.end(),[itemId](const DockItem& i) {
            return i.id==itemId && !i.removing;
        });
        if(itemId && it==g_items.end()) return 0;
        const DockItem* selected=itemId?&*it:nullptr;
        return TrackDarkDockMenu(hwnd,DockPopupAnchor(hwnd,selected,screenPoint),entries,
                                 selected?AppCaption(*selected):L"Graphite Dock",
                                 selected?selected->icon:g_trayIcon,&g_style);
    };
    UINT command=player?DockMenuMusic:showActions();
    if (command==DockMenuMusic) {
        command=0;
        // Never hold a reference into g_items across a popup message loop.
        auto current=std::find_if(g_items.begin(),g_items.end(),[itemId](const DockItem& i) {
            return i.id==itemId && !i.removing;
        });
        if (current!=g_items.end()) {
            const auto key=PlayerKey(*current);
            RECT anchor=current->hit;
            MapWindowPoints(hwnd,nullptr,reinterpret_cast<POINT*>(&anchor),2);
            music::Options options{{PlayerName(*current),current->appUserModelId,
                ExecutableFileName(current->processPath.empty()?current->path:current->processPath),
                key==g_musicKey?g_musicSource:L""},anchor,current->pinned,
                CanPinRuntimeItem(*current),!current->windows.empty(),IsVerticalDock()};
            if (SavePlayer(hwnd,key,options.target.source)) {
                auto action=music::show(hwnd,options);
                if (key==g_musicKey) SavePlayer(hwnd,key,options.target.source);
                switch(action) {
                case music::Action::CloseWindows: command=DockMenuCloseAllWindows; break;
                case music::Action::Pin: command=DockMenuPinRunningApplication; break;
                case music::Action::Unpin: command=DockMenuRemove; break;
                case music::Action::More:
                    entries.front().command=DockMenuDisableMusic;
                    entries.front().text=L"Отключить плеер";
                    command=showActions();
                    break;
                default: break;
                }
            }
        }
    }
    if (command==DockMenuDisableMusic) SavePlayer(hwnd,L"",L"");
    g_dockContextMenuOpen = false;
    g_lastDockPointerAt = GetTickCount64();

    if(RouteMenuShortcut(hwnd,command)) return;
    if(command==6301 || command==6302) {
        if(!ChangeDockIcon(hwnd,itemId,command==6302))
            MessageBoxW(hwnd,L"Проверьте файл значка и доступ к папке настроек.",L"Graphite Dock",MB_ICONWARNING);
        return;
    }
    if (command == DockMenuAddApplication) {
        AddApplicationFromDialog(hwnd);
        return;
    }
    if (command == DockMenuOpenSettings) {
        ShowSettingsCenter(hwnd);
        return;
    }
    if (!command || itemId == 0) return;

    auto item = std::find_if(g_items.begin(), g_items.end(),
        [itemId](const DockItem& candidate) { return candidate.id == itemId; });
    if (item == g_items.end()) return;

    if(command==6303) {
        if(!item->activationPending) item->activationPending=activation::enqueue(
            {item->id,item->path,item->processPath,nullptr,0,true});
    } else if (command == DockMenuCloseAllWindows) {
        PruneItemWindows(*item);
        CloseItemWindows(*item);
    } else if (command == DockMenuPinRunningApplication) {
        const int from = static_cast<int>(std::distance(g_items.begin(), item));
        if (PinRuntimeItemAt(from, PinnedItemCount()) && !SaveAllItems()) ShowSaveFailure(hwnd);
    } else if (command == DockMenuRemove && item->pinned && !item->fixedPosition) {
        UnpinItemAt(static_cast<int>(std::distance(g_items.begin(), item)));
        LayoutWindow();
        if (!SaveAllItems()) ShowSaveFailure(hwnd);
        StartAnimation(hwnd);
    }

    DrawDock();
}

static std::wstring ProcessImagePath(DWORD processId) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (process) {
        std::vector<wchar_t> buffer(32768, L'\0');
        DWORD size = static_cast<DWORD>(buffer.size());
        std::wstring result;
        if (QueryFullProcessImageNameW(process, 0, buffer.data(), &size)) {
            result.assign(buffer.data(), size);
        }
        CloseHandle(process);
        if (!result.empty()) {
            const std::wstring normalized = NormalizeExecutablePath(result);
            return normalized.empty() ? result : normalized;
        }
    }

    // QueryFullProcessImageName can be unavailable for protected or elevated
    // processes. Toolhelp still gives us the image name, allowing a safe,
    // unique-filename fallback when the full path cannot be read.
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return {};

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    std::wstring imageName;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (entry.th32ProcessID == processId) {
                imageName = entry.szExeFile;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return imageName;
}

static bool ProcessMatchesDockItem(const DockItem& item, const std::wstring& actualPath) {
    if (actualPath.empty()) return false;

    const std::wstring& expectedPath = item.processPath.empty() ? item.path : item.processPath;
    if (IsAppsFolderPath(expectedPath)) return false;
    if (!expectedPath.empty() && _wcsicmp(expectedPath.c_str(), actualPath.c_str()) == 0) return true;

    const std::wstring expectedName = ExecutableFileName(expectedPath);
    const std::wstring actualName = ExecutableFileName(actualPath);
    if (expectedName.empty() || actualName.empty() ||
        _wcsicmp(expectedName.c_str(), actualName.c_str()) != 0) return false;

    // Filename fallback is intentionally limited to pinned shortcuts. Transient
    // entries must never make an otherwise unique pinned match ambiguous.
    std::size_t matchingPinnedNames = 0;
    for (const auto& candidate : g_items) {
        if (!candidate.pinned) continue;
        const std::wstring& candidatePath = candidate.processPath.empty()
            ? candidate.path : candidate.processPath;
        if (IsAppsFolderPath(candidatePath)) continue;
        const std::wstring candidateName = ExecutableFileName(candidatePath);
        if (!candidateName.empty() && _wcsicmp(candidateName.c_str(), actualName.c_str()) == 0) {
            ++matchingPinnedNames;
            if (matchingPinnedNames > 1) return false;
        }
    }
    return matchingPinnedNames == 1;
}

static bool RuntimeIdentityMatchesDockItem(const DockItem& item,
                                           const std::wstring& actualPath,
                                           const std::wstring& actualAppUserModelId,
                                           const std::wstring& actualRuntimeKey) {
    // A shared host can own several unrelated apps simultaneously.
    if (IsAppsFolderPath(item.path) || actualRuntimeKey.starts_with(L"APPID:")) {
        return !item.appUserModelId.empty() && !actualAppUserModelId.empty() &&
            _wcsicmp(item.appUserModelId.c_str(), actualAppUserModelId.c_str()) == 0;
    }
    // Exact executable identity wins even when a shortcut's AUMID is stale or
    // differs from the identity Windows exposes on a particular window.
    if (!actualPath.empty()) {
        const std::wstring& expectedPath = item.processPath.empty() ? item.path : item.processPath;
        if (!expectedPath.empty() && !IsAppsFolderPath(expectedPath) &&
            _wcsicmp(expectedPath.c_str(), actualPath.c_str()) == 0) return true;
    }
    if (!item.runtimeKey.empty() && !actualRuntimeKey.empty() &&
        item.runtimeKey == actualRuntimeKey) return true;
    if (!item.appUserModelId.empty() && !actualAppUserModelId.empty() &&
        _wcsicmp(item.appUserModelId.c_str(), actualAppUserModelId.c_str()) == 0) return true;
    return ProcessMatchesDockItem(item, actualPath);
}

struct ProcessRecord {
    DWORD parentProcessId{};
    std::wstring imageName;
};

struct ProcessMetadataCacheEntry {
    std::wstring imageName;
    std::wstring processPath;
    std::wstring appUserModelId;
    bool pathResolved{};
    bool appUserModelIdResolved{};
};

struct WindowAppIdCacheEntry {
    DWORD processId{};
    std::wstring appUserModelId;
};

struct RunningWindowInfo {
    HWND handle{};
    DWORD processId{};
    DWORD rootProcessId{};
    std::wstring processPath;
    std::wstring appUserModelId;
    std::wstring runtimeKey;
};

struct WindowScan {
    std::vector<RunningWindowInfo> windows;
    std::unordered_map<DWORD, ProcessRecord> processes;
    std::unordered_map<DWORD, std::wstring> processPaths;
    std::unordered_map<DWORD, std::wstring> processAppUserModelIds;
};

static std::unordered_map<HWND, RunningWindowInfo> g_windowIdentityByHandle;
// The two metadata caches below are owned exclusively by the background
// window-scan worker (or by the synchronous fallback if worker creation fails).
static std::unordered_map<DWORD, ProcessMetadataCacheEntry> g_processMetadataCache;
static std::unordered_map<HWND, WindowAppIdCacheEntry> g_windowAppIdCache;
static constexpr UINT kWindowScanReadyMessage = WM_APP + 0x44;
struct WindowScanResult {
    std::vector<RunningWindowInfo> windows;
};
static std::mutex g_windowScanMutex;
static std::condition_variable g_windowScanCondition;
static std::thread g_windowScanWorker;
static HWND g_windowScanTargetWindow{};
static bool g_windowScanWorkerStarted{};
static bool g_windowScanWorkerStopping{};
static bool g_windowScanRequested{};
static bool g_eventsEnabled{};
static constexpr UINT_PTR kScanTimer = 6;
static constexpr UINT kPanelClosed=WM_APP+0x4d;
static performance::ScanGate g_scanGate;

static void CALLBACK OnWindowEvent(HWINEVENTHOOK, DWORD event, HWND window,
                                    LONG object, LONG child, DWORD, DWORD) {
    if (!g_eventsEnabled || !window) return;
    if (event >= EVENT_OBJECT_DESTROY) {
        if (object != OBJID_WINDOW || child != CHILDID_SELF) return;
        if (event != EVENT_OBJECT_DESTROY && GetAncestor(window, GA_ROOT) != window) return;
    }
    // Handle every menu event before the slower, coalesced window scan.
    if(!g_trayDockManuallyHidden) {
        if(event==EVENT_OBJECT_DESTROY || event==EVENT_OBJECT_HIDE || event==EVENT_OBJECT_CLOAKED) {
            if(g_shellPanels.forget(window)) PostMessageW(g_hwnd,kPanelClosed,0,0);
        }
        else if(event==EVENT_OBJECT_SHOW || event==EVENT_SYSTEM_MENUPOPUPSTART ||
                event==EVENT_OBJECT_UNCLOAKED || event==EVENT_SYSTEM_FOREGROUND) {
            if(!g_taskbarHidden || !tray::popupShown(window))
                g_shellPanels.notice(g_hwnd,window,ShellPanelLayout(),event==EVENT_SYSTEM_FOREGROUND);
        }
    }
    if(g_scanGate.queued || event==EVENT_SYSTEM_MENUPOPUPSTART ||
       event==EVENT_OBJECT_CLOAKED || event==EVENT_OBJECT_UNCLOAKED) return;
    // Arm once per burst. Repeated events must not postpone the deadline.
    if (g_scanGate.schedule() && !SetTimer(g_hwnd, kScanTimer, 140, nullptr)) {
        g_scanGate.queued = false;
        RequestWindowScan();
    }
}
static void RequestWindowScan() {
    {
        std::lock_guard lock(g_windowScanMutex);
        g_windowScanRequested = true;
    }
    g_windowScanCondition.notify_one();
}
static std::atomic_bool g_windowScanResultPending{ false };

static bool IsWindowOwnedByItem(HWND window, const DockItem& item) {
    if (!window || !IsWindow(window)) return false;
    const auto knownWindow = g_windowIdentityByHandle.find(window);
    if (knownWindow != g_windowIdentityByHandle.end()) {
        DWORD owner = 0;
        if (!GetWindowThreadProcessId(window, &owner) || owner != knownWindow->second.processId) return false;
        if (item.pinned) {
            return RuntimeIdentityMatchesDockItem(item, knownWindow->second.processPath,
                                                  knownWindow->second.appUserModelId,
                                                  knownWindow->second.runtimeKey);
        }
        return !item.runtimeKey.empty() && item.runtimeKey == knownWindow->second.runtimeKey;
    }

    // Window ownership is populated by the background scanner. Do not query
    // process paths or Shell AppUserModelID synchronously from menu/preview
    // interactions; the next scan will add a newly-created window safely.
    return false;
}

static std::wstring WindowClassName(HWND hwnd) {
    wchar_t className[128]{};
    const int copied = hwnd ? GetClassNameW(hwnd, className, ARRAYSIZE(className)) : 0;
    return copied > 0 ? std::wstring(className, static_cast<std::size_t>(copied)) : std::wstring{};
}

static bool IsExplorerFileManagerWindow(HWND hwnd) {
    const std::wstring className = WindowClassName(hwnd);
    return _wcsicmp(className.c_str(), L"CabinetWClass") == 0 ||
           _wcsicmp(className.c_str(), L"ExploreWClass") == 0;
}

static bool IsShellSurfaceWindow(HWND hwnd) {
    const std::wstring className = WindowClassName(hwnd);
    return _wcsicmp(className.c_str(), L"Progman") == 0 ||
           _wcsicmp(className.c_str(), L"WorkerW") == 0 ||
           _wcsicmp(className.c_str(), L"Shell_TrayWnd") == 0 ||
           _wcsicmp(className.c_str(), L"Shell_SecondaryTrayWnd") == 0 ||
           _wcsicmp(className.c_str(), L"XamlExplorerHostIslandWindow") == 0;
}

// The Settings Center is a separate WS_EX_APPWINDOW owned by Graphite Dock.
// EnumWindows therefore sees it just like any other top-level application.
// Exclude every window owned by this process, not only the layered dock HWND,
// so the dock can never create a transient icon for its own Settings window.
static bool IsOwnProcessWindow(HWND hwnd) noexcept {
    if (!hwnd) return false;
    DWORD processId = 0;
    return GetWindowThreadProcessId(hwnd, &processId) != 0 &&
           processId == GetCurrentProcessId();
}

static bool IsGraphiteDockIdentity(const std::wstring& processPath,
                                    const std::wstring& appUserModelId) {
    const std::wstring executable = ExecutableFileName(processPath);
    return _wcsicmp(executable.c_str(), L"GraphiteDock.exe") == 0 ||
           _wcsicmp(appUserModelId.c_str(), kGraphiteAppUserModelId) == 0;
}

// Desktop Window Manager owns compositor/helper HWNDs, not user-facing apps.
// One such window was being surfaced as a transient dock item with the generic
// application icon. Filter the process as a whole and also guard the known
// notification-window title if process-path metadata is unavailable.
static bool IsDesktopWindowManagerWindow(HWND hwnd, const std::wstring& processPath) {
    const std::wstring executable = LowercaseIdentity(ExecutableFileName(processPath));
    if (executable == L"dwm.exe") return true;
    return LowercaseIdentity(GetWindowCaption(hwnd)) == L"dwm notification window";
}

static bool IsPreviewableWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd) || IsOwnProcessWindow(hwnd) ||
        IsDesktopWindowManagerWindow(hwnd, {}) ||
        !IsWindowVisible(hwnd) || IsShellSurfaceWindow(hwnd)) return false;
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if ((style & WS_CHILD) != 0) return false;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }

    const LONG_PTR extendedStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const bool isAppWindow = (extendedStyle & WS_EX_APPWINDOW) != 0;
    if ((extendedStyle & WS_EX_TOOLWINDOW) != 0 && !isAppWindow) return false;
    if(HWND owner=GetWindow(hwnd,GW_OWNER);owner && !isAppWindow && IsWindowVisible(owner) &&
       (extendedStyle & WS_EX_DLGMODALFRAME)) return false;

    if (!activation::hasPreviewFrame(hwnd)) return false;

    const std::wstring title = GetWindowCaption(hwnd);
    if (title.empty() || title == L"(Без названия)") return false;

    const auto identity = g_windowIdentityByHandle.find(hwnd);
    if (identity != g_windowIdentityByHandle.end()) {
        const std::wstring executable = ExecutableFileName(identity->second.processPath);
        const bool explorerIdentity = _wcsicmp(executable.c_str(), L"explorer.exe") == 0 ||
            _wcsicmp(identity->second.appUserModelId.c_str(), L"Microsoft.Windows.Explorer") == 0 ||
            _wcsicmp(identity->second.appUserModelId.c_str(), L"Microsoft.Windows.FileExplorer") == 0;
        if (explorerIdentity && !IsExplorerFileManagerWindow(hwnd)) {
        // Explorer.exe also owns desktop/Progman/WorkerW and shell surfaces.
        // Those are not user windows and often render as permanent black previews.
            return false;
        }
    }
    return true;
}

static std::vector<HWND> CollectPreviewableWindows(const DockItem& item) {
    std::vector<HWND> result;
    result.reserve(item.windows.size());
    for (HWND window : item.windows) {
        if (IsWindowOwnedByItem(window, item) && IsPreviewableWindow(window)) result.push_back(window);
    }
    return result;
}

static void SnapshotProcesses(WindowScan& scan) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            scan.processes[entry.th32ProcessID] = ProcessRecord{
                entry.th32ParentProcessID, entry.szExeFile
            };
            auto& cache = g_processMetadataCache[entry.th32ProcessID];
            if (_wcsicmp(cache.imageName.c_str(), entry.szExeFile) != 0) {
                cache = ProcessMetadataCacheEntry{};
                cache.imageName = entry.szExeFile;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);

    // Drop exited processes and stale PID entries. Resolved executable paths
    // and AUMIDs are then reused rather than reopening every process on every
    // 500 ms window scan.
    for (auto it = g_processMetadataCache.begin(); it != g_processMetadataCache.end();) {
        if (scan.processes.find(it->first) == scan.processes.end()) it = g_processMetadataCache.erase(it);
        else ++it;
    }
}

static std::wstring CachedProcessPath(WindowScan& scan, DWORD processId) {
    const auto local = scan.processPaths.find(processId);
    if (local != scan.processPaths.end()) return local->second;

    std::wstring path;
    auto cache = g_processMetadataCache.find(processId);
    if (cache != g_processMetadataCache.end() && cache->second.pathResolved) {
        path = cache->second.processPath;
    } else {
        path = ProcessImagePath(processId);
        if (path.empty()) {
            const auto process = scan.processes.find(processId);
            if (process != scan.processes.end()) path = process->second.imageName;
        }
        if (cache != g_processMetadataCache.end()) {
            cache->second.processPath = path;
            cache->second.pathResolved = fs::path(path).is_absolute();
        }
    }
    scan.processPaths.emplace(processId, path);
    return path;
}

static std::wstring CachedProcessAppUserModelId(WindowScan& scan, DWORD processId) {
    const auto local = scan.processAppUserModelIds.find(processId);
    if (local != scan.processAppUserModelIds.end()) return local->second;

    std::wstring appId;
    auto cache = g_processMetadataCache.find(processId);
    if (cache != g_processMetadataCache.end() && cache->second.appUserModelIdResolved) {
        appId = cache->second.appUserModelId;
    } else {
        appId = ProcessAppUserModelId(processId);
        if (cache != g_processMetadataCache.end()) {
            cache->second.appUserModelId = appId;
            cache->second.appUserModelIdResolved = true;
        }
    }
    scan.processAppUserModelIds.emplace(processId, appId);
    return appId;
}

static bool IsWindowsInputExperience(const std::wstring& imagePath,
                                    const std::wstring& appUserModelId) {
    const std::wstring imageName = LowercaseIdentity(ExecutableFileName(imagePath));
    // These are Windows shell/input components, not user applications. Some
    // Windows 11 builds expose their top-level surface as an app window, which
    // otherwise creates a permanent transient dock icon (often titled
    // "Windows Input Experience" / "Интерфейс ввода Windows").
    static const std::unordered_set<std::wstring> inputProcesses = {
        L"textinputhost.exe", L"inputapp.exe", L"tabtip.exe",
        L"windowsinternal.composableshell.experiences.textinput.inputapp.exe"
    };
    if (inputProcesses.find(imageName) != inputProcesses.end()) return true;

    const std::wstring lowerAppId = LowercaseIdentity(appUserModelId);
    return lowerAppId.find(L"inputapp") != std::wstring::npos ||
           lowerAppId.find(L"textinput") != std::wstring::npos ||
           lowerAppId.find(L"windows.inputexperience") != std::wstring::npos;
}

static bool IsWindowsInputExperienceWindowTitle(HWND hwnd) {
    const std::wstring title = LowercaseIdentity(GetWindowCaption(hwnd));
    return title == L"windows input experience" ||
           title == L"интерфейс ввода windows" ||
           title == L"microsoft text input application";
}

static bool IsWindowsSettingsApplication(HWND hwnd, const std::wstring& imagePath,
                                        const std::wstring& appUserModelId) {
    const std::wstring executable = LowercaseIdentity(ExecutableFileName(imagePath));
    if (dock::settingsIdentity(executable, LowercaseIdentity(appUserModelId))) return true;
    if (dock::sharedHost(executable)) {
        const auto title = GetWindowCaption(hwnd);
        // Ordinal Unicode comparison works even in the default C locale.
        for (auto label : { L"Параметры", L"Параметры Windows", L"Settings", L"Windows Settings" }) {
            if (CompareStringOrdinal(title.c_str(), -1, label, -1, TRUE) == CSTR_EQUAL) return true;
        }
    }
    return false;
}

static bool IsShellOrSystemProcess(const std::wstring& imagePath) {
    const std::wstring name = LowercaseIdentity(ExecutableFileName(imagePath));
    static const std::unordered_set<std::wstring> boundaries = {
        L"explorer.exe", L"cmd.exe", L"powershell.exe", L"pwsh.exe",
        L"services.exe", L"svchost.exe", L"wininit.exe", L"winlogon.exe",
        L"sihost.exe", L"taskhostw.exe", L"runtimebroker.exe",
        L"applicationframehost.exe", L"startmenuexperiencehost.exe",
        L"shellexperiencehost.exe", L"searchhost.exe", L"searchapp.exe",
        L"conhost.exe", L"openconsole.exe", L"taskmgr.exe",
        L"textinputhost.exe", L"inputapp.exe", L"tabtip.exe", L"dwm.exe",
        L"systemsettings.exe", L"systemsettingsbroker.exe"
    };
    return boundaries.find(name) != boundaries.end();
}

static bool IsApplicationChildProcess(const std::wstring& childPath,
                                      const std::wstring& parentPath) {
    if (childPath.empty() || parentPath.empty()) return false;
    if (_wcsicmp(childPath.c_str(), parentPath.c_str()) == 0) return true;

    const std::wstring childName = ExecutableFileName(childPath);
    const std::wstring parentName = ExecutableFileName(parentPath);
    if (!childName.empty() && !parentName.empty() &&
        _wcsicmp(childName.c_str(), parentName.c_str()) == 0) return true;
    // QueryFullProcessImageName can be denied for an elevated/helper process,
    // leaving only Toolhelp's image name. Keep Steam's well-known UI helper
    // attached to the main client in that restricted-path case as well.
    if (_wcsicmp(parentName.c_str(), L"steam.exe") == 0 &&
        _wcsicmp(childName.c_str(), L"steamwebhelper.exe") == 0) return true;

    // Steam is a game launcher as well as a multi-process desktop application.
    // Do not attribute a game executable under steamapps\common to Steam.exe.
    const std::wstring lowerChildPath = LowercaseIdentity(childPath);
    if (_wcsicmp(parentName.c_str(), L"steam.exe") == 0 &&
        lowerChildPath.find(L"\\steamapps\\common\\") != std::wstring::npos) return false;

    std::wstring parentDirectory = fs::path(parentPath).parent_path().wstring();
    if (parentDirectory.size() < 7) return false;
    if (parentDirectory.back() != L'\\') parentDirectory.push_back(L'\\');
    const std::wstring lowerChild = LowercaseIdentity(childPath);
    const std::wstring lowerDirectory = LowercaseIdentity(parentDirectory);
    return lowerChild.size() > lowerDirectory.size() &&
           lowerChild.compare(0, lowerDirectory.size(), lowerDirectory) == 0;
}

struct HostedIdentity {
    WindowScan* scan;
    DWORD host;
    std::wstring appId;
    bool settings{};
};

static BOOL CALLBACK ReadHostedIdentity(HWND child, LPARAM data) {
    auto& result = *reinterpret_cast<HostedIdentity*>(data);
    DWORD pid = 0;
    GetWindowThreadProcessId(child, &pid);
    if (!pid || pid == result.host || WindowClassName(child) != L"Windows.UI.Core.CoreWindow") return TRUE;
    const auto name = LowercaseIdentity(ExecutableFileName(CachedProcessPath(*result.scan, pid)));
    const auto id = CachedProcessAppUserModelId(*result.scan, pid);
    result.settings = dock::settingsIdentity(name, LowercaseIdentity(id));
    if (result.settings) return FALSE;
    if (!id.empty() && result.appId.empty()) result.appId = id;
    return TRUE;
}

static RunningWindowInfo ResolveWindowIdentity(HWND hwnd, WindowScan& scan) {
    RunningWindowInfo info{};
    info.handle = hwnd;
    GetWindowThreadProcessId(hwnd, &info.processId);
    if (info.processId == 0) return info;

    DWORD rootProcessId = info.processId;
    std::wstring rootPath = CachedProcessPath(scan, rootProcessId);
    std::wstring appId;
    const auto windowAppId = g_windowAppIdCache.find(hwnd);
    const bool hosted = dock::sharedHost(LowercaseIdentity(ExecutableFileName(rootPath)));
    if (hosted) {
        HostedIdentity child{ &scan, info.processId, {}, false };
        EnumChildWindows(hwnd, ReadHostedIdentity, reinterpret_cast<LPARAM>(&child));
        if (child.settings) return {};
        appId = WindowAppUserModelId(hwnd);
        if (appId.empty()) appId = child.appId;
    } else if (windowAppId != g_windowAppIdCache.end() && windowAppId->second.processId == info.processId) {
        appId = windowAppId->second.appUserModelId;
    } else {
        appId = WindowAppUserModelId(hwnd);
        g_windowAppIdCache[hwnd] = WindowAppIdCacheEntry{ info.processId, appId };
    }
    if (!hosted && appId.empty()) appId = CachedProcessAppUserModelId(scan, info.processId);

    DWORD currentProcessId = info.processId;
    std::wstring currentPath = rootPath;
    for (int depth = 0; !hosted && depth < 10; ++depth) {
        const auto current = scan.processes.find(currentProcessId);
        if (current == scan.processes.end() || current->second.parentProcessId == 0) break;
        const DWORD parentProcessId = current->second.parentProcessId;
        const auto parentRecord = scan.processes.find(parentProcessId);
        if (parentRecord == scan.processes.end() || IsShellOrSystemProcess(parentRecord->second.imageName)) break;

        const std::wstring parentPath = CachedProcessPath(scan, parentProcessId);
        if (!IsApplicationChildProcess(currentPath, parentPath)) break;

        currentProcessId = parentProcessId;
        rootProcessId = parentProcessId;
        rootPath = parentPath;
        if (appId.empty()) appId = CachedProcessAppUserModelId(scan, parentProcessId);
    }

    // For classic desktop applications the root executable groups helper
    // windows (notably Steam's steamwebhelper.exe) with the owning application.
    if (appId.empty() && rootProcessId != info.processId) {
        appId = CachedProcessAppUserModelId(scan, rootProcessId);
    }
    info.rootProcessId = rootProcessId;
    info.processPath = rootPath;
    info.appUserModelId = appId;
    info.runtimeKey = MakeRuntimeKey(rootPath, appId);
    return info;
}

static BOOL CALLBACK CollectWindowProcess(HWND hwnd, LPARAM parameter) {
    const bool minimized = hwnd && IsIconic(hwnd) != FALSE;
    if (hwnd == g_hwnd || IsOwnProcessWindow(hwnd) ||
        !activation::hasDockWindow(hwnd) || IsShellSurfaceWindow(hwnd)) return TRUE;
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if ((style & WS_CHILD) != 0) return TRUE;

    const LONG_PTR extendedStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const bool isAppWindow = (extendedStyle & WS_EX_APPWINDOW) != 0;
    const bool isToolWindow = (extendedStyle & WS_EX_TOOLWINDOW) != 0;
    if (isToolWindow && !isAppWindow) return TRUE;

    const std::wstring caption = GetWindowCaption(hwnd);
    if (caption.empty() || caption == L"(Без названия)") return TRUE;
    RECT windowRect{};
    if (!GetWindowRect(hwnd, &windowRect)) return TRUE;
    // GetWindowRect for a minimized window can describe the minimized icon or
    // an off-screen placeholder rather than the restored window dimensions.
    // Apply the minimum-size filter only to non-minimized windows.
    if (!minimized && (windowRect.right - windowRect.left < 120 ||
                       windowRect.bottom - windowRect.top < 80)) return TRUE;

    auto* scan = reinterpret_cast<WindowScan*>(parameter);
    RunningWindowInfo info = ResolveWindowIdentity(hwnd, *scan);
    if (!info.handle || info.runtimeKey.empty()) return TRUE;
    if (IsGraphiteDockIdentity(info.processPath, info.appUserModelId)) return TRUE;
    if (IsWindowsSettingsApplication(hwnd, info.processPath, info.appUserModelId)) return TRUE;
    if (IsDesktopWindowManagerWindow(hwnd, info.processPath)) return TRUE;
    if (IsWindowsInputExperience(info.processPath, info.appUserModelId) ||
        IsWindowsInputExperienceWindowTitle(hwnd)) return TRUE;
    const std::wstring executable = ExecutableFileName(info.processPath);
    const bool explorerIdentity = _wcsicmp(executable.c_str(), L"explorer.exe") == 0 ||
        _wcsicmp(info.appUserModelId.c_str(), L"Microsoft.Windows.Explorer") == 0 ||
        _wcsicmp(info.appUserModelId.c_str(), L"Microsoft.Windows.FileExplorer") == 0;
    if (explorerIdentity && !IsExplorerFileManagerWindow(hwnd)) {
        // Shell desktop surfaces and unnamed Explorer-owned host windows are
        // not File Explorer documents and must never become preview cards.
        return TRUE;
    }
    if (info.processPath.empty() && info.appUserModelId.empty()) return TRUE;
    scan->windows.push_back(std::move(info));
    return TRUE;
}

static std::vector<RunningWindowInfo> CollectRunningWindowSnapshot() {
    diagnostics::countScan();
    WindowScan scan;
    SnapshotProcesses(scan);
    EnumWindows(CollectWindowProcess, reinterpret_cast<LPARAM>(&scan));

    std::unordered_set<HWND> liveWindowHandles;
    liveWindowHandles.reserve(scan.windows.size());
    for (const auto& window : scan.windows) liveWindowHandles.insert(window.handle);
    for (auto it = g_windowAppIdCache.begin(); it != g_windowAppIdCache.end();) {
        if (liveWindowHandles.find(it->first) == liveWindowHandles.end()) {
            it = g_windowAppIdCache.erase(it);
        } else {
            ++it;
        }
    }
    return std::move(scan.windows);
}

static void WindowScanWorkerMain() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninitializeCom = SUCCEEDED(comResult);
    bool firstScan = true;

    for (;;) {
        {
            std::unique_lock<std::mutex> lock(g_windowScanMutex);
            if (!firstScan) {
                g_windowScanCondition.wait_for(lock, std::chrono::milliseconds(performance::scanInterval(g_eventsEnabled)), [] {
                    return g_windowScanWorkerStopping || g_windowScanRequested;
                });
            }
            if (g_windowScanWorkerStopping) break;
            g_windowScanRequested = false;
        }
        firstScan = false;
        if (g_windowScanResultPending.load()) {
            std::unique_lock lock(g_windowScanMutex);
            g_windowScanCondition.wait(lock, [] {
                return g_windowScanWorkerStopping || !g_windowScanResultPending.load();
            });
            if (g_windowScanWorkerStopping) break;
            g_windowScanRequested = false;
        }

        auto* result = new (std::nothrow) WindowScanResult{};
        if (!result) continue;
        result->windows = CollectRunningWindowSnapshot();

        bool expected = false;
        if (!g_windowScanResultPending.compare_exchange_strong(expected, true)) {
            delete result; // A previous snapshot is still waiting for the UI thread.
            continue;
        }

        HWND target = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_windowScanMutex);
            target = g_windowScanTargetWindow;
        }
        if (!target || !PostMessageW(target, kWindowScanReadyMessage, 0,
                                     reinterpret_cast<LPARAM>(result))) {
            g_windowScanResultPending.store(false);
            delete result;
        }
    }

    if (uninitializeCom) CoUninitialize();
}

static void StartWindowScanWorker(HWND targetWindow) {
    std::lock_guard<std::mutex> lock(g_windowScanMutex);
    if (g_windowScanWorkerStarted) return;
    g_windowScanTargetWindow = targetWindow;
    g_windowScanWorkerStopping = false;
    try {
        g_windowScanWorker = std::thread(WindowScanWorkerMain);
        g_windowScanWorkerStarted = true;
    } catch (...) {
        g_windowScanTargetWindow = nullptr;
        g_windowScanWorkerStarted = false;
    }
}

static void StopWindowScanWorker() {
    {
        std::lock_guard<std::mutex> lock(g_windowScanMutex);
        if (!g_windowScanWorkerStarted) return;
        g_windowScanWorkerStopping = true;
    }
    g_windowScanCondition.notify_all();
    if (g_windowScanWorker.joinable()) g_windowScanWorker.join();
    std::lock_guard<std::mutex> lock(g_windowScanMutex);
    g_windowScanTargetWindow = nullptr;
    g_windowScanWorkerStarted = false;
}

static HICON CopyWindowIcon(HWND window) {
    if (!window || !IsWindow(window)) return nullptr;
    HICON icon = nullptr;
    DWORD_PTR messageResult = 0;
    for (WPARAM iconKind : { static_cast<WPARAM>(ICON_BIG),
                             static_cast<WPARAM>(ICON_SMALL2),
                             static_cast<WPARAM>(ICON_SMALL) }) {
        if (SendMessageTimeoutW(window, WM_GETICON, iconKind, 0,
                                SMTO_ABORTIFHUNG | SMTO_BLOCK, 120, &messageResult) &&
            messageResult != 0) {
            icon = reinterpret_cast<HICON>(static_cast<ULONG_PTR>(messageResult));
            break;
        }
    }
    if (!icon) {
        const ULONG_PTR classIcon = GetClassLongPtrW(window, GCLP_HICON);
        if (classIcon != 0) icon = reinterpret_cast<HICON>(classIcon);
    }
    if (!icon) {
        const ULONG_PTR classIconSmall = GetClassLongPtrW(window, GCLP_HICONSM);
        if (classIconSmall != 0) icon = reinterpret_cast<HICON>(classIconSmall);
    }
    return icon ? CopyIcon(icon) : nullptr;
}


static HICON LoadRuntimeWindowIcon(const RuntimeIconTask& task) {
    SHFILEINFOW info{};
    if (!task.displayPath.empty() &&
        SHGetFileInfoW(task.displayPath.c_str(), 0, &info, sizeof(info),
                       SHGFI_ICON | SHGFI_LARGEICON)) {
        return info.hIcon;
    }
    if (!task.processPath.empty() &&
        _wcsicmp(task.displayPath.c_str(), task.processPath.c_str()) != 0 &&
        SHGetFileInfoW(task.processPath.c_str(), 0, &info, sizeof(info),
                       SHGFI_ICON | SHGFI_LARGEICON)) {
        return info.hIcon;
    }
    if (!task.processPath.empty()) {
        HICON executableIcon = nullptr;
        if (ExtractIconExW(task.processPath.c_str(), 0, &executableIcon, nullptr, 1) > 0) {
            return executableIcon;
        }
    }
    if (HICON windowIcon = CopyWindowIcon(task.sourceWindow)) return windowIcon;
    return CopyIcon(LoadIconW(nullptr, IDI_APPLICATION));
}

static void DestroyRuntimeIconResult(RuntimeIconResult* result) noexcept {
    if (!result) return;
    if (result->icon) DestroyIcon(result->icon);
    if (result->highResolutionIcon) DeleteObject(result->highResolutionIcon);
    delete result;
}

static void RuntimeIconWorkerMain() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninitializeCom = SUCCEEDED(comResult);
    Microsoft::WRL::ComPtr<IWICImagingFactory> workerWicFactory;
    if (SUCCEEDED(comResult)) {
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(workerWicFactory.GetAddressOf()));
    }
    for (;;) {
        RuntimeIconTask task;
        {
            std::unique_lock<std::mutex> lock(g_runtimeIconMutex);
            g_runtimeIconCondition.wait(lock, [] {
                return g_runtimeIconWorkerStopping || !g_runtimeIconTasks.empty();
            });
            if (g_runtimeIconWorkerStopping && g_runtimeIconTasks.empty()) break;
            task = std::move(g_runtimeIconTasks.front());
            g_runtimeIconTasks.pop_front();
        }

        auto* result = new (std::nothrow) RuntimeIconResult{};
        if (!result) continue;
        result->itemId = task.itemId;
        result->source=task.themedIconPath;
        // A selected icon pack takes precedence over Shell icons. If its asset
        // is missing or unreadable, keep the original Windows icon as fallback.
        if (!task.themedIconPath.empty()) {
            (void)DecodeImageFileOnWorker(workerWicFactory.Get(), task.themedIconPath,
                                          result->decodedPixels,
                                          result->pixelWidth, result->pixelHeight);
        }
        HBITMAP shellBitmap = nullptr;
        if (result->decodedPixels.empty()) {
            shellBitmap = LoadHighResolutionShellIcon(task.displayPath);
            if (!shellBitmap && !task.processPath.empty() &&
                _wcsicmp(task.displayPath.c_str(), task.processPath.c_str()) != 0) {
                shellBitmap = LoadHighResolutionShellIcon(task.processPath);
            }
            if (shellBitmap && DecodeIconPixelsOnWorker(workerWicFactory.Get(), shellBitmap, nullptr,
                                                         result->decodedPixels,
                                                         result->pixelWidth, result->pixelHeight)) {
                DeleteObject(shellBitmap);
                shellBitmap = nullptr;
            }
            if (shellBitmap) result->highResolutionIcon = shellBitmap;
        }

        // Only request a second icon source if the high-resolution Shell bitmap
        // could not be decoded. Avoid doing two expensive Shell extractions for
        // the same newly discovered application.
        if (result->decodedPixels.empty()) {
            HICON windowIcon = LoadRuntimeWindowIcon(task);
            if (windowIcon && DecodeIconPixelsOnWorker(workerWicFactory.Get(), nullptr, windowIcon,
                                                       result->decodedPixels,
                                                       result->pixelWidth, result->pixelHeight)) {
                DestroyIcon(windowIcon);
                if (result->highResolutionIcon) {
                    DeleteObject(result->highResolutionIcon);
                    result->highResolutionIcon = nullptr;
                }
            } else {
                result->icon = windowIcon;
            }
        }

        HWND target = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_runtimeIconMutex);
            target = g_runtimeIconTargetWindow;
        }
        if (!target || !PostMessageW(target, kRuntimeIconReadyMessage, 0,
                                     reinterpret_cast<LPARAM>(result))) {
            DestroyRuntimeIconResult(result);
        }
    }
    if (uninitializeCom) CoUninitialize();
}

static void StartRuntimeIconWorker(HWND targetWindow) {
    std::lock_guard<std::mutex> lock(g_runtimeIconMutex);
    if (g_runtimeIconWorkerStarted) return;
    g_runtimeIconTargetWindow = targetWindow;
    g_runtimeIconWorkerStopping = false;
    try {
        g_runtimeIconWorker = std::thread(RuntimeIconWorkerMain);
        g_runtimeIconWorkerStarted = true;
    } catch (...) {
        g_runtimeIconTargetWindow = nullptr;
        g_runtimeIconWorkerStarted = false;
    }
}

static void QueueRuntimeIconTask(RuntimeIconTask task) {
    {
        std::lock_guard<std::mutex> lock(g_runtimeIconMutex);
        if (!g_runtimeIconWorkerStarted || g_runtimeIconWorkerStopping) return;
        g_runtimeIconTasks.push_back(std::move(task));
    }
    g_runtimeIconCondition.notify_one();
}

static void StopRuntimeIconWorker() {
    {
        std::lock_guard<std::mutex> lock(g_runtimeIconMutex);
        if (!g_runtimeIconWorkerStarted) return;
        g_runtimeIconWorkerStopping = true;
        g_runtimeIconTasks.clear();
    }
    g_runtimeIconCondition.notify_all();
    if (g_runtimeIconWorker.joinable()) g_runtimeIconWorker.join();
    std::lock_guard<std::mutex> lock(g_runtimeIconMutex);
    g_runtimeIconTargetWindow = nullptr;
    g_runtimeIconWorkerStarted = false;
}

static void LogRuntimeWindowDiscovery(const RunningWindowInfo& window) noexcept {
    try {
        std::error_code error;
        const fs::path directory = g_configRoot / L"diagnostics";
        fs::create_directories(directory, error);
        if (error) return;
        std::ofstream output(directory / L"runtime-windows.log", std::ios::binary | std::ios::app);
        if (!output) return;

        SYSTEMTIME now{};
        GetLocalTime(&now);
        const std::string title = WideToUtf8(GetWindowCaption(window.handle));
        const std::string process = WideToUtf8(window.processPath);
        const std::string appId = WideToUtf8(window.appUserModelId);
        const std::string line =
            "time=" + std::to_string(now.wYear) + "-" + std::to_string(now.wMonth) + "-" +
            std::to_string(now.wDay) + " " + std::to_string(now.wHour) + ":" +
            std::to_string(now.wMinute) + ":" + std::to_string(now.wSecond) +
            " hwnd=0x" + std::to_string(reinterpret_cast<std::uintptr_t>(window.handle)) +
            " pid=" + std::to_string(window.processId) +
            " rootPid=" + std::to_string(window.rootProcessId) +
            " title=\"" + title + "\" process=\"" + process +
            "\" appId=\"" + appId + "\"\r\n";
        output.write(line.data(), static_cast<std::streamsize>(line.size()));
    } catch (...) {
        // Diagnostics must never interfere with normal dock operation.
    }
}

static bool CreateRuntimeDockItem(const RunningWindowInfo& window, DockItem& item) {
    if (window.runtimeKey.empty()) return false;

    const bool hostProcess = _wcsicmp(ExecutableFileName(window.processPath).c_str(),
                                      L"ApplicationFrameHost.exe") == 0 ||
                             _wcsicmp(ExecutableFileName(window.processPath).c_str(),
                                      L"RuntimeBroker.exe") == 0;
    const std::wstring appsFolderPath = window.appUserModelId.empty()
        ? std::wstring{} : std::wstring(kAppsFolderPrefix) + window.appUserModelId;
    std::wstring displayPath = window.processPath;
    if ((displayPath.empty() || hostProcess) && !appsFolderPath.empty()) {
        displayPath = appsFolderPath;
    }
    if (displayPath.empty()) return false;

    item.id = g_nextDockItemId++;
    item.pinned = false;
    item.runtimeKey = window.runtimeKey;
    item.path = displayPath;
    item.processPath = window.processPath;
    item.appUserModelId = window.appUserModelId;
    item.iconAccent = IconAccentForPath(item.processPath.empty() ? item.path : item.processPath);
    const fs::path themedFile = ResolveIconThemeFile(item.path, item.processPath, item.appUserModelId);
    if (!themedFile.empty()) item.themedIconPath = themedFile.wstring();
    item.running = true;
    item.windows.push_back(window.handle);
    item.activeWindow = nullptr;
    item.opacity = 0.0f;

    // Keep creation on the UI thread deliberately cheap. The real Shell icon
    // is loaded asynchronously; this placeholder is replaced when the worker
    // posts kRuntimeIconReadyMessage.
    item.icon = CopyIcon(LoadIconW(nullptr, IDI_APPLICATION));
    item.highResolutionIcon = nullptr;
    if (!item.icon) return false;

    QueueRuntimeIconTask(RuntimeIconTask{
        item.id, displayPath, window.processPath, window.handle, item.themedIconPath
    });
    LogRuntimeWindowDiscovery(window);
    return true;
}

static bool ApplyRunningState(std::vector<RunningWindowInfo> windows) {
    // A snapshot can have been taken before the close command was processed.
    std::erase_if(windows, [](const RunningWindowInfo& info) {
        DWORD pid = 0;
        return !activation::hasDockWindow(info.handle) ||
               !GetWindowThreadProcessId(info.handle, &pid) || pid != info.processId;
    });
    g_windowIdentityByHandle.clear();
    g_windowIdentityByHandle.reserve(windows.size());
    for (const auto& window : windows) {
        g_windowIdentityByHandle.emplace(window.handle, window);
        if(taskbar::enabled()) {
            tray::remember(window.handle,window.processId);
            if(window.rootProcessId!=window.processId) tray::remember(window.handle,window.rootProcessId);
        }
    }

    HWND foreground = GetForegroundWindow();
    HWND foregroundRoot = foreground ? GetAncestor(foreground, GA_ROOT) : nullptr;
    if (!foregroundRoot) foregroundRoot = foreground;
    DWORD foregroundProcessId = 0;
    if (foreground) GetWindowThreadProcessId(foreground, &foregroundProcessId);

    bool changed = false;
    bool layoutChanged = false;
    std::unordered_map<std::wstring, std::vector<RunningWindowInfo>> transientGroups;

    std::unordered_set<HWND> pinnedWindows;
    pinnedWindows.reserve(windows.size());
    // First assign each window to every matching pinned shortcut. The path is
    // normalized to the owning application process before matching, so helper
    // windows are attributed to Steam.exe / Firefox.exe rather than their
    // short-lived renderer executable whenever the process tree proves it.
    for (auto& item : g_items) {
        if (!item.pinned || item.fixedPosition) continue;
        std::vector<HWND> matchingWindows;
        matchingWindows.reserve(4);
        HWND foregroundWindow = nullptr;
        const HWND previousPreferredWindow = item.activeWindow;
        for (const auto& window : windows) {
            if (!RuntimeIdentityMatchesDockItem(item, window.processPath,
                                                window.appUserModelId, window.runtimeKey)) continue;
            pinnedWindows.insert(window.handle);
            matchingWindows.push_back(window.handle);
            if (window.handle == foreground || window.handle == foregroundRoot) {
                foregroundWindow = window.handle;
            }
        }
        if (!foregroundWindow && foregroundProcessId != 0) {
            for (const auto& window : windows) {
                if (window.processId == foregroundProcessId && !window.runtimeKey.starts_with(L"APPID:") &&
                    std::find(matchingWindows.begin(), matchingWindows.end(), window.handle) != matchingWindows.end()) {
                    foregroundWindow = window.handle;
                    break;
                }
            }
        }
        // Keep a useful restore target while the application is minimized or
        // merely not foreground. The separate `active` flag still controls the
        // active-window highlight; `activeWindow` remains the last-used HWND.
        HWND preferredWindow = foregroundWindow;
        if (!preferredWindow && previousPreferredWindow &&
            std::find(matchingWindows.begin(), matchingWindows.end(), previousPreferredWindow) != matchingWindows.end()) {
            preferredWindow = previousPreferredWindow;
        }
        if (!preferredWindow) {
            const auto minimizedWindow = std::find_if(matchingWindows.begin(), matchingWindows.end(),
                [](HWND window) { return IsWindow(window) && IsIconic(window); });
            if (minimizedWindow != matchingWindows.end()) preferredWindow = *minimizedWindow;
        }
        if (!preferredWindow && !matchingWindows.empty()) preferredWindow = matchingWindows.front();

        const bool running = !matchingWindows.empty();
        const bool active = foregroundWindow != nullptr;
        if (item.running != running || item.active != active ||
            item.windows != matchingWindows || item.activeWindow != preferredWindow) {
            changed = true;
        }
        item.running = running;
        item.active = active;
        item.windows = std::move(matchingWindows);
        item.activeWindow = preferredWindow;
        // A tray app can hide its frame between scans. Keep its last verified
        // identity separate from visible windows and live previews.
        if (preferredWindow) {
            item.retryActivationAt = 0;
            item.lastMainWindow = preferredWindow;
            item.lastMainPid = g_windowIdentityByHandle.at(preferredWindow).processId;
        }
    }

    // Anything not represented by a pinned shortcut becomes a temporary dock
    // item. AUMID is the preferred group key; classic applications group by
    // their resolved root executable path.
    for (const auto& window : windows) {
        if (!pinnedWindows.contains(window.handle)) {
            transientGroups[window.runtimeKey].push_back(window);
        }
    }

    std::unordered_set<std::wstring> representedGroups;
    for (auto& item : g_items) {
        if (item.pinned || item.fixedPosition) continue;
        const auto group = transientGroups.find(item.runtimeKey);
        if (group == transientGroups.end() || representedGroups.contains(item.runtimeKey)) {
            if (!item.removing) {
                item.windows.clear();
                item.activeWindow = nullptr;
                item.running = false;
                item.active = false;
                item.removing = true;
                changed = true;
                layoutChanged = true;
            }
            continue;
        }

        representedGroups.insert(item.runtimeKey);
        std::vector<HWND> matchingWindows;
        matchingWindows.reserve(group->second.size());
        HWND foregroundWindow = nullptr;
        const HWND previousPreferredWindow = item.activeWindow;
        for (const auto& window : group->second) {
            matchingWindows.push_back(window.handle);
            if (window.handle == foreground || window.handle == foregroundRoot) {
                foregroundWindow = window.handle;
            }
        }
        if (!foregroundWindow && foregroundProcessId != 0) {
            for (const auto& window : group->second) {
                if (window.processId == foregroundProcessId && !window.runtimeKey.starts_with(L"APPID:")) {
                    foregroundWindow = window.handle;
                    break;
                }
            }
        }
        HWND preferredWindow = foregroundWindow;
        if (!preferredWindow && previousPreferredWindow &&
            std::find(matchingWindows.begin(), matchingWindows.end(), previousPreferredWindow) != matchingWindows.end()) {
            preferredWindow = previousPreferredWindow;
        }
        if (!preferredWindow) {
            const auto minimizedWindow = std::find_if(matchingWindows.begin(), matchingWindows.end(),
                [](HWND window) { return IsWindow(window) && IsIconic(window); });
            if (minimizedWindow != matchingWindows.end()) preferredWindow = *minimizedWindow;
        }
        if (!preferredWindow && !matchingWindows.empty()) preferredWindow = matchingWindows.front();

        const bool wasRemoving = item.removing;
        if (item.removing) {
            item.removing = false;
            layoutChanged = true;
        }
        const bool running = !matchingWindows.empty();
        const bool active = foregroundWindow != nullptr;
        if (wasRemoving || item.running != running || item.active != active ||
            item.windows != matchingWindows || item.activeWindow != preferredWindow) {
            changed = true;
        }
        item.running = running;
        item.active = active;
        item.windows = std::move(matchingWindows);
        item.activeWindow = preferredWindow;
    }

    for (const auto& [runtimeKey, groupWindows] : transientGroups) {
        if (representedGroups.find(runtimeKey) != representedGroups.end() || groupWindows.empty()) continue;
        DockItem item{};
        if (!CreateRuntimeDockItem(groupWindows.front(), item)) continue;

        item.windows.clear();
        item.windows.reserve(groupWindows.size());
        for (const auto& window : groupWindows) {
            item.windows.push_back(window.handle);
            if (window.handle == foreground || window.handle == foregroundRoot) {
                item.activeWindow = window.handle;
            }
        }
        if (!item.activeWindow && foregroundProcessId != 0) {
            for (const auto& window : groupWindows) {
                if (window.processId == foregroundProcessId && !window.runtimeKey.starts_with(L"APPID:")) {
                    item.activeWindow = window.handle;
                    break;
                }
            }
        }
        if (!item.activeWindow) {
            const auto minimizedWindow = std::find_if(item.windows.begin(), item.windows.end(),
                [](HWND window) { return IsWindow(window) && IsIconic(window); });
            if (minimizedWindow != item.windows.end()) item.activeWindow = *minimizedWindow;
        }
        if (!item.activeWindow && !item.windows.empty()) item.activeWindow = item.windows.front();
        item.active = std::find(item.windows.begin(), item.windows.end(), foreground) != item.windows.end() ||
                      std::find(item.windows.begin(), item.windows.end(), foregroundRoot) != item.windows.end();
        g_items.push_back(std::move(item));
        representedGroups.insert(runtimeKey);
        changed = true;
        layoutChanged = true;
    }

    if (changed && g_hwnd) {
        if (layoutChanged) LayoutWindow();
        if (std::any_of(g_items.begin(), g_items.end(), [](const DockItem& item) {
                return !item.pinned && !item.removing && item.opacity < 0.999f;
            })) {
            StartAnimation(g_hwnd);
        }
    }
    return changed;
}

static bool RefreshRunningState() {
    // Recovery timers also call here. Never race the worker's metadata caches.
    if (g_windowScanWorkerStarted || g_dragItemId || g_dragging || g_pressedIndex >= 0) return false;
    return ApplyRunningState(CollectRunningWindowSnapshot());
}

static bool ActivateDockItemWindow(DockItem& item) {
    PruneItemWindows(item);
    if (item.windows.empty()) return false;

    HWND foreground = GetForegroundWindow();
    HWND foregroundRoot = foreground ? GetAncestor(foreground, GA_ROOT) : nullptr;
    if (!foregroundRoot) foregroundRoot = foreground;

    auto current = std::find(item.windows.begin(), item.windows.end(), foreground);
    if (current == item.windows.end()) {
        current = std::find(item.windows.begin(), item.windows.end(), foregroundRoot);
    }
    if (current == item.windows.end() && item.active && item.activeWindow) {
        const auto activeIdentity = g_windowIdentityByHandle.find(item.activeWindow);
        DWORD foregroundProcessId = 0;
        if (foreground) GetWindowThreadProcessId(foreground, &foregroundProcessId);
        if (activeIdentity != g_windowIdentityByHandle.end() && foregroundProcessId != 0 &&
            activeIdentity->second.processId == foregroundProcessId &&
            !activeIdentity->second.runtimeKey.starts_with(L"APPID:")) {
            current = std::find(item.windows.begin(), item.windows.end(), item.activeWindow);
        }
    }
    if (current != item.windows.end()) {
        // One active instance behaves like a normal dock toggle: click to minimize.
        // With several instances, clicking again cycles to the next window.
        if (item.windows.size() == 1) {
            // Minimize the existing window but keep its HWND as the preferred
            // restore target. The scanner also retains iconic windows, so the
            // next click restores this instance rather than launching a new one.
            item.activeWindow = *current;
            ShowWindowAsync(*current, SW_MINIMIZE);
            item.active = false;
            return true;
        }
        return CycleDockItemWindow(item, 1);
    }

    // When the application is not foreground, restore the most recently active
    // tracked instance when possible; otherwise use the first window in z-order.
    HWND target = item.activeWindow;
    if (!target || std::find(item.windows.begin(), item.windows.end(), target) == item.windows.end()) {
        target = nullptr;
    }
    // If the last-active target has disappeared, restore a minimized instance
    // before considering any other window. This is especially important for
    // browsers that keep helper processes alive after minimizing their window.
    if (!target) {
        const auto minimizedWindow = std::find_if(item.windows.begin(), item.windows.end(),
            [](HWND window) { return IsWindow(window) && IsIconic(window); });
        if (minimizedWindow != item.windows.end()) target = *minimizedWindow;
    }
    if (!target && !item.windows.empty()) target = item.windows.front();
    return target && ActivateWindowForItem(item, target);
}

static void ApplyJellyMomentumImpulse(std::uint64_t itemId, float multiplier) noexcept;

static std::pair<float, float> SpringParameters(int durationMilliseconds, float dampingRatio) {
    const float duration = std::clamp(static_cast<float>(durationMilliseconds) / 1000.0f, 0.12f, 2.5f);
    constexpr float twoPi = 6.28318530718f;
    const float angularFrequency = twoPi / duration;
    const float stiffness = angularFrequency * angularFrequency;
    const float damping = 2.0f * std::clamp(dampingRatio, 0.35f, 1.15f) * angularFrequency;
    return { stiffness, damping };
}

static bool UpdateAnimation() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    float deltaSeconds = 1.0f / 60.0f;
    if (g_lastAnimationCounter.QuadPart != 0 && g_animationFrequency.QuadPart > 0) {
        deltaSeconds = static_cast<float>(
            static_cast<double>(now.QuadPart - g_lastAnimationCounter.QuadPart) /
            static_cast<double>(g_animationFrequency.QuadPart));
    }
    g_lastAnimationCounter = now;
    deltaSeconds = std::clamp(deltaSeconds, 0.001f, 0.05f);

    bool animating = g_menuMotion.advance(deltaSeconds);
    bool removedAny = false;
    bool removedPinnedAny = false;
    const float iconSize = static_cast<float>(CurrentIconSizePx());
    // While the dock is sliding away, release magnification faster than the
    // panel itself moves. This prevents a previously hovered icon from staying
    // enlarged and protruding below the screen edge after auto-hide begins.
    const bool dockIsHiding = g_dockVisibilityTargetProgress >= 0.5f ||
                              g_dockVisibilityProgress > 0.001f;
    const hover::Frame hoverFrame(g_behavior.hoverOptions,g_theme.slideTime,dockIsHiding,deltaSeconds);
    const bool hovering=g_mouseInside && !g_dragging && !g_dockVisibilityAnimating &&
        !dockIsHiding && g_behavior.hoverOptions.enabled();
    if(hoverFrame.advance(g_spot,hovering,static_cast<float>(g_mouseX))) animating=true;
    const motion::Spring pressSpring(g_theme.clickTime, .87f, deltaSeconds);
    const motion::Spring bounceSpring(g_theme.launchBounceTime, .57f, deltaSeconds);
    const motion::Spring fadeSpring(g_theme.fadeTime, 1.f, deltaSeconds);
    const motion::Spring moveSpring(std::clamp(g_theme.itemMoveTime, 160, 400), .81f, deltaSeconds);
    // A lower damping ratio at higher inertia values lets the icon visibly
    // overshoot and wobble instead of simply easing back like a rigid scale.
    const float inertia = static_cast<float>(g_behavior.jellyInertiaPercent) / 100.0f;
    const float jellyDampingRatio = .86f - inertia * .46f;
    const motion::Spring jellySpring(390, jellyDampingRatio, deltaSeconds);
    // Keep a short, filtered momentum tail. The spring handles the visible
    // follow-through after the pointer stops or the mouse button is released.
    const float dragVelocityDecay = std::exp(-5.0f * deltaSeconds);
    g_dragVelocityX *= dragVelocityDecay;
    g_dragVelocityY *= dragVelocityDecay;
    const float currentDragSpeed = std::sqrt(g_dragVelocityX * g_dragVelocityX +
                                             g_dragVelocityY * g_dragVelocityY);
    if (g_dragging && g_behavior.jellyEnabled) {
        if (!g_dragStopImpulseApplied && g_previousDragSpeed > ScalePx(240.0f) &&
            currentDragSpeed < g_previousDragSpeed * 0.52f) {
            // A sharp deceleration should make the icon continue moving for a
            // moment, then rebound. This is separate from the release impulse.
            ApplyJellyMomentumImpulse(g_dragItemId, 0.70f);
            g_dragStopImpulseApplied = true;
        } else if (currentDragSpeed > ScalePx(180.0f) && currentDragSpeed >= g_previousDragSpeed) {
            g_dragStopImpulseApplied = false;
        }
        // Compare with a short peak envelope, not just the preceding frame.
        // At an 8 ms cadence a real stop is distributed over several samples.
        g_previousDragSpeed = std::max(currentDragSpeed, g_previousDragSpeed * std::exp(-10.f * deltaSeconds));
    } else {
        g_previousDragSpeed = 0.0f;
    }
    for (std::size_t i = 0; i < g_items.size();) {
        DockItem& item = g_items[i];

        if (!item.running || item.removing) {
            item.indicatorProgress = 0.0f;
        } else if (item.indicatorProgress < 1.0f) {
            item.indicatorProgress = std::min(1.0f, item.indicatorProgress + deltaSeconds / 0.14f);
            if (item.indicatorProgress < 1.0f) animating = true;
        }

        float zoomTarget = item.removing ? 0.82f : 1.0f;
        const bool over=hovering && !item.removing && item.hit.right>item.hit.left;
        float slots=0.f;
        if(over) {
            const int center=IsVerticalDock() ? (item.hit.top+item.hit.bottom)/2 :
                                               (item.hit.left+item.hit.right)/2;
            slots=static_cast<float>(g_mouseX-center+item.visualShift)/(iconSize+CurrentItemGap());
        }
        if(hoverFrame.advance(item.hoverState,over,slots,zoomTarget)) animating=true;

        const float pressTarget = (!item.removing && static_cast<int>(i) == g_pressedIndex) ? 0.92f : 1.0f;
        const float opacityTarget = item.removing ? 0.0f : 1.0f;
        float jellyTargetX = 1.0f;
        float jellyTargetY = 1.0f;
        float jellyTargetShear = 0.0f;
        if (g_behavior.jellyEnabled && g_dragging && g_dragItemId == item.id) {
            const float speed = std::sqrt(g_dragVelocityX * g_dragVelocityX +
                                          g_dragVelocityY * g_dragVelocityY);
            const float referenceSpeed = std::max(1.0f, static_cast<float>(ScalePx(650.0f)));
            const float normalizedSpeed = std::clamp(speed / referenceSpeed, 0.0f, 1.35f);
            const float strength = static_cast<float>(g_behavior.jellyStrengthPercent) / 100.0f;
            // The deformation follows the actual pointer vector, not just the
            // dock orientation. This creates a diagonal stretch when the user
            // drags at an angle and a clear long/short axis during normal drags.
            const float motion = SmootherStep(std::clamp((normalizedSpeed - 0.005f) / 0.16f,
                                                         0.0f, 1.0f));
            const float stretch = strength * motion * (0.065f + 0.135f * normalizedSpeed);
            const float squash = strength * motion * (0.045f + 0.085f * normalizedSpeed);
            const float directionX = speed > ScalePx(18.0f)
                ? g_dragVelocityX / speed : g_dragDirectionX;
            const float directionY = speed > ScalePx(18.0f)
                ? g_dragVelocityY / speed : g_dragDirectionY;
            const float xx = directionX * directionX;
            const float yy = directionY * directionY;
            const float xy = directionX * directionY;
            // Symmetric 2D stretch matrix: elongate along the movement vector
            // and compress its perpendicular axis. The off-diagonal term is
            // what gives diagonal movement a soft, elastic lean.
            jellyTargetX = 1.0f + stretch * xx - squash * yy;
            jellyTargetY = 1.0f + stretch * yy - squash * xx;
            jellyTargetShear = (stretch + squash) * xy;
        }
        if (hoverFrame.spring.advance(item.zoom, item.zoomVelocity, zoomTarget)) animating = true;
        if (pressSpring.advance(item.pressScale, item.pressVelocity, pressTarget)) animating = true;
        if (jellySpring.advance(item.jellyScaleX, item.jellyVelocityX, jellyTargetX)) animating = true;
        if (jellySpring.advance(item.jellyScaleY, item.jellyVelocityY, jellyTargetY)) animating = true;
        if (jellySpring.advance(item.jellyShear, item.jellyShearVelocity, jellyTargetShear)) animating = true;
        if (bounceSpring.advance(item.bounceOffset, item.bounceVelocity, 0.0f)) animating = true;
        const bool opacityAnimating = fadeSpring.advance(item.opacity, item.opacityVelocity, opacityTarget);
        if (opacityAnimating) animating = true;
        if (!(g_dragging && g_dragItemId == item.id) &&
            moveSpring.advance(item.xOffset, item.xVelocity, 0.0f)) animating = true;

        if (item.removing && (g_pressedIndex >= 0 || g_dragging)) {
            // Keep the animation timer alive until mouse capture ends; otherwise
            // a fading item could remain in the vector after an outside click.
            animating = true;
        }
        if (item.removing && !opacityAnimating && item.opacity <= 0.002f &&
            g_pressedIndex < 0 && !g_dragging) {
            if (item.icon) DestroyIcon(item.icon);
            if (item.highResolutionIcon) DeleteObject(item.highResolutionIcon);
            removedPinnedAny = removedPinnedAny || item.pinned;
            g_items.erase(g_items.begin() + static_cast<std::ptrdiff_t>(i));
            removedAny = true;
            continue;
        }
        ++i;
    }
    if (removedAny) {
        settingsui::refreshPreview(g_settingsHwnd);
        if (removedPinnedAny && !SaveAllItems()) ShowSaveFailure(g_hwnd);
        LayoutWindow();
    }
    return animating;
}

static int HitTestItem(POINT point) {
    int best = -1;
    long distance = std::numeric_limits<long>::max();
    for (std::size_t i = 0; i < g_items.size(); ++i) {
        const auto& item = g_items[i];
        if (item.removing || item.opacity < .15f || !PtInRect(&item.hit, point)) continue;
        const long delta = IsVerticalDock() ? point.y - (item.hit.top + item.hit.bottom) / 2
                                           : point.x - (item.hit.left + item.hit.right) / 2;
        if (std::abs(delta) <= distance) {
            best = static_cast<int>(i);
            distance = std::abs(delta);
        }
    }
    return best;
}

static int PinnedItemCount() noexcept {
    int count = 0;
    for (const DockItem& item : g_items) {
        if (!item.pinned) break; // Pinned entries are kept before transient ones.
        ++count;
    }
    return count;
}

static int DockSectionDividerGap(int iconSize, int pinnedCount, int itemCount) noexcept {
    return pinnedCount > 0 && pinnedCount < itemCount ? g_style.gap(iconSize) : 0;
}

static int CurrentDockSectionDividerGap() noexcept {
    return DockSectionDividerGap(CurrentIconSizePx(), PinnedItemCount(),
                                 static_cast<int>(g_items.size()));
}

static std::vector<std::pair<std::uint64_t, int>> CaptureDockItemIndices() {
    std::vector<std::pair<std::uint64_t, int>> positions;
    positions.reserve(g_items.size());
    for (std::size_t i = 0; i < g_items.size(); ++i) {
        positions.emplace_back(g_items[i].id, static_cast<int>(i));
    }
    return positions;
}

static void PreserveDockPositionsAfterMembershipChange(
    const std::vector<std::pair<std::uint64_t, int>>& oldPositions,
    int oldPinnedCount, int oldDividerGap, float slotWidth) {
    const int newPinnedCount = PinnedItemCount();
    const int newDividerGap = CurrentDockSectionDividerGap();
    for (std::size_t newIndex = 0; newIndex < g_items.size(); ++newIndex) {
        DockItem& item = g_items[newIndex];
        const auto old = std::find_if(oldPositions.begin(), oldPositions.end(), [&item](const auto& entry) {
            return entry.first == item.id;
        });
        if (old == oldPositions.end()) continue;
        const int oldIndex = old->second;
        const float oldDividerOffset = oldIndex >= oldPinnedCount ? static_cast<float>(oldDividerGap) : 0.0f;
        const float newDividerOffset = static_cast<int>(newIndex) >= newPinnedCount
            ? static_cast<float>(newDividerGap) : 0.0f;
        const float oldPosition = static_cast<float>(oldIndex) * slotWidth + oldDividerOffset;
        const float newPosition = static_cast<float>(newIndex) * slotWidth + newDividerOffset;
        item.xOffset += oldPosition - newPosition;
    }
}

static dock::Slots DragSlots() noexcept {
    // The Windows button anchors slot zero. Subtract the hover displacement.
    const RECT hit = g_items.empty() ? RECT{} : g_items.front().hit;
    const int center = IsVerticalDock() ? (hit.top + hit.bottom)/2 : (hit.left + hit.right)/2;
    const int origin = center - (g_items.empty() ? 0 : g_items.front().visualShift);
    return {origin, CurrentIconSizePx() + CurrentItemGap(), PinnedItemCount(),
            static_cast<int>(g_items.size()), CurrentDockSectionDividerGap()};
}

static int DragTargetIndexFromAxis(int axis) noexcept {
    const auto slots = DragSlots();
    return slots.nearest(axis, 1, slots.pinned - 1);
}

static int PinTargetIndexFromAxis(int axis) noexcept {
    const auto slots = DragSlots();
    return slots.nearest(axis, 1, slots.pinned);
}

static int DragTransientTargetIndexFromAxis(int axis) noexcept {
    const auto slots = DragSlots();
    return slots.nearest(axis, slots.pinned, slots.count - 1);
}

static bool IsPointerInPinnedSection(int axis) noexcept {
    return DragSlots().overPins(axis);
}

static int CurrentDraggedItemIndex() noexcept {
    if (g_dragItemId == 0) return -1;
    if (g_dragIndex >= 0 && g_dragIndex < static_cast<int>(g_items.size()) &&
        g_items[static_cast<std::size_t>(g_dragIndex)].id == g_dragItemId) {
        return g_dragIndex;
    }
    const auto found = std::find_if(g_items.begin(), g_items.end(), [](const DockItem& item) {
        return item.id == g_dragItemId;
    });
    if (found == g_items.end()) return -1;
    g_dragIndex = static_cast<int>(std::distance(g_items.begin(), found));
    return g_dragIndex;
}

static void ReorderItem(int from, int to) {
    if (from < 0 || to < 0 || from == to ||
        from >= static_cast<int>(g_items.size()) || to >= static_cast<int>(g_items.size()) ||
        from >= PinnedItemCount() || to >= PinnedItemCount() ||
        !g_items[static_cast<std::size_t>(from)].pinned ||
        !g_items[static_cast<std::size_t>(to)].pinned ||
        g_items[static_cast<std::size_t>(from)].fixedPosition ||
        g_items[static_cast<std::size_t>(to)].fixedPosition ||
        g_items[static_cast<std::size_t>(from)].removing ||
        g_items[static_cast<std::size_t>(to)].removing) return;

    const float slotWidth = static_cast<float>(CurrentIconSizePx() + CurrentItemGap());
    if (from < to) {
        std::rotate(g_items.begin() + from, g_items.begin() + from + 1, g_items.begin() + to + 1);
        for (int newIndex = from; newIndex <= to; ++newIndex) {
            const int oldIndex = (newIndex == to) ? from : newIndex + 1;
            DockItem& moved = g_items[static_cast<std::size_t>(newIndex)];
            // std::rotate moves the previous offset together with its item, so
            // no temporary per-drag offset vector is needed.
            moved.xOffset = static_cast<float>(oldIndex) * slotWidth + moved.xOffset -
                            static_cast<float>(newIndex) * slotWidth;
        }
    } else {
        std::rotate(g_items.begin() + to, g_items.begin() + from, g_items.begin() + from + 1);
        for (int newIndex = to; newIndex <= from; ++newIndex) {
            const int oldIndex = (newIndex == to) ? from : newIndex - 1;
            DockItem& moved = g_items[static_cast<std::size_t>(newIndex)];
            moved.xOffset = static_cast<float>(oldIndex) * slotWidth + moved.xOffset -
                            static_cast<float>(newIndex) * slotWidth;
        }
    }
    g_dragIndex = to;
    StartAnimation(g_hwnd);
}

static void ReorderTransientItem(int from, int to) {
    const int pinnedCount = PinnedItemCount();
    if (from < pinnedCount || to < pinnedCount || from == to ||
        from < 0 || to < 0 || from >= static_cast<int>(g_items.size()) ||
        to >= static_cast<int>(g_items.size()) ||
        g_items[static_cast<std::size_t>(from)].pinned ||
        g_items[static_cast<std::size_t>(to)].pinned ||
        g_items[static_cast<std::size_t>(from)].removing ||
        g_items[static_cast<std::size_t>(to)].removing) return;

    const float slotWidth = static_cast<float>(CurrentIconSizePx() + CurrentItemGap());
    if (from < to) {
        std::rotate(g_items.begin() + from, g_items.begin() + from + 1, g_items.begin() + to + 1);
        for (int newIndex = from; newIndex <= to; ++newIndex) {
            const int oldIndex = (newIndex == to) ? from : newIndex + 1;
            DockItem& moved = g_items[static_cast<std::size_t>(newIndex)];
            moved.xOffset += static_cast<float>(oldIndex - newIndex) * slotWidth;
        }
    } else {
        std::rotate(g_items.begin() + to, g_items.begin() + from, g_items.begin() + from + 1);
        for (int newIndex = to; newIndex <= from; ++newIndex) {
            const int oldIndex = (newIndex == to) ? from : newIndex - 1;
            DockItem& moved = g_items[static_cast<std::size_t>(newIndex)];
            moved.xOffset += static_cast<float>(oldIndex - newIndex) * slotWidth;
        }
    }
    g_dragIndex = to;
    StartAnimation(g_hwnd);
}

// Menu and drag removal use the same transition. Keep the existing icon
// and its windows alive when a running shortcut becomes a temporary item.
static void UnpinItemAt(int from) {
    const int oldPins = PinnedItemCount();
    const int oldGap = CurrentDockSectionDividerGap();
    const auto positions = CaptureDockItemIndices();
    auto& source = g_items[static_cast<std::size_t>(from)];
    PruneItemWindows(source);
    DockItem moved = std::move(source);
    g_items.erase(g_items.begin() + from);
    moved.pinned = false;
    moved.removing = moved.windows.empty();
    if (!moved.removing) {
        const auto identity = g_windowIdentityByHandle.find(moved.windows.front());
        if (identity != g_windowIdentityByHandle.end()) moved.runtimeKey = identity->second.runtimeKey;
    }
    g_items.insert(g_items.begin() + oldPins - 1, std::move(moved));
    PreserveDockPositionsAfterMembershipChange(positions, oldPins, oldGap,
        static_cast<float>(CurrentIconSizePx() + CurrentItemGap()));
}

static bool CanPinRuntimeItem(const DockItem& item) {
    if (item.pinned || item.fixedPosition || item.removing) return false;
    if (IsAppsFolderPath(item.path)) return !item.appUserModelId.empty();

    const std::wstring sourceExecutable = LowercaseIdentity(ExecutableFileName(
        item.processPath.empty() ? item.path : item.processPath));
    // Never persist the shared Windows UWP broker as though it were the app.
    // Packaged windows must use the AppsFolder identity created by the scanner.
    if (sourceExecutable == L"applicationframehost.exe" ||
        sourceExecutable == L"runtimebroker.exe") return false;

    const fs::path path(item.path);
    if (!path.is_absolute() || !IsSupportedApplicationPath(path)) return false;
    const DWORD attributes = GetFileAttributesW(item.path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static bool PinRuntimeItemAt(int from, int to) {
    const int pinnedCount = PinnedItemCount();
    if (from < pinnedCount || from >= static_cast<int>(g_items.size()) ||
        !CanPinRuntimeItem(g_items[static_cast<std::size_t>(from)])) return false;

    const int firstMovableIndex = !g_items.empty() && g_items.front().fixedPosition ? 1 : 0;
    const int target = std::clamp(to, firstMovableIndex, pinnedCount);
    const float slotWidth = static_cast<float>(CurrentIconSizePx() + CurrentItemGap());
    const int oldDividerGap = CurrentDockSectionDividerGap();
    const auto oldPositions = CaptureDockItemIndices();
    DockItem pinnedItem = std::move(g_items[static_cast<std::size_t>(from)]);
    g_items.erase(g_items.begin() + from);
    pinnedItem.pinned = true;
    if (const auto it = g_windowIdentityByHandle.find(pinnedItem.activeWindow);
        it != g_windowIdentityByHandle.end()) {
        pinnedItem.lastMainWindow = it->first;
        pinnedItem.lastMainPid = it->second.processId;
    }
    pinnedItem.removing = false;

    const auto insertion = g_items.begin() + std::min(target, static_cast<int>(g_items.size()));
    g_items.insert(insertion, std::move(pinnedItem));
    PreserveDockPositionsAfterMembershipChange(oldPositions, pinnedCount, oldDividerGap, slotWidth);
    if (g_dragging) g_dragIndex = target;
    LayoutWindow();
    StartAnimation(g_hwnd);
    return true;
}

// Track pointer momentum independently from the reorder target. A low-pass
// velocity estimate drives a restrained squash/stretch response on the item
// being dragged; it is deliberately not tied to mouse polling frequency.
static void ResetDragMotionTracking() noexcept {
    g_lastDragSamplePoint = POINT{};
    g_lastDragSampleAt = 0;
    g_dragVelocityX = 0.0f;
    g_dragVelocityY = 0.0f;
    g_dragDirectionX = IsVerticalDock() ? 0.0f : 1.0f;
    g_dragDirectionY = IsVerticalDock() ? 1.0f : 0.0f;
    g_previousDragSpeed = 0.0f;
    g_dragStopImpulseApplied = false;
}

static void UpdateDragMotionTracking(const POINT& point) noexcept {
    const ULONGLONG now = GetTickCount64();
    if (g_lastDragSampleAt != 0 && now > g_lastDragSampleAt) {
        const ULONGLONG elapsedMs = now - g_lastDragSampleAt;
        if (elapsedMs <= 250) {
            const float seconds = static_cast<float>(elapsedMs) / 1000.0f;
            const float rawX = std::clamp(
                static_cast<float>(point.x - g_lastDragSamplePoint.x) / seconds, -6000.0f, 6000.0f);
            const float rawY = std::clamp(
                static_cast<float>(point.y - g_lastDragSamplePoint.y) / seconds, -6000.0f, 6000.0f);
            const float filter = 1.f - std::exp(-seconds / .019f);
            g_dragVelocityX += (rawX - g_dragVelocityX) * filter;
            g_dragVelocityY += (rawY - g_dragVelocityY) * filter;
            const float filteredSpeed = std::sqrt(g_dragVelocityX * g_dragVelocityX +
                                                  g_dragVelocityY * g_dragVelocityY);
            if (filteredSpeed > ScalePx(22.0f)) {
                g_dragDirectionX = g_dragVelocityX / filteredSpeed;
                g_dragDirectionY = g_dragVelocityY / filteredSpeed;
            }
        } else {
            g_dragVelocityX = 0.0f;
            g_dragVelocityY = 0.0f;
        }
    } else if (g_lastDragSampleAt != 0) {
        // Keep the displacement for the next tick.
        return;
    }
    g_lastDragSamplePoint = point;
    g_lastDragSampleAt = now;
}

static void ApplyJellyMomentumImpulse(std::uint64_t itemId, float multiplier) noexcept {
    if (!g_behavior.jellyEnabled || itemId == 0) return;
    const auto found = std::find_if(g_items.begin(), g_items.end(), [itemId](const DockItem& item) {
        return item.id == itemId;
    });
    if (found == g_items.end()) return;

    const float speed = std::sqrt(g_dragVelocityX * g_dragVelocityX +
                                  g_dragVelocityY * g_dragVelocityY);
    const float referenceSpeed = std::max(1.0f, static_cast<float>(ScalePx(650.0f)));
    const float normalizedSpeed = std::clamp(speed / referenceSpeed, 0.0f, 1.35f);
    const float strength = static_cast<float>(g_behavior.jellyStrengthPercent) / 100.0f;
    // Velocity is expressed in scale-units/second. The larger kick is
    // intentional: it carries visible momentum into the under-damped spring.
    const float inertia = g_behavior.jellyInertiaPercent * .01f;
    const float impulse = strength * multiplier * (1.2f + 5.2f * normalizedSpeed) * (.6f + inertia);
    const float ux = g_dragDirectionX;
    const float uy = g_dragDirectionY;
    constexpr float perpendicularCompression = 0.62f;

    found->jellyVelocityX += impulse * (ux * ux - perpendicularCompression * uy * uy);
    found->jellyVelocityY += impulse * (uy * uy - perpendicularCompression * ux * ux);
    found->jellyShearVelocity += impulse * (1.0f + perpendicularCompression) * ux * uy;
}

static void ApplyJellyReleaseImpulse(std::uint64_t itemId) noexcept {
    // Release gets a full follow-through; deceleration while still dragging
    // gets a smaller kick from UpdateAnimation().
    ApplyJellyMomentumImpulse(itemId, 1.0f);
}

static bool IsDragReleasedOutsideDock(const POINT& screenPoint) noexcept {
    RECT dropArea = g_dockVisualRect;
    // Give the user a forgiving grab/drop margin so the icon does not detach
    // when the cursor slips just outside the rendered background by a pixel.
    const int margin = std::max(ScalePx(34.0f), ScalePx(static_cast<float>(g_behavior.iconSize) * 0.45f));
    InflateRect(&dropArea, margin, margin);
    return !PtInRect(&dropArea, screenPoint);
}

// Re-evaluate the drag target from a stable cursor/icon relationship. This
// helper is used both by WM_MOUSEMOVE and the frame pump, so coalesced mouse
// messages cannot leave a drag stuck between slots.
static bool UpdateDragTargetFromPoint(const POINT& point) {
    if (!g_dragging || g_dragItemId == 0) return false;
    const int from = CurrentDraggedItemIndex();
    if (from < 0 || from >= static_cast<int>(g_items.size()) ||
        g_items[static_cast<std::size_t>(from)].fixedPosition ||
        g_items[static_cast<std::size_t>(from)].removing) {
        g_dragItemId = 0;
        g_dragIndex = -1;
        g_dragGrabOffset = 0;
        g_dragging = false;
        if (GetCapture() == g_hwnd) ReleaseCapture();
        return false;
    }

    g_dragIndex = from;
    const int pointerAxis = (IsVerticalDock() ? point.y : point.x) - g_dragGrabOffset;
    const auto slots = DragSlots();
    auto& dragged = g_items[static_cast<std::size_t>(from)];
    const int visualAxis = std::clamp(pointerAxis, slots.center(0), slots.center(slots.count - 1));
    dragged.xOffset = static_cast<float>(visualAxis - slots.center(from));
    dragged.xVelocity = 0.0f;
    if (dragged.pinned) {
        if (from >= PinnedItemCount()) return false;
        const int target = DragTargetIndexFromAxis(pointerAxis);
        if (target != from) ReorderItem(from, target);
        return true;
    }

    // Running (not yet pinned) apps are now draggable too. Keep them within
    // their runtime section while the pointer is there; dropping over the
    // pinned side converts the item into a saved pin on mouse release.
    if (!IsPointerInPinnedSection(pointerAxis)) {
        const int target = DragTransientTargetIndexFromAxis(pointerAxis);
        if (target >= 0 && target != from) ReorderTransientItem(from, target);
    }
    return true;
}

static bool UpdateDragTargetFromCursor(HWND hwnd) {
    if (!g_dragging || g_dragItemId == 0 ||
        (GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0) return false;
    POINT screenPoint{};
    if (!GetCursorPos(&screenPoint)) return false;
    ScreenToClient(hwnd, &screenPoint);
    // Sample physical cursor position once per frame; WM_MOUSEMOVE may be
    // coalesced or arrive at the same millisecond on high-polling devices.
    UpdateDragMotionTracking(screenPoint);
    return UpdateDragTargetFromPoint(screenPoint);
}

static RECT DockFrameRect();
static void DrawDock() {
    if (g_trayDockManuallyHidden) return;
    const auto frameStart = diagnostics::Clock::now();
    if (!g_hwnd) return;

    RECT client{};
    if (!GetClientRect(g_hwnd, &client)) return;
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width <= 0 || height <= 0) return;
    if (!g_backBuffer.ensure(width, height)) {
        diagnostics::record(false, frameStart);
        return;
    }

    // UpdateLayeredWindow uses premultiplied alpha. Explicitly zero the complete
    // reused DIB before every frame so pixels from a formerly enlarged icon can
    // never survive as translucent trails when the icon shrinks or moves.
    if (g_backBuffer.pixels) {
        const std::size_t pixelBytes = static_cast<std::size_t>(width) *
                                       static_cast<std::size_t>(height) * 4u;
        std::memset(g_backBuffer.pixels, 0, pixelBytes);
    }
    g_renderItems.clear();
    if (g_renderItems.capacity() < g_items.size()) g_renderItems.reserve(g_items.size());
    const float visibleHoverWeight = 1.0f - SmootherStep(g_dockVisibilityProgress);
    for (auto& item : g_items) {
        const float renderZoom = 1.0f + (item.zoom - 1.0f) * visibleHoverWeight;
        g_renderItems.push_back(DockRenderItem{
            item.id,
            item.icon,
            item.highResolutionIcon,
            item.decodedIconPixels.empty() ? nullptr : item.decodedIconPixels.data(),
            item.decodedIconWidth,
            item.decodedIconHeight,
            &item.hit,
            item.running,
            item.active,
            static_cast<UINT>(item.windows.size()),
            item.iconAccent,
            item.fixedPosition,
            renderZoom,
            item.opacity,
            item.pressScale,
            std::abs(item.bounceOffset),
            item.xOffset,
            item.jellyScaleX,
            item.jellyScaleY,
            item.jellyShear,
            g_dragging && item.id == g_dragItemId,
            SmootherStep(item.indicatorProgress)
        });
        auto& render=g_renderItems.back();
        if(!render.dragged) {
            render.lift=item.hoverState.lift.x*visibleHoverWeight;
            render.angle=item.hoverState.angle.x*visibleHoverWeight;
            render.light=item.hoverState.light.x*visibleHoverWeight;
            render.wave=item.hoverState.wave;
        }
    }

    const int pins = PinnedItemCount();
    const auto layout = motion::arrange(g_renderItems, pins, CurrentIconSizePx(), CurrentItemGap(),
                                        CurrentDockSectionDividerGap());
    for (std::size_t i = 0; i < g_items.size(); ++i) {
        g_items[i].visualShift = static_cast<int>(std::lround(g_renderItems[i].shift));
        if (!g_renderItems[i].dragged)
            g_renderItems[i].xOffset += static_cast<float>(g_items[i].visualShift);
    }
    const auto& options=g_behavior.hoverOptions;
    const COLORREF color=options.color==6 ? RGB(255,255,255) : graphite::colors[options.color];
    g_renderer.SetHover(options,{GetRValue(color),GetGValue(color),GetBValue(color),255},g_spot,visibleHoverWeight);
    g_renderer.SetStyle(g_style);
    g_renderer.SetLayout(layout, g_behavior.glassEnabled);
    g_renderer.SetMenuFrame(g_menuMotion.current);
    const RECT viewport{ 0, 0, width, height };
    const bool rendered = g_renderer.Draw(
        g_backBuffer.memoryDc,
        viewport,
        g_renderItems,
        pins,
        CurrentIconSizePx(),
        g_theme,
        g_behavior.edge,
        static_cast<float>(g_behavior.panelOpacityPercent) / 100.0f,
        CurrentItemGap(),
        _wcsicmp(g_iconThemeName.c_str(), L"WhiteSur") == 0);

    if (!rendered && g_backBuffer.pixels) {
        // A failed Direct2D EndDraw may leave the previous layered-window frame
        // on screen if UpdateLayeredWindow is skipped. Publish a clean transparent
        // frame now; the next animation tick will redraw after target recovery.
        const std::size_t pixelBytes = static_cast<std::size_t>(width) *
                                       static_cast<std::size_t>(height) * 4u;
        std::memset(g_backBuffer.pixels, 0, pixelBytes);
    }
    POINT source{ 0, 0 };
    // Publish the animated window origin with its new pixels in a single
    // UpdateLayeredWindow. A separate move would flash the previous frame.
    const RECT windowRect=DockFrameRect();
    RECT glassRect = g_renderer.PanelBounds();
    OffsetRect(&glassRect, windowRect.left, windowRect.top);
    g_glass.sync(g_hwnd, glassRect, rendered && g_behavior.glassEnabled &&
        !g_trayDockManuallyHidden && g_dockVisibilityProgress < .999f && IsWindowVisible(g_hwnd),
        g_style[style::Radius]<0?-1:static_cast<int>(std::lround(g_style[style::Radius]*CurrentIconSizePx()/48.f)));
    POINT destination{ windowRect.left, windowRect.top };
    SIZE size{ width, height };
    BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    const BOOL published = UpdateLayeredWindow(g_hwnd, g_backBuffer.screenDc, &destination, &size,
                        g_backBuffer.memoryDc, &source, 0, &blend, ULW_ALPHA);
    diagnostics::record(rendered && published, frameStart);
}

static RECT InterpolateDockRect(const RECT& visible, const RECT& hidden, float progress) {
    const float t = std::clamp(progress, 0.0f, 1.0f);
    const auto blend = [t](LONG a, LONG b) {
        return static_cast<LONG>(std::lround(static_cast<float>(a) +
            (static_cast<float>(b) - static_cast<float>(a)) * t));
    };
    return RECT{ blend(visible.left, hidden.left), blend(visible.top, hidden.top),
                 blend(visible.right, hidden.right), blend(visible.bottom, hidden.bottom) };
}

static RECT DockFrameRect() {
    RECT target=InterpolateDockRect(g_dockVisibleWindowRect,g_dockHiddenWindowRect,
                                    g_dockVisibilityProgress);
    const auto& frame=g_menuMotion.current;
    OffsetRect(&target,std::lround(frame.shift),std::lround(frame.drop));
    return target;
}
static void MoveDockWindowToProgress() {
    if (!g_hwnd) return;
    const RECT target=DockFrameRect();
    // A work-area broadcast must not promote the dock over its own picker.
    const UINT preserveOrder=(g_previewHwnd || g_dockContextMenuOpen || g_shellPanels.tracking()) ? SWP_NOZORDER : 0;
    SetWindowPos(g_hwnd, HWND_TOPMOST, target.left, target.top,
                 target.right - target.left, target.bottom - target.top,
                 SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW | preserveOrder);
}

static void LayoutWindow() {
    if (!g_hwnd) return;
    if(g_behavior.edge!=DockEdge::Bottom) ResetMenuFit();

    const int count = static_cast<int>(g_items.size());
    const int iconSize = CurrentIconSizePx();
    const int itemGap = CurrentItemGap();
    const int padding = CurrentHorizontalPadding();
    const int lineWidth = std::max(0, static_cast<int>(std::lround(
        static_cast<float>(g_theme.lineWidth) * (static_cast<float>(iconSize) / 48.0f))));
    const int margin = ScalePx(static_cast<float>(g_behavior.edgeMargin));
    const int alignmentOffset = ScalePx(static_cast<float>(g_behavior.alignmentOffset));
    const int verticalOuterBleed = CurrentIconVisualBleed();
    const int themePadding = ThemePixels(g_theme.horizPadding, iconSize);
    const int panelBaseThickness = std::max(
        iconSize + themePadding * 2 + 4 * lineWidth,
        static_cast<int>(std::lround(94.0f * static_cast<float>(iconSize) / 48.0f)));
    const int headroom = CurrentAnimationHeadroom();

    HMONITOR monitor = MonitorFromPoint(
        { GetSystemMetrics(SM_CXSCREEN) / 2, GetSystemMetrics(SM_CYSCREEN) / 2 }, MONITOR_DEFAULTTOPRIMARY);
    g_dockMonitorInfo = MONITORINFO{ sizeof(MONITORINFO) };
    if (!GetMonitorInfoW(monitor, &g_dockMonitorInfo)) return;

    const RECT bounds = g_dockMonitorInfo.rcMonitor;
    RECT work = g_dockMonitorInfo.rcWork;
    // The guard owns the temporary work area. Never offset the dock twice.
    if(g_taskbarHidden) work=bounds;
    if(g_taskbarHidden && g_behavior.mode==DockDisplayMode::Reserve) {
        const int edge=g_behavior.edge==DockEdge::Top?1:g_behavior.edge==DockEdge::Left?2:g_behavior.edge==DockEdge::Right?3:0;
        SetPropW(g_hwnd,L"Graphite.TrayHeight",reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(tray::options.height+15)));
        SetPropW(g_hwnd,L"Graphite.Reserve",reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(4*(panelBaseThickness+margin)+edge)));
    } else {RemovePropW(g_hwnd,L"Graphite.Reserve");RemovePropW(g_hwnd,L"Graphite.TrayHeight");}
    const int workWidth = work.right - work.left;
    const int workHeight = work.bottom - work.top;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    if (!IsVerticalDock()) {
        const int contentLength = count * iconSize + std::max(0, count - 1) * itemGap +
                                  CurrentDockSectionDividerGap();
        width = std::max(ScalePx(180.0f), contentLength + 2 * padding + 4 * lineWidth + ScalePx(20.0f));
        height = CurrentDockWindowHeight();
        const int maxX = std::max(work.left, work.right - width);
        x = std::clamp(static_cast<int>(work.left) + (workWidth - width) / 2 + alignmentOffset,
                       static_cast<int>(work.left), maxX);
        const int topPadding = ThemePixels(g_theme.topPadding, iconSize);
        const int bottomPadding = ThemePixels(g_theme.bottomPadding, iconSize);
        const float iconScale = static_cast<float>(iconSize) / 48.0f;
        const int baseViewportHeight = std::max(1, static_cast<int>(std::lround(94.0f * iconScale)));
        const int baseTopInset = static_cast<int>(std::lround(12.0f * iconScale));
        const int baseBottomInset = static_cast<int>(std::lround(20.0f * iconScale));
        const int renderedTopOffset = std::clamp(baseTopInset + topPadding, 0,
                                                  std::max(0, baseViewportHeight - 2));
        if (g_behavior.edge == DockEdge::Bottom) {
            y = static_cast<int>(work.bottom) - height - margin;
        } else {
            // Align the visible top of the panel to the configured screen margin.
            // The transparent animation headroom remains below the panel, inward
            // from the top edge, just as it does above a bottom-oriented dock.
            y = static_cast<int>(work.top) + margin - renderedTopOffset;
        }

        int visualTop = 0;
        int visualBottom = 0;
        if (g_behavior.edge == DockEdge::Bottom) {
            visualTop = y + headroom + renderedTopOffset;
            visualBottom = y + height - baseBottomInset - bottomPadding;
        } else {
            visualTop = y + renderedTopOffset;
            const int renderedBottomOffset = std::clamp(
                renderedTopOffset + baseViewportHeight - baseBottomInset - bottomPadding,
                renderedTopOffset + 1, baseViewportHeight + renderedTopOffset);
            visualBottom = y + renderedBottomOffset;
        }
        g_dockVisualRect = RECT{ x, visualTop, x + width, std::max(visualTop + 1, visualBottom) };
    } else {
        const int contentLength = count * iconSize + std::max(0, count - 1) * itemGap +
                                  CurrentDockSectionDividerGap();
        const int endHeadroom = CurrentDockEndHeadroom();
        const int panelLength = contentLength + 2 * themePadding + 4 * lineWidth;
        width = panelBaseThickness + headroom + 2 * verticalOuterBleed;
        height = std::max(panelBaseThickness, panelLength) + 2 * endHeadroom;
        const int minY = static_cast<int>(work.top);
        const int maxY = std::max(minY, static_cast<int>(work.bottom) - height);
        y = std::clamp(static_cast<int>(work.top) + (workHeight - height) / 2 + alignmentOffset,
                       minY, maxY);
        if (g_behavior.edge == DockEdge::Left) {
            // Reserve horizontal magnification space toward the desktop (right).
            x = static_cast<int>(work.left) + margin - verticalOuterBleed;
            const int panelLeft = x + verticalOuterBleed;
            g_dockVisualRect = RECT{ panelLeft, y + endHeadroom,
                                     panelLeft + panelBaseThickness, y + height - endHeadroom };
        } else {
            // Mirror the same layout: magnification space is to the left of the panel.
            x = static_cast<int>(work.right) - margin - headroom - verticalOuterBleed - panelBaseThickness;
            const int panelLeft = x + headroom + verticalOuterBleed;
            g_dockVisualRect = RECT{ panelLeft, y + endHeadroom,
                                     panelLeft + panelBaseThickness, y + height - endHeadroom };
        }
    }

    g_dockVisibleWindowRect = RECT{ x, y, x + width, y + height };
    const int reveal = std::max(2, ScalePx(static_cast<float>(kDockRevealStripLogical)));
    g_dockHiddenWindowRect = g_dockVisibleWindowRect;
    switch (g_behavior.edge) {
    case DockEdge::Bottom: {
        // The bottom dock's transparent animation headroom sits above the
        // visible panel. Move by the panel's actual inward offset, not by the
        // full layered-window height, otherwise part of the panel can remain
        // visible after auto-hide.
        const float iconScale = static_cast<float>(CurrentIconSizePx()) / 48.0f;
        const int baseTopInset = static_cast<int>(std::lround(12.0f * iconScale));
        const int topPadding = ThemePixels(g_theme.topPadding, CurrentIconSizePx());
        const int baseViewportHeight = std::max(1, static_cast<int>(std::lround(94.0f * iconScale)));
        const int panelTopOffset = std::clamp(baseTopInset + topPadding, 0,
                                               std::max(0, baseViewportHeight - 2));
        const int panelInwardOffset = headroom + panelTopOffset;
        g_dockHiddenWindowRect.top = bounds.bottom + reveal - panelInwardOffset;
        g_dockHiddenWindowRect.bottom = g_dockHiddenWindowRect.top + height;
        break;
    }
    case DockEdge::Top:
        g_dockHiddenWindowRect.top = bounds.top - height + reveal;
        g_dockHiddenWindowRect.bottom = bounds.top + reveal;
        break;
    case DockEdge::Left:
        g_dockHiddenWindowRect.left = bounds.left - width + reveal;
        g_dockHiddenWindowRect.right = bounds.left + reveal;
        break;
    case DockEdge::Right:
        g_dockHiddenWindowRect.left = bounds.right - reveal;
        g_dockHiddenWindowRect.right = bounds.right + width - reveal;
        break;
    }
    MoveDockWindowToProgress();
    if (g_trayDockManuallyHidden) ShowWindow(g_hwnd, SW_HIDE);
}

static bool PointInRect(const RECT& rect, const POINT& point) {
    return rect.right > rect.left && rect.bottom > rect.top && PtInRect(&rect, point) != FALSE;
}

static bool IsPointerNearDockReveal(const POINT& point) {
    const int reveal = std::max(3, ScalePx(static_cast<float>(kDockRevealStripLogical + 5)));
    const int alongMargin = ScalePx(static_cast<float>(g_behavior.iconSize + 64));
    switch (g_behavior.edge) {
    case DockEdge::Bottom:
        return point.y >= g_dockMonitorInfo.rcMonitor.bottom - reveal &&
               point.x >= g_dockVisualRect.left - alongMargin && point.x <= g_dockVisualRect.right + alongMargin;
    case DockEdge::Top:
        return point.y <= g_dockMonitorInfo.rcMonitor.top + reveal &&
               point.x >= g_dockVisualRect.left - alongMargin && point.x <= g_dockVisualRect.right + alongMargin;
    case DockEdge::Left:
        return point.x <= g_dockMonitorInfo.rcMonitor.left + reveal &&
               point.y >= g_dockVisualRect.top - alongMargin && point.y <= g_dockVisualRect.bottom + alongMargin;
    case DockEdge::Right:
        return point.x >= g_dockMonitorInfo.rcMonitor.right - reveal &&
               point.y >= g_dockVisualRect.top - alongMargin && point.y <= g_dockVisualRect.bottom + alongMargin;
    }
    return false;
}

static bool IsPointerInDockHysteresisZone(const POINT& point) {
    // Build a continuous corridor between the visible dock and the reveal edge.
    // Inflating only by a small fixed amount left a dead strip on some display
    // sizes; the visibility animation then reversed every 90 ms and appeared to
    // dance. The corridor also gives the pointer a forgiving 24-DIP exit margin.
    const RECT monitor = g_dockMonitorInfo.rcMonitor;
    RECT zone = g_dockVisualRect;
    const int along = ScalePx(static_cast<float>(g_behavior.iconSize + 88));
    const int exitMargin = ScalePx(24.0f);
    switch (g_behavior.edge) {
    case DockEdge::Bottom:
        zone.left -= along;
        zone.right += along;
        zone.top -= exitMargin;
        zone.bottom = monitor.bottom;
        break;
    case DockEdge::Top:
        zone.left -= along;
        zone.right += along;
        zone.top = monitor.top;
        zone.bottom += exitMargin;
        break;
    case DockEdge::Left:
        zone.top -= along;
        zone.bottom += along;
        zone.left = monitor.left;
        zone.right += exitMargin;
        break;
    case DockEdge::Right:
        zone.top -= along;
        zone.bottom += along;
        zone.right = monitor.right;
        zone.left -= exitMargin;
        break;
    }
    return PointInRect(zone, point);
}

static bool IsPointerOverVisibleDockSurface(const POINT& point) {
    // Do not treat the old dock position as interactive after it has slid away.
    if (g_dockVisibilityProgress >= 0.98f || !g_hwnd) return false;
    if (PointInRect(PresentedDockRect(), point)) return true;
    // Enlarged/bouncing glyphs can extend beyond the visible dock background.
    // While the dock is on-screen, include their current hit rectangles too.
    RECT windowRect{};
    if (!GetWindowRect(g_hwnd, &windowRect)) return false;
    for (const DockItem& item : g_items) {
        if (item.removing || item.hit.right <= item.hit.left || item.hit.bottom <= item.hit.top) continue;
        RECT screenHit = item.hit;
        OffsetRect(&screenHit, windowRect.left, windowRect.top);
        if (PointInRect(screenHit, point)) return true;
    }
    return false;
}

static bool PreviewingHover() {
    return g_settingsReady && settingsui::page==SettingsHover && g_settingsHwnd &&
        IsWindowVisible(g_settingsHwnd) && !IsIconic(g_settingsHwnd);
}

static void UpdateDockHoverStateFromPhysicalCursor(HWND hwnd) {
    const bool blocked = g_shellPanels.blocksHover() || g_menuMotion.running || g_dragging || g_dragItemId != 0 || g_dockVisibilityAnimating ||
        g_dockVisibilityProgress > 0.001f || g_dockVisibilityTargetProgress > 0.001f ||
        g_dockContextMenuOpen || (g_settingsHwnd && IsWindowVisible(g_settingsHwnd) &&
                                 !IsIconic(g_settingsHwnd) && !PreviewingHover());
    if (blocked || !hwnd || !IsWindow(hwnd)) {
        const bool hadHover = g_mouseInside || g_mouseX != 0;
        g_mouseInside = false;
        g_mouseX = 0;
        if (hadHover) StartAnimation(hwnd);
        return;
    }

    POINT cursor{};
    POINT client{};
    bool overDock = GetCursorPos(&cursor) && IsPointerOverVisibleDockSurface(cursor);
    if (overDock) {
        client = cursor;
        ScreenToClient(hwnd, &client);
        const int axis = IsVerticalDock() ? client.y : client.x;
        const bool changed = !g_mouseInside || g_mouseX != axis;
        g_mouseInside = true;
        g_mouseX = axis;
        if (changed && g_behavior.hoverOptions.enabled()) StartAnimation(hwnd);
        return;
    }

    // The layered HWND includes transparent animation headroom. Leaving the
    // visible dock surface may therefore not produce WM_MOUSELEAVE; poll the
    // physical cursor and release magnification even while the dock stays still.
    const bool wasHovering = g_mouseInside || g_mouseX != 0 ||
        std::any_of(g_items.begin(), g_items.end(), [](const DockItem& item) {
            return item.zoom > 1.002f || std::fabs(item.zoomVelocity) > 0.01f;
        });
    g_mouseInside = false;
    g_mouseX = 0;
    if (wasHovering) StartAnimation(hwnd);
}

static bool IsPointerOverPreview(const POINT& point) {
    RECT previewRect{};
    return g_previewHwnd && IsWindow(g_previewHwnd) && GetWindowRect(g_previewHwnd, &previewRect) &&
           (PointInRect(previewRect, point) || InPreviewCorridor(point,previewRect) ||
            GetCapture()==g_previewHwnd || (g_previewCloseStartedAt &&
            GetTickCount64()-g_previewCloseStartedAt<popup::leaveDelay));
}

struct StartMenuWindowProbe {
    bool visible{};
};

static BOOL CALLBACK FindVisibleStartMenuWindow(HWND window, LPARAM parameter) {
    auto* probe = reinterpret_cast<StartMenuWindowProbe*>(parameter);
    if (!probe || !IsWindowVisible(window)) return TRUE;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return TRUE;
    }

    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (processId == 0) return TRUE;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) return TRUE;
    std::vector<wchar_t> path(2048, L'\0');
    DWORD length = static_cast<DWORD>(path.size());
    const bool queried = QueryFullProcessImageNameW(process, 0, path.data(), &length) != FALSE;
    CloseHandle(process);
    if (!queried || length == 0) return TRUE;

    const std::wstring executable = ExecutableFileName(std::wstring(path.data(), length));
    if (_wcsicmp(executable.c_str(), L"StartMenuExperienceHost.exe") == 0) {
        probe->visible = true;
        return FALSE;
    }
    return TRUE;
}

static bool IsStartMenuExperienceVisible() {
    const ULONGLONG now = GetTickCount64();
    if (g_lastStartMenuProbeAt != 0 && now - g_lastStartMenuProbeAt < 220) {
        return g_startMenuVisibleCache;
    }
    StartMenuWindowProbe probe{};
    EnumWindows(FindVisibleStartMenuWindow, reinterpret_cast<LPARAM>(&probe));
    g_startMenuVisibleCache = probe.visible;
    g_lastStartMenuProbeAt = now;
    return probe.visible;
}

static bool ForegroundWindowOverlapsDock() {
    HWND foreground = GetForegroundWindow();
    if (!foreground || foreground == g_hwnd || foreground == g_previewHwnd || !IsWindowVisible(foreground) || IsIconic(foreground)) {
        return false;
    }
    foreground = GetAncestor(foreground, GA_ROOT);
    if (!foreground || foreground == g_hwnd || foreground == g_previewHwnd) return false;
    wchar_t className[128]{};
    GetClassNameW(foreground, className, ARRAYSIZE(className));
    if (_wcsicmp(className, L"Progman") == 0 || _wcsicmp(className, L"WorkerW") == 0 ||
        _wcsicmp(className, L"Shell_TrayWnd") == 0 || _wcsicmp(className, L"Shell_SecondaryTrayWnd") == 0) {
        return false;
    }
    RECT windowRect{};
    if (!GetWindowRect(foreground, &windowRect)) return false;
    RECT intersection{};
    return IntersectRect(&intersection, &windowRect, &g_dockVisualRect) != FALSE;
}

static void SetDockVisibilityTarget(bool hidden, HWND hwnd) {
    const float target = hidden ? 1.0f : 0.0f;
    if (std::fabs(g_dockVisibilityTargetProgress - target) < 0.001f && g_dockVisibilityAnimating) return;
    if (std::fabs(g_dockVisibilityProgress - target) < 0.001f && !g_dockVisibilityAnimating) return;

    if (hidden && g_dockVisibilityTargetProgress < 0.5f) {
        // Drop the hover target before moving the layered window. WM_MOUSELEAVE
        // is not guaranteed when the HWND itself is animated under a stationary
        // cursor, so relying on that message can leave a stale 1.5x icon behind.
        g_mouseInside = false;
        g_mouseX = 0;
        g_hoveredPreviewItemId = 0;
        g_hoverStartedAt = 0;
        g_previewCloseStartedAt = 0;
        HideWindowPreview();
        KillTimer(hwnd, kWindowPreviewTimerId);
        g_windowPreviewTimerActive = false;
    }

    g_dockVisibilityStartProgress = g_dockVisibilityProgress;
    g_dockVisibilityTargetProgress = target;
    g_travelMs = motion::travelMs(g_behavior.animationMs, target - g_dockVisibilityStartProgress);
    QueryPerformanceCounter(&g_dockVisibilityStartTime);
    g_dockVisibilityAnimating = true;
    StartAnimation(hwnd);
}

static void UpdateDockVisibilityAnimation(HWND hwnd) {
    if (!g_dockVisibilityAnimating) return;
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const float elapsed = g_animationFrequency.QuadPart > 0
        ? static_cast<float>(1000.0 * (now.QuadPart - g_dockVisibilityStartTime.QuadPart) /
            g_animationFrequency.QuadPart) / g_travelMs : 1.f;
    const float progress = std::clamp(elapsed, 0.0f, 1.0f);
    const float eased = SmootherStep(progress);
    g_dockVisibilityProgress = g_dockVisibilityStartProgress +
        (g_dockVisibilityTargetProgress - g_dockVisibilityStartProgress) * eased;
    MoveDockWindowToProgress();
    if (progress >= 1.0f) {
        g_dockVisibilityProgress = g_dockVisibilityTargetProgress;
        g_dockVisibilityAnimating = false;
        MoveDockWindowToProgress();

        if (g_dockVisibilityProgress <= 0.001f && hwnd && IsWindow(hwnd) &&
            !g_shellPanels.blocksHover() && !g_menuMotion.running && !g_dockContextMenuOpen) {
            // A stationary pointer may remain over the dock while its HWND
            // slides back into place, without generating a fresh WM_MOUSEMOVE.
            // Rebuild hover state only after the reveal has fully completed.
            g_mouseInside = false;
            g_mouseX = 0;
            POINT cursor{};
            RECT windowRect{};
            if (GetCursorPos(&cursor) && GetWindowRect(hwnd, &windowRect) &&
                PtInRect(&windowRect, cursor) && IsPointerOverVisibleDockSurface(cursor)) {
                POINT client = cursor;
                ScreenToClient(hwnd, &client);
                g_mouseX = IsVerticalDock() ? client.y : client.x;
                g_mouseInside = true;
            }
            if (g_mouseInside) StartAnimation(hwnd);
        }
    }
}

static void UpdateMenuFit() {
    if(g_dragging || g_pressedIndex>=0 || g_trayDockManuallyHidden) return;
    if(g_shellPanels.blocksHover() || g_menuMotion.running) {
        if(g_windowPreviewTimerActive || g_previewHwnd) UpdateWindowPreviewTracking(g_hwnd);
        if(g_mouseInside || g_mouseX) UpdateDockHoverStateFromPhysicalCursor(g_hwnd);
    }
    placement::Fit next{};
    if(g_behavior.edge==DockEdge::Bottom && g_shellPanels.tracking()) {
        RECT normal=g_dockVisualRect;
        // The layout HWND includes transparent end padding. Test the actual
        // width of the dock rather than treating those margins as icons.
        const int trim=CurrentIconVisualBleed()+ScalePx(10.f);
        InflateRect(&normal,-trim,0);
        next=g_shellPanels.fit(DockFitArea(),normal,tray::visibleBar(),
                               GetDpiForWindow(g_hwnd),GetTickCount64());
    }
    if(next==placement::Fit{} && next==g_menuFit) return;
    const auto goal=motion::MenuFrame::from(next,g_dockVisualRect.bottom-g_dockVisualRect.top,
        g_dockVisibleWindowRect.bottom-g_dockVisualRect.bottom,
        DockFitArea().bottom-g_dockVisibleWindowRect.bottom,CurrentIconSizePx());
    if(!g_menuMotion.retarget(goal)) return;
    g_menuFit=next;
    g_mouseInside=false;g_mouseX=0;
    HideDockLabel(true);
    const bool animate=graphite::animations();
    if(animate) StartAnimation(g_hwnd);
    if(!animate || !g_animationTimerRunning) {
        g_menuMotion.current=goal;
        g_menuMotion.velocity={};
        g_menuMotion.running=false;
        DrawDock();
    }
}
static void UpdateDockBehavior(HWND hwnd) {
    const ULONGLONG now = GetTickCount64();
    if (g_trayDockManuallyHidden) return;

    const bool panelOpen=g_shellPanels.active(hwnd,ShellPanelLayout());
    UpdateMenuFit();
    const bool holdDock=panelOpen || g_shellPanels.blocksHover() || g_menuMotion.running;
    const bool full=(g_taskbarHidden || holdDock) && tray::isFullscreen();
    if(g_taskbarHidden) tray::tick(full,g_dockContextMenuOpen || panelOpen);
    if(holdDock && !full) {
        g_overlapHideCandidateAt=0;
        g_lastDockPointerAt=now;
        SetDockVisibilityTarget(false,hwnd);
        return;
    }
    if(g_taskbarHidden && full && !g_dragging) {SetDockVisibilityTarget(true,hwnd);return;}
    if(!g_dockContextMenuOpen && PreviewingHover()) {
        UpdateDockHoverStateFromPhysicalCursor(hwnd);
        g_overlapHideCandidateAt=0;
        g_lastDockPointerAt=now;
        SetDockVisibilityTarget(false,hwnd);
        return;
    }
    // Do not move the dock while one of its own menus/settings is being used.
    if (g_dockContextMenuOpen || (g_settingsHwnd && IsWindowVisible(g_settingsHwnd) && !IsIconic(g_settingsHwnd))) {
        g_mouseInside = false;
        g_mouseX = 0;
        g_overlapHideCandidateAt = 0;
        g_lastDockPointerAt = now;
        SetDockVisibilityTarget(false, hwnd);
        return;
    }

    // The Start menu is a Shell overlay, not an ordinary app window that should
    // force the dock underneath itself. Keep the dock visible while it is open.
    if (g_startMenuRequested) {
        const bool startMenuVisible = IsStartMenuExperienceVisible();
        const bool startupGrace = now - g_startMenuRequestedAt < 1100;
        if (startMenuVisible || startupGrace) {
            g_lastDockPointerAt = now;
            SetDockVisibilityTarget(false, hwnd);
            return;
        }
        g_startMenuRequested = false;
        g_startMenuVisibleCache = false;
    }
    // Also cover Start opened from the keyboard or taskbar, not only our dock button.
    if (DisplayMode() == DockDisplayMode::HideOnOverlap && IsStartMenuExperienceVisible()) {
        g_mouseInside = false;
        g_mouseX = 0;
        g_lastDockPointerAt = now;
        SetDockVisibilityTarget(false, hwnd);
        return;
    }

    // Preview tracking alone decides when to dismiss the picker.
    if(g_previewHwnd && IsWindowVisible(g_previewHwnd)) {
        g_lastDockPointerAt=now;g_overlapHideCandidateAt=0;
        SetDockVisibilityTarget(false,hwnd);
        return;
    }
    // Refresh hover from the physical cursor every behavior tick. WM_MOUSELEAVE
    // only tracks the full transparent HWND bounds, which are larger than the
    // visible dock surface because of animation headroom.
    UpdateDockHoverStateFromPhysicalCursor(hwnd);

    if (DisplayMode() == DockDisplayMode::AlwaysVisible) {
        SetDockVisibilityTarget(false, hwnd);
        return;
    }
    // Never slide the dock away while it owns a drag capture. The pointer is
    // allowed to travel beyond the dock bounds to reach the first/last slot;
    // treating that as inactivity previously interrupted long drag operations.
    if (g_dragging || g_dragItemId != 0 || g_pressedIndex >= 0) {
        g_overlapHideCandidateAt = 0;
        g_lastDockPointerAt = GetTickCount64();
        SetDockVisibilityTarget(false, hwnd);
        return;
    }
    POINT cursor{};
    if (!GetCursorPos(&cursor)) return;
    const bool pointerOverVisibleDock = IsPointerOverVisibleDockSurface(cursor);
    const bool pointerOverPreview = IsPointerOverPreview(cursor);
    const bool pointerAtReveal = IsPointerNearDockReveal(cursor) && !(g_taskbarHidden && tray::corner(cursor));
    const bool dockIsShowingOrShown = g_dockVisibilityProgress < 0.98f ||
        (g_dockVisibilityAnimating && g_dockVisibilityTargetProgress < 0.5f);
    const bool pointerInHysteresis = dockIsShowingOrShown && IsPointerInDockHysteresisZone(cursor);
    const bool pointerInSafeZone = pointerOverVisibleDock || pointerOverPreview ||
                                   pointerAtReveal || pointerInHysteresis;
    if (pointerInSafeZone) {
        g_lastDockPointerAt = now;
        g_overlapHideCandidateAt = 0;
    }

    bool shouldHide = false;
    if (pointerInSafeZone) {
        shouldHide = false;
    } else if (DisplayMode() == DockDisplayMode::AutoHide) {
        // Do not collapse on a one-pixel leave or on a transient cursor sample.
        // The reveal corridor above holds the dock during approach; this minimum
        // exit grace keeps the visible panel stable when a pointer crosses its edge.
        const ULONGLONG hideDelay = static_cast<ULONGLONG>(std::max(500, g_behavior.hideDelayMs));
        shouldHide = g_lastDockPointerAt != 0 && now - g_lastDockPointerAt >= hideDelay;
    } else if (DisplayMode() == DockDisplayMode::HideOnOverlap) {
        if (ForegroundWindowOverlapsDock()) {
            if (g_overlapHideCandidateAt == 0) g_overlapHideCandidateAt = now;
            const ULONGLONG overlapGrace = static_cast<ULONGLONG>(
                std::clamp(g_behavior.hideDelayMs, 450, 900));
            shouldHide = now - g_overlapHideCandidateAt >= overlapGrace;
        } else {
            g_overlapHideCandidateAt = 0;
        }
    }
    SetDockVisibilityTarget(shouldHide, hwnd);
}


static HWND CreateSettingsControl(HWND parent, int page, const wchar_t* className,
                                  const wchar_t* text, DWORD style,
                                  int x, int y, int width, int height, int id = 0,
                                  DWORD exStyle = 0) {
    const bool combo = _wcsicmp(className,L"COMBOBOX")==0;
    const bool button = _wcsicmp(className,L"BUTTON")==0;
    const bool toggle = button && settingsui::isSwitch(id);
    if (button) style = (style & ~BS_TYPEMASK) | (toggle?BS_CHECKBOX:BS_OWNERDRAW);
    if (page>=0 && page!=SettingsInterface) {
        width=prefs::bodyX(x+width)-prefs::bodyX(x);
        x=prefs::bodyX(x);
        y=page==SettingsAppearance?prefs::appearanceY(y):prefs::bodyY(y);
    }
    if (combo) style |= CBS_OWNERDRAWFIXED | CBS_HASSTRINGS;
    HWND control = CreateWindowExW(exStyle, className, text, WS_CHILD | style,
        0,0,1,1,parent,id ? reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)) : nullptr,
        GetModuleHandleW(nullptr),nullptr);
    if (control) {
        if(button || combo || !_wcsicmp(className,TRACKBAR_CLASSW))
            SetWindowSubclass(control,settingsui::interaction,2,combo?1:toggle?2:0);
        settingsui::controls.push_back({control,x,y,width,height,combo});
        settingsui::place(settingsui::controls.back());
        if (page<0) ShowWindow(control,SW_SHOWNA);
        if (page >= 0 && page < SettingsPageCount) {
            g_settingsControls.pageControls[page].push_back(control);
        }
    }
    return control;
}

static HWND CreateSettingsLabel(HWND parent,int page,const wchar_t* text,
                                int x,int y,int width,int height=34,int id=0) {
    return CreateSettingsControl(parent,page,L"STATIC",text,SS_LEFT|SS_CENTERIMAGE|SS_ENDELLIPSIS|SS_NOPREFIX,
                                  x,y,width,height,id);
}

static void AddComboOption(HWND combo, const wchar_t* text) {
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
}

static void SelectComboText(HWND combo, const std::vector<std::wstring>& values,
                            const std::wstring& current) {
    int selected = 0;
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (_wcsicmp(values[i].c_str(), current.c_str()) == 0) {
            selected = static_cast<int>(i);
            break;
        }
    }
    SendMessageW(combo, CB_SETCURSEL, selected, 0);
}

static void ShowSurfaceTab(HWND hwnd,int page) {
    auto& c=g_settingsControls;
    for(int i=0;i<5;++i) {
        const bool current=i==(i<2?c.panelTab:c.menuTab);
        const auto button=GetDlgItem(hwnd,6500+i);
        if(current) SetPropW(button,L"CurrentTab",reinterpret_cast<HANDLE>(INT_PTR{1}));
        else RemovePropW(button,L"CurrentTab");
        InvalidateRect(button,nullptr,FALSE);
        const bool visible=current && page==(i<2?SettingsPanel:SettingsMenu);
        for(auto control:c.surfaces[i]) ShowWindow(control,visible?SW_SHOWNA:SW_HIDE);
    }
}
static_assert(SettingsPageCount==static_cast<int>(prefs::order.size()));
static void SetSettingsPage(int page) {
    page = std::clamp(page, 0, SettingsPageCount - 1);
    const bool leavingHover=settingsui::page==SettingsHover && page!=SettingsHover;
    settingsui::switchPage(g_settingsHwnd,page);
    if(leavingHover) UpdateDockHoverStateFromPhysicalCursor(g_hwnd);
    if (page==SettingsAppearance) settingsui::preview.dirty=true;
    for (int i = 0; i < SettingsPageCount; ++i) {
        InvalidateRect(g_settingsControls.nav[i], nullptr, FALSE);
        const int command = (i == page) ? SW_SHOWNA : SW_HIDE;
        for (HWND control : g_settingsControls.pageControls[i]) {
            if (IsWindow(control)) ShowWindow(control, command);
        }
    }
    ShowSurfaceTab(g_settingsHwnd,page);
    if (g_settingsHwnd) InvalidateRect(g_settingsHwnd,nullptr,FALSE);
}

static void SetEditInteger(HWND edit, int value) {
    const std::wstring text = std::to_wstring(value);
    SetWindowTextW(edit, text.c_str());
}

static int GetEditInteger(HWND edit, int fallback, int minimum, int maximum) {
    wchar_t buffer[64]{};
    GetWindowTextW(edit, buffer, static_cast<int>(std::size(buffer)));
    return ParseBoundedInteger(TrimConfigText(buffer), fallback, minimum, maximum);
}

static void PreviewHover() {
    const auto& c=g_settingsControls;
    auto selection=[](HWND combo,int maximum) {
        return std::clamp(static_cast<int>(SendMessageW(combo,CB_GETCURSEL,0,0)),0,maximum);
    };
    auto value=[&](int i){return static_cast<int>(SendMessageW(c.hoverTracks[i],TBM_GETPOS,0,0));};
    g_behavior.hoverOptions={static_cast<hover::Movement>(selection(c.hoverMotion,4)),
        static_cast<hover::Light>(selection(c.hoverLight,5)),selection(c.hoverColor,6),
        value(0),value(1),value(2),value(3)};
    g_previewChanged=true;
    StartAnimation(g_hwnd);
}

static void UpdateSettingsSliderLabels() {
    for(int i=0;i<4;++i) {
        const auto& c=g_settingsControls;
        const auto value=SendMessageW(c.hoverTracks[i],TBM_GETPOS,0,0);
        SetWindowTextW(c.hoverValues[i],(std::to_wstring(value)+L"%").c_str());
    }
    for(int i=0;i<6;++i) {
        const auto& c=g_settingsControls;
        if(!c.trayValues[i]) continue;
        auto value=SendMessageW(c.traySliders[i],TBM_GETPOS,0,0);
        auto label=std::to_wstring(value)+(i==3?L"%":i==5?L" мс":L" пкс");
        SetWindowTextW(c.trayValues[i],label.c_str());
    }
    if (g_settingsControls.opacityTrack && g_settingsControls.opacityValue) {
        const int value = static_cast<int>(SendMessageW(g_settingsControls.opacityTrack, TBM_GETPOS, 0, 0));
        const std::wstring text = std::to_wstring(value) + L"%";
        SetWindowTextW(g_settingsControls.opacityValue, text.c_str());
    }
    if (g_settingsControls.hideDelayTrack && g_settingsControls.hideDelayValue) {
        const int value = static_cast<int>(SendMessageW(g_settingsControls.hideDelayTrack, TBM_GETPOS, 0, 0));
        const std::wstring text = std::to_wstring(value) + L" мс";
        SetWindowTextW(g_settingsControls.hideDelayValue, text.c_str());
    }
    if (g_settingsControls.animationTrack && g_settingsControls.animationValue) {
        const int value = static_cast<int>(SendMessageW(g_settingsControls.animationTrack, TBM_GETPOS, 0, 0));
        const std::wstring text = std::to_wstring(value) + L" мс";
        SetWindowTextW(g_settingsControls.animationValue, text.c_str());
    }
    if (g_settingsControls.jellyStrengthTrack && g_settingsControls.jellyStrengthValue) {
        const int value = static_cast<int>(SendMessageW(g_settingsControls.jellyStrengthTrack, TBM_GETPOS, 0, 0));
        const std::wstring text = std::to_wstring(value) + L"%";
        SetWindowTextW(g_settingsControls.jellyStrengthValue, text.c_str());
    }
    if (g_settingsControls.jellyInertiaTrack && g_settingsControls.jellyInertiaValue) {
        const int value = static_cast<int>(SendMessageW(g_settingsControls.jellyInertiaTrack, TBM_GETPOS, 0, 0));
        const std::wstring text = std::to_wstring(value) + L"%";
        SetWindowTextW(g_settingsControls.jellyInertiaValue, text.c_str());
    }
    if (g_settingsControls.iconSizeTrack && g_settingsControls.iconSizeValue) {
        const int value = static_cast<int>(SendMessageW(g_settingsControls.iconSizeTrack, TBM_GETPOS, 0, 0));
        const std::wstring text = std::to_wstring(value) + L" DIP";
        SetWindowTextW(g_settingsControls.iconSizeValue, text.c_str());
    }
    if (g_settingsControls.iconSpacingTrack && g_settingsControls.iconSpacingValue) {
        const int value = static_cast<int>(SendMessageW(g_settingsControls.iconSpacingTrack, TBM_GETPOS, 0, 0));
        const std::wstring text = std::to_wstring(value) + L" DIP";
        SetWindowTextW(g_settingsControls.iconSpacingValue, text.c_str());
    }
}

static bool ReadStyleFile(const fs::path& path,style::Style& dest,std::wstring* theme=nullptr,std::wstring* icons=nullptr) {
    std::ifstream in(path,std::ios::binary);
    char data[4097]{};
    if(!in) return false;
    in.read(data,sizeof(data));
    if(in.bad() || in.gcount()>=4097) return false;
    std::istringstream input(std::string(data,static_cast<size_t>(in.gcount())));
    std::string first,panel,pack,extra;
    if(!std::getline(input,first) || !std::getline(input,panel) || !std::getline(input,pack) ||
       std::getline(input,extra) || !dest.decode(first)) return false;
    if(theme) *theme=Utf8ToWide(panel);
    if(icons) *icons=Utf8ToWide(pack);
    return true;
}
static std::string StyleData(const std::wstring& panel,const std::wstring& icons) {
    auto snapshot=g_style;
    snapshot.v[style::IconSize]=g_behavior.iconSize;
    snapshot.v[style::Spacing]=g_behavior.iconSpacing;
    snapshot.v[style::Opacity]=g_behavior.panelOpacityPercent;
    snapshot.v[style::Glass]=g_behavior.glassEnabled;
    return snapshot.encode()+WideToUtf8(panel)+"\n"+WideToUtf8(icons)+"\n";
}
static COLORREF WinColor(int n) {return RGB((n>>16)&255,(n>>8)&255,n&255);}
static void SyncStyleControls(HWND hwnd) {
    for(int i=0;i<style::Count;++i) {
        if(i==style::IconSize || i==style::Spacing) continue;
        int value=g_style.v[i], id=(i<style::IconSize?6000:6600)+2*i;
        if(i==style::Opacity) value=static_cast<int>(SendMessageW(g_settingsControls.opacityTrack,TBM_GETPOS,0,0));
        if(i==style::Glass) value=settingsui::checked(g_settingsControls.glassCheck);
        HWND h=GetDlgItem(hwnd,id);
        if(style::isColor(i)) {
            wchar_t name[40]=L"По теме";
            if(value>=0) {
                swprintf_s(name,40,L"#%06X",static_cast<unsigned>(value));
                SetPropW(h,L"Swatch",reinterpret_cast<HANDLE>(static_cast<INT_PTR>(WinColor(value))+1));
            } else RemovePropW(h,L"Swatch");
            SetWindowTextW(h,name);
            InvalidateRect(h,nullptr,FALSE);
        } else if(i==style::Shape || i==style::Direction) SendMessageW(h,CB_SETCURSEL,value,0);
        else if(i==style::Separate || style::isSwitch(i)) settingsui::check(h,value!=0);
        else {
            if(SendMessageW(h,TBM_GETPOS,0,0)!=value) SendMessageW(h,TBM_SETPOS,TRUE,value);
            bool pct=i==style::Padding || i==style::Shade || i==style::Tint || i==style::Alpha ||
                     i==style::Length || i==style::Space || i==style::Strength ||
                     i==style::Shine || i==style::BorderAlpha || i==style::Opacity ||
                     (i>=style::MenuOpacity && i<=style::MenuRules);
            auto label=value<0?std::wstring(L"Тема"):std::to_wstring(value)+(pct?L"%":L"");
            SetDlgItemTextW(hwnd,id+1,label.c_str());
        }
    }
}

static std::wstring SelectedPlayerKey() {
    auto& c=g_settingsControls;
    auto index=static_cast<size_t>(SendMessageW(c.musicApp,CB_GETCURSEL,0,0));
    return index<c.musicKeys.size()?c.musicKeys[index]:g_musicKey;
}

static void PopulatePlayers(const std::wstring& selected) {
    auto& c=g_settingsControls;
    SendMessageW(c.musicApp,CB_RESETCONTENT,0,0);
    c.musicKeys.clear();
    auto add=[&](const std::wstring& key,const std::wstring& label) {
        if(std::find(c.musicKeys.begin(),c.musicKeys.end(),key)!=c.musicKeys.end()) return;
        c.musicKeys.push_back(key);
        AddComboOption(c.musicApp,label.c_str());
    };
    add(L"",L"Выключено");
    for(const auto& item:g_items) {
        if(item.fixedPosition || item.removing) continue;
        add(PlayerKey(item),PlayerName(item)+(item.pinned?L"  ·  закреплено":L"  ·  запущено"));
    }
    if(!selected.empty()) add(selected,music::filename(selected)+L"  ·  недоступно");
    SelectComboText(c.musicApp,c.musicKeys,selected);
}

static void CreateSettingsCenterControls(HWND hwnd) {
    namespace ui=settingsui;
    auto& c=g_settingsControls;
    c=SettingsCenterControls{};
    g_settingsReady=false;
    g_previewChanged=false;
    g_savedBehavior=g_behavior;
    g_savedTheme=g_theme; g_savedStyle=g_style; g_savedBase=g_baseTheme;
    CreateSettingsControl(hwnd,-1,L"BUTTON",L"Закрыть",WS_TABSTOP,13,16,24,30,ui::closeId);
    CreateSettingsControl(hwnd,-1,L"BUTTON",L"Свернуть",WS_TABSTOP,37,16,24,30,ui::minimizeId);
    for (int row=0; row<SettingsPageCount; ++row) {
        const int i=prefs::order[row];
        c.nav[i]=CreateSettingsControl(hwnd,-1,L"BUTTON",ui::names[i],WS_TABSTOP,
            14,prefs::navY(row),192,prefs::navHeight,ui::navBase+i);
    }
    auto combo=[&](int page,int y,const wchar_t* label,int id) {
        CreateSettingsLabel(hwnd,page,label,250,y,221);
        return CreateSettingsControl(hwnd,page,L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_VSCROLL|WS_TABSTOP,
            480,y,354,260,id);
    };
    auto slider=[&](int page,int y,const wchar_t* label,int id,int lo,int hi,int value,HWND& out) {
        CreateSettingsLabel(hwnd,page,label,250,y,218);
        HWND track=CreateSettingsControl(hwnd,page,TRACKBAR_CLASSW,L"",TBS_NOTICKS|WS_TABSTOP,
                                          476,y,278,34,id);
        SetWindowSubclass(track,ui::trackProc,1,0);
        SendMessageW(track,TBM_SETRANGE,FALSE,MAKELONG(lo,hi));
        SendMessageW(track,TBM_SETPOS,TRUE,value);
        out=CreateSettingsLabel(hwnd,page,L"",764,y,76,34,id+1);
        return track;
    };
    auto toggle=[&](int page,int y,const wchar_t* label,int id,bool on) {
        HWND button=CreateSettingsControl(hwnd,page,L"BUTTON",label,WS_TABSTOP,250,y,584,38,id);
        ui::check(button,on);
        return button;
    };
    auto button=[&](int page,int x,int y,int width,const wchar_t* label,int id) {
        return CreateSettingsControl(hwnd,page,L"BUTTON",label,WS_TABSTOP,x,y,width,36,id);
    };
    c.themeCombo=combo(SettingsAppearance,115,L"Тема панели",SettingsThemeComboId);
    const fs::path themesDirectory = g_resourceRoot / L"assets-themes";
    std::error_code themeError;
    for (fs::directory_iterator it(themesDirectory, themeError), end;
         !themeError && it != end; it.increment(themeError)) {
        std::error_code entryError;
        if (it->is_directory(entryError) && !entryError) {
            g_settingsControls.themeValues.push_back(it->path().filename().wstring());
        }
    }
    std::sort(g_settingsControls.themeValues.begin(), g_settingsControls.themeValues.end());
    if (g_settingsControls.themeValues.empty()) g_settingsControls.themeValues.push_back(L"Default");
    const auto currentThemeLines = ReadUtf8Lines(ConfigFile(L"theme.txt"));
    const std::wstring currentTheme = currentThemeLines.empty() ? L"Default" : currentThemeLines.front();
    const bool currentThemeListed = std::any_of(g_settingsControls.themeValues.begin(),
        g_settingsControls.themeValues.end(), [&currentTheme](const std::wstring& value) {
            return _wcsicmp(value.c_str(), currentTheme.c_str()) == 0;
        });
    if (!currentThemeListed) g_settingsControls.themeValues.push_back(currentTheme);
    for (const auto& theme : g_settingsControls.themeValues) AddComboOption(g_settingsControls.themeCombo, theme.c_str());
    SelectComboText(g_settingsControls.themeCombo, g_settingsControls.themeValues, currentTheme);

    c.iconThemeCombo=combo(SettingsAppearance,164,L"Значки",SettingsIconThemeComboId);
    g_settingsControls.iconThemeValues = { L"WhiteSur", L"System" };
    const auto appendIconThemeDirectory = [](const fs::path& directory,
                                             std::vector<std::wstring>& values) {
        std::error_code error;
        for (fs::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
            std::error_code entryError;
            if (!it->is_directory(entryError) || entryError) continue;
            const std::wstring name = it->path().filename().wstring();
            if (!IsSafeIconThemeName(name)) continue;
            if (std::none_of(values.begin(), values.end(), [&name](const std::wstring& value) {
                    return _wcsicmp(value.c_str(), name.c_str()) == 0;
                })) values.push_back(name);
        }
    };
    appendIconThemeDirectory(g_resourceRoot / L"assets-icon-themes", g_settingsControls.iconThemeValues);
    appendIconThemeDirectory(g_userIconThemesRoot, g_settingsControls.iconThemeValues);
    for (const auto& themeName : g_settingsControls.iconThemeValues) AddComboOption(g_settingsControls.iconThemeCombo, themeName.c_str());
    SelectComboText(g_settingsControls.iconThemeCombo, g_settingsControls.iconThemeValues, g_iconThemeName);

    CreateSettingsLabel(hwnd,SettingsAppearance,L"Размер и интервалы",250,214,220);
    button(SettingsAppearance,480,214,115,L"Компактно",ui::presetBase);
    button(SettingsAppearance,602,214,112,L"Обычно",ui::presetBase+1);
    button(SettingsAppearance,721,214,113,L"Крупно",ui::presetBase+2);
    c.iconSizeTrack=slider(SettingsAppearance,266,L"Размер значков",SettingsIconSizeTrackId,
                           32,80,g_behavior.iconSize,c.iconSizeValue);
    c.iconSpacingTrack=slider(SettingsAppearance,314,L"Между значками",SettingsIconSpacingTrackId,
                              0,40,g_behavior.iconSpacing,c.iconSpacingValue);
    c.opacityTrack=slider(SettingsAppearance,362,L"Непрозрачность фона",SettingsOpacityTrackId,
                          0,100,g_behavior.panelOpacityPercent,c.opacityValue);
    c.glassCheck=toggle(SettingsAppearance,406,L"Размытие фона Windows 11",SettingsGlassId,g_behavior.glassEnabled);
    button(SettingsAppearance,250,460,242,L"Открыть папку тем значков",SettingsOpenIconThemesId);
    CreateSettingsLabel(hwnd,SettingsAppearance,L"Стиль значков меняется при сохранении",504,461,334);

    c.modeCombo=combo(SettingsBehavior,128,L"Отображение",SettingsModeComboId);
    AddComboOption(g_settingsControls.modeCombo, L"По умолчанию (умное скрытие при замене)");
    AddComboOption(g_settingsControls.modeCombo, L"Автоматически скрывать");
    AddComboOption(g_settingsControls.modeCombo, L"Скрывать при перекрытии окнами");
    AddComboOption(g_settingsControls.modeCombo,L"Поверх окон");
    AddComboOption(g_settingsControls.modeCombo,L"Резервировать место при замене");
    SendMessageW(g_settingsControls.modeCombo,CB_SETCURSEL,static_cast<int>(g_behavior.mode),0);

    c.edgeCombo=combo(SettingsBehavior,195,L"Положение",SettingsEdgeComboId);
    AddComboOption(g_settingsControls.edgeCombo, L"Снизу");
    AddComboOption(g_settingsControls.edgeCombo, L"Сверху");
    AddComboOption(g_settingsControls.edgeCombo, L"Слева");
    AddComboOption(g_settingsControls.edgeCombo, L"Справа");
    SendMessageW(g_settingsControls.edgeCombo, CB_SETCURSEL, static_cast<int>(g_behavior.edge), 0);


    auto number=[&](int y,const wchar_t* label,int id,int value) {
        CreateSettingsLabel(hwnd,SettingsBehavior,label,250,y,310);
        HWND edit=CreateSettingsControl(hwnd,SettingsBehavior,L"EDIT",L"",ES_AUTOHSCROLL|WS_TABSTOP|WS_BORDER,
                                         695,y,139,30,id);
        SendMessageW(edit,EM_SETMARGINS,EC_LEFTMARGIN,MAKELPARAM(ui::px(8),0));
        SetEditInteger(edit,value);
        return edit;
    };
    c.marginEdit=number(263,L"Отступ от края (DIP)",SettingsMarginEditId,g_behavior.edgeMargin);
    c.alignmentEdit=number(329,L"Смещение вдоль края (DIP)",SettingsAlignmentEditId,g_behavior.alignmentOffset);
    c.hideDelayTrack=slider(SettingsBehavior,397,L"Задержка скрытия",SettingsHideDelayTrackId,
                            100,5000,g_behavior.hideDelayMs,c.hideDelayValue);
    CreateSettingsLabel(hwnd,SettingsBehavior,L"Для смещения влево или вверх введите отрицательное число.",250,457,584);

    const auto& hoverSettings=g_behavior.hoverOptions;
    c.hoverMotion=combo(SettingsHover,115,L"Движение значков",6400);
    for(auto name:{L"Без движения",L"Увеличение",L"Подъём",L"Наклон",L"Пружина"})
        AddComboOption(c.hoverMotion,name);
    c.hoverLight=combo(SettingsHover,159,L"Подсветка",6401);
    for(auto name:{L"Без подсветки",L"Свечение",L"Подложка",L"Волна",L"Прожектор",L"Контур"})
        AddComboOption(c.hoverLight,name);
    c.hoverColor=combo(SettingsHover,203,L"Цвет подсветки",6402);
    for(auto name:{L"Сиреневый",L"Синий",L"Мятный",L"Фиолетовый",L"Розовый",L"Оранжевый",L"Белый"})
        AddComboOption(c.hoverColor,name);
    SendMessageW(c.hoverMotion,CB_SETCURSEL,static_cast<int>(hoverSettings.movement),0);
    SendMessageW(c.hoverLight,CB_SETCURSEL,static_cast<int>(hoverSettings.light),0);
    SendMessageW(c.hoverColor,CB_SETCURSEL,hoverSettings.color,0);
    const struct { const wchar_t* name; int low,high,value; } sliders[]{
        {L"Интенсивность",0,100,hoverSettings.strength},
        {L"Скорость",50,200,hoverSettings.speed},
        {L"Плавность",0,100,hoverSettings.smoothing},
        {L"Радиус действия",25,125,hoverSettings.radius}
    };
    for(int i=0;i<4;++i) {
        const auto& f=sliders[i];
        c.hoverTracks[i]=slider(SettingsHover,260+45*i,f.name,6410+i*2,f.low,f.high,f.value,c.hoverValues[i]);
    }
    CreateSettingsLabel(hwnd,SettingsHover,L"Проведите курсором по доку, чтобы проверить эффект.",250,451,584);

    c.animationTrack=slider(SettingsAnimations,127,L"Появление и скрытие",SettingsAnimationTrackId,
                            360,1500,g_behavior.animationMs,c.animationValue);
    c.fastAnimationCheck=toggle(SettingsAnimations,189,L"Повышенная частота анимации (120 Гц и выше)",
                                SettingsFastAnimationId,g_behavior.fastAnimation);
    CreateSettingsLabel(hwnd,SettingsAnimations,L"Более частая отрисовка может увеличить нагрузку во время движения.",250,229,584);
    c.jellyEnabledCheck=toggle(SettingsAnimations,288,L"Эффект желе при перетаскивании",
                               SettingsJellyEnabledId,g_behavior.jellyEnabled);
    c.jellyStrengthTrack=slider(SettingsAnimations,358,L"Сила эффекта",SettingsJellyStrengthTrackId,
                                0,100,g_behavior.jellyStrengthPercent,c.jellyStrengthValue);
    c.jellyInertiaTrack=slider(SettingsAnimations,427,L"Инерция и упругость",SettingsJellyInertiaTrackId,
                               0,100,g_behavior.jellyInertiaPercent,c.jellyInertiaValue);

    c.musicApp=combo(SettingsMusic,124,L"Приложение на панели",SettingsMusicAppId);
    PopulatePlayers(g_musicKey);
    button(SettingsMusic,480,174,354,L"Обновить список приложений",SettingsRefreshAppsId);
    CreateSettingsLabel(hwnd,SettingsMusic,L"1. Выберите приложение и нажмите «Применить».",250,238,584);
    CreateSettingsLabel(hwnd,SettingsMusic,L"2. Включите музыку и нажмите правой кнопкой на значок приложения.",250,280,584);
    CreateSettingsLabel(hwnd,SettingsMusic,L"3. Если трек не появился, выберите источник вверху плеера.",250,322,584);
    CreateSettingsLabel(hwnd,SettingsMusic,L"Левый клик по значку открывает приложение как обычно.",250,391,584);
    CreateSettingsLabel(hwnd,SettingsMusic,L"Чтобы значок остался после закрытия, закрепите его в доке.",250,433,584);

    const auto& opt=tray::options;
    const struct { const wchar_t* name; int low,high,value; } fields[]={
        {L"Размер значков",16,32,opt.icon},{L"Интервал значков",8,20,opt.spacing},
        {L"Высота панели",44,68,opt.height},{L"Прозрачность фона",0,100,opt.transparency},
        {L"Скругление",0,22,opt.radius},{L"Анимация",0,400,opt.duration}};
    for(int i=0;i<6;++i) {
        const auto& f=fields[i];
        c.traySliders[i]=slider(SettingsTray,115+42*i,f.name,5600+i*2,f.low,f.high,f.value,c.trayValues[i]);
    }
    c.trayBlur=toggle(SettingsTray,367,L"Размывать фон",5620,opt.blur);
    c.trayTop=toggle(SettingsTray,409,L"Всегда поверх окон (выкл. — скрывать при перекрытии)",5621,opt.topmost);
    c.trayAuto=toggle(SettingsTray,451,L"Автоскрытие трея · показать в правом нижнем углу",5622,opt.automatic);

    c.autoStartCheck=toggle(SettingsGeneral,127,L"Запускать вместе с Windows",SettingsAutoStartId,IsAutoStartEnabled());
    CreateSettingsLabel(hwnd,SettingsGeneral,L"Папка настроек",250,194,584);
    CreateSettingsLabel(hwnd,SettingsGeneral,g_configRoot.c_str(),250,228,584);
    button(SettingsGeneral,250,284,281,L"Открыть папку настроек",SettingsOpenConfigId);
    button(SettingsGeneral,551,284,283,L"Закреплённые приложения",SettingsOpenAppsId);
    const auto version=L"Graphite Dock для Windows 11   /   "+Utf8ToWide(GRAPHITE_DOCK_VERSION);
    c.replaceCheck=toggle(SettingsGeneral,332,L"Заменить панель задач Windows (экспериментально)",SettingsReplaceId,taskbar::enabled());
    CreateSettingsLabel(hwnd,SettingsGeneral,L"Ctrl+Alt+T   Показать или скрыть панель с треем",250,368,584);
    CreateSettingsLabel(hwnd,SettingsGeneral,L"Ctrl+Alt+F11   Вернуть панель и отключить замену",250,397,584);
    CreateSettingsLabel(hwnd,SettingsGeneral,version.c_str(),250,456,584);
    auto tint=[&](int page,int y,style::Field field,const wchar_t* name) {
        CreateSettingsLabel(hwnd,page,name,250,y,221);
        button(page,480,y,218,L"",6000+2*field);
        button(page,710,y,124,L"Сброс",6100+field);
    };
    auto range=[&](int page,int y,style::Field field,const wchar_t* name) {
        HWND label{};
        auto spec=style::limits[field];
        slider(page,y,name,6000+2*field,spec.low,spec.high,g_style[field],label);
    };
    // Keep common preset buttons visible while switching groups of controls.
    for(const int page:{SettingsPanel,SettingsMenu}) {
        const int base=page==SettingsPanel?6510:6520;
        button(page,250,109,162,L"Жидкое стекло",base+1);
        button(page,422,109,134,L"Графит",base+2);
        button(page,566,109,134,L"Аврора",base+3);
        button(page,710,109,124,L"Сброс",base);
    }
    button(SettingsPanel,250,149,287,L"Фон и стекло",6500);
    button(SettingsPanel,547,149,287,L"Форма и тень",6501);
    button(SettingsMenu,250,149,188,L"Цвета",6502);
    button(SettingsMenu,448,149,188,L"Эффекты",6503);
    button(SettingsMenu,646,149,188,L"Размеры и вид",6504);
    button(SettingsMenu,250,457,584,L"Проверить меню",6530);
    struct SurfaceField { style::Field field; const wchar_t* name; };
    auto group=[&](int tab,std::initializer_list<SurfaceField> fields) {
        const int page=tab<2?SettingsPanel:SettingsMenu;
        auto& controls=c.pageControls[page];
        const auto first=controls.size();
        int y=193;
        for(auto [f,name]:fields) {
            const int id=6600+2*f;
            if(f<style::IconSize) {
                if(style::isColor(f)) tint(page,y,f,name);
                else range(page,y,f,name);
            } else if(style::isColor(f)) {
                CreateSettingsLabel(hwnd,page,name,250,y,221);
                button(page,480,y,218,L"",id);
                button(page,710,y,124,L"Сброс",6700+f);
            } else if(f==style::Direction) {
                auto list=combo(page,y,name,id);
                for(auto option:{L"Поперёк панели",L"Вдоль панели",L"По диагонали"}) AddComboOption(list,option);
            } else if(style::isSwitch(f)) toggle(page,y,name,id,g_style[f]!=0);
            else {
                HWND label{};
                const auto spec=style::limits[f];
                slider(page,y,name,id,spec.low,spec.high,g_style[f],label);
            }
            y+=tab>=2?43:tab==0?38:44;
        }
        c.surfaces[tab].assign(controls.begin()+first,controls.end());
        controls.resize(first);
    };
    group(0,{{style::Background,L"Начальный цвет"},{style::EndColor,L"Конечный цвет"},
             {style::Direction,L"Градиент"},{style::Opacity,L"Непрозрачность фона"},
             {style::Shine,L"Блик на стекле"},{style::Glass,L"Размывать фон средствами Windows"},
             {style::TintColor,L"Оттенок акрила"},{style::Tint,L"Плотность акрила"}});
    group(1,{{style::Radius,L"Скругление"},{style::Padding,L"Отступ по краям"},
             {style::Border,L"Цвет рамки"},{style::Stroke,L"Толщина рамки"},
             {style::BorderAlpha,L"Видимость рамки"},{style::ShadowColor,L"Цвет тени панели"},
             {style::Shade,L"Интенсивность тени"}});
    group(2,{{style::MenuTop,L"Верх фона"},{style::MenuBottom,L"Низ фона"},
             {style::MenuText,L"Текст и значки"},{style::MenuHover,L"Подсветка строки"},
             {style::MenuDanger,L"Команда «Закрыть»"},{style::MenuBorder,L"Рамка"}});
    group(3,{{style::MenuOpacity,L"Непрозрачность фона"},{style::MenuShine,L"Блик на стекле"},
             {style::MenuBlur,L"Размывать фон средствами Windows"},{style::MenuBorderAlpha,L"Видимость рамки"},
             {style::MenuHoverAlpha,L"Сила подсветки"},{style::MenuRules,L"Разделители"}});
    group(4,{{style::MenuWidth,L"Ширина меню"},{style::MenuRow,L"Высота строки"},
             {style::MenuFont,L"Размер текста"},{style::MenuRadius,L"Скругление"},
             {style::MenuIcons,L"Показывать значки"},{style::MenuHeader,L"Показывать заголовок"}});
    HWND shapes=combo(SettingsMarkers,119,L"Вид индикатора",6018);
    for(auto name:{L"Как в теме",L"Точки по числу окон",L"Полоска",L"Скрыть"}) AddComboOption(shapes,name);
    tint(SettingsMarkers,177,style::Marker,L"Цвет индикатора");
    range(SettingsMarkers,235,style::Size,L"Размер метки");
    range(SettingsMarkers,293,style::Alpha,L"Непрозрачность");
    CreateSettingsLabel(hwnd,SettingsMarkers,L"Изменение размера включит точки, если выбрана форма из темы.",250,354,584);
    button(SettingsMarkers,250,454,584,L"Вернуть индикаторы из темы",6111);
    toggle(SettingsDivider,117,L"Разделять закреплённые и запущенные",6024,true);
    tint(SettingsDivider,173,style::Divider,L"Цвет линии");
    range(SettingsDivider,229,style::Weight,L"Толщина");
    range(SettingsDivider,285,style::Length,L"Длина линии");
    range(SettingsDivider,341,style::Space,L"Зазор (% от значка)");
    range(SettingsDivider,397,style::Strength,L"Непрозрачность");
    button(SettingsDivider,250,458,584,L"Сбросить разделитель",6112);
    HWND slots=combo(SettingsProfiles,118,L"Быстрый доступ",6200);
    for(auto name:{L"Профиль 1",L"Профиль 2",L"Профиль 3"}) AddComboOption(slots,name);
    SendMessageW(slots,CB_SETCURSEL,0,0);
    button(SettingsProfiles,250,172,285,L"Примерить профиль",6201);
    button(SettingsProfiles,550,172,284,L"Записать в профиль",6202);
    button(SettingsProfiles,250,225,285,L"Импорт из файла…",6203);
    button(SettingsProfiles,550,225,284,L"Экспорт в файл…",6204);
    CreateSettingsLabel(hwnd,SettingsProfiles,L"Профиль хранит параметры оформления и названия установленных тем.",250,275,584);
    CreateSettingsLabel(hwnd,SettingsProfiles,L"Запись в профиль и импорт набора значков выполняются сразу.",250,310,584);
    button(SettingsProfiles,250,362,285,L"Импорт набора значков…",6205);
    button(SettingsProfiles,550,362,284,L"Сбросить оформление",6206);
    CreateSettingsLabel(hwnd,SettingsProfiles,L"Чтобы заменить один значок, нажмите на него правой кнопкой в доке.",250,431,584);
    SyncStyleControls(hwnd);

    CreateSettingsLabel(hwnd,SettingsInterface,L"Тема настроек",272,121,220);
    auto mode=CreateSettingsControl(hwnd,SettingsInterface,L"COMBOBOX",L"",
        CBS_DROPDOWNLIST|WS_VSCROLL|WS_TABSTOP,522,121,386,180,ui::modeId);
    for(auto label:{L"Как в Windows",L"Тёмная",L"Светлая"}) AddComboOption(mode,label);
    SendMessageW(mode,CB_SETCURSEL,ui::choice.mode,0);
    CreateSettingsLabel(hwnd,SettingsInterface,L"Акцентный цвет",272,193,221);
    constexpr const wchar_t* tones[]={L"Индиго",L"Синий",L"Мятный",L"Сиреневый",L"Розовый",L"Оранжевый"};
    for (int i=0;i<prefs::accentCount;++i)
        CreateSettingsControl(hwnd,SettingsInterface,L"BUTTON",tones[i],WS_TABSTOP,
                              518+i*64,188,58,44,ui::toneBase+i);
    CreateSettingsLabel(hwnd,SettingsInterface,L"Цвет выделяет активный раздел, переключатели и кнопки.",272,254,636);
    auto smooth=CreateSettingsControl(hwnd,SettingsInterface,L"BUTTON",L"Плавные переходы в настройках",
        WS_TABSTOP,272,358,636,38,ui::motionId);
    ui::check(smooth,ui::choice.animate);
    CreateSettingsLabel(hwnd,SettingsInterface,L"Если в Windows отключены эффекты анимации, переходы тоже отключатся.",272,413,636);
    CreateSettingsLabel(hwnd,SettingsInterface,L"Скорость движения самого дока меняется в разделе «Анимации».",272,491,636);
    button(SettingsInterface,272,537,636,L"Вернуть тёмную тему и синий акцент",6321);
    c.status=CreateSettingsLabel(hwnd,-1,L"Настройки сохранены",249,631,265,36,SettingsStatusId);
    button(-1,520,631,114,L"Отмена",SettingsCancelId);
    button(-1,646,631,130,L"Применить",SettingsApplyId);
    button(-1,788,631,144,L"Сохранить",SettingsSaveCloseId);
    UpdateSettingsSliderLabels();
    SetSettingsPage(SettingsAppearance);
    g_settingsReady=true;
}

static bool ApplySettingsCenter(HWND owner) {
    const int themeIndex = static_cast<int>(SendMessageW(g_settingsControls.themeCombo, CB_GETCURSEL, 0, 0));
    if (themeIndex < 0 || themeIndex >= static_cast<int>(g_settingsControls.themeValues.size())) return false;
    const std::wstring selectedTheme = g_settingsControls.themeValues[static_cast<std::size_t>(themeIndex)];
    const int iconThemeIndex = static_cast<int>(SendMessageW(g_settingsControls.iconThemeCombo, CB_GETCURSEL, 0, 0));
    if (iconThemeIndex < 0 || iconThemeIndex >= static_cast<int>(g_settingsControls.iconThemeValues.size())) return false;
    const std::wstring selectedIconTheme = g_settingsControls.iconThemeValues[static_cast<std::size_t>(iconThemeIndex)];

    DockBehaviorSettings candidate = g_behavior;
    const int modeIndex = static_cast<int>(SendMessageW(g_settingsControls.modeCombo, CB_GETCURSEL, 0, 0));
    candidate.mode=static_cast<DockDisplayMode>(std::clamp(modeIndex,0,4));
    const int edgeIndex = static_cast<int>(SendMessageW(g_settingsControls.edgeCombo, CB_GETCURSEL, 0, 0));
    candidate.edge = edgeIndex == 1 ? DockEdge::Top : edgeIndex == 2 ? DockEdge::Left :
        edgeIndex == 3 ? DockEdge::Right : DockEdge::Bottom;
    candidate.edgeMargin = GetEditInteger(g_settingsControls.marginEdit, candidate.edgeMargin, 0, 256);
    candidate.alignmentOffset = GetEditInteger(g_settingsControls.alignmentEdit,
        candidate.alignmentOffset, -4096, 4096);
    candidate.hideDelayMs = static_cast<int>(SendMessageW(g_settingsControls.hideDelayTrack, TBM_GETPOS, 0, 0));
    candidate.animationMs = static_cast<int>(SendMessageW(g_settingsControls.animationTrack, TBM_GETPOS, 0, 0));
    candidate.panelOpacityPercent = static_cast<int>(SendMessageW(g_settingsControls.opacityTrack, TBM_GETPOS, 0, 0));
    candidate.iconSize = static_cast<int>(SendMessageW(g_settingsControls.iconSizeTrack, TBM_GETPOS, 0, 0));
    candidate.iconSpacing = static_cast<int>(SendMessageW(g_settingsControls.iconSpacingTrack, TBM_GETPOS, 0, 0));
    candidate.fastAnimation = settingsui::checked(g_settingsControls.fastAnimationCheck);
    candidate.glassEnabled = settingsui::checked(g_settingsControls.glassCheck);
    candidate.jellyEnabled = g_settingsControls.jellyEnabledCheck &&
        settingsui::checked(g_settingsControls.jellyEnabledCheck);
    candidate.jellyStrengthPercent = static_cast<int>(SendMessageW(g_settingsControls.jellyStrengthTrack, TBM_GETPOS, 0, 0));
    candidate.jellyInertiaPercent = static_cast<int>(SendMessageW(g_settingsControls.jellyInertiaTrack, TBM_GETPOS, 0, 0));
    candidate.hideDelayMs = std::clamp(candidate.hideDelayMs, 100, 5000);
    candidate.animationMs = std::clamp(candidate.animationMs, 360, 1500);
    candidate.panelOpacityPercent = std::clamp(candidate.panelOpacityPercent, 0, 100);
    candidate.iconSize = std::clamp(candidate.iconSize, 32, 80);
    candidate.iconSpacing = std::clamp(candidate.iconSpacing, 0, 40);
    candidate.jellyStrengthPercent = std::clamp(candidate.jellyStrengthPercent, 0, 100);
    candidate.jellyInertiaPercent = std::clamp(candidate.jellyInertiaPercent, 0, 100);

    std::string behaviorText =
        "# Graphite Dock " GRAPHITE_DOCK_VERSION " Settings Center\r\n"
        "mode=" + std::string(candidate.mode == DockDisplayMode::AutoHide ? "auto-hide" :
            candidate.mode == DockDisplayMode::HideOnOverlap ? "hide-on-overlap" :
            candidate.mode == DockDisplayMode::Reserve ? "reserve" :
            candidate.mode == DockDisplayMode::Overlay ? "overlay" : "always-visible") + "\r\n";
    behaviorText += "position=" + std::string(candidate.edge == DockEdge::Top ? "top" :
        candidate.edge == DockEdge::Left ? "left" : candidate.edge == DockEdge::Right ? "right" : "bottom") + "\r\n";
    behaviorText += "edge_margin=" + std::to_string(candidate.edgeMargin) + "\r\n";
    behaviorText += "alignment_offset=" + std::to_string(candidate.alignmentOffset) + "\r\n";
    behaviorText += "hide_delay_ms=" + std::to_string(candidate.hideDelayMs) + "\r\n";
    behaviorText += "animation_ms=" + std::to_string(candidate.animationMs) + "\r\n";
    behaviorText += "panel_opacity=" + std::to_string(candidate.panelOpacityPercent) + "\r\n";
    behaviorText += "icon_size=" + std::to_string(candidate.iconSize) + "\r\n";
    behaviorText += "icon_spacing=" + std::to_string(candidate.iconSpacing) + "\r\n";
    behaviorText += "fast_animation=" + std::string(candidate.fastAnimation ? "true" : "false") + "\r\n";
    behaviorText += "glass_enabled=" + std::string(candidate.glassEnabled ? "true" : "false") + "\r\n";
    behaviorText += "jelly_enabled=" + std::string(candidate.jellyEnabled ? "true" : "false") + "\r\n";
    behaviorText += "jelly_strength=" + std::to_string(candidate.jellyStrengthPercent) + "\r\n";
    behaviorText += "jelly_inertia=" + std::to_string(candidate.jellyInertiaPercent) + "\r\n";
    behaviorText += "hover=" + hover::encode(candidate.hoverOptions) + "\r\n";
    behaviorText += "layout_profile=whitesur-compact-v1\r\n";

    const auto selectedPlayer=SelectedPlayerKey();
    if(!SavePlayer(owner,selectedPlayer,selectedPlayer==g_musicKey?g_musicSource:L"")) return false;
    const auto& tc=g_settingsControls;
    auto readTray=[&](int i){return static_cast<int>(SendMessageW(tc.traySliders[i],TBM_GETPOS,0,0));};
    const tray::Options trayOptions{readTray(0),readTray(1),readTray(2),readTray(3),readTray(4),readTray(5),
        settingsui::checked(tc.trayBlur),settingsui::checked(tc.trayTop),settingsui::checked(tc.trayAuto)};
    if (!trayOptions.valid() || !WriteSettingsFileAtomically(ConfigFile(L"tray.txt"),tray::encode(trayOptions)) ||
        !WriteSettingsFileAtomically(ConfigFile(L"interface.txt"),prefs::encode(settingsui::choice)) ||
        !WriteSettingsFileAtomically(ConfigFile(L"appearance.graphitestyle"),StyleData(selectedTheme,selectedIconTheme)) ||
        !WriteSettingsFileAtomically(ConfigFile(L"theme.txt"), WideToUtf8(selectedTheme + L"\r\n")) ||
        !WriteSettingsFileAtomically(ConfigFile(L"behavior.txt"), behaviorText) ||
        !WriteSettingsFileAtomically(ConfigFile(L"icon-theme.txt"), WideToUtf8(selectedIconTheme + L"\r\n"))) {
        MessageBoxW(owner, L"Не удалось сохранить настройки. Проверьте доступ к папке конфигурации.",
                    L"Graphite Dock", MB_OK | MB_ICONWARNING);
        return false;
    }

    const bool autoStartWanted = g_settingsControls.autoStartCheck &&
        settingsui::checked(g_settingsControls.autoStartCheck);
    const bool autoStartConfigured = IsAutoStartEnabled();
    const bool autoStartNeedsUpdate = autoStartWanted
        ? (!autoStartConfigured || !IsAutoStartPathCurrent())
        : autoStartConfigured;
    if (autoStartNeedsUpdate && !SetAutoStartEnabled(autoStartWanted)) {
        MessageBoxW(owner,
            L"Основные настройки сохранены, но не удалось обновить автозапуск Windows. Проверьте доступ к разделу HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Run.",
            L"Graphite Dock", MB_OK | MB_ICONWARNING);
        return false;
    }

    if(g_settingsControls.replaceCheck &&
       !ApplyTaskbarMode(owner,settingsui::checked(g_settingsControls.replaceCheck))) return false;
    tray::configure(trayOptions);
    graphite::saved=settingsui::choice;
    g_behavior = candidate;
    SetBehaviorPeriod(g_hwnd, 90);
    const bool iconsChanged = g_iconThemeName != selectedIconTheme;
    g_iconThemeName = selectedIconTheme;
    LoadTheme();
    g_savedBehavior = g_behavior;
    g_savedTheme = g_theme; g_savedStyle=g_style; g_savedBase=g_baseTheme;
    g_previewChanged = false;
    if (iconsChanged) for (auto& item : g_items) {
        item.iconAccent = IconAccentForPath(item.processPath.empty() ? item.path : item.processPath,
                                            item.fixedPosition);
        if (item.fixedPosition) continue;
        if (item.pinned) {
            ApplyIconThemeOverride(item);
        } else {
            const fs::path themedFile = ResolveIconThemeFile(item.path, item.processPath, item.appUserModelId);
            item.themedIconPath = themedFile.empty() ? std::wstring{} : themedFile.wstring();
            item.decodedIconPixels.clear();
            item.decodedIconWidth = item.decodedIconHeight = 0;
            QueueRuntimeIconTask(RuntimeIconTask{
                item.id, item.path, item.processPath,
                item.windows.empty() ? nullptr : item.windows.front(), item.themedIconPath
            });
        }
    }
    if (iconsChanged) {
        g_renderer.InvalidateIconCache();
        settingsui::preview.renderer.InvalidateIconCache();
    }
    settingsui::preview.dirty=true;
    InvalidateRect(owner,nullptr,FALSE);
    if (!SaveAllItems()) {
        MessageBoxW(owner, L"Настройки сохранены, но не удалось записать список приложений.",
                    L"Graphite Dock", MB_OK | MB_ICONWARNING);
        return false;
    }

    HideWindowPreview();
    LayoutWindow();
    if (g_hwnd && IsWindow(g_hwnd)) {
        StartAnimation(g_hwnd);
        DrawDock();
    }
    if (g_settingsControls.status) SetWindowTextW(g_settingsControls.status, L"Настройки сохранены");
    return true;
}

static void ShowSettingsCenter(HWND owner) {
    HideWindowPreview();
    g_hoveredPreviewItemId = 0;
    g_hoverStartedAt = 0;
    if (owner && IsWindow(owner)) {
        KillTimer(owner, kWindowPreviewTimerId);
        g_windowPreviewTimerActive = false;
    }
    if (g_settingsHwnd && IsWindow(g_settingsHwnd)) {
        ShowWindow(g_settingsHwnd, IsIconic(g_settingsHwnd) ? SW_RESTORE : SW_SHOWNORMAL);
        SetForegroundWindow(g_settingsHwnd);
        return;
    }
    HWND settings = CreateWindowExW(WS_EX_APPWINDOW, kSettingsWindowClass,
        L"Graphite Dock — Настройки", WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 780, 650, nullptr, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    if (!settings) {
        MessageBoxW(owner, L"Не удалось открыть окно настроек.", L"Graphite Dock", MB_OK | MB_ICONERROR);
        return;
    }
    g_settingsHwnd = settings;
    ShowWindow(settings, SW_SHOWNORMAL);
    UpdateWindow(settings);
    SetForegroundWindow(settings);
}

static void PreviewAppearance(bool reloadTheme) {
    auto& c=g_settingsControls;
    const auto value=[](HWND track) { return static_cast<int>(SendMessageW(track,TBM_GETPOS,0,0)); };
    if (reloadTheme) {
        const auto n=static_cast<std::size_t>(SendMessageW(c.themeCombo,CB_GETCURSEL,0,0));
        if (n<c.themeValues.size() && IsSafeIconThemeName(c.themeValues[n])) {
            DockThemeConfig next{};
            if (LoadDockTheme(g_resourceRoot/L"assets-themes"/c.themeValues[n]/L"dock.theme",next)) g_baseTheme=next;
        }
    }
    const auto previous=g_theme;
    g_theme=g_style.apply(g_baseTheme);
    reloadTheme=reloadTheme || previous.horizPadding!=g_theme.horizPadding || previous.lineWidth!=g_theme.lineWidth;
    const int size=value(c.iconSizeTrack), gap=value(c.iconSpacingTrack);
    const bool resize=reloadTheme || size!=g_behavior.iconSize || gap!=g_behavior.iconSpacing;
    g_behavior.iconSize=size;
    g_behavior.iconSpacing=gap;
    g_behavior.panelOpacityPercent=value(c.opacityTrack);
    g_behavior.glassEnabled=settingsui::checked(c.glassCheck);
    if(settingsui::page==SettingsAppearance) {
        SendDlgItemMessageW(g_settingsHwnd,6600+2*style::Opacity,TBM_SETPOS,TRUE,g_behavior.panelOpacityPercent);
        SetDlgItemTextW(g_settingsHwnd,6601+2*style::Opacity,(std::to_wstring(g_behavior.panelOpacityPercent)+L"%").c_str());
        settingsui::check(GetDlgItem(g_settingsHwnd,6600+2*style::Glass),g_behavior.glassEnabled);
    }
    g_previewChanged=true;
    settingsui::preview.dirty=true;
    if(settingsui::page==SettingsAppearance && g_settingsHwnd) {
        settingsui::refreshPreview(g_settingsHwnd);
        for(int i=0;i<3;++i) {
            if(auto preset=GetDlgItem(g_settingsHwnd,settingsui::presetBase+i))
                InvalidateRect(preset,nullptr,FALSE);
        }
    }
    if (resize) LayoutWindow();
    StartAnimation(g_hwnd);
}

static bool ImportPack(HWND hwnd) {
    Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
    if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(dialog.GetAddressOf())))) return false;
    if(FAILED(dialog->SetOptions(FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST))) return false;
    auto hr=dialog->Show(hwnd);
    if(FAILED(hr)) return hr==HRESULT_FROM_WIN32(ERROR_CANCELLED);
    Microsoft::WRL::ComPtr<IShellItem> dir;
    PWSTR raw=nullptr;
    if(FAILED(dialog->GetResult(dir.GetAddressOf())) || FAILED(dir->GetDisplayName(SIGDN_FILESYSPATH,&raw))) return false;
    fs::path root(raw);
    CoTaskMemFree(raw);
    const auto name=root.filename().wstring();
    if(!IsSafeIconThemeName(name) || !_wcsicmp(name.c_str(),L"System") || !FindIconThemeDirectory(name).empty()) return false;
    std::error_code ec;
    std::vector<fs::path> paths;
    size_t total=0,images=0;
    for(const wchar_t* folder:{L"",L"icons",L"apps/scalable",L"apps/256",L"apps/128"}) {
        auto src=root/folder;
        if(!fs::is_directory(src,ec)) continue;
        if(*folder && (GetFileAttributesW(src.c_str())&FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        for(fs::directory_iterator it(src,ec),end; !ec && it!=end;it.increment(ec)) {
            const auto& file=it->path();
            if((GetFileAttributesW(file.c_str())&FILE_ATTRIBUTE_REPARSE_POINT) || !it->is_regular_file(ec)) continue;
            const auto ext=LowercaseIdentity(file.extension().wstring());
            if(ext==L".png" || ext==L".svg" || ext==L".ico" || ext==L".bmp" || ext==L".jpg" || ext==L".jpeg") ++images;
            else if(*folder || file.filename()!=L"mappings.txt") continue;
            const auto bytes=it->file_size(ec);
            if(ec || bytes>16777216 || (total+=bytes)>268435456 || paths.size()>=8192) return false;
            paths.push_back(fs::path(folder)/file.filename());
        }
        if(ec) return false;
    }
    const auto dest=g_userIconThemesRoot/name;
    if(!images || !fs::create_directory(dest,ec)) return false;
    for(const auto& rel:paths) {
        fs::create_directories((dest/rel).parent_path(),ec);
        if(ec || !fs::copy_file(root/rel,dest/rel,ec)) { fs::remove_all(dest,ec); return false; }
    }
    auto& c=g_settingsControls;
    c.iconThemeValues.push_back(name);
    AddComboOption(c.iconThemeCombo,name.c_str());
    SelectComboText(c.iconThemeCombo,c.iconThemeValues,name);
    SetWindowTextW(c.status,L"Набор выбран. Примените");
    return true;
}
static void StyleAction(HWND hwnd,int id) {
    auto& c=g_settingsControls;
    auto& v=g_style.v;
    bool reload=false;
    if(id>=6500 && id<=6504) {
        (id<6502?c.panelTab:c.menuTab)=id-6500;
        ShowSurfaceTab(hwnd,settingsui::page);
        return;
    }
    if(id==6530) {
        RECT anchor{};
        GetWindowRect(GetDlgItem(hwnd,id),&anchor);
        // Preview commands have no application actions attached.
        TrackDarkDockMenu(hwnd,{anchor,popup::Side::Above},
            {{1,L"Сделать плеером",true,false,L"\uE8D6"},
             {2,L"Открыть в новом окне",true,false,L"\uE8A7"},
             {3,L"Открепить от дока",true,false,L"\uE77A"},
             {4,L"Заменить значок…",true,false,L"\uEB9F"},
             {0,L"",false,true},{5,L"Закрыть",true,false,L"\uE711",{},true}},
             L"Пример меню",g_trayIcon,&g_style);
        return;
    }
    if(id==6205) {
        if(!ImportPack(hwnd)) MessageBoxW(hwnd,L"Проверьте имя папки и файлы. Существующий набор нельзя заменить.",L"Импорт значков",MB_ICONWARNING);
        return;
    }
    if(id>=6201 && id<=6206) {
        style::Style next;
        std::wstring panel=L"Transparent",pack=L"WhiteSur";
        if(id!=6206) {
            const bool save=id==6202 || id==6204;
            fs::path file;
            if(id>=6203) {
                file=PickAsset(hwnd,save,false);
                if(file.empty()) return;
            } else {
                int slot=1+static_cast<int>(SendDlgItemMessageW(hwnd,6200,CB_GETCURSEL,0,0));
                file=g_configRoot/(L"profile-"+std::to_wstring(slot)+L".graphitestyle");
                std::error_code ec;
                if(save && fs::exists(file,ec) && MessageBoxW(hwnd,L"Заменить сохранённый профиль?",L"Graphite Dock",MB_YESNO|MB_DEFBUTTON2)!=IDYES) return;
            }
            if(save) {
                auto i=static_cast<size_t>(SendMessageW(c.themeCombo,CB_GETCURSEL,0,0));
                auto j=static_cast<size_t>(SendMessageW(c.iconThemeCombo,CB_GETCURSEL,0,0));
                bool ok=i<c.themeValues.size() && j<c.iconThemeValues.size() &&
                    WriteSettingsFileAtomically(file,StyleData(c.themeValues[i],c.iconThemeValues[j]));
                SetWindowTextW(c.status,ok?L"Профиль записан":L"Ошибка записи");
                return;
            }
            if(!ReadStyleFile(file,next,&panel,&pack)) {
                SetWindowTextW(c.status,L"Профиль пуст или повреждён");
                return;
            }
        }
        auto select=[](HWND combo,const auto& values,const std::wstring& key) {
            if(std::find(values.begin(),values.end(),key)==values.end()) return false;
            SelectComboText(combo,values,key);
            return true;
        };
        bool a=select(c.themeCombo,c.themeValues,panel),b=select(c.iconThemeCombo,c.iconThemeValues,pack);
        if(!a || !b) MessageBoxW(hwnd,L"Отсутствующие темы заменены текущими.",L"Graphite Dock",MB_ICONINFORMATION);
        g_style=next;
        SendMessageW(c.iconSizeTrack,TBM_SETPOS,TRUE,next[style::IconSize]);
        SendMessageW(c.iconSpacingTrack,TBM_SETPOS,TRUE,next[style::Spacing]);
        SendMessageW(c.opacityTrack,TBM_SETPOS,TRUE,next[style::Opacity]);
        settingsui::check(c.glassCheck,next[style::Glass]!=0);
        reload=true;
    } else if(id>=6510 && id<=6513) {
        g_style.panelPreset(static_cast<style::Preset>(id-6510));
        SendMessageW(c.opacityTrack,TBM_SETPOS,TRUE,v[style::Opacity]);
        settingsui::check(c.glassCheck,v[style::Glass]!=0);
    } else if(id>=6520 && id<=6523) {
        g_style.menuPreset(static_cast<style::Preset>(id-6520));
    } else if(id>=6700 && id<6700+style::Count) {
        const int f=id-6700;
        v[f]=style::limits[f].initial;
    } else if(id>=6100 && id<=6103) {
        int f=id-6100;
        v[f]=style::limits[f].initial;
    } else if(id>=6110 && id<=6112) {
        for(int i=0;i<style::IconSize;++i) {
            int group=i<=1?0:i==2?1:i==3?2:i<style::Shape?0:i<style::Separate?1:2;
            if(group==id-6110) v[i]=style::limits[i].initial;
        }
    } else if((id>=6000 && id<=6006) || (id>=6600 && style::isColor((id-6600)/2))) {
        int f=(id-(id>=6600?6600:6000))/2;
        static COLORREF palette[16]{};
        CHOOSECOLORW dlg{};
        dlg.lStructSize=sizeof(dlg);
        dlg.hwndOwner=hwnd;
        dlg.lpCustColors=palette;
        dlg.rgbResult=WinColor(v[f]<0?(f==0?0x202838:0x80ceff):v[f]);
        dlg.Flags=CC_FULLOPEN|CC_RGBINIT;
        if(!ChooseColorW(&dlg)) return;
        auto rgb=dlg.rgbResult;
        v[f]=(GetRValue(rgb)<<16)|(GetGValue(rgb)<<8)|GetBValue(rgb);
        if((f==style::Background || f==style::EndColor) && !g_behavior.panelOpacityPercent) SendMessageW(c.opacityTrack,TBM_SETPOS,TRUE,65);
        if(f==style::Border && v[style::Stroke]==0) v[style::Stroke]=1;
    } else if(id>=6600 && id<6600+2*style::Count) {
        const int f=(id-6600)/2;
        if(f==style::Glass) settingsui::check(c.glassCheck,!settingsui::checked(c.glassCheck));
        else if(style::isSwitch(f)) v[f]=!v[f];
        else {
            const int x=static_cast<int>(SendDlgItemMessageW(hwnd,id,f==style::Direction?CB_GETCURSEL:TBM_GETPOS,0,0));
            if(x<style::limits[f].low || x>style::limits[f].high) return;
            v[f]=x;
            if(f==style::Opacity) SendMessageW(c.opacityTrack,TBM_SETPOS,TRUE,x);
        }
    } else if(id==6018) {
        int n=static_cast<int>(SendDlgItemMessageW(hwnd,id,CB_GETCURSEL,0,0));
        if(n<0 || n>3) return;
        v[style::Shape]=n;
    } else if(id==6024) v[style::Separate]=!v[style::Separate];
    else if(id>=6008 && id<=6032) {
        int f=(id-6000)/2;
        v[f]=static_cast<int>(SendDlgItemMessageW(hwnd,id,TBM_GETPOS,0,0));
        if(f==style::Size && !v[style::Shape]) v[style::Shape]=1;
    } else return;
    SyncStyleControls(hwnd);
    if(id==6024 || id==6026 || id==6030 || id==6112) LayoutWindow();
    UpdateSettingsSliderLabels();
    PreviewAppearance(reload);
    SetWindowTextW(c.status,L"Есть изменения");
}

static LRESULT CALLBACK SettingsCenterWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    namespace ui=settingsui;
    auto& c=g_settingsControls;
    switch (message) {
    case WM_CREATE: {
        g_settingsHwnd=hwnd;
        auto config=ReadUtf8Lines(ConfigFile(L"interface.txt"));
        ui::choice=config.empty()?prefs::Choice{}:prefs::decode(WideToUtf8(config.front()));
        ui::applyTheme(hwnd);
        ui::fit(hwnd,GetDpiForWindow(hwnd),MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST));
        CreateSettingsCenterControls(hwnd);
        return 0;
    }
    case WM_DPICHANGED:
        ui::fit(hwnd,HIWORD(wParam),MonitorFromRect(reinterpret_cast<RECT*>(lParam),MONITOR_DEFAULTTONEAREST));
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_NCHITTEST: {
        POINT p{GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd,&p);
        if(p.x>=ui::px(64) && p.x<ui::px(ui::width) && p.y>=0 && p.y<ui::px(56))
            return HTCAPTION;
        break;
    }
    case WM_PAINT:
        ui::paint(hwnd,[](HDC dc,RECT area) {
            return settingsui::preview.paint(dc,area,g_items,g_theme,g_style,
                _wcsicmp(g_iconThemeName.c_str(),L"WhiteSur")==0,g_behavior.iconSize,
                g_behavior.iconSpacing,g_behavior.panelOpacityPercent,g_behavior.glassEnabled,settingsui::scale);
        });
        return 0;
    case WM_TIMER:
        if(wParam==ui::animationId) { ui::tick(hwnd); return 0; }
        break;
    case WM_SETTINGCHANGE:
        if(g_settingsReady) ui::applyTheme(hwnd);
        break;
    case WM_MEASUREITEM: {
        auto* m=reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
        if (m && m->CtlType==ODT_COMBOBOX) { m->itemHeight=ui::px(28); return TRUE; }
        break;
    }
    case WM_DRAWITEM:
        if (lParam) return ui::draw(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
        break;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        const auto dc=reinterpret_cast<HDC>(wParam);
        const int id=GetDlgCtrlID(reinterpret_cast<HWND>(lParam));
        const bool status=id==SettingsStatusId;
        const bool field=message==WM_CTLCOLOREDIT || message==WM_CTLCOLORLISTBOX;
        const auto bg=field?ui::field:status?ui::canvas:ui::card;
        SetBkColor(dc,bg);
        SetTextColor(dc,status?ui::muted:(!field && id>0)?ui::accent:ui::ink);
        return reinterpret_cast<LRESULT>(field?ui::fieldBrush:status?ui::canvasBrush:ui::cardBrush);
    }
    case WM_NOTIFY: {
        auto* hdr=reinterpret_cast<NMHDR*>(lParam);
        if (hdr && hdr->code==NM_CUSTOMDRAW) {
            wchar_t name[64]{};
            GetClassNameW(hdr->hwndFrom,name,64);
            if (!_wcsicmp(name,TRACKBAR_CLASSW)) return ui::slider(*reinterpret_cast<NMCUSTOMDRAW*>(lParam));
        }
        break;
    }
    case WM_HSCROLL:
        if (g_settingsReady) {
            if(lParam) {
                HWND track=reinterpret_cast<HWND>(lParam);
                InvalidateRect(track,nullptr,FALSE);
                int id=GetDlgCtrlID(track);
                if((id>=6008 && id<=6032) || (id>=6600 && id<6600+2*style::Count)) { StyleAction(hwnd,id); return 0; }
            }
            UpdateSettingsSliderLabels();
            SetWindowTextW(c.status,L"Есть изменения");
            if (ui::page==SettingsAppearance) PreviewAppearance(false);
            if (ui::page==SettingsHover) PreviewHover();
        }
        return 0;
    case WM_COMMAND: {
        if (!g_settingsReady) return 0;
        const int command = LOWORD(wParam);
        const int event=HIWORD(wParam);
        if(command==ui::closeId && event==BN_CLICKED) { DestroyWindow(hwnd);return 0; }
        if(command==ui::minimizeId && event==BN_CLICKED) { ShowWindow(hwnd,SW_MINIMIZE);return 0; }
        if (event==CBN_SELCHANGE || event==CBN_CLOSEUP || event==CBN_DROPDOWN) {
            if(lParam) InvalidateRect(reinterpret_cast<HWND>(lParam),nullptr,FALSE);
        }
        if(command==ui::modeId && event==CBN_SELCHANGE) {
            const auto idx=SendDlgItemMessageW(hwnd,command,CB_GETCURSEL,0,0);
            if(idx>=0 && idx<=2) ui::choice.mode=static_cast<int>(idx);
        } else if(command>=ui::toneBase && command<ui::toneBase+prefs::accentCount && event==BN_CLICKED) {
            ui::choice.accent=command-ui::toneBase;
        } else if(command==ui::motionId && event==BN_CLICKED) {
            ui::choice.animate=!ui::choice.animate;
            ui::check(GetDlgItem(hwnd,command),ui::choice.animate);
        } else if(command==6321 && event==BN_CLICKED) {
            ui::choice.mode=prefs::Choice{}.mode;
            ui::choice.accent=prefs::Choice{}.accent;
            SendDlgItemMessageW(hwnd,ui::modeId,CB_SETCURSEL,ui::choice.mode,0);
        } else if(command>=ui::modeId && command<=6321) return 0;
        if(command>=ui::modeId && command<=6321) {
            ui::applyTheme(hwnd);
            SetWindowTextW(c.status,L"Есть изменения");
            return 0;
        }
        if(command==SettingsRefreshAppsId && event==BN_CLICKED) {
            PopulatePlayers(SelectedPlayerKey());
            return 0;
        }
        if(command>=6500 && command<6700+style::Count) {
            if(command==6600+2*style::Direction ? event==CBN_SELCHANGE : event==BN_CLICKED)
                StyleAction(hwnd,command);
            return 0;
        }
        if(command>=6000 && command<=6206) {
            if(command!=6200 && (event==BN_CLICKED || (command==6018 && event==CBN_SELCHANGE)))
                StyleAction(hwnd,command);
            return 0;
        }
        if (command>=ui::navBase && command<ui::navBase+SettingsPageCount && event==BN_CLICKED) {
            SetSettingsPage(command-ui::navBase);
            return 0;
        }
        if (command>=ui::presetBase && command<ui::presetBase+3 && event==BN_CLICKED) {
            constexpr int sizes[]={40,48,60};
            constexpr int gaps[]={6,12,9};
            const int preset=command-ui::presetBase;
            SendMessageW(c.iconSizeTrack,TBM_SETPOS,TRUE,sizes[preset]);
            SendMessageW(c.iconSpacingTrack,TBM_SETPOS,TRUE,gaps[preset]);
            UpdateSettingsSliderLabels();
            SetWindowTextW(c.status,L"Есть изменения");
            PreviewAppearance(false);
            return 0;
        }
        if (ui::isSwitch(command) && event==BN_CLICKED) {
            const auto sw=reinterpret_cast<HWND>(lParam);
            ui::check(sw,!ui::checked(sw));
            SetWindowTextW(c.status,L"Есть изменения");
            if (command==SettingsGlassId) PreviewAppearance(false);
            return 0;
        }
        if (event==CBN_SELCHANGE || event==EN_CHANGE) {
            SetWindowTextW(c.status,L"Есть изменения");
            if (command==SettingsThemeComboId) PreviewAppearance(true);
            if (command>=6400 && command<=6402 && event==CBN_SELCHANGE) PreviewHover();
            return 0;
        }
        if (command == SettingsApplyId && HIWORD(wParam) == BN_CLICKED) {
            ApplySettingsCenter(hwnd);
            return 0;
        }
        if (command == SettingsSaveCloseId && HIWORD(wParam) == BN_CLICKED) {
            if (ApplySettingsCenter(hwnd)) DestroyWindow(hwnd);
            return 0;
        }
        if (command == SettingsCancelId && HIWORD(wParam) == BN_CLICKED) {
            DestroyWindow(hwnd);
            return 0;
        }
        if (command == SettingsOpenConfigId || command == SettingsOpenAppsId ||
            command == SettingsOpenIconThemesId) {
            const fs::path target = command == SettingsOpenConfigId ? g_configRoot :
                command == SettingsOpenAppsId ? ConfigFile(L"apps.txt") :
                g_userIconThemesRoot;
            ShellExecuteW(hwnd, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd,ui::animationId);
        g_settingsReady=false;
        g_settingsHwnd=nullptr;
        if (g_previewChanged) {
            g_behavior=g_savedBehavior;
            g_theme=g_savedTheme; g_style=g_savedStyle; g_baseTheme=g_savedBase;
            g_previewChanged=false;
            if (IsWindow(g_hwnd)) { LayoutWindow(); DrawDock(); StartAnimation(g_hwnd); }
        }
        return 0;
    case WM_NCDESTROY:
        ui::release();
        g_settingsControls=SettingsCenterControls{};
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

enum TrayMenuCommand : UINT {
    TrayMenuSettings = 7101,
    TrayMenuShowDock = 7102,
    TrayMenuHideDock = 7103,
    TrayMenuRestart = 7105,
    TrayMenuExit = 7104
};

static bool AddTrayIcon(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    if (g_trayIconAdded) return true;
    if (!g_trayIcon) {
        const std::wstring executable = CurrentExecutablePath();
        if (!executable.empty()) {
            HICON largeIcon{};
            HICON smallIcon{};
            if (ExtractIconExW(executable.c_str(), 0, &largeIcon, &smallIcon, 1) > 0) {
                g_trayIcon = largeIcon ? largeIcon : smallIcon;
                if (largeIcon && smallIcon) DestroyIcon(smallIcon);
                else if (smallIcon) g_trayIcon = smallIcon;
            }
        }
        if (!g_trayIcon) {
            const auto startItem = std::find_if(g_items.begin(), g_items.end(), [](const DockItem& item) {
                return item.fixedPosition && item.icon;
            });
            if (startItem != g_items.end()) g_trayIcon = CopyIcon(startItem->icon);
        }
        if (!g_trayIcon) g_trayIcon = CopyIcon(LoadIconW(nullptr, IDI_APPLICATION));
    }
    if (!g_trayIcon) return false;

    tray::setIcon(g_trayIcon);
    g_trayNotifyData = NOTIFYICONDATAW{};
    g_trayNotifyData.cbSize = sizeof(g_trayNotifyData);
    g_trayNotifyData.hWnd = hwnd;
    g_trayNotifyData.uID = kTrayIconId;
    g_trayNotifyData.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_trayNotifyData.uCallbackMessage = kTrayCallbackMessage;
    g_trayNotifyData.hIcon = g_trayIcon;
    wcsncpy_s(g_trayNotifyData.szTip, ARRAYSIZE(g_trayNotifyData.szTip), L"Graphite Dock", _TRUNCATE);
    if (!Shell_NotifyIconW(NIM_ADD, &g_trayNotifyData)) return false;
    g_trayIconAdded = true;
    g_trayNotifyData.uVersion = NOTIFYICON_VERSION;
    Shell_NotifyIconW(NIM_SETVERSION, &g_trayNotifyData);
    return true;
}

static void RemoveTrayIcon() noexcept {
    if (g_trayIconAdded) {
        Shell_NotifyIconW(NIM_DELETE, &g_trayNotifyData);
        g_trayIconAdded = false;
    }
    if (g_trayIcon) {
        DestroyIcon(g_trayIcon);
        g_trayIcon = nullptr;
    }
    tray::setIcon(g_trayIcon);
    g_trayNotifyData = NOTIFYICONDATAW{};
}

static void SetDockVisibleFromTray(HWND hwnd, bool visible) {
    if (!hwnd || !IsWindow(hwnd)) return;
    if (!visible) {
        g_prepareUntil=0;
        tray::cancelPreparation();
        taskbar::reveal(true);
        RefreshTaskbarLayout();
        g_shellPanels.reset(hwnd);
        ResetMenuFit();
        g_trayDockManuallyHidden = true;
        g_glass.hide();
        HideWindowPreview();
        g_mouseInside = false;
        g_mouseX = 0;
        g_dockVisibilityAnimating = false;
        g_dockVisibilityProgress = 1.0f;
        g_dockVisibilityStartProgress = 1.0f;
        g_dockVisibilityTargetProgress = 1.0f;
        ShowWindow(hwnd, SW_HIDE);
        return;
    }

    const bool wasHidden = g_trayDockManuallyHidden;
    g_trayDockManuallyHidden = false;
    SetBehaviorPeriod(hwnd, 90);
    if (wasHidden) {
        // Recreate the fully-hidden geometry first, then animate the dock back
        // to its visible position using the regular easing path.
        g_dockVisibilityProgress = 1.0f;
        g_dockVisibilityStartProgress = 1.0f;
        g_dockVisibilityTargetProgress = 1.0f;
        g_dockVisibilityAnimating = false;
    }
    LayoutWindow();
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    SetDockVisibilityTarget(false, hwnd);
    DrawDock();
    StartAnimation(hwnd);
    g_lastDockPointerAt = GetTickCount64();
}

static void ShowTrayContextMenu(HWND hwnd) {
    if(g_dockContextMenuOpen) return;
    POINT point{};
    if(!GetCursorPos(&point)) return;
    std::vector<DarkDockMenuEntry> entries={
        {TrayMenuSettings,L"Настройки…",true,false,L"\uE713"},
        PageChoices(),
        {menuDiagnostics,L"Диагностика…",true,false,L"\uE9D9"},
        {0,L"",false,true},
        {g_trayDockManuallyHidden?TrayMenuShowDock:TrayMenuHideDock,
         g_trayDockManuallyHidden?L"Показать док":L"Скрыть док",true,false,
         g_trayDockManuallyHidden?L"\uE7B3":L"\uED1A"},
        {0,L"",false,true},
        {TrayMenuRestart,L"Перезапустить",true,false,L"\uE72C"},
        {TrayMenuExit,L"Выход",true,false,L"\uE7E8",{},true}
    };
    if(taskbar::enabled()) entries.insert(entries.begin()+1,NativeTrayEntry());
    HideWindowPreview();
    g_dockContextMenuOpen=true;
    g_lastDockPointerAt=GetTickCount64();
    SetForegroundWindow(hwnd);
    const UINT command=TrackDarkDockMenu(nullptr,{{point.x,point.y,point.x,point.y},popup::Side::Above},
                                        entries,L"Graphite Dock",g_trayIcon);
    g_dockContextMenuOpen=false;
    g_lastDockPointerAt=GetTickCount64();
    if(RouteMenuShortcut(hwnd,command)) return;

    switch (command) {
    case TrayMenuSettings:
        ShowSettingsCenter(hwnd);
        break;
    case TrayMenuShowDock:
        SetDockVisibleFromTray(hwnd, true);
        break;
    case TrayMenuHideDock:
        SetDockVisibleFromTray(hwnd, false);
        break;
    case TrayMenuRestart:
        g_restartRequested=true;
        [[fallthrough]];
    case TrayMenuExit:
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        break;
    default:
        break;
    }
}

struct ScopedSingleInstanceMutex {
    HANDLE handle{};
    bool owns{};
    ~ScopedSingleInstanceMutex() {
        if (handle) {
            if (owns) ReleaseMutex(handle);
            CloseHandle(handle);
        }
    }
};

static void RunDockFrame() {
    if(!g_animationTimerRunning || !g_hwnd) return;
    UpdateDragTargetFromCursor(g_hwnd);
    if(g_dockVisibilityAnimating) UpdateDockVisibilityAnimation(g_hwnd);
    const bool resizing=g_menuMotion.running;
    const bool icons=UpdateAnimation();
    const bool preview=AdvanceWindowPreviewAnimation();
    DrawDock();
    if(resizing && !g_menuMotion.running && !g_shellPanels.blocksHover() && !g_trayDockManuallyHidden) {
        UpdateDockHoverStateFromPhysicalCursor(g_hwnd);
        if(g_mouseInside) {
            EnsureWindowPreviewTimer(g_hwnd);
            return;
        }
    }
    if(icons || preview || g_dockVisibilityAnimating || g_menuMotion.running) return;
    if(g_animationTimerUsesWaitable) CancelWaitableTimer(g_animationWaitableTimer);
    else KillTimer(g_hwnd,1);
    g_animationTimerRunning=false;
    g_animationTimerUsesWaitable=false;
    EndAnimationTimerResolution();
    g_lastAnimationCounter.QuadPart=0;
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (g_taskbarCreatedMessage != 0 && message == g_taskbarCreatedMessage) {
        // Explorer recreates the notification area after a shell restart.
        g_trayIconAdded = false;
        tray::refresh();
        if (!AddTrayIcon(hwnd)) SetTimer(hwnd, kShellRecoveryTimerId, 1500, nullptr);
        if (!g_trayDockManuallyHidden) {
            LayoutWindow();
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            DrawDock();
        }
        return 0;
    }
    switch (message) {
    case WM_HOTKEY:
        if(wParam==taskbar::toggleKey) ToggleNativeTray();
        return 0;
    case tray::requestMenu:
        ShowTrayContextMenu(hwnd);
        return 0;
    case tray::requestSettings:
        ShowSettingsCenter(hwnd);
        return 0;
    case kPanelClosed:
        UpdateMenuFit();
        return 0;
    case tray::requestFlyout:
        if(g_taskbarHidden) g_shellPanels.request(hwnd,shellpanels::Kind::Controls);
        return 0;
    case tray::requestNative:
        if(taskbar::hidden()) ToggleNativeTray();
        return 0;
    case kRestoreTaskbarMessage:
        StopReplacement(taskbar::emergency);
        return taskbar::restoreNative()?1:0;
    case kActivateExistingInstanceMessage:
        SetDockVisibleFromTray(hwnd, true);
        ShowSettingsCenter(hwnd);
        return 0;

    case kTrayCallbackMessage:
        if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) {
            ShowSettingsCenter(hwnd);
            return 0;
        }
        if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
            ShowTrayContextMenu(hwnd);
            return 0;
        }
        return 0;
    case activation::completed: {
        const auto result = static_cast<activation::Result>(lParam);
        const auto it = std::find_if(g_items.begin(), g_items.end(),
            [wParam](const DockItem& entry) { return entry.id == static_cast<std::uint64_t>(wParam); });
        if (it != g_items.end() && it->activationPending) {
            it->activationPending = false;
            const bool failed = result == activation::Result::Failed ||
                                result == activation::Result::Unresponsive;
            it->retryActivationAt = (failed || it->running || !it->closingWindows.empty()) ? 0 : GetTickCount64() +
                (result == activation::Result::Restored ? 450ULL : 1500ULL);
            if (failed) {
                MessageBoxW(hwnd, result == activation::Result::Unresponsive
                    ? L"Окно не ответило. Открой приложение из трея."
                    : L"Windows не удалось запустить это приложение или ярлык.",
                    L"Graphite Dock", MB_OK | MB_ICONWARNING);
            }
        }
        RequestWindowScan();
        return 0;
    }
    case kWindowScanReadyMessage: {
        auto* result = reinterpret_cast<WindowScanResult*>(lParam);
        if (!result) return 0;
        bool changed = false;
        if (g_dragItemId == 0 && !g_dragging && g_pressedIndex < 0) {
            changed = ApplyRunningState(std::move(result->windows));
        } else {
            g_scanGate.deferred = true;
        }
        delete result;
        {
            std::lock_guard lock(g_windowScanMutex);
            g_windowScanResultPending.store(false);
        }
        g_windowScanCondition.notify_one();
        if (changed) {
            StartAnimation(hwnd);
            settingsui::refreshPreview(g_settingsHwnd);
        }
        return 0;
    }
    case kRuntimeIconReadyMessage: {
        auto* result = reinterpret_cast<RuntimeIconResult*>(lParam);
        if (!result) return 0;
        auto item = std::find_if(g_items.begin(), g_items.end(), [result](const DockItem& candidate) {
            return candidate.id == result->itemId && !candidate.removing && candidate.themedIconPath==result->source &&
                   (fs::path(result->source).extension()!=L".picon" || candidate.decodedIconPixels.empty());
        });
        if (item != g_items.end()) {
            if (result->icon) {
                if (item->icon) DestroyIcon(item->icon);
                item->icon = result->icon;
                result->icon = nullptr;
            }
            if (!result->decodedPixels.empty() && result->pixelWidth > 0 && result->pixelHeight > 0) {
                if (item->highResolutionIcon) {
                    DeleteObject(item->highResolutionIcon);
                    item->highResolutionIcon = nullptr;
                }
                item->decodedIconPixels = std::move(result->decodedPixels);
                item->decodedIconWidth = result->pixelWidth;
                item->decodedIconHeight = result->pixelHeight;
            }
            if (result->highResolutionIcon) {
                if (item->highResolutionIcon) DeleteObject(item->highResolutionIcon);
                item->highResolutionIcon = result->highResolutionIcon;
                result->highResolutionIcon = nullptr;
                item->decodedIconPixels.clear();
                item->decodedIconWidth = item->decodedIconHeight = 0;
            }
            StartAnimation(hwnd);
            settingsui::refreshPreview(g_settingsHwnd);
        }
        DestroyRuntimeIconResult(result);
        return 0;
    }
    case WM_CREATE:
        DragAcceptFiles(hwnd, TRUE);
        UpdateRefreshRate();
        SetBehaviorPeriod(hwnd, 90);
        g_lastDockPointerAt = GetTickCount64();
        return 0;

    case WM_TIMER:
        if(wParam==taskbar::timer) {
            if(taskbar::enabled()) {
                const auto code=taskbar::health();
                if(code!=STILL_ACTIVE) StopReplacement(code);
                else RefreshTaskbarLayout();
            }
            return 0;
        }
        if (wParam == 1 && !g_animationTimerUsesWaitable) {
            RunDockFrame();
        } else if (wParam == shellpanels::Controller::timer) {
            if(!g_trayDockManuallyHidden) {
                g_shellPanels.tick(hwnd,ShellPanelLayout());
                UpdateMenuFit();
                ReportShellPanels();
            }
            else g_shellPanels.reset(hwnd);
        } else if (wParam == kScanTimer) {
            KillTimer(hwnd, kScanTimer);
            if(g_taskbarHidden) taskbar::recheck();
            if (g_scanGate.consume(g_dragItemId || g_dragging || g_pressedIndex >= 0)) RequestWindowScan();
        } else if (wParam == 2 && !g_windowScanWorkerStarted &&
                   g_dragItemId == 0 && !g_dragging && RefreshRunningState()) {
            // Rare fallback if a background thread could not be created.
            StartAnimation(hwnd);
        } else if (wParam == kWindowPreviewTimerId) {
            UpdateWindowPreviewTracking(hwnd);
        } else if (wParam == kDockBehaviorTimerId) {
            if (g_scanGate.deferred && !g_dragItemId && !g_dragging && g_pressedIndex < 0) {
                g_scanGate.deferred = false;
                RequestWindowScan();
            }
            CheckClosingWindows(hwnd);
            if (!g_trayDockManuallyHidden) UpdateDockBehavior(hwnd);
            const bool busy = g_mouseInside || g_dragItemId || g_pressedIndex >= 0 ||
                g_dockVisibilityAnimating || g_startMenuRequested || g_scanGate.deferred ||
                std::any_of(g_items.begin(), g_items.end(), [](const DockItem& item) {
                    return !item.closingWindows.empty();
                });
            SetBehaviorPeriod(hwnd, performance::behaviorPeriod(
                DisplayMode() == DockDisplayMode::AlwaysVisible, g_trayDockManuallyHidden, busy));
        } else if (wParam == kShellRecoveryTimerId) {
            KillTimer(hwnd, kShellRecoveryTimerId);
            if (!AddTrayIcon(hwnd)) SetTimer(hwnd, kShellRecoveryTimerId, 3000, nullptr);
            if (!g_trayDockManuallyHidden) {
                LayoutWindow();
                SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                if (g_windowScanWorkerStarted) RequestWindowScan();
                else RefreshRunningState();
                DrawDock();
                StartAnimation(hwnd);
            }
        }
        return 0;

    case WM_POWERBROADCAST:
        if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND ||
            wParam == PBT_APMRESUMECRITICAL) {
            HideWindowPreview();
            tray::refresh();
            SetTimer(hwnd, kShellRecoveryTimerId, 900, nullptr);
            return TRUE;
        }
        return TRUE;

    case WM_MOUSEMOVE: {
        POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        const bool leftButtonDown = (wParam & MK_LBUTTON) != 0 ||
            (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;

        // With capture, lParam is normally client-relative even outside the
        // window. Querying the physical cursor as well avoids stale/coalesced
        // coordinates on high-polling-rate mice and touchpads.
        if (g_dragItemId != 0 && leftButtonDown) {
            POINT screenPoint{};
            if (GetCursorPos(&screenPoint)) {
                ScreenToClient(hwnd, &screenPoint);
                point = screenPoint;
            }
        }
        // The hover helper compares the physical axis with the previous position.
        SetBehaviorPeriod(hwnd, 90);
        g_lastDockPointerAt = GetTickCount64();
        if (g_dragItemId == 0 && !g_dockContextMenuOpen &&
            !(g_settingsHwnd && IsWindowVisible(g_settingsHwnd) && !IsIconic(g_settingsHwnd))) {
            EnsureWindowPreviewTimer(hwnd);
        }

        if (leftButtonDown && g_dragItemId != 0) {
            const int draggedIndex = CurrentDraggedItemIndex();
            if (draggedIndex < 0 || draggedIndex >= static_cast<int>(g_items.size()) ||
                g_items[static_cast<std::size_t>(draggedIndex)].fixedPosition ||
                g_items[static_cast<std::size_t>(draggedIndex)].removing) {
                g_dragItemId = 0;
                g_dragIndex = -1;
                g_dragGrabOffset = 0;
                g_dragging = false;
                ResetDragMotionTracking();
            } else {
                const std::int64_t dx = static_cast<std::int64_t>(point.x) - g_dragStart.x;
                const std::int64_t dy = static_cast<std::int64_t>(point.y) - g_dragStart.y;
                const std::int64_t dragThreshold = std::max(4, ScalePx(5.0f));
                if (!g_dragging && dx * dx + dy * dy >= dragThreshold * dragThreshold) {
                    g_dragging = true;
                    g_pressedIndex = -1;
                    g_lastDragSamplePoint = point;
                    g_lastDragSampleAt = GetTickCount64();
                    g_dragVelocityX = 0.0f;
                    g_dragVelocityY = 0.0f;
                }
                if (g_dragging) {
                    UpdateDragMotionTracking(point);
                    UpdateDragTargetFromPoint(point);
                }
            }
        }

        UpdateDockHoverStateFromPhysicalCursor(hwnd);
        TRACKMOUSEEVENT tracking{ sizeof(tracking), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tracking);
        if (g_dragging) StartAnimation(hwnd);
        return 0;
    }

    case WM_MOUSELEAVE: {
        // Test the actual visible dock surface, not the much larger layered
        // HWND rectangle that includes transparent animation headroom.
        UpdateDockHoverStateFromPhysicalCursor(hwnd);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        HideDockLabel(true);
        const POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        HideWindowPreview();
        g_pressedIndex = HitTestItem(point);
        g_pressedHit = g_pressedIndex >= 0 ? g_items[static_cast<std::size_t>(g_pressedIndex)].hit : RECT{};
        const bool pressedDraggable = g_pressedIndex >= 0 &&
            !g_items[static_cast<std::size_t>(g_pressedIndex)].fixedPosition &&
            !g_items[static_cast<std::size_t>(g_pressedIndex)].removing;
        g_dragIndex = pressedDraggable ? g_pressedIndex : -1;
        g_dragItemId = pressedDraggable ? g_items[static_cast<std::size_t>(g_pressedIndex)].id : 0;
        g_dragging = false;
        g_dragStart = point;
        ResetDragMotionTracking();
        if (g_pressedIndex >= 0) {
            const RECT& pressedRect = g_items[static_cast<std::size_t>(g_pressedIndex)].hit;
            const int itemCenter = IsVerticalDock()
                ? (pressedRect.top + pressedRect.bottom) / 2
                : (pressedRect.left + pressedRect.right) / 2;
            g_dragGrabOffset = (IsVerticalDock() ? point.y : point.x) - itemCenter;
            SetCapture(hwnd);
            if (GetCapture() != hwnd) {
                g_pressedIndex = -1;
                g_dragIndex = -1;
                g_dragItemId = 0;
                g_dragGrabOffset = 0;
            }
            StartAnimation(hwnd);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        POINT screenPoint{};
        const bool haveScreenPoint = GetCursorPos(&screenPoint) != FALSE;
        POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        if (haveScreenPoint) {
            point = screenPoint;
            ScreenToClient(hwnd, &point);
        } else {
            screenPoint = point;
            ClientToScreen(hwnd, &screenPoint);
        }
        g_mouseInside = false;
        g_mouseX = 0;
        g_lastDockPointerAt = GetTickCount64();
        if (g_dragging && (point.x != g_lastDragSamplePoint.x || point.y != g_lastDragSamplePoint.y)) {
            UpdateDragMotionTracking(point);
        }
        const bool wasDragging = g_dragging;
        const std::uint64_t releasedDragItemId = wasDragging ? g_dragItemId : 0;
        const int pressedIndex = g_pressedIndex;
        bool detachedFromDock = false;
        const bool draggedPin = wasDragging && g_dragIndex >= 0 &&
            g_dragIndex < PinnedItemCount();
        if (wasDragging && g_dragItemId != 0) {
            const int from = CurrentDraggedItemIndex();
            if (from >= 0 && from < static_cast<int>(g_items.size())) {
                DockItem& draggedItem = g_items[static_cast<std::size_t>(from)];
                const int pointerAxis = (IsVerticalDock() ? point.y : point.x) - g_dragGrabOffset;
                if (draggedItem.pinned && from < PinnedItemCount()) {
                    if (!draggedItem.fixedPosition && IsDragReleasedOutsideDock(screenPoint)) {
                        UnpinItemAt(from);
                        detachedFromDock = true;
                    } else {
                        const int to = DragTargetIndexFromAxis(pointerAxis);
                        if (from != to) ReorderItem(from, to);
                    }
                } else if (!draggedItem.pinned) {
                    const bool droppedInsideDock = !IsDragReleasedOutsideDock(screenPoint);
                    if (droppedInsideDock && IsPointerInPinnedSection(pointerAxis) &&
                        CanPinRuntimeItem(draggedItem)) {
                        const int to = PinTargetIndexFromAxis(pointerAxis);
                        detachedFromDock = PinRuntimeItemAt(from, to);
                    } else if (droppedInsideDock && !IsPointerInPinnedSection(pointerAxis)) {
                        const int to = DragTransientTargetIndexFromAxis(pointerAxis);
                        if (to >= 0 && from != to) ReorderTransientItem(from, to);
                    }
                }
            }
        }
        if (wasDragging && releasedDragItemId != 0) {
            ApplyJellyReleaseImpulse(releasedDragItemId);
        }
        g_pressedIndex = -1;
        g_dragIndex = -1;
        g_dragItemId = 0;
        g_dragGrabOffset = 0;
        g_dragging = false;
        ResetDragMotionTracking();
        if (GetCapture() == hwnd) ReleaseCapture();

        UpdateDockHoverStateFromPhysicalCursor(hwnd);
        if (wasDragging) {
            if (detachedFromDock && draggedPin) LayoutWindow();
            if ((draggedPin || detachedFromDock) && !SaveAllItems()) ShowSaveFailure(hwnd);
            StartAnimation(hwnd);
            return 0;
        }

        if (pressedIndex >= 0 && pressedIndex < static_cast<int>(g_items.size()) &&
            PtInRect(&g_pressedHit, point)) {
            DockItem& item = g_items[static_cast<std::size_t>(pressedIndex)];
            const auto bounceSpring = SpringParameters(g_theme.launchBounceTime, 0.57f);
            item.bounceVelocity = std::min(.90f, static_cast<float>(g_theme.launchBounceHeight)) *
                                  std::sqrt(bounceSpring.first) * (item.running ? .85f : 1.60f);
            if (item.fixedPosition) SendWindowsStartKey();
            else if (!item.closingWindows.empty()) item.reopenAfterClose = true;
            else if(item.windows.size()>1 && CollectPreviewableWindows(item).size()>1) {
                g_hoveredPreviewItemId=item.id;
                g_hoverStartedAt=GetTickCount64()-400;
                ShowWindowPreviewForItem(item);
                g_pickerPinned=g_previewHwnd!=nullptr;
                EnsureWindowPreviewTimer(hwnd);
            }
            else if (!item.activationPending && !ActivateDockItemWindow(item) &&
                     item.pinned && item.windows.empty()) LaunchDockItem(hwnd, item);
            StartAnimation(hwnd);
        }
        return 0;
    }

    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(lParam) != hwnd) {
            g_pressedIndex = -1;
            g_dragIndex = -1;
            g_dragItemId = 0;
            g_dragGrabOffset = 0;
            g_dragging = false;
            ResetDragMotionTracking();
            StartAnimation(hwnd);
        }
        return 0;

    case WM_CANCELMODE:
        g_pressedIndex = -1;
        g_dragIndex = -1;
        g_dragItemId = 0;
        g_dragGrabOffset = 0;
        g_dragging = false;
        ResetDragMotionTracking();
        g_mouseInside = false;
        if (GetCapture() == hwnd) ReleaseCapture();
        StartAnimation(hwnd);
        return 0;

    case WM_CONTEXTMENU: {
        POINT screenPoint{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        if (screenPoint.x == -1 && screenPoint.y == -1) GetCursorPos(&screenPoint);
        POINT clientPoint = screenPoint;
        ScreenToClient(hwnd, &clientPoint);
        const int contextItem = HitTestItem(clientPoint);
        if (contextItem >= 0 && contextItem < static_cast<int>(g_items.size()) &&
            g_items[static_cast<std::size_t>(contextItem)].fixedPosition) {
            HideWindowPreview();
            g_hoveredPreviewItemId = 0;
            g_hoverStartedAt = 0;
            KillTimer(hwnd, kWindowPreviewTimerId);
            g_windowPreviewTimerActive = false;
            g_lastDockPointerAt = GetTickCount64();
            // Launch the real Windows Quick Link menu (Win+X); it uses the
            // system language and the entries available on this Windows build.
            SendWindowsShortcut('X');
            UpdateDockHoverStateFromPhysicalCursor(hwnd);
            return 0;
        }
        ShowDockContextMenu(hwnd, clientPoint);
        return 0;
    }

    case WM_DROPFILES: {
        const HDROP drop = reinterpret_cast<HDROP>(wParam);
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        bool changed = false;
        for (UINT i = 0; i < count; ++i) {
            std::vector<wchar_t> path(32768, L'\0');
            const UINT length = DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size()));
            if (length > 0 && length < path.size()) {
                const std::wstring droppedPath(path.data(), length);
                if (IsSupportedApplicationPath(fs::path(droppedPath)) &&
                    AddItem(droppedPath, true)) changed = true;
            }
        }
        DragFinish(drop);
        if (changed) {
            if (!SaveAllItems()) ShowSaveFailure(hwnd);
            LayoutWindow();
            DrawDock();
            StartAnimation(hwnd);
        }
        return 0;
    }

    case WM_DISPLAYCHANGE:
        UpdateRefreshRate();
        [[fallthrough]];
    case WM_SETTINGCHANGE:
        // Explorer and our taskbar guard can broadcast SPI_SETWORKAREA
        // repeatedly. Relayout the dock without destroying a live picker.
        if(message==WM_DISPLAYCHANGE) {HideWindowPreview();ResetMenuFit();}
        LayoutWindow();
        if(message==WM_DISPLAYCHANGE) g_shellPanels.relayout(hwnd,ShellPanelLayout());
        if(g_taskbarHidden && (message==WM_DISPLAYCHANGE || wParam==SPI_SETWORKAREA))
            taskbar::recheck();
        DrawDock();
        return 0;

    case WM_DPICHANGED:
        HideWindowPreview();
        g_dpiScale = static_cast<float>(HIWORD(wParam)) / 96.0f;
        if (g_dpiScale < 0.75f) g_dpiScale = 0.75f;
        if (g_dpiScale > 3.0f) g_dpiScale = 3.0f;
        ResetMenuFit();
        LayoutWindow();
        g_shellPanels.relayout(hwnd,ShellPanelLayout());
        DrawDock();
        return 0;

    case WM_QUERYENDSESSION:
        return TRUE;

    case WM_ENDSESSION:
        if (wParam) {
            DestroyWindow(hwnd);
        }
        return 0;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        tray::close();
        taskbar::disable();
        g_glass.destroy();
        RemoveTrayIcon();
        KillTimer(hwnd, kShellRecoveryTimerId);
        g_previewChanged=false;
        if (g_settingsHwnd && IsWindow(g_settingsHwnd)) DestroyWindow(g_settingsHwnd);
        HideWindowPreview();
        KillTimer(hwnd, 1);
        if (g_animationWaitableTimer) CancelWaitableTimer(g_animationWaitableTimer);
        windowevents::stop();
        g_shellPanels.reset(hwnd);
        KillTimer(hwnd, kScanTimer);
        KillTimer(hwnd, 2);
        KillTimer(hwnd, kWindowPreviewTimerId);
        KillTimer(hwnd, kDockBehaviorTimerId);
        g_windowPreviewTimerActive = false;
        g_dockVisibilityAnimating = false;
        g_animationTimerRunning = false;
        EndAnimationTimerResolution();
        g_lastAnimationCounter.QuadPart = 0;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static bool HandleSettingsKey(const MSG& msg) {
    if (!g_settingsHwnd || msg.message!=WM_KEYDOWN ||
        (msg.hwnd!=g_settingsHwnd && !IsChild(g_settingsHwnd,msg.hwnd))) return false;
    const int focused=GetDlgCtrlID(msg.hwnd);
    const bool nav=focused>=settingsui::navBase && focused<settingsui::navBase+SettingsPageCount;
    const bool cycle=msg.wParam==VK_TAB && (GetKeyState(VK_CONTROL)&0x8000);
    if (cycle || (nav && (msg.wParam==VK_UP || msg.wParam==VK_DOWN))) {
        const bool backwards=cycle?(GetKeyState(VK_SHIFT)<0):(msg.wParam==VK_UP);
        const int from=cycle?settingsui::page:focused-settingsui::navBase;
        const int target=prefs::next(from,backwards?-1:1);
        SetSettingsPage(target);
        SetFocus(g_settingsControls.nav[target]);
        return true;
    }
    if (msg.wParam==VK_TAB) {
        HWND next=GetNextDlgTabItem(g_settingsHwnd,msg.hwnd==g_settingsHwnd?nullptr:msg.hwnd,
                                    GetKeyState(VK_SHIFT)<0);
        if (next) SetFocus(next);
        return true;
    }
    if (msg.wParam==VK_ESCAPE || msg.wParam==VK_RETURN) {
        wchar_t name[64]{};
        GetClassNameW(msg.hwnd,name,64);
        if (!_wcsicmp(name,L"COMBOBOX") && SendMessageW(msg.hwnd,CB_GETDROPPEDSTATE,0,0)) return false;
        if (msg.wParam==VK_ESCAPE) PostMessageW(g_settingsHwnd,WM_CLOSE,0,0);
        else if (!_wcsicmp(name,L"BUTTON")) SendMessageW(msg.hwnd,BM_CLICK,0,0);
        else PostMessageW(g_settingsHwnd,WM_COMMAND,SettingsApplyId,0);
        return true;
    }
    return false;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR args, int) {
    if(args && !wcsncmp(args,taskbar::argument,std::size(taskbar::argument)-1))
        return taskbar::guard(args+std::size(taskbar::argument)-1);
    const bool recover=args && !_wcsicmp(args,L"--restore-taskbar");
    ScopedSingleInstanceMutex singleInstance;
    SetLastError(ERROR_SUCCESS);
    singleInstance.handle = CreateMutexW(nullptr, TRUE, kSingleInstanceMutexName);
    if (!singleInstance.handle) {
        MessageBoxW(nullptr, L"Не удалось создать блокировку единственного экземпляра.",
                    L"Graphite Dock", MB_OK | MB_ICONERROR);
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(singleInstance.handle);
        singleInstance.handle = nullptr;
        HWND existing = nullptr;
        for (int attempt = 0; attempt < 30 && !existing; ++attempt) {
            existing = FindWindowW(L"GraphiteDockNativeDock", nullptr);
            if (!existing) Sleep(50);
        }
        if (existing) {
            DWORD_PTR ignored{};
            if(recover) {
                if(SendMessageTimeoutW(existing,kRestoreTaskbarMessage,0,0,
                        SMTO_ABORTIFHUNG|SMTO_BLOCK,2500,&ignored) && ignored) return 0;
                MessageBoxW(nullptr,L"Док не отвечает. Нажмите Ctrl+Alt+F11 или закройте док и повторите восстановление.",
                            L"Graphite Dock",MB_ICONWARNING);
                return 1;
            }
            SendMessageTimeoutW(existing, kActivateExistingInstanceMessage, 0, 0,
                SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, &ignored);
        }
        return 0;
    }
    singleInstance.owns = true;
    if(recover) {
        const bool restored=taskbar::restoreNative();
        InitializeConfig(g_resourceRoot,g_configRoot,g_userIconThemesRoot);
        if(!SaveTaskbarMode(false) || !restored) {
            MessageBoxW(nullptr,L"Проверьте доступность Проводника и папки настроек.",L"Graphite Dock",MB_ICONWARNING);
            return 1;
        }
        return 0;
    }
    if (g_animationFrequency.QuadPart == 0) QueryPerformanceFrequency(&g_animationFrequency);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // Give the native dock a stable identity for Windows Shell grouping and
    // process-level application identity without adding a taskbar button.
    SetCurrentProcessExplicitAppUserModelID(kGraphiteAppUserModelId);
    g_taskbarCreatedMessage = RegisterWindowMessageW(L"TaskbarCreated");

    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    g_comInitialized = SUCCEEDED(comResult);
    if (!g_comInitialized) {
        MessageBoxW(nullptr, L"Не удалось инициализировать COM.", L"Graphite Dock", MB_OK | MB_ICONERROR);
        return 1;
    }

    if (FAILED(g_renderer.Initialize())) {
        MessageBoxW(nullptr,
                    L"Не удалось инициализировать графический движок Direct2D/WIC.",
                    L"Graphite Dock",
                    MB_OK | MB_ICONERROR);
        g_renderer.Shutdown();
        CoUninitialize();
        return 1;
    }

    // Also release the frame timer and icons if class or window creation fails.
    struct DockSession {
        ~DockSession() noexcept {
            if (g_animationWaitableTimer) {
                CancelWaitableTimer(g_animationWaitableTimer);
                CloseHandle(g_animationWaitableTimer);
                g_animationWaitableTimer = nullptr;
            }
            g_renderer.Shutdown();
            g_backBuffer.reset();
            g_renderItems.clear();
            for (auto& item : g_items) {
                if (item.icon) DestroyIcon(item.icon);
                if (item.highResolutionIcon) DeleteObject(item.highResolutionIcon);
            }
            if (g_comInitialized) CoUninitialize();
        }
    };
    [[maybe_unused]] DockSession session;

    INITCOMMONCONTROLSEX commonControls{ sizeof(commonControls), ICC_TAB_CLASSES | ICC_BAR_CLASSES };
    InitCommonControlsEx(&commonControls);

    g_dpiScale = static_cast<float>(GetDpiForSystem()) / 96.0f;
    if (g_dpiScale <= 0.0f) g_dpiScale = 1.0f;
    InitializeConfig(g_resourceRoot, g_configRoot, g_userIconThemesRoot);
    const auto trayConfig=ReadUtf8Lines(ConfigFile(L"tray.txt"));
    if(!trayConfig.empty()) tray::configure(tray::decode(WideToUtf8(trayConfig.front())));
    const auto uiConfig=ReadUtf8Lines(ConfigFile(L"interface.txt"));
    if(!uiConfig.empty()) graphite::saved=prefs::decode(WideToUtf8(uiConfig.front()));
    ReadStyleFile(ConfigFile(L"appearance.graphitestyle"),g_style);
    LoadTheme();
    LoadBehaviorSettings();
    LoadIconThemeSetting();
    LoadItems();
    InsertWindowsStartButton();
    const auto musicConfig=ReadUtf8Lines(ConfigFile(L"music.txt"));
    if(!musicConfig.empty()) g_musicKey=musicConfig.front();
    if(musicConfig.size()>1) g_musicSource=musicConfig[1];

    g_animationWaitableTimer = CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    g_animationWaitableTimerHighResolution = g_animationWaitableTimer != nullptr;
    if (!g_animationWaitableTimer) {
        g_animationWaitableTimer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        g_animationWaitableTimerHighResolution = false;
    }

    WNDCLASSEXW previewClass{ sizeof(previewClass) };
    previewClass.hInstance = instance;
    previewClass.lpfnWndProc = WindowPreviewWndProc;
    previewClass.lpszClassName = L"GraphiteDockWindowPreview";
    previewClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&previewClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return 2;
    }

    WNDCLASSEXW settingsClass{ sizeof(settingsClass) };
    settingsClass.hInstance = instance;
    settingsClass.lpfnWndProc = SettingsCenterWndProc;
    settingsClass.lpszClassName = kSettingsWindowClass;
    settingsClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    settingsClass.hbrBackground = nullptr;
    if (!RegisterClassExW(&settingsClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return 3;
    }

    WNDCLASSEXW windowClass{ sizeof(windowClass) };
    windowClass.hInstance = instance;
    windowClass.lpfnWndProc = WndProc;
    windowClass.lpszClassName = L"GraphiteDockNativeDock";
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return 3;
    }

    g_hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
                             windowClass.lpszClassName, L"Graphite Dock", WS_POPUP,
                             0, 0, 200, CurrentDockWindowHeight(),
                             nullptr, nullptr, instance, nullptr);
    if (!g_hwnd) {
        return 4;
    }

    activation::start(g_hwnd);
    g_eventsEnabled = windowevents::start(OnWindowEvent);
    StartWindowScanWorker(g_hwnd);
    if (!g_windowScanWorkerStarted) {
        windowevents::stop();
        g_eventsEnabled = false;
        SetTimer(g_hwnd, 2, 900, nullptr);
    }
    diagnostics::setEventMode(g_eventsEnabled);
    StartRuntimeIconWorker(g_hwnd);
    // Queue icons for any transient entries already present at startup. The
    // first background window scan will populate new entries asynchronously.
    for (const DockItem& item : g_items) {
        if (!item.pinned && !item.removing) {
            QueueRuntimeIconTask(RuntimeIconTask{
                item.id, item.path, item.processPath,
                item.windows.empty() ? nullptr : item.windows.front(), item.themedIconPath
            });
        }
    }
    if (!g_windowScanWorkerStarted) RefreshRunningState();
    LayoutWindow();
    g_lastDockPointerAt = GetTickCount64();
    if (std::any_of(g_items.begin(), g_items.end(), [](const DockItem& item) {
            return !item.pinned && !item.removing && item.opacity < 0.999f;
        })) {
        StartAnimation(g_hwnd);
    }
    ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    DrawDock();
    if (!AddTrayIcon(g_hwnd)) SetTimer(g_hwnd, kShellRecoveryTimerId, 1500, nullptr);

    const auto modeLines=ReadUtf8Lines(ConfigFile(L"taskbar.txt"));
    if(modeLines.size()==1 && modeLines.front()==L"replace" && !EnableReplacement())
        StopReplacement(1);

    MSG message{};
    int messageResult = 0;
    bool quitRequested = false;
    if (g_animationWaitableTimer) {
        // An independent one-shot timer advances the small tray surface only.
        g_trayFrameTimer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                                TIMER_MODIFY_STATE|SYNCHRONIZE);
        tray::bindFrameTimer(g_trayFrameTimer,g_refreshHz);
        popup::frames={g_animationWaitableTimer,RunDockFrame};
        HANDLE timers[]{g_animationWaitableTimer,g_trayFrameTimer};
        while (!quitRequested) {
            const DWORD waitResult = MsgWaitForMultipleObjectsEx(
                g_trayFrameTimer?2:1, timers, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (waitResult == WAIT_FAILED) {
                messageResult = -1;
                break;
            }

            // Bound each drain so a high-polling-rate pointer cannot monopolize
            // the UI queue. Re-check the frame timer after dispatch as well:
            // input and timer signals can become ready in the same wait cycle.
            for (int processed = 0; processed < 128 &&
                 PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); ++processed) {
                if (message.message == WM_QUIT) {
                    messageResult = static_cast<int>(message.wParam);
                    quitRequested = true;
                    break;
                }
                if (HandleSettingsKey(message)) continue;
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            if (quitRequested) break;

            if(g_trayFrameTimer && (waitResult==WAIT_OBJECT_0+1 ||
               WaitForSingleObject(g_trayFrameTimer,0)==WAIT_OBJECT_0)) tray::advanceFrame();
            const bool frameReady = (waitResult == WAIT_OBJECT_0) ||
                (g_animationTimerRunning && g_animationTimerUsesWaitable &&
                 WaitForSingleObject(g_animationWaitableTimer, 0) == WAIT_OBJECT_0);
            if(frameReady && g_animationTimerUsesWaitable) RunDockFrame();
        }
    } else {
        while ((messageResult = GetMessageW(&message, nullptr, 0, 0)) > 0) {
            if (HandleSettingsKey(message)) continue;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (messageResult == 0) messageResult = static_cast<int>(message.wParam);
    }

    popup::frames={};
    tray::close();
    tray::bindFrameTimer(nullptr,g_refreshHz);
    if(g_trayFrameTimer) {CloseHandle(g_trayFrameTimer);g_trayFrameTimer=nullptr;}
    taskbar::disable();
    EndAnimationTimerResolution();
    activation::stop();
    windowevents::stop();
    StopWindowScanWorker();
    StopRuntimeIconWorker();
    MSG pendingWindowScanMessage{};
    while (PeekMessageW(&pendingWindowScanMessage, nullptr,
                        kWindowScanReadyMessage, kWindowScanReadyMessage, PM_REMOVE)) {
        delete reinterpret_cast<WindowScanResult*>(pendingWindowScanMessage.lParam);
        g_windowScanResultPending.store(false);
    }
    MSG pendingRuntimeIconMessage{};
    while (PeekMessageW(&pendingRuntimeIconMessage, nullptr,
                        kRuntimeIconReadyMessage, kRuntimeIconReadyMessage, PM_REMOVE)) {
        DestroyRuntimeIconResult(reinterpret_cast<RuntimeIconResult*>(pendingRuntimeIconMessage.lParam));
    }
    if(g_restartRequested) {
        const auto path=CurrentExecutablePath();
        ReleaseMutex(singleInstance.handle);
        CloseHandle(singleInstance.handle);
        singleInstance.handle=nullptr;
        singleInstance.owns=false;
        STARTUPINFOW start{sizeof(start)};
        PROCESS_INFORMATION child{};
        if(path.empty() || !CreateProcessW(path.c_str(),nullptr,nullptr,nullptr,FALSE,0,nullptr,
                                          nullptr,&start,&child)) {
            MessageBoxW(nullptr,L"Не удалось перезапустить Graphite Dock.",L"Graphite Dock",MB_ICONWARNING);
            return 1;
        }
        CloseHandle(child.hThread);CloseHandle(child.hProcess);
    }
    return messageResult == -1 ? 5 : static_cast<int>(message.wParam);
}
