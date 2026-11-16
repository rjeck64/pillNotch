using System;
using System.Collections.Generic;
using System.IO;
using System.Text.Json;

namespace PillNotch.Config
{
    public enum NotchDisplayMode
    {
        FloatingPill,
        AttachedNotch
    }

    public enum NotchVisibilityMode
    {
        SmartAutoHide,
        TriggerOnly,
        HideFullscreenOnly,
        AlwaysVisible
    }

    public sealed class NotchSettings
    {
        public static readonly string[] RecommendedTabOrder =
        {
            "TabMusic",
            "TabNotifications",
            "TabTodo",
            "TabTimer",
            "TabShelf",
            "TabNotes",
            "TabSystem"
        };

        public static readonly string[] ClassicTabOrder =
        {
            "TabMusic",
            "TabSystem",
            "TabTimer",
            "TabShelf",
            "TabNotes",
            "TabTodo",
            "TabNotifications"
        };

        // General: Layout & Dimensions (Nusa 150x30 Collapsed / 420x140 Expanded)
        public int ConfigVersion { get; set; } = 10;
        public NotchDisplayMode DisplayMode { get; set; } = NotchDisplayMode.AttachedNotch;
        public NotchVisibilityMode VisibilityMode { get; set; } = NotchVisibilityMode.SmartAutoHide;
        public bool KeepMiniOnMediaOrTimer { get; set; } = true;
        public bool ShowAutoHideTopLine { get; set; } = true;
        public int AutoHideIdleDelayMs { get; set; } = 1800;
        public bool HideInFullscreenApps { get; set; } = true;
        public bool HideInMaximizedApps { get; set; } = false;
        public bool AutoDodgeMaximizedTopBar { get; set; } = true;
        public List<string> AutoHideExcludedApps { get; set; } = new();
        public List<string> AutoHideForceApps { get; set; } = new();
        public string GlobalHotkeyPreset { get; set; } = "CtrlAltN";
        public double CollapsedWidth { get; set; } = 150;
        public double CollapsedHeight { get; set; } = 30;
        public double ExpandedWidth { get; set; } = 420;
        public double ExpandedHeight { get; set; } = 140;
        public double PillTopMargin { get; set; } = 4;

        // General: Animation & Behavior
        public int ExpandDurationMs { get; set; } = 260;
        public int CollapseDurationMs { get; set; } = 220;
        public int HoverCollapseDelayMs { get; set; } = 250;
        public bool StartPinned { get; set; } = false;
        public bool AutoStartWithWindows { get; set; } = false;
        public bool LowRamSoftwareRender { get; set; } = true;

        // General: Theme (Pure Jet Black Nusa Style)
        public string ThemeName { get; set; } = "Nusa Obsidian";
        public string BackgroundHex { get; set; } = "#FF000000";
        public string AccentHex { get; set; } = "#60A5FA";

        // Feature toggles & options
        public bool ShowMediaInCollapsedPill { get; set; } = true;
        public bool EnableMediaModule { get; set; } = true;
        public bool EnableAsianLyricsSources { get; set; } = true;
        public bool EnableMonitorModule { get; set; } = true;
        public int MonitorIntervalMs { get; set; } = 1500;

        public bool EnableTimerModule { get; set; } = true;
        public bool PlaySoundOnTimerFinish { get; set; } = true;
        public bool AutoExpandOnTimerFinish { get; set; } = true;

        public bool EnableNotesModule { get; set; } = true;
        public bool EnableShelfModule { get; set; } = true;
        public bool EnableTodoModule { get; set; } = true;
        public bool AutoExpandOnFileDrop { get; set; } = true;

        public bool EnableNotificationPopup { get; set; } = true;
        public bool EnableNotificationsModule { get; set; } = true;
        public bool ShowNotificationsInFullscreen { get; set; } = false;
        public int NotificationPopupDurationMs { get; set; } = 4000;

