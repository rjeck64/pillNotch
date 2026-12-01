#include "config/NotchSettings.hpp"
#include "core/JsonLite.hpp"
#include "core/StringUtil.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <unordered_set>

namespace pn {

namespace {

std::string NormalizeChoice(const std::string& raw, const std::string& fallback, std::initializer_list<const char*> allowed) {
    std::string trimmed = TrimAscii(raw);
    if (!trimmed.empty()) {
        for (const char* cand : allowed) {
            if (EqualsIgnoreCaseAscii(trimmed, cand)) return cand;
        }
    }
    return fallback;
}

NotchDisplayMode ParseDisplayMode(const JsonValue& obj, NotchDisplayMode def) {
    const auto* v = obj.Find("DisplayMode");
    if (!v) return def;
    if (v->IsNumber()) return static_cast<int>(v->AsNumber()) == 0 ? NotchDisplayMode::FloatingPill : NotchDisplayMode::AttachedNotch;
    if (v->IsString()) return EqualsIgnoreCaseAscii(v->AsString(), "FloatingPill") ? NotchDisplayMode::FloatingPill : NotchDisplayMode::AttachedNotch;
    return def;
}

NotchVisibilityMode ParseVisibilityMode(const JsonValue& obj, NotchVisibilityMode def) {
    const auto* v = obj.Find("VisibilityMode");
    if (!v) return def;
    if (v->IsNumber()) {
        int i = static_cast<int>(v->AsNumber());
        if (i >= 0 && i <= 3) return static_cast<NotchVisibilityMode>(i);
    } else if (v->IsString()) {
        if (EqualsIgnoreCaseAscii(v->AsString(), "TriggerOnly")) return NotchVisibilityMode::TriggerOnly;
        if (EqualsIgnoreCaseAscii(v->AsString(), "HideFullscreenOnly")) return NotchVisibilityMode::HideFullscreenOnly;
        if (EqualsIgnoreCaseAscii(v->AsString(), "AlwaysVisible")) return NotchVisibilityMode::AlwaysVisible;
        return NotchVisibilityMode::SmartAutoHide;
    }
    return def;
}

std::vector<std::string> ReadStringArray(const JsonValue& obj, const std::string& key) {
    std::vector<std::string> out;
    const auto* v = obj.Find(key);
    if (v && v->IsArray()) {
        const auto& arr = v->AsArray();
        out.reserve(arr.size());
        for (const auto& item : arr) {
            if (item.IsString()) out.push_back(item.AsString());
        }
    }
    return out;
}

JsonValue MakeStringArray(const std::vector<std::string>& items) {
    JsonValue arr = JsonValue::MakeArray();
    arr.AsArray().reserve(items.size());
    for (const auto& s : items) {
        arr.Push(JsonValue::MakeString(s));
    }
    return arr;
}

} // namespace

const std::vector<std::string>& NotchSettings::RecommendedTabOrder() {
    static const std::vector<std::string> order = {
        "TabMusic", "TabDevices", "TabNotifications", "TabTodo", "TabTimer", "TabShelf", "TabNotes", "TabSystem"
    };
    return order;
}

const std::vector<std::string>& NotchSettings::ClassicTabOrder() {
    static const std::vector<std::string> order = {
        "TabMusic", "TabDevices", "TabSystem", "TabTimer", "TabShelf", "TabNotes", "TabTodo", "TabNotifications"
    };
    return order;
}

std::wstring NotchSettings::SettingsDirectory() {
    static const std::wstring cachedDir = []() -> std::wstring {
        wchar_t overrideDir[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableW(L"PILLNOTCH_DATA_DIR", overrideDir, MAX_PATH);
        if (n > 0 && n < MAX_PATH && overrideDir[0]) {
            return std::wstring(overrideDir);
        }
        PWSTR appData = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData) {
            std::wstring dir = std::wstring(appData) + L"\\PillNotch";
            CoTaskMemFree(appData);
            return dir;
        }
        wchar_t buf[MAX_PATH]{};
        GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
        return std::wstring(buf) + L"\\PillNotch";
    }();
    return cachedDir;
}

std::wstring NotchSettings::SettingsFilePath() {
    return SettingsDirectory() + L"\\settings.json";
}

void NotchSettings::EnsureSettingsDirectory() {
    CreateDirectoryW(SettingsDirectory().c_str(), nullptr);
}

void NotchSettings::ResetDefaults() {
    *this = NotchSettings{};
    tabOrder = RecommendedTabOrder();
}

NotchSettings NotchSettings::Load() {
    NotchSettings s;
    s.tabOrder = RecommendedTabOrder();

    std::string raw;
    if (!ReadFileUtf8(SettingsFilePath(), raw)) {
        return s;
    }

    JsonValue root;
    if (!ParseJson(raw, root) || !root.IsObject()) {
        return s;
    }

    s.configVersion = root.GetInt("ConfigVersion", s.configVersion);
    s.displayMode = ParseDisplayMode(root, s.displayMode);
    s.visibilityMode = ParseVisibilityMode(root, s.visibilityMode);
    s.monitorMode = static_cast<MonitorPlacementMode>(std::clamp(root.GetInt("MonitorMode", static_cast<int>(s.monitorMode)), 0, 2));
    s.targetMonitorName = root.GetString("TargetMonitorName", s.targetMonitorName);
    s.keepMiniOnMediaOrTimer = root.GetBool("KeepMiniOnMediaOrTimer", s.keepMiniOnMediaOrTimer);
    s.showAutoHideTopLine = root.GetBool("ShowAutoHideTopLine", s.showAutoHideTopLine);
    s.autoHideIdleDelayMs = std::clamp(root.GetInt("AutoHideIdleDelayMs", s.autoHideIdleDelayMs), 0, 15000);
    s.hideInFullscreenApps = root.GetBool("HideInFullscreenApps", s.hideInFullscreenApps);
    s.hideInMaximizedApps = root.GetBool("HideInMaximizedApps", s.hideInMaximizedApps);
    s.autoDodgeMaximizedTopBar = root.GetBool("AutoDodgeMaximizedTopBar", s.autoDodgeMaximizedTopBar);
    s.autoHideExcludedApps = NormalizeAppList(ReadStringArray(root, "AutoHideExcludedApps"));
    s.autoHideForceApps = NormalizeAppList(ReadStringArray(root, "AutoHideForceApps"));
    s.globalHotkeyPreset = root.GetString("GlobalHotkeyPreset", s.globalHotkeyPreset);

    s.collapsedWidth = std::clamp(root.GetDouble("CollapsedWidth", s.collapsedWidth), 110.0, 240.0);
    s.collapsedHeight = std::clamp(root.GetDouble("CollapsedHeight", s.collapsedHeight), 22.0, 44.0);
    s.expandedWidth = std::clamp(root.GetDouble("ExpandedWidth", s.expandedWidth), 340.0, 620.0);
    s.expandedHeight = std::clamp(root.GetDouble("ExpandedHeight", s.expandedHeight), 118.0, 240.0);
    s.pillTopMargin = std::clamp(root.GetDouble("PillTopMargin", s.pillTopMargin), 0.0, 24.0);

    s.expandDurationMs = std::clamp(root.GetInt("ExpandDurationMs", s.expandDurationMs), 80, 700);
    s.collapseDurationMs = std::clamp(root.GetInt("CollapseDurationMs", s.collapseDurationMs), 80, 700);
    s.hoverCollapseDelayMs = std::clamp(root.GetInt("HoverCollapseDelayMs", s.hoverCollapseDelayMs), 50, 2000);
    s.startPinned = root.GetBool("StartPinned", s.startPinned);

    s.themeName = root.GetString("ThemeName", s.themeName);
    s.backgroundHex = root.GetString("BackgroundHex", s.backgroundHex);
    s.accentHex = root.GetString("AccentHex", s.accentHex);
    if (s.themeName != "Obsidian Blue" && s.themeName != "Midnight Emerald" &&
        s.themeName != "Amber Onyx" && s.themeName != "Rose Graphite" &&
        s.themeName != "Arctic Slate" && s.themeName != "Kustom" &&
        s.backgroundHex == "#FF000000" && s.accentHex == "#60A5FA") {
        s.themeName = "Obsidian Blue";
    }

    s.showMediaInCollapsedPill = root.GetBool("ShowMediaInCollapsedPill", s.showMediaInCollapsedPill);
    s.enableMediaModule = root.GetBool("EnableMediaModule", s.enableMediaModule);
    s.enableAsianLyricsSources = root.GetBool("EnableAsianLyricsSources", s.enableAsianLyricsSources);
    s.enableDevicesModule = root.GetBool("EnableDevicesModule", s.enableDevicesModule);
    s.showDeviceConnectOsd = root.GetBool("ShowDeviceConnectOsd", s.showDeviceConnectOsd);
    s.showLowBatteryAlert = root.GetBool("ShowLowBatteryAlert", s.showLowBatteryAlert);
    s.enableMonitorModule = root.GetBool("EnableMonitorModule", s.enableMonitorModule);
    s.monitorIntervalMs = std::clamp(root.GetInt("MonitorIntervalMs", s.monitorIntervalMs), 500, 10000);

    s.enableTimerModule = root.GetBool("EnableTimerModule", s.enableTimerModule);
    s.playSoundOnTimerFinish = root.GetBool("PlaySoundOnTimerFinish", s.playSoundOnTimerFinish);
    s.autoExpandOnTimerFinish = root.GetBool("AutoExpandOnTimerFinish", s.autoExpandOnTimerFinish);

    s.enableNotesModule = root.GetBool("EnableNotesModule", s.enableNotesModule);
    s.enableShelfModule = root.GetBool("EnableShelfModule", s.enableShelfModule);
    s.enableTodoModule = root.GetBool("EnableTodoModule", s.enableTodoModule);
    s.autoExpandOnFileDrop = root.GetBool("AutoExpandOnFileDrop", s.autoExpandOnFileDrop);

    s.enableNotificationPopup = root.GetBool("EnableNotificationPopup", s.enableNotificationPopup);
    s.enableNotificationsModule = root.GetBool("EnableNotificationsModule", s.enableNotificationsModule);
    s.showNotificationsInFullscreen = root.GetBool("ShowNotificationsInFullscreen", s.showNotificationsInFullscreen);
    s.notificationPopupDurationMs = std::clamp(root.GetInt("NotificationPopupDurationMs", s.notificationPopupDurationMs), 1500, 12000);

    s.enableSystemOsd = root.GetBool("EnableSystemOsd", s.enableSystemOsd);
    s.takeOverVolumeKeys = root.GetBool("TakeOverVolumeKeys", s.takeOverVolumeKeys);
    s.suppressWindowsNativeOsd = root.GetBool("SuppressWindowsNativeOsd", s.suppressWindowsNativeOsd);
    s.showKeyLockOsd = root.GetBool("ShowKeyLockOsd", s.showKeyLockOsd);
    s.showPowerOsd = root.GetBool("ShowPowerOsd", s.showPowerOsd);

    s.musicViewStyle = NormalizeChoice(root.GetString("MusicViewStyle", s.musicViewStyle), "SplitLyrics", {"SplitLyrics", "PlayerFocus", "CompactStrip"});
    s.devicesViewStyle = NormalizeChoice(root.GetString("DevicesViewStyle", s.devicesViewStyle), "AutoGrid", {"AutoGrid", "Cards", "CompactList"});
    s.notificationViewStyle = NormalizeChoice(root.GetString("NotificationViewStyle", s.notificationViewStyle), "Frameless", {"Frameless", "Compact", "Cards"});
    s.todoViewStyle = NormalizeChoice(root.GetString("TodoViewStyle", s.todoViewStyle), "Frameless", {"Frameless", "ProgressFooter", "CompactFocus"});
    s.notesViewStyle = NormalizeChoice(root.GetString("NotesViewStyle", s.notesViewStyle), "Minimal", {"Minimal", "Boxed", "FocusClean"});
    s.systemStatsViewStyle = NormalizeChoice(root.GetString("SystemStatsViewStyle", s.systemStatsViewStyle), "FourCards", {"FourCards", "MinimalFlat", "CompactBars"});
    s.timerViewStyle = NormalizeChoice(root.GetString("TimerViewStyle", s.timerViewStyle), "Ring", {"Ring", "DigitalBar"});
    s.shelfViewStyle = NormalizeChoice(root.GetString("ShelfViewStyle", s.shelfViewStyle), "Tiles", {"Tiles", "CompactList"});

    auto rawOrder = ReadStringArray(root, "TabOrder");
    s.tabOrder = NormalizeTabOrder(rawOrder.empty() ? RecommendedTabOrder() : rawOrder);
    if (s.configVersion < 11) {
        if (std::abs(s.expandedWidth - 420.0) < 0.5) s.expandedWidth = 468.0;
        if (std::abs(s.expandedHeight - 140.0) < 0.5) s.expandedHeight = 164.0;
        if (std::abs(s.collapsedWidth - 150.0) < 0.5) s.collapsedWidth = 156.0;
        if (std::abs(s.collapsedHeight - 30.0) < 0.5) s.collapsedHeight = 31.0;
        s.configVersion = 12;
    } else if (s.configVersion < 12) {
        if (std::abs(s.expandedHeight - 188.0) < 0.5) s.expandedHeight = 164.0;
        s.configVersion = 12;
    }
    if (s.configVersion < 13) {
        if (s.devicesViewStyle == "Cards") s.devicesViewStyle = "AutoGrid";
        s.configVersion = 13;
    }

    return s;
}

void NotchSettings::Save() const {
    EnsureSettingsDirectory();

    JsonValue root = JsonValue::MakeObject();
    root.Set("ConfigVersion", JsonValue::MakeNumber(configVersion));
    root.Set("DisplayMode", JsonValue::MakeNumber(static_cast<int>(displayMode)));
    root.Set("VisibilityMode", JsonValue::MakeNumber(static_cast<int>(visibilityMode)));
    root.Set("MonitorMode", JsonValue::MakeNumber(static_cast<int>(monitorMode)));
    root.Set("TargetMonitorName", JsonValue::MakeString(targetMonitorName));
    root.Set("KeepMiniOnMediaOrTimer", JsonValue::MakeBool(keepMiniOnMediaOrTimer));
    root.Set("ShowAutoHideTopLine", JsonValue::MakeBool(showAutoHideTopLine));
    root.Set("AutoHideIdleDelayMs", JsonValue::MakeNumber(autoHideIdleDelayMs));
    root.Set("HideInFullscreenApps", JsonValue::MakeBool(hideInFullscreenApps));
    root.Set("HideInMaximizedApps", JsonValue::MakeBool(hideInMaximizedApps));
    root.Set("AutoDodgeMaximizedTopBar", JsonValue::MakeBool(autoDodgeMaximizedTopBar));
    root.Set("AutoHideExcludedApps", MakeStringArray(autoHideExcludedApps));
    root.Set("AutoHideForceApps", MakeStringArray(autoHideForceApps));
    root.Set("GlobalHotkeyPreset", JsonValue::MakeString(globalHotkeyPreset));

    root.Set("CollapsedWidth", JsonValue::MakeNumber(collapsedWidth));
    root.Set("CollapsedHeight", JsonValue::MakeNumber(collapsedHeight));
    root.Set("ExpandedWidth", JsonValue::MakeNumber(expandedWidth));
    root.Set("ExpandedHeight", JsonValue::MakeNumber(expandedHeight));
    root.Set("PillTopMargin", JsonValue::MakeNumber(pillTopMargin));

    root.Set("ExpandDurationMs", JsonValue::MakeNumber(expandDurationMs));
    root.Set("CollapseDurationMs", JsonValue::MakeNumber(collapseDurationMs));
    root.Set("HoverCollapseDelayMs", JsonValue::MakeNumber(hoverCollapseDelayMs));
    root.Set("StartPinned", JsonValue::MakeBool(startPinned));

    root.Set("ThemeName", JsonValue::MakeString(themeName));
    root.Set("BackgroundHex", JsonValue::MakeString(backgroundHex));
    root.Set("AccentHex", JsonValue::MakeString(accentHex));

    root.Set("ShowMediaInCollapsedPill", JsonValue::MakeBool(showMediaInCollapsedPill));
    root.Set("EnableMediaModule", JsonValue::MakeBool(enableMediaModule));
    root.Set("EnableAsianLyricsSources", JsonValue::MakeBool(enableAsianLyricsSources));
    root.Set("EnableDevicesModule", JsonValue::MakeBool(enableDevicesModule));
    root.Set("ShowDeviceConnectOsd", JsonValue::MakeBool(showDeviceConnectOsd));
    root.Set("ShowLowBatteryAlert", JsonValue::MakeBool(showLowBatteryAlert));
    root.Set("EnableMonitorModule", JsonValue::MakeBool(enableMonitorModule));
    root.Set("MonitorIntervalMs", JsonValue::MakeNumber(monitorIntervalMs));

    root.Set("EnableTimerModule", JsonValue::MakeBool(enableTimerModule));
    root.Set("PlaySoundOnTimerFinish", JsonValue::MakeBool(playSoundOnTimerFinish));
    root.Set("AutoExpandOnTimerFinish", JsonValue::MakeBool(autoExpandOnTimerFinish));

    root.Set("EnableNotesModule", JsonValue::MakeBool(enableNotesModule));
    root.Set("EnableShelfModule", JsonValue::MakeBool(enableShelfModule));
    root.Set("EnableTodoModule", JsonValue::MakeBool(enableTodoModule));
    root.Set("AutoExpandOnFileDrop", JsonValue::MakeBool(autoExpandOnFileDrop));

    root.Set("EnableNotificationPopup", JsonValue::MakeBool(enableNotificationPopup));
    root.Set("EnableNotificationsModule", JsonValue::MakeBool(enableNotificationsModule));
    root.Set("ShowNotificationsInFullscreen", JsonValue::MakeBool(showNotificationsInFullscreen));
    root.Set("NotificationPopupDurationMs", JsonValue::MakeNumber(notificationPopupDurationMs));

    root.Set("EnableSystemOsd", JsonValue::MakeBool(enableSystemOsd));
    root.Set("TakeOverVolumeKeys", JsonValue::MakeBool(takeOverVolumeKeys));
    root.Set("SuppressWindowsNativeOsd", JsonValue::MakeBool(suppressWindowsNativeOsd));
    root.Set("ShowKeyLockOsd", JsonValue::MakeBool(showKeyLockOsd));
    root.Set("ShowPowerOsd", JsonValue::MakeBool(showPowerOsd));

    root.Set("MusicViewStyle", JsonValue::MakeString(musicViewStyle));
    root.Set("DevicesViewStyle", JsonValue::MakeString(devicesViewStyle));
    root.Set("NotificationViewStyle", JsonValue::MakeString(notificationViewStyle));
    root.Set("TodoViewStyle", JsonValue::MakeString(todoViewStyle));
    root.Set("NotesViewStyle", JsonValue::MakeString(notesViewStyle));
    root.Set("SystemStatsViewStyle", JsonValue::MakeString(systemStatsViewStyle));
    root.Set("TimerViewStyle", JsonValue::MakeString(timerViewStyle));
    root.Set("ShelfViewStyle", JsonValue::MakeString(shelfViewStyle));
    root.Set("TabOrder", MakeStringArray(NormalizeTabOrder(tabOrder)));

    WriteFileUtf8(SettingsFilePath(), DumpJson(root, 2));
}

std::vector<std::string> NotchSettings::NormalizeTabOrder(const std::vector<std::string>& raw) {
    const auto& rec = RecommendedTabOrder();
    std::vector<std::string> res;
    res.reserve(rec.size());

    for (const auto& k : raw) {
        if (std::find(rec.begin(), rec.end(), k) != rec.end() &&
            std::find(res.begin(), res.end(), k) == res.end()) {
            res.push_back(k);
        }
    }
    for (const auto& f : rec) {
        if (std::find(res.begin(), res.end(), f) == res.end()) {
            res.push_back(f);
        }
    }
    return res;
}

std::string NotchSettings::NormalizeProcessName(const std::string& raw) {
    std::string s = TrimAscii(raw);
    if (s.empty()) return "";
    size_t slash = s.find_last_of("\\/");
    if (slash != std::string::npos && slash + 1 < s.size()) {
        s = s.substr(slash + 1);
    }
    s = ToLowerAscii(TrimAscii(s));
    if (s.size() > 4 && s.compare(s.size() - 4, 4, ".exe") == 0) {
        s.resize(s.size() - 4);
    }
    return TrimAscii(s);
}

std::vector<std::string> NotchSettings::NormalizeAppList(const std::vector<std::string>& raw) {
    std::vector<std::string> res;
    res.reserve(raw.size());
    std::unordered_set<std::string> seen;
    for (const auto& item : raw) {
        std::string n = NormalizeProcessName(item);
        if (!n.empty() && seen.insert(n).second) {
            res.push_back(std::move(n));
        }
    }
    return res;
}

bool NotchSettings::IsTabEnabled(const std::string& tabKey) const {
    if (tabKey == "TabMusic") return enableMediaModule;
    if (tabKey == "TabDevices") return enableDevicesModule;
    if (tabKey == "TabSystem") return enableMonitorModule;
    if (tabKey == "TabTimer") return enableTimerModule;
    if (tabKey == "TabShelf") return enableShelfModule;
    if (tabKey == "TabNotes") return enableNotesModule;
    if (tabKey == "TabTodo") return enableTodoModule;
    if (tabKey == "TabNotifications") return enableNotificationsModule;
    return false;
}

void NotchSettings::SetTabEnabled(const std::string& tabKey, bool enabled) {
    if (tabKey == "TabMusic") enableMediaModule = enabled;
    else if (tabKey == "TabDevices") enableDevicesModule = enabled;
    else if (tabKey == "TabSystem") enableMonitorModule = enabled;
    else if (tabKey == "TabTimer") enableTimerModule = enabled;
    else if (tabKey == "TabShelf") enableShelfModule = enabled;
    else if (tabKey == "TabNotes") enableNotesModule = enabled;
    else if (tabKey == "TabTodo") enableTodoModule = enabled;
    else if (tabKey == "TabNotifications") enableNotificationsModule = enabled;
}

bool NotchSettings::IsAppAutoHideExcluded(const std::string& proc) const {
    std::string n = NormalizeProcessName(proc);
    if (n.empty()) return false;
    for (const auto& item : autoHideExcludedApps) {
        if (EqualsIgnoreCaseAscii(item, n)) return true;
    }
    return false;
}

bool NotchSettings::IsAppAutoHideForced(const std::string& proc) const {
    std::string n = NormalizeProcessName(proc);
    if (n.empty()) return false;
    for (const auto& item : autoHideForceApps) {
        if (EqualsIgnoreCaseAscii(item, n)) return true;
    }
    return false;
}

void NotchSettings::SetAppAutoHideRule(const std::string& proc, const std::string& rule) {
    std::string n = NormalizeProcessName(proc);
    if (n.empty()) return;

    autoHideExcludedApps = NormalizeAppList(autoHideExcludedApps);
    autoHideForceApps = NormalizeAppList(autoHideForceApps);

    std::erase_if(autoHideExcludedApps, [&](const std::string& p) { return p == n; });
    std::erase_if(autoHideForceApps, [&](const std::string& p) { return p == n; });

    if (EqualsIgnoreCaseAscii(rule, "exclude")) autoHideExcludedApps.push_back(n);
    else if (EqualsIgnoreCaseAscii(rule, "force")) autoHideForceApps.push_back(n);
}

bool NotchSettings::ParseHexColor(const std::string& hex, uint32_t& outArgb) {
    std::string s = TrimAscii(hex);
    if (!s.empty() && s[0] == '#') s.erase(0, 1);
    if (s.size() != 6 && s.size() != 8) return false;
    for (char c : s) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    }
    uint32_t v = static_cast<uint32_t>(std::stoul(s, nullptr, 16));
    if (s.size() == 6) v |= 0xFF000000u;
    outArgb = v;
    return true;
}

} // namespace pn
