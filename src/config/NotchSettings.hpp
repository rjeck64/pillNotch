#pragma once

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

struct NotchSettings {
    int configVersion = 10;
    NotchDisplayMode displayMode = NotchDisplayMode::AttachedNotch;
    NotchVisibilityMode visibilityMode = NotchVisibilityMode::SmartAutoHide;
    bool keepMiniOnMediaOrTimer = true;
    bool showAutoHideTopLine = true;
    int autoHideIdleDelayMs = 1800;
    bool hideInFullscreenApps = true;
    bool hideInMaximizedApps = false;
    bool autoDodgeMaximizedTopBar = true;
    std::vector<std::string> autoHideExcludedApps;
    std::vector<std::string> autoHideForceApps;
    std::string globalHotkeyPreset = "CtrlAltN";

    double collapsedWidth = 150.0;
    double collapsedHeight = 30.0;
    double expandedWidth = 420.0;
    double expandedHeight = 140.0;
    double pillTopMargin = 4.0;

    int expandDurationMs = 260;
    int collapseDurationMs = 220;
    int hoverCollapseDelayMs = 250;
    bool startPinned = false;
    bool autoStartWithWindows = false;

    std::string themeName = "Nusa Obsidian";
    std::string backgroundHex = "#FF000000";
    std::string accentHex = "#60A5FA";

    bool showMediaInCollapsedPill = true;
    bool enableMediaModule = true;
    bool enableAsianLyricsSources = true;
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