        // Windows System OSD takeover (Volume, Brightness, Key Locks, Power)
        public bool EnableSystemOsd { get; set; } = true;
        public bool TakeOverVolumeKeys { get; set; } = true;
        public bool SuppressWindowsNativeOsd { get; set; } = true;
        public bool ShowKeyLockOsd { get; set; } = true;
        public bool ShowPowerOsd { get; set; } = true;

        // Visual layout presets per feature module
        public string MusicViewStyle { get; set; } = "SplitLyrics";
        public string NotificationViewStyle { get; set; } = "Frameless";
        public string TodoViewStyle { get; set; } = "Frameless";
        public string NotesViewStyle { get; set; } = "Minimal";
        public string SystemStatsViewStyle { get; set; } = "FourCards";
        public string TimerViewStyle { get; set; } = "Ring";
        public string ShelfViewStyle { get; set; } = "Tiles";

        // Custom tab order (canonical keys: TabMusic, TabNotifications, TabTodo, TabTimer, TabShelf, TabNotes, TabSystem)
        public List<string> TabOrder { get; set; } = new(RecommendedTabOrder);

        private static readonly JsonSerializerOptions JsonOptions = new()
        {
            WriteIndented = true
        };

        public static string SettingsDirectory =>
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "PillNotch");

        public static string SettingsFilePath =>
            Path.Combine(SettingsDirectory, "settings.json");

