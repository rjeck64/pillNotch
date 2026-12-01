#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pn {

enum class NotchDisplayMode {
    FloatingPill = 0,
    AttachedNotch = 1
};

enum class NotchVisibilityMode {
    SmartAutoHide = 0,
    TriggerOnly = 1,
    HideFullscreenOnly = 2,
    AlwaysVisible = 3
};

enum class MonitorPlacementMode {
    SelectedMonitor = 0,
    FollowCursor = 1,
    FollowActiveWindow = 2
};

struct NotchSettings {
    int configVersion = 13;
    NotchDisplayMode displayMode = NotchDisplayMode::AttachedNotch;
    NotchVisibilityMode visibilityMode = NotchVisibilityMode::SmartAutoHide;
    MonitorPlacementMode monitorMode = MonitorPlacementMode::SelectedMonitor;
    std::string targetMonitorName;
    bool keepMiniOnMediaOrTimer = true;
    bool showAutoHideTopLine = true;
    int autoHideIdleDelayMs = 1800;
    bool hideInFullscreenApps = true;
    bool hideInMaximizedApps = false;
    bool autoDodgeMaximizedTopBar = true;
    std::vector<std::string> autoHideExcludedApps;
    std::vector<std::string> autoHideForceApps;
    std::string globalHotkeyPreset = "CtrlAltN";

    double collapsedWidth = 156.0;
    double collapsedHeight = 31.0;
    double expandedWidth = 468.0;
    double expandedHeight = 164.0;
    double pillTopMargin = 4.0;

    int expandDurationMs = 240;
    int collapseDurationMs = 200;
    int hoverCollapseDelayMs = 250;
    bool startPinned = false;

    std::string themeName = "Obsidian Blue";
    std::string backgroundHex = "#FF000000";
    std::string accentHex = "#60A5FA";

    bool showMediaInCollapsedPill = true;
    bool enableMediaModule = true;
    bool enableAsianLyricsSources = true;
    bool enableDevicesModule = true;
    bool showDeviceConnectOsd = true;
    bool showLowBatteryAlert = true;
    bool enableMonitorModule = true;
    int monitorIntervalMs = 1500;

    bool enableTimerModule = true;
    bool playSoundOnTimerFinish = true;
    bool autoExpandOnTimerFinish = true;

    bool enableNotesModule = true;
    bool enableShelfModule = true;
    bool enableTodoModule = true;
    bool autoExpandOnFileDrop = true;

    bool enableNotificationPopup = true;
    bool enableNotificationsModule = true;
    bool showNotificationsInFullscreen = false;
    int notificationPopupDurationMs = 4000;

    bool enableSystemOsd = true;
    bool takeOverVolumeKeys = true;
    bool suppressWindowsNativeOsd = true;
    bool showKeyLockOsd = true;
    bool showPowerOsd = true;

    std::string musicViewStyle = "SplitLyrics";
    std::string devicesViewStyle = "AutoGrid";
    std::string notificationViewStyle = "Frameless";
    std::string todoViewStyle = "Frameless";
    std::string notesViewStyle = "Minimal";
    std::string systemStatsViewStyle = "FourCards";
    std::string timerViewStyle = "Ring";
    std::string shelfViewStyle = "Tiles";

    std::vector<std::string> tabOrder;

    static const std::vector<std::string>& RecommendedTabOrder();
    static const std::vector<std::string>& ClassicTabOrder();

    static std::wstring SettingsDirectory();
    static std::wstring SettingsFilePath();
    static void EnsureSettingsDirectory();

    static NotchSettings Load();
    void Save() const;
    void ResetDefaults();

    static std::vector<std::string> NormalizeTabOrder(const std::vector<std::string>& raw);
    static std::string NormalizeProcessName(const std::string& raw);
    static std::vector<std::string> NormalizeAppList(const std::vector<std::string>& raw);

    bool IsTabEnabled(const std::string& tabKey) const;
    void SetTabEnabled(const std::string& tabKey, bool enabled);
    bool IsAppAutoHideExcluded(const std::string& proc) const;
    bool IsAppAutoHideForced(const std::string& proc) const;
    void SetAppAutoHideRule(const std::string& proc, const std::string& rule);

    static bool ParseHexColor(const std::string& hex, uint32_t& outArgb);
};

} // namespace pn
