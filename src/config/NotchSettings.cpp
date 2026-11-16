#include "config/NotchSettings.hpp"
#include "core/JsonLite.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace pn {

namespace {

std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string TrimAscii(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool EqualsIgnoreCase(const std::string& a, const std::string& b) {
    return ToLowerAscii(a) == ToLowerAscii(b);
}

std::string NormalizeChoice(const std::string& raw, const std::string& fallback, std::initializer_list<const char*> allowed) {
    std::string trimmed = TrimAscii(raw);
    if (!trimmed.empty()) {
        for (const char* cand : allowed) {
            if (EqualsIgnoreCase(trimmed, cand)) return cand;
        }
    }
    return fallback;
}

NotchDisplayMode ParseDisplayMode(const JsonValue& obj, NotchDisplayMode def) {
    const auto* v = obj.Find("DisplayMode");
    if (!v) return def;
    if (v->IsNumber()) return static_cast<int>(v->numVal) == 0 ? NotchDisplayMode::FloatingPill : NotchDisplayMode::AttachedNotch;
    if (v->IsString()) return EqualsIgnoreCase(v->strVal, "FloatingPill") ? NotchDisplayMode::FloatingPill : NotchDisplayMode::AttachedNotch;
    return def;
}

NotchVisibilityMode ParseVisibilityMode(const JsonValue& obj, NotchVisibilityMode def) {
    const auto* v = obj.Find("VisibilityMode");
    if (!v) return def;
    if (v->IsNumber()) {
        int i = static_cast<int>(v->numVal);
        if (i >= 0 && i <= 3) return static_cast<NotchVisibilityMode>(i);
    } else if (v->IsString()) {
        if (EqualsIgnoreCase(v->strVal, "TriggerOnly")) return NotchVisibilityMode::TriggerOnly;
        if (EqualsIgnoreCase(v->strVal, "HideFullscreenOnly")) return NotchVisibilityMode::HideFullscreenOnly;
        if (EqualsIgnoreCase(v->strVal, "AlwaysVisible")) return NotchVisibilityMode::AlwaysVisible;
        return NotchVisibilityMode::SmartAutoHide;
    }
    return def;
}

std::vector<std::string> ReadStringArray(const JsonValue& obj, const std::string& key) {
    std::vector<std::string> out;
    const auto* v = obj.Find(key);
    if (v && v->IsArray()) {
        for (const auto& item : v->arrVal) {
            if (item.IsString()) out.push_back(item.strVal);
        }
    }
    return out;
}

JsonValue MakeStringArray(const std::vector<std::string>& items) {
    JsonValue arr = JsonValue::MakeArray();
    arr.arrVal.reserve(items.size());
    for (const auto& s : items) {
        arr.arrVal.push_back(JsonValue::MakeString(s));
    }
    return arr;
}

} // namespace

const std::vector<std::string>& NotchSettings::RecommendedTabOrder() {
    static const std::vector<std::string> order = {
        "TabMusic", "TabNotifications", "TabTodo", "TabTimer", "TabShelf", "TabNotes", "TabSystem"
    };
    return order;
}

const std::vector<std::string>& NotchSettings::ClassicTabOrder() {
    static const std::vector<std::string> order = {
        "TabMusic", "TabSystem", "TabTimer", "TabShelf", "TabNotes", "TabTodo", "TabNotifications"
    };
    return order;
}

std::wstring NotchSettings::SettingsDirectory() {
    wchar_t overrideDir[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"PILLNOTCH_DATA_DIR", overrideDir, MAX_PATH);
    if (n > 0 && n < MAX_PATH && overrideDir[0]) {
        return std::wstring(overrideDir);
    }
    PWSTR appData = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData) {
        dir = std::wstring(appData) + L"\\PillNotch";
        CoTaskMemFree(appData);
    } else {
        wchar_t buf[MAX_PATH]{};
        GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
        dir = std::wstring(buf) + L"\\PillNotch";
    }
    return dir;
}