        public static NotchSettings Load()
        {
            try
            {
                if (File.Exists(SettingsFilePath))
                {
                    var json = File.ReadAllText(SettingsFilePath);
                    var loaded = JsonSerializer.Deserialize<NotchSettings>(json, JsonOptions);
                    if (loaded != null)
                    {
                        bool needsSave = false;
                        if (loaded.ConfigVersion < 4)
                        {
                            // Upgrade legacy collapsed/expanded dimensions to Nusa 150x30 & 420x140
                            loaded.ExpandedWidth = 420;
                            loaded.ExpandedHeight = 140;
                            loaded.CollapsedWidth = 150;
                            loaded.CollapsedHeight = 30;
                            needsSave = true;
                        }

                        if (loaded.ConfigVersion < 5)
                        {
                            loaded.VisibilityMode = NotchVisibilityMode.SmartAutoHide;
                            loaded.KeepMiniOnMediaOrTimer = true;
                            loaded.EnableNotificationsModule = true;
                            if (string.IsNullOrWhiteSpace(loaded.GlobalHotkeyPreset))
                            {
                                loaded.GlobalHotkeyPreset = "CtrlAltN";
                            }
                            if (loaded.AutoHideIdleDelayMs <= 0)
                            {
                                loaded.AutoHideIdleDelayMs = 1800;
                            }
                            loaded.ConfigVersion = 5;
                            needsSave = true;
                        }

                        if (loaded.ConfigVersion < 6)
                        {
                            loaded.ShowAutoHideTopLine = true;
                            loaded.EnableSystemOsd = true;
                            loaded.TakeOverVolumeKeys = true;
                            loaded.SuppressWindowsNativeOsd = true;
                            loaded.ShowKeyLockOsd = true;
                            loaded.ShowPowerOsd = true;
                            loaded.ConfigVersion = 6;
                            needsSave = true;
                        }

                        if (loaded.ConfigVersion < 7)
                        {
                            loaded.TabOrder = new List<string>(RecommendedTabOrder);
                            loaded.ConfigVersion = 7;
                            needsSave = true;
                        }

                        if (loaded.ConfigVersion < 8)
                        {
                            loaded.HideInFullscreenApps = true;
                            loaded.AutoHideExcludedApps ??= new List<string>();
                            loaded.AutoHideForceApps ??= new List<string>();
                            loaded.ConfigVersion = 8;
                            needsSave = true;
                        }

                        if (loaded.ConfigVersion < 9)
                        {
                            loaded.HideInMaximizedApps = false;
                            loaded.AutoDodgeMaximizedTopBar = true;
                            loaded.ConfigVersion = 9;
                            needsSave = true;
                        }

                        if (loaded.ConfigVersion < 10)
                        {
                            loaded.MusicViewStyle = NormalizeChoice(loaded.MusicViewStyle, "SplitLyrics", "SplitLyrics", "PlayerFocus", "CompactStrip");
                            loaded.NotificationViewStyle = NormalizeChoice(loaded.NotificationViewStyle, "Frameless", "Frameless", "Compact", "Cards");
                            loaded.TodoViewStyle = NormalizeChoice(loaded.TodoViewStyle, "Frameless", "Frameless", "ProgressFooter", "CompactFocus");
                            loaded.NotesViewStyle = NormalizeChoice(loaded.NotesViewStyle, "Minimal", "Minimal", "Boxed", "FocusClean");
                            loaded.SystemStatsViewStyle = NormalizeChoice(loaded.SystemStatsViewStyle, "FourCards", "FourCards", "MinimalFlat", "CompactBars");
                            loaded.TimerViewStyle = NormalizeChoice(loaded.TimerViewStyle, "Ring", "Ring", "DigitalBar");
                            loaded.ShelfViewStyle = NormalizeChoice(loaded.ShelfViewStyle, "Tiles", "Tiles", "CompactList");
                            loaded.ConfigVersion = 10;
                            needsSave = true;
                        }

                        loaded.MusicViewStyle = NormalizeChoice(loaded.MusicViewStyle, "SplitLyrics", "SplitLyrics", "PlayerFocus", "CompactStrip");
                        loaded.NotificationViewStyle = NormalizeChoice(loaded.NotificationViewStyle, "Frameless", "Frameless", "Compact", "Cards");
                        loaded.TodoViewStyle = NormalizeChoice(loaded.TodoViewStyle, "Frameless", "Frameless", "ProgressFooter", "CompactFocus");
                        loaded.NotesViewStyle = NormalizeChoice(loaded.NotesViewStyle, "Minimal", "Minimal", "Boxed", "FocusClean");
                        loaded.SystemStatsViewStyle = NormalizeChoice(loaded.SystemStatsViewStyle, "FourCards", "FourCards", "MinimalFlat", "CompactBars");
                        loaded.TimerViewStyle = NormalizeChoice(loaded.TimerViewStyle, "Ring", "Ring", "DigitalBar");
                        loaded.ShelfViewStyle = NormalizeChoice(loaded.ShelfViewStyle, "Tiles", "Tiles", "CompactList");

                        loaded.TabOrder = NormalizeTabOrder(loaded.TabOrder);
                        loaded.AutoHideExcludedApps = NormalizeAppList(loaded.AutoHideExcludedApps);
                        loaded.AutoHideForceApps = NormalizeAppList(loaded.AutoHideForceApps);

                        if (needsSave)
                        {
                            loaded.Save();
                        }

                        loaded.ExpandedWidth = Math.Clamp(loaded.ExpandedWidth, 340, 620);
                        loaded.ExpandedHeight = Math.Clamp(loaded.ExpandedHeight, 118, 220);
                        loaded.CollapsedWidth = Math.Clamp(loaded.CollapsedWidth, 110, 240);
                        loaded.CollapsedHeight = Math.Clamp(loaded.CollapsedHeight, 22, 44);
                        loaded.PillTopMargin = Math.Clamp(loaded.PillTopMargin, 0, 24);
                        loaded.AutoHideIdleDelayMs = Math.Clamp(loaded.AutoHideIdleDelayMs, 0, 15000);
                        return loaded;
                    }
                }
            }
            catch
            {
                // Fall back to defaults if settings file is unreadable or malformed.
            }

            return new NotchSettings();
        }

        public void ResetDefaults()
        {
            var def = new NotchSettings();
            ConfigVersion = def.ConfigVersion;
            DisplayMode = def.DisplayMode;
            VisibilityMode = def.VisibilityMode;
            KeepMiniOnMediaOrTimer = def.KeepMiniOnMediaOrTimer;
            ShowAutoHideTopLine = def.ShowAutoHideTopLine;
            AutoHideIdleDelayMs = def.AutoHideIdleDelayMs;
            HideInFullscreenApps = def.HideInFullscreenApps;
            HideInMaximizedApps = def.HideInMaximizedApps;
            AutoDodgeMaximizedTopBar = def.AutoDodgeMaximizedTopBar;
            AutoHideExcludedApps = new List<string>();
            AutoHideForceApps = new List<string>();
            GlobalHotkeyPreset = def.GlobalHotkeyPreset;
            CollapsedWidth = def.CollapsedWidth;
            CollapsedHeight = def.CollapsedHeight;
            ExpandedWidth = def.ExpandedWidth;
            ExpandedHeight = def.ExpandedHeight;
            PillTopMargin = def.PillTopMargin;
            ExpandDurationMs = def.ExpandDurationMs;
            CollapseDurationMs = def.CollapseDurationMs;
            HoverCollapseDelayMs = def.HoverCollapseDelayMs;
            StartPinned = def.StartPinned;
            LowRamSoftwareRender = def.LowRamSoftwareRender;
            ThemeName = def.ThemeName;
            BackgroundHex = def.BackgroundHex;
            AccentHex = def.AccentHex;
            ShowMediaInCollapsedPill = def.ShowMediaInCollapsedPill;
            EnableMediaModule = def.EnableMediaModule;
            EnableAsianLyricsSources = def.EnableAsianLyricsSources;
            EnableMonitorModule = def.EnableMonitorModule;
            MonitorIntervalMs = def.MonitorIntervalMs;
            EnableTimerModule = def.EnableTimerModule;
            PlaySoundOnTimerFinish = def.PlaySoundOnTimerFinish;
            AutoExpandOnTimerFinish = def.AutoExpandOnTimerFinish;
            EnableNotesModule = def.EnableNotesModule;
            EnableShelfModule = def.EnableShelfModule;
            EnableTodoModule = def.EnableTodoModule;
            AutoExpandOnFileDrop = def.AutoExpandOnFileDrop;
            EnableNotificationPopup = def.EnableNotificationPopup;
            EnableNotificationsModule = def.EnableNotificationsModule;
            ShowNotificationsInFullscreen = def.ShowNotificationsInFullscreen;
            NotificationPopupDurationMs = def.NotificationPopupDurationMs;
            EnableSystemOsd = def.EnableSystemOsd;
            TakeOverVolumeKeys = def.TakeOverVolumeKeys;
            SuppressWindowsNativeOsd = def.SuppressWindowsNativeOsd;
            ShowKeyLockOsd = def.ShowKeyLockOsd;
            ShowPowerOsd = def.ShowPowerOsd;
            MusicViewStyle = def.MusicViewStyle;
            NotificationViewStyle = def.NotificationViewStyle;
            TodoViewStyle = def.TodoViewStyle;
            NotesViewStyle = def.NotesViewStyle;
            SystemStatsViewStyle = def.SystemStatsViewStyle;
            TimerViewStyle = def.TimerViewStyle;
            ShelfViewStyle = def.ShelfViewStyle;
            TabOrder = new List<string>(RecommendedTabOrder);
        }

        private static string NormalizeChoice(string? raw, string fallback, params string[] allowed)
        {
            if (!string.IsNullOrWhiteSpace(raw))
            {
                foreach (var candidate in allowed)
                {
                    if (string.Equals(raw.Trim(), candidate, StringComparison.OrdinalIgnoreCase))
                    {
                        return candidate;
                    }
                }
            }
            return fallback;
        }

        public static List<string> NormalizeTabOrder(IEnumerable<string>? raw)
        {
            var result = new List<string>(RecommendedTabOrder.Length);
            var seen = new HashSet<string>(StringComparer.Ordinal);
            var validSet = new HashSet<string>(RecommendedTabOrder, StringComparer.Ordinal);

            if (raw != null)
            {
                foreach (var key in raw)
                {
                    if (!string.IsNullOrWhiteSpace(key) && validSet.Contains(key) && seen.Add(key))
                    {
                        result.Add(key);
                    }
                }
            }

            foreach (var fallback in RecommendedTabOrder)
            {
                if (seen.Add(fallback))
                {
                    result.Add(fallback);
                }
            }

            return result;
        }