std::wstring NotchSettings::SettingsFilePath() {
    return SettingsDirectory() + L"\\settings.json";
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
    s.expandedHeight = std::clamp(root.GetDouble("ExpandedHeight", s.expandedHeight), 118.0, 220.0);
    s.pillTopMargin = std::clamp(root.GetDouble("PillTopMargin", s.pillTopMargin), 0.0, 24.0);

    s.expandDurationMs = std::clamp(root.GetInt("ExpandDurationMs", s.expandDurationMs), 80, 700);
    s.collapseDurationMs = std::clamp(root.GetInt("CollapseDurationMs", s.collapseDurationMs), 80, 700);
    s.hoverCollapseDelayMs = std::clamp(root.GetInt("HoverCollapseDelayMs", s.hoverCollapseDelayMs), 50, 2000);
    s.startPinned = root.GetBool("StartPinned", s.startPinned);
    s.autoStartWithWindows = root.GetBool("AutoStartWithWindows", s.autoStartWithWindows);

    s.themeName = root.GetString("ThemeName", s.themeName);
    s.backgroundHex = root.GetString("BackgroundHex", s.backgroundHex);
    s.accentHex = root.GetString("AccentHex", s.accentHex);

    s.showMediaInCollapsedPill = root.GetBool("ShowMediaInCollapsedPill", s.showMediaInCollapsedPill);
    s.enableMediaModule = root.GetBool("EnableMediaModule", s.enableMediaModule);
    s.enableAsianLyricsSources = root.GetBool("EnableAsianLyricsSources", s.enableAsianLyricsSources);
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
    s.notificationViewStyle = NormalizeChoice(root.GetString("NotificationViewStyle", s.notificationViewStyle), "Frameless", {"Frameless", "Compact", "Cards"});
    s.todoViewStyle = NormalizeChoice(root.GetString("TodoViewStyle", s.todoViewStyle), "Frameless", {"Frameless", "ProgressFooter", "CompactFocus"});
    s.notesViewStyle = NormalizeChoice(root.GetString("NotesViewStyle", s.notesViewStyle), "Minimal", {"Minimal", "Boxed", "FocusClean"});
    s.systemStatsViewStyle = NormalizeChoice(root.GetString("SystemStatsViewStyle", s.systemStatsViewStyle), "FourCards", {"FourCards", "MinimalFlat", "CompactBars"});
    s.timerViewStyle = NormalizeChoice(root.GetString("TimerViewStyle", s.timerViewStyle), "Ring", {"Ring", "DigitalBar"});
    s.shelfViewStyle = NormalizeChoice(root.GetString("ShelfViewStyle", s.shelfViewStyle), "Tiles", {"Tiles", "CompactList"});

    auto rawOrder = ReadStringArray(root, "TabOrder");
    s.tabOrder = NormalizeTabOrder(rawOrder.empty() ? RecommendedTabOrder() : rawOrder);
    if (s.configVersion < 10) s.configVersion = 10;

    return s;
}

void NotchSettings::Save() const {
    CreateDirectoryW(SettingsDirectory().c_str(), nullptr);

    JsonValue root = JsonValue::MakeObject();
    auto& o = root.objVal;
    o["ConfigVersion"] = JsonValue::MakeNumber(configVersion);
    o["DisplayMode"] = JsonValue::MakeNumber(static_cast<int>(displayMode));
    o["VisibilityMode"] = JsonValue::MakeNumber(static_cast<int>(visibilityMode));
    o["KeepMiniOnMediaOrTimer"] = JsonValue::MakeBool(keepMiniOnMediaOrTimer);
    o["ShowAutoHideTopLine"] = JsonValue::MakeBool(showAutoHideTopLine);
    o["AutoHideIdleDelayMs"] = JsonValue::MakeNumber(autoHideIdleDelayMs);
    o["HideInFullscreenApps"] = JsonValue::MakeBool(hideInFullscreenApps);
    o["HideInMaximizedApps"] = JsonValue::MakeBool(hideInMaximizedApps);
    o["AutoDodgeMaximizedTopBar"] = JsonValue::MakeBool(autoDodgeMaximizedTopBar);
    o["AutoHideExcludedApps"] = MakeStringArray(autoHideExcludedApps);
    o["AutoHideForceApps"] = MakeStringArray(autoHideForceApps);
    o["GlobalHotkeyPreset"] = JsonValue::MakeString(globalHotkeyPreset);

    o["CollapsedWidth"] = JsonValue::MakeNumber(collapsedWidth);
    o["CollapsedHeight"] = JsonValue::MakeNumber(collapsedHeight);
    o["ExpandedWidth"] = JsonValue::MakeNumber(expandedWidth);
    o["ExpandedHeight"] = JsonValue::MakeNumber(expandedHeight);
    o["PillTopMargin"] = JsonValue::MakeNumber(pillTopMargin);

    o["ExpandDurationMs"] = JsonValue::MakeNumber(expandDurationMs);
    o["CollapseDurationMs"] = JsonValue::MakeNumber(collapseDurationMs);
    o["HoverCollapseDelayMs"] = JsonValue::MakeNumber(hoverCollapseDelayMs);
    o["StartPinned"] = JsonValue::MakeBool(startPinned);
    o["AutoStartWithWindows"] = JsonValue::MakeBool(autoStartWithWindows);

    o["ThemeName"] = JsonValue::MakeString(themeName);
    o["BackgroundHex"] = JsonValue::MakeString(backgroundHex);
    o["AccentHex"] = JsonValue::MakeString(accentHex);

    o["ShowMediaInCollapsedPill"] = JsonValue::MakeBool(showMediaInCollapsedPill);
    o["EnableMediaModule"] = JsonValue::MakeBool(enableMediaModule);
    o["EnableAsianLyricsSources"] = JsonValue::MakeBool(enableAsianLyricsSources);
    o["EnableMonitorModule"] = JsonValue::MakeBool(enableMonitorModule);
    o["MonitorIntervalMs"] = JsonValue::MakeNumber(monitorIntervalMs);

    o["EnableTimerModule"] = JsonValue::MakeBool(enableTimerModule);
    o["PlaySoundOnTimerFinish"] = JsonValue::MakeBool(playSoundOnTimerFinish);
    o["AutoExpandOnTimerFinish"] = JsonValue::MakeBool(autoExpandOnTimerFinish);

    o["EnableNotesModule"] = JsonValue::MakeBool(enableNotesModule);
    o["EnableShelfModule"] = JsonValue::MakeBool(enableShelfModule);
    o["EnableTodoModule"] = JsonValue::MakeBool(enableTodoModule);
    o["AutoExpandOnFileDrop"] = JsonValue::MakeBool(autoExpandOnFileDrop);

    o["EnableNotificationPopup"] = JsonValue::MakeBool(enableNotificationPopup);
    o["EnableNotificationsModule"] = JsonValue::MakeBool(enableNotificationsModule);
    o["ShowNotificationsInFullscreen"] = JsonValue::MakeBool(showNotificationsInFullscreen);
    o["NotificationPopupDurationMs"] = JsonValue::MakeNumber(notificationPopupDurationMs);

    o["EnableSystemOsd"] = JsonValue::MakeBool(enableSystemOsd);
    o["TakeOverVolumeKeys"] = JsonValue::MakeBool(takeOverVolumeKeys);
    o["SuppressWindowsNativeOsd"] = JsonValue::MakeBool(suppressWindowsNativeOsd);
    o["ShowKeyLockOsd"] = JsonValue::MakeBool(showKeyLockOsd);
    o["ShowPowerOsd"] = JsonValue::MakeBool(showPowerOsd);

    o["MusicViewStyle"] = JsonValue::MakeString(musicViewStyle);
    o["NotificationViewStyle"] = JsonValue::MakeString(notificationViewStyle);
    o["TodoViewStyle"] = JsonValue::MakeString(todoViewStyle);
    o["NotesViewStyle"] = JsonValue::MakeString(notesViewStyle);
    o["SystemStatsViewStyle"] = JsonValue::MakeString(systemStatsViewStyle);
    o["TimerViewStyle"] = JsonValue::MakeString(timerViewStyle);
    o["ShelfViewStyle"] = JsonValue::MakeString(shelfViewStyle);
    o["TabOrder"] = MakeStringArray(NormalizeTabOrder(tabOrder));

    WriteFileUtf8(SettingsFilePath(), DumpJson(root, 2));
}

std::vector<std::string> NotchSettings::NormalizeTabOrder(const std::vector<std::string>& raw) {
    const auto& rec = RecommendedTabOrder();
    std::unordered_set<std::string> valid(rec.begin(), rec.end());
    std::unordered_set<std::string> seen;
    std::vector<std::string> res;
    res.reserve(rec.size());

    for (const auto& k : raw) {
        if (valid.count(k) && seen.insert(k).second) {
            res.push_back(k);
        }
    }
    for (const auto& f : rec) {
        if (seen.insert(f).second) {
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
        if (NormalizeProcessName(item) == n) return true;
    }
    return false;
}

bool NotchSettings::IsAppAutoHideForced(const std::string& proc) const {
    std::string n = NormalizeProcessName(proc);
    if (n.empty()) return false;
    for (const auto& item : autoHideForceApps) {
        if (NormalizeProcessName(item) == n) return true;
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

    if (EqualsIgnoreCase(rule, "exclude")) autoHideExcludedApps.push_back(n);
    else if (EqualsIgnoreCase(rule, "force")) autoHideForceApps.push_back(n);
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