        public bool IsTabEnabled(string tabKey) => tabKey switch
        {
            "TabMusic" => EnableMediaModule,
            "TabSystem" => EnableMonitorModule,
            "TabTimer" => EnableTimerModule,
            "TabShelf" => EnableShelfModule,
            "TabNotes" => EnableNotesModule,
            "TabTodo" => EnableTodoModule,
            "TabNotifications" => EnableNotificationsModule,
            _ => false
        };

        public void SetTabEnabled(string tabKey, bool enabled)
        {
            switch (tabKey)
            {
                case "TabMusic": EnableMediaModule = enabled; break;
                case "TabSystem": EnableMonitorModule = enabled; break;
                case "TabTimer": EnableTimerModule = enabled; break;
                case "TabShelf": EnableShelfModule = enabled; break;
                case "TabNotes": EnableNotesModule = enabled; break;
                case "TabTodo": EnableTodoModule = enabled; break;
                case "TabNotifications": EnableNotificationsModule = enabled; break;
            }
        }

        public static string NormalizeProcessName(string? raw)
        {
            if (string.IsNullOrWhiteSpace(raw)) return string.Empty;
            string s = raw.Trim();
            int slash = Math.Max(s.LastIndexOf('\\'), s.LastIndexOf('/'));
            if (slash >= 0 && slash + 1 < s.Length)
            {
                s = s[(slash + 1)..];
            }
            if (s.EndsWith(".exe", StringComparison.OrdinalIgnoreCase))
            {
                s = s[..^4];
            }
            return s.Trim().ToLowerInvariant();
        }

        public static List<string> NormalizeAppList(IEnumerable<string>? raw)
        {
            var result = new List<string>();
            var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            if (raw == null) return result;

            foreach (var item in raw)
            {
                string norm = NormalizeProcessName(item);
                if (!string.IsNullOrEmpty(norm) && seen.Add(norm))
                {
                    result.Add(norm);
                }
            }
            return result;
        }

        public bool IsAppAutoHideExcluded(string? processName)
        {
            string norm = NormalizeProcessName(processName);
            if (string.IsNullOrEmpty(norm)) return false;
            return AutoHideExcludedApps != null &&
                   AutoHideExcludedApps.Exists(p => string.Equals(NormalizeProcessName(p), norm, StringComparison.OrdinalIgnoreCase));
        }

        public bool IsAppAutoHideForced(string? processName)
        {
            string norm = NormalizeProcessName(processName);
            if (string.IsNullOrEmpty(norm)) return false;
            return AutoHideForceApps != null &&
                   AutoHideForceApps.Exists(p => string.Equals(NormalizeProcessName(p), norm, StringComparison.OrdinalIgnoreCase));
        }

        /// <summary>
        /// Sets per-app auto-hide rule: "exclude" (never hide), "force" (always hide), or "default".
        /// </summary>
        public void SetAppAutoHideRule(string? processName, string rule)
        {
            string norm = NormalizeProcessName(processName);
            if (string.IsNullOrEmpty(norm)) return;

            AutoHideExcludedApps = NormalizeAppList(AutoHideExcludedApps);
            AutoHideForceApps = NormalizeAppList(AutoHideForceApps);

            AutoHideExcludedApps.RemoveAll(p => string.Equals(p, norm, StringComparison.OrdinalIgnoreCase));
            AutoHideForceApps.RemoveAll(p => string.Equals(p, norm, StringComparison.OrdinalIgnoreCase));

            if (string.Equals(rule, "exclude", StringComparison.OrdinalIgnoreCase))
            {
                AutoHideExcludedApps.Add(norm);
            }
            else if (string.Equals(rule, "force", StringComparison.OrdinalIgnoreCase))
            {
                AutoHideForceApps.Add(norm);
            }
        }

        public void Save()
        {
            try
            {
                Directory.CreateDirectory(SettingsDirectory);
                var json = JsonSerializer.Serialize(this, JsonOptions);
                File.WriteAllText(SettingsFilePath, json);
            }
            catch
            {
                // Ignore persistence errors so UI stays responsive.
            }
        }
    }
}
