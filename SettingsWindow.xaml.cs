using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Shapes;
using PillNotch.Config;
using PillNotch.Interop;
using PillNotch.Services;

namespace PillNotch
{
    public static class SettingUi
    {
        public static readonly DependencyProperty IsSelectedProperty =
            DependencyProperty.RegisterAttached(
                "IsSelected",
                typeof(bool),
                typeof(SettingUi),
                new PropertyMetadata(false));

        public static bool GetIsSelected(DependencyObject obj) => (bool)obj.GetValue(IsSelectedProperty);
        public static void SetIsSelected(DependencyObject obj, bool value) => obj.SetValue(IsSelectedProperty, value);

        public static readonly DependencyProperty HasSwatchProperty =
            DependencyProperty.RegisterAttached(
                "HasSwatch",
                typeof(bool),
                typeof(SettingUi),
                new PropertyMetadata(false));

        public static bool GetHasSwatch(DependencyObject obj) => (bool)obj.GetValue(HasSwatchProperty);
        public static void SetHasSwatch(DependencyObject obj, bool value) => obj.SetValue(HasSwatchProperty, value);

        public static readonly DependencyProperty AccentSwatchProperty =
            DependencyProperty.RegisterAttached(
                "AccentSwatch",
                typeof(Brush),
                typeof(SettingUi),
                new PropertyMetadata(null));

        public static Brush? GetAccentSwatch(DependencyObject obj) => (Brush?)obj.GetValue(AccentSwatchProperty);
        public static void SetAccentSwatch(DependencyObject obj, Brush? value) => obj.SetValue(AccentSwatchProperty, value);

        public static readonly DependencyProperty SearchKeywordsProperty =
            DependencyProperty.RegisterAttached(
                "SearchKeywords",
                typeof(string),
                typeof(SettingUi),
                new PropertyMetadata(string.Empty));

        public static string GetSearchKeywords(DependencyObject obj) => (string)obj.GetValue(SearchKeywordsProperty);
        public static void SetSearchKeywords(DependencyObject obj, string value) => obj.SetValue(SearchKeywordsProperty, value);
    }

    public partial class SettingsWindow : Window
    {
        private sealed record TabMeta(string Key, string Title, string ShortLabel, string Description);

        private static readonly IReadOnlyDictionary<string, TabMeta> TabMetadata = new Dictionary<string, TabMeta>(StringComparer.Ordinal)
        {
            ["TabMusic"] = new TabMeta("TabMusic", "Media Player & Lirik", "Musik", "Kontrol pemutaran musik Spotify/YouTube/VLC serta tampilan lirik sinkron."),
            ["TabNotifications"] = new TabMeta("TabNotifications", "Pusat Notifikasi", "Notifikasi", "Riwayat notifikasi Windows 11 terbaru lengkap dengan badge belum dibaca."),
            ["TabTodo"] = new TabMeta("TabTodo", "To-Do List", "To-Do", "Daftar tugas harian ringkas langsung di notch dengan progress bar."),
            ["TabTimer"] = new TabMeta("TabTimer", "Timer & Stopwatch", "Timer", "Hitung mundur cepat untuk fokus/Pomodoro dan stopwatch praktis."),
            ["TabShelf"] = new TabMeta("TabShelf", "Shortcut Cepat (File Shelf)", "Shortcut", "Tempat menaruh folder, file, dan aplikasi favorit via drag & drop atau Ctrl+V."),
            ["TabNotes"] = new TabMeta("TabNotes", "Text Editor Mini (Notepad)", "Catatan", "Catatan cepat bergaya notepad dengan auto-save otomatis."),
            ["TabSystem"] = new TabMeta("TabSystem", "Monitor Sistem & Jaringan", "Sistem", "Memantau penggunaan CPU, RAM, suhu, dan kecepatan internet secara real-time.")
        };

        private readonly NotchSettings _settings;
        private readonly NotificationListenerService _notificationService;
        private readonly SystemOsdService? _systemOsdService;
        private bool _isInitializing;
        private bool _isCustomThemeMode;
        private bool _isCustomSizeMode;

        public event Action? GeneralSettingsChanged;
        public event Action? FeatureSettingsChanged;

        public SettingsWindow(NotchSettings settings, NotificationListenerService notificationService, string initialSection = "General")
            : this(settings, notificationService, null, initialSection)
        {
        }

        public SettingsWindow(NotchSettings settings, NotificationListenerService notificationService, SystemOsdService? systemOsdService, string initialSection = "General")
        {
            InitializeComponent();
            _settings = settings;
            _notificationService = notificationService;
            _systemOsdService = systemOsdService;

            SourceInitialized += (_, _) => Win32Helper.EnableDarkTitleBar(this);

            LoadControlsFromSettings();
            RecentNotificationsList.ItemsSource = _notificationService.RecentNotifications;
            UpdateNotificationStatus(_notificationService.StatusMessage);
            UpdateSystemOsdStatus(_systemOsdService?.GetCapabilitiesSummary() ?? "OSD sistem dikelola oleh jendela utama");
            UpdateAboutRuntimeInfo();
            SelectSection(initialSection);
        }

        public void SelectSection(string section)
        {
            if (SettingsSearchBox != null && !string.IsNullOrEmpty(SettingsSearchBox.Text))
            {
                SettingsSearchBox.Text = string.Empty;
            }

            switch (section)
            {
                case "AutoHide":
                    NavAutoHide.IsChecked = true;
                    break;
                case "Tabs":
                    NavTabs.IsChecked = true;
                    break;
                case "Features":
                    NavFeatures.IsChecked = true;
                    break;
                case "Notifications":
                case "OSD":
                    NavNotifications.IsChecked = true;
                    break;
                case "About":
                    NavAbout.IsChecked = true;
                    break;
                default:
                    NavGeneral.IsChecked = true;
                    break;
            }
        }

        public void UpdateNotificationStatus(string message)
        {
            NotificationStatusText.Text = $"Status: {message}";
        }

        public void UpdateSystemOsdStatus(string message)
        {
            SystemOsdStatusText.Text = $"Status: {message}";
        }

        public void RefreshAutoHideRuleControls()
        {
            if (RunningAppsWrapPanel == null || ConfiguredAppRulesWrapPanel == null) return;

            bool prevInit = _isInitializing;
            _isInitializing = true;
            HideFullscreenCheckBox.IsChecked = _settings.HideInFullscreenApps;
            AutoDodgeTopBarCheckBox.IsChecked = _settings.AutoDodgeMaximizedTopBar;
            HideMaximizedCheckBox.IsChecked = _settings.HideInMaximizedApps;
            _isInitializing = prevInit;

            var chipBtnStyle = TryFindResource("SettingsActionButtonStyle") as Style;

            // 1. Live running desktop apps
            RunningAppsWrapPanel.Children.Clear();
            var running = Win32Helper.GetRunningTopLevelWindowApps(this).Take(12).ToList();
            if (running.Count == 0)
            {
                RunningAppsWrapPanel.Children.Add(new TextBlock
                {
                    Text = "Tidak ada jendela aplikasi lain yang terbuka saat ini.",
                    Foreground = new SolidColorBrush(Color.FromRgb(0x8E, 0x96, 0xA5)),
                    FontSize = 11,
                    Margin = new Thickness(0, 2, 0, 4)
                });
            }
            else
            {
                foreach (var (proc, title) in running)
                {
                    bool isExcluded = _settings.IsAppAutoHideExcluded(proc);
                    bool isForced = _settings.IsAppAutoHideForced(proc);

                    var btn = new Button
                    {
                        Style = chipBtnStyle,
                        Padding = new Thickness(9, 4, 9, 4),
                        MinHeight = 26,
                        FontSize = 11.5,
                        Content = isExcluded
                            ? $"✓ {proc} (Tampil)"
                            : (isForced ? $"• {proc} (Selalu Hide)" : $"+ {proc}"),
                        ToolTip = $"{proc} — \"{title}\"\nKlik kiri: {(isExcluded ? "Hapus dari Jangan Hide" : "Jaga tetap tampil (Jangan Hide)")}\nKlik kanan: {(isForced ? "Hapus dari Selalu Hide" : "Jadikan Selalu Hide")}"
                    };

                    if (isExcluded)
                    {
                        btn.Background = new SolidColorBrush(Color.FromArgb(0x26, 0x34, 0xD3, 0x99));
                        btn.BorderBrush = new SolidColorBrush(Color.FromRgb(0x34, 0xD3, 0x99));
                        btn.Foreground = new SolidColorBrush(Color.FromRgb(0xD1, 0xFA, 0xE5));
                    }
                    else if (isForced)
                    {
                        btn.Background = new SolidColorBrush(Color.FromArgb(0x26, 0xFB, 0xBF, 0x24));
                        btn.BorderBrush = new SolidColorBrush(Color.FromRgb(0xFB, 0xBF, 0x24));
                        btn.Foreground = new SolidColorBrush(Color.FromRgb(0xFE, 0xF3, 0xC7));
                    }

                    btn.Click += (_, _) =>
                    {
                        _settings.SetAppAutoHideRule(proc, isExcluded ? "default" : "exclude");
                        _settings.Save();
                        RefreshAutoHideRuleControls();
                        GeneralSettingsChanged?.Invoke();
                    };
                    btn.MouseRightButtonUp += (_, e) =>
                    {
                        e.Handled = true;
                        _settings.SetAppAutoHideRule(proc, isForced ? "default" : "force");
                        _settings.Save();
                        RefreshAutoHideRuleControls();
                        GeneralSettingsChanged?.Invoke();
                    };

                    RunningAppsWrapPanel.Children.Add(btn);
                }
            }

            // 2. Configured App Rules chips
            ConfiguredAppRulesWrapPanel.Children.Clear();
            var excluded = NotchSettings.NormalizeAppList(_settings.AutoHideExcludedApps);
            var forced = NotchSettings.NormalizeAppList(_settings.AutoHideForceApps);
            AppRulesSummaryText.Text = $"Aturan aplikasi aktif ({excluded.Count} Jangan Hide • {forced.Count} Selalu Hide):";

            if (excluded.Count == 0 && forced.Count == 0)
            {
                ConfiguredAppRulesWrapPanel.Children.Add(new TextBlock
                {
                    Text = "Belum ada aturan aplikasi khusus.",
                    Foreground = new SolidColorBrush(Color.FromRgb(0x6B, 0x72, 0x80)),
                    FontSize = 11,
                    FontStyle = FontStyles.Italic
                });
                return;
            }

            void AddRuleChip(string procName, bool isExcludeRule)
            {
                var btn = new Button
                {
                    Style = chipBtnStyle,
                    Padding = new Thickness(9, 4, 9, 4),
                    MinHeight = 25,
                    FontSize = 11.5,
                    Content = isExcludeRule ? $"Tampil: {procName}  ✕" : $"Hide: {procName}  ✕",
                    Background = new SolidColorBrush(isExcludeRule ? Color.FromArgb(0x24, 0x34, 0xD3, 0x99) : Color.FromArgb(0x24, 0xFB, 0xBF, 0x24)),
                    BorderBrush = new SolidColorBrush(isExcludeRule ? Color.FromRgb(0x34, 0xD3, 0x99) : Color.FromRgb(0xFB, 0xBF, 0x24)),
                    Foreground = new SolidColorBrush(isExcludeRule ? Color.FromRgb(0xA7, 0xF3, 0xD0) : Color.FromRgb(0xFD, 0xE6, 0x8A)),
                    ToolTip = isExcludeRule
                        ? $"{procName}: notch tetap tampil meski aplikasi Maximized / F11. Klik untuk hapus."
                        : $"{procName}: notch selalu auto-hide saat aplikasi ini aktif/menutupi atas. Klik untuk hapus."
                };
                btn.Click += (_, _) =>
                {
                    _settings.SetAppAutoHideRule(procName, "default");
                    _settings.Save();
                    RefreshAutoHideRuleControls();
                    GeneralSettingsChanged?.Invoke();
                };
                ConfiguredAppRulesWrapPanel.Children.Add(btn);
            }

            foreach (var proc in excluded) AddRuleChip(proc, true);
            foreach (var proc in forced) AddRuleChip(proc, false);
        }

        private void LoadControlsFromSettings()
        {
            _isInitializing = true;
            HideFullscreenCheckBox.IsChecked = _settings.HideInFullscreenApps;
            AutoDodgeTopBarCheckBox.IsChecked = _settings.AutoDodgeMaximizedTopBar;
            HideMaximizedCheckBox.IsChecked = _settings.HideInMaximizedApps;
            KeepMiniOnMediaOrTimerCheckBox.IsChecked = _settings.KeepMiniOnMediaOrTimer;
            ShowTopLineCheckBox.IsChecked = _settings.ShowAutoHideTopLine;
            StartPinnedCheckBox.IsChecked = _settings.StartPinned;
            AutoStartCheckBox.IsChecked = AutoStartService.IsEnabled() || _settings.AutoStartWithWindows;
            LowRamSoftwareRenderCheckBox.IsChecked = _settings.LowRamSoftwareRender;

            ShowMediaCollapsedCheckBox.IsChecked = _settings.ShowMediaInCollapsedPill;
            EnableAsianLyricsCheckBox.IsChecked = _settings.EnableAsianLyricsSources;
            TimerSoundCheckBox.IsChecked = _settings.PlaySoundOnTimerFinish;
            TimerAutoExpandCheckBox.IsChecked = _settings.AutoExpandOnTimerFinish;
            ShelfAutoExpandCheckBox.IsChecked = _settings.AutoExpandOnFileDrop;
            PopupEnabledCheckBox.IsChecked = _settings.EnableNotificationPopup;
            ShowNotifFullscreenCheckBox.IsChecked = _settings.ShowNotificationsInFullscreen;
            EnableSystemOsdCheckBox.IsChecked = _settings.EnableSystemOsd;
            TakeOverVolumeKeysCheckBox.IsChecked = _settings.TakeOverVolumeKeys;
            SuppressNativeOsdCheckBox.IsChecked = _settings.SuppressWindowsNativeOsd;
            ShowKeyLockOsdCheckBox.IsChecked = _settings.ShowKeyLockOsd;
            ShowPowerOsdCheckBox.IsChecked = _settings.ShowPowerOsd;

            string theme = _settings.ThemeName ?? "";
            _isCustomThemeMode = string.Equals(theme, "Custom", StringComparison.OrdinalIgnoreCase) ||
                (!IsPresetThemeMatch("Obsidian") && !IsPresetThemeMatch("Midnight") &&
                 !IsPresetThemeMatch("Emerald") && !IsPresetThemeMatch("Crimson") &&
                 !string.Equals(theme, "Nusa Obsidian", StringComparison.OrdinalIgnoreCase));

            _isCustomSizeMode = !IsExactSizePreset(130, 24, 380, 126) &&
                                !IsExactSizePreset(150, 30, 420, 140) &&
                                !IsExactSizePreset(170, 32, 460, 152);

            SyncCustomThemeAndSizeControls();
            UpdateAllOptionHighlights();
            RefreshAutoHideRuleControls();
            RebuildTabOrderUi();
            _isInitializing = false;
        }

        private bool IsExactSizePreset(double cw, double ch, double ew, double eh) =>
            Math.Abs(_settings.CollapsedWidth - cw) < 0.5 &&
            Math.Abs(_settings.CollapsedHeight - ch) < 0.5 &&
            Math.Abs(_settings.ExpandedWidth - ew) < 0.5 &&
            Math.Abs(_settings.ExpandedHeight - eh) < 0.5;

        private bool IsPresetThemeMatch(string preset) => preset switch
        {
            "Obsidian" => string.Equals(_settings.BackgroundHex, "#FF000000", StringComparison.OrdinalIgnoreCase) &&
                          string.Equals(_settings.AccentHex, "#60A5FA", StringComparison.OrdinalIgnoreCase),
            "Midnight" => string.Equals(_settings.BackgroundHex, "#F5091024", StringComparison.OrdinalIgnoreCase) &&
                          string.Equals(_settings.AccentHex, "#38BDF8", StringComparison.OrdinalIgnoreCase),
            "Emerald" => string.Equals(_settings.BackgroundHex, "#F5061510", StringComparison.OrdinalIgnoreCase) &&
                         string.Equals(_settings.AccentHex, "#34D399", StringComparison.OrdinalIgnoreCase),
            "Crimson" => string.Equals(_settings.BackgroundHex, "#F5160810", StringComparison.OrdinalIgnoreCase) &&
                         string.Equals(_settings.AccentHex, "#F472B6", StringComparison.OrdinalIgnoreCase),
            _ => false
        };

        private void SyncCustomThemeAndSizeControls()
        {
            if (CustomBgHexBox != null) CustomBgHexBox.Text = _settings.BackgroundHex ?? "#FF000000";
            if (CustomAccentHexBox != null) CustomAccentHexBox.Text = _settings.AccentHex ?? "#60A5FA";
            if (CustomCwSlider != null) CustomCwSlider.Value = Math.Clamp(_settings.CollapsedWidth, 110, 240);
            if (CustomChSlider != null) CustomChSlider.Value = Math.Clamp(_settings.CollapsedHeight, 22, 44);
            if (CustomEwSlider != null) CustomEwSlider.Value = Math.Clamp(_settings.ExpandedWidth, 340, 540);
            if (CustomEhSlider != null) CustomEhSlider.Value = Math.Clamp(_settings.ExpandedHeight, 120, 200);
            UpdateCustomSizeLabels();
        }

        private void UpdateCustomSizeLabels()
        {
            if (CustomCwValText != null) CustomCwValText.Text = $"{_settings.CollapsedWidth:0} px";
            if (CustomChValText != null) CustomChValText.Text = $"{_settings.CollapsedHeight:0} px";
            if (CustomEwValText != null) CustomEwValText.Text = $"{_settings.ExpandedWidth:0} px";
            if (CustomEhValText != null) CustomEhValText.Text = $"{_settings.ExpandedHeight:0} px";
        }

        private void UpdateAllOptionHighlights()
        {
            // 1. Display Mode
            bool isFloating = _settings.DisplayMode == NotchDisplayMode.FloatingPill;
            SettingUi.SetIsSelected(DisplayPillBtn, isFloating);
            SettingUi.SetIsSelected(DisplayNotchBtn, !isFloating);

            // 2. Top Margin (only applies in FloatingPill)
            Margin4Btn.IsEnabled = isFloating;
            Margin6Btn.IsEnabled = isFloating;
            Margin12Btn.IsEnabled = isFloating;
            TopMarginHintText.Text = isFloating
                ? "Celah piksel dari tepi atas layar pada mode Floating Pill."
                : "Tidak berlaku pada mode Attached Notch (menempel rapat di tepi atas layar).";
            SettingUi.SetIsSelected(Margin4Btn, _settings.PillTopMargin <= 5);
            SettingUi.SetIsSelected(Margin6Btn, _settings.PillTopMargin > 5 && _settings.PillTopMargin <= 9);
            SettingUi.SetIsSelected(Margin12Btn, _settings.PillTopMargin > 9);

            // 3. Theme Preset + Custom Hex
            string theme = _settings.ThemeName ?? "";
            bool isCustomTheme = _isCustomThemeMode || string.Equals(theme, "Custom", StringComparison.OrdinalIgnoreCase);
            bool isMidnight = !isCustomTheme && string.Equals(theme, "Midnight", StringComparison.OrdinalIgnoreCase);
            bool isEmerald = !isCustomTheme && string.Equals(theme, "Emerald", StringComparison.OrdinalIgnoreCase);
            bool isCrimson = !isCustomTheme && string.Equals(theme, "Crimson", StringComparison.OrdinalIgnoreCase);
            bool isObsidian = !isCustomTheme && !isMidnight && !isEmerald && !isCrimson;
            SettingUi.SetIsSelected(ThemeObsidianBtn, isObsidian);
            SettingUi.SetIsSelected(ThemeMidnightBtn, isMidnight);
            SettingUi.SetIsSelected(ThemeEmeraldBtn, isEmerald);
            SettingUi.SetIsSelected(ThemeCrimsonBtn, isCrimson);
            SettingUi.SetIsSelected(ThemeCustomBtn, isCustomTheme);
            if (CustomThemePanel != null)
            {
                CustomThemePanel.Visibility = isCustomTheme ? Visibility.Visible : Visibility.Collapsed;
            }

            // 4. Size Preset + Custom Sliders
            bool isCustomSize = _isCustomSizeMode ||
                (!IsExactSizePreset(130, 24, 380, 126) &&
                 !IsExactSizePreset(150, 30, 420, 140) &&
                 !IsExactSizePreset(170, 32, 460, 152));
            bool isCompact = !isCustomSize && IsExactSizePreset(130, 24, 380, 126);
            bool isStandard = !isCustomSize && IsExactSizePreset(150, 30, 420, 140);
            bool isWide = !isCustomSize && IsExactSizePreset(170, 32, 460, 152);
            SettingUi.SetIsSelected(SizeCompactBtn, isCompact);
            SettingUi.SetIsSelected(SizeStandardBtn, isStandard);
            SettingUi.SetIsSelected(SizeWideBtn, isWide);
            SettingUi.SetIsSelected(SizeCustomBtn, isCustomSize);
            if (CustomSizePanel != null)
            {
                CustomSizePanel.Visibility = isCustomSize ? Visibility.Visible : Visibility.Collapsed;
            }

            // 5. Visibility Mode
            SettingUi.SetIsSelected(VisModeSmartBtn, _settings.VisibilityMode == NotchVisibilityMode.SmartAutoHide);
            SettingUi.SetIsSelected(VisModeTriggerBtn, _settings.VisibilityMode == NotchVisibilityMode.TriggerOnly);
            SettingUi.SetIsSelected(VisModeFullscreenBtn, _settings.VisibilityMode == NotchVisibilityMode.HideFullscreenOnly);
            SettingUi.SetIsSelected(VisModeAlwaysBtn, _settings.VisibilityMode == NotchVisibilityMode.AlwaysVisible);

            VisibilityModeDescText.Text = _settings.VisibilityMode switch
            {
                NotchVisibilityMode.SmartAutoHide =>
                    "Tampil normal di desktop kosong / saat bar atas bebas; otomatis sembunyi saat aplikasi Fullscreen atau jendela Maximized menutupi bar atas.",
                NotchVisibilityMode.TriggerOnly =>
                    "Selalu sembunyi saat normal; hanya muncul ketika kursor menyentuh tepi atas tengah, lewat shortcut, atau saat notifikasi masuk.",
                NotchVisibilityMode.HideFullscreenOnly =>
                    "Tetap tampil di desktop & aplikasi biasa, dan bersembunyi otomatis saat aplikasi atau video dalam mode Fullscreen.",
                _ =>
                    "Notch selalu terlihat di atas layar setiap saat (mode klasik)."
            };

            // 6. Auto-Hide Delay
            SettingUi.SetIsSelected(IdleHide1sBtn, _settings.AutoHideIdleDelayMs <= 1300);
            SettingUi.SetIsSelected(IdleHide18sBtn, _settings.AutoHideIdleDelayMs > 1300 && _settings.AutoHideIdleDelayMs <= 2600);
            SettingUi.SetIsSelected(IdleHide4sBtn, _settings.AutoHideIdleDelayMs > 2600);

            // 7. Global Hotkey Preset
            SettingUi.SetIsSelected(HotkeyCtrlAltNBtn, string.Equals(_settings.GlobalHotkeyPreset, "CtrlAltN", StringComparison.OrdinalIgnoreCase));
            SettingUi.SetIsSelected(HotkeyCtrlShiftSpaceBtn, string.Equals(_settings.GlobalHotkeyPreset, "CtrlShiftSpace", StringComparison.OrdinalIgnoreCase));
            SettingUi.SetIsSelected(HotkeyAltOem3Btn, string.Equals(_settings.GlobalHotkeyPreset, "AltOem3", StringComparison.OrdinalIgnoreCase));
            SettingUi.SetIsSelected(HotkeyNoneBtn, string.Equals(_settings.GlobalHotkeyPreset, "None", StringComparison.OrdinalIgnoreCase));

            // 8. Animation Speed
            SettingUi.SetIsSelected(AnimFastBtn, _settings.ExpandDurationMs <= 190);
            SettingUi.SetIsSelected(AnimNormalBtn, _settings.ExpandDurationMs > 190 && _settings.ExpandDurationMs < 310);
            SettingUi.SetIsSelected(AnimSmoothBtn, _settings.ExpandDurationMs >= 310);

            // 9. Hover Collapse Delay
            SettingUi.SetIsSelected(Hover100Btn, _settings.HoverCollapseDelayMs <= 150);
            SettingUi.SetIsSelected(Hover200Btn, _settings.HoverCollapseDelayMs > 150 && _settings.HoverCollapseDelayMs <= 320);
            SettingUi.SetIsSelected(Hover450Btn, _settings.HoverCollapseDelayMs > 320);

            // 10. Hardware Monitor Interval
            SettingUi.SetIsSelected(Mon1sBtn, _settings.MonitorIntervalMs <= 1200);
            SettingUi.SetIsSelected(Mon15sBtn, _settings.MonitorIntervalMs > 1200 && _settings.MonitorIntervalMs <= 2200);
            SettingUi.SetIsSelected(Mon3sBtn, _settings.MonitorIntervalMs > 2200);

            // 11. Notification Popup Duration & Dependent Switches
            SettingUi.SetIsSelected(Notif25sBtn, _settings.NotificationPopupDurationMs <= 3000);
            SettingUi.SetIsSelected(Notif4sBtn, _settings.NotificationPopupDurationMs > 3000 && _settings.NotificationPopupDurationMs <= 5000);
            SettingUi.SetIsSelected(Notif6sBtn, _settings.NotificationPopupDurationMs > 5000);

            bool popupEnabled = _settings.EnableNotificationPopup;
            ShowNotifFullscreenCheckBox.IsEnabled = popupEnabled;
            Notif25sBtn.IsEnabled = popupEnabled;
            Notif4sBtn.IsEnabled = popupEnabled;
            Notif6sBtn.IsEnabled = popupEnabled;

            bool osdEnabled = _settings.EnableSystemOsd;
            TakeOverVolumeKeysCheckBox.IsEnabled = osdEnabled;
            SuppressNativeOsdCheckBox.IsEnabled = osdEnabled;
            ShowKeyLockOsdCheckBox.IsEnabled = osdEnabled;
            ShowPowerOsdCheckBox.IsEnabled = osdEnabled;

            HideFullscreenCheckBox.IsEnabled = _settings.VisibilityMode != NotchVisibilityMode.AlwaysVisible &&
                                               _settings.VisibilityMode != NotchVisibilityMode.TriggerOnly;
            HideMaximizedCheckBox.IsEnabled = _settings.VisibilityMode == NotchVisibilityMode.SmartAutoHide;

            // 12. Visual Layout Presets Across Modules
            SettingUi.SetIsSelected(MusicStyleSplitBtn, _settings.MusicViewStyle == "SplitLyrics");
            SettingUi.SetIsSelected(MusicStyleFocusBtn, _settings.MusicViewStyle == "PlayerFocus");
            SettingUi.SetIsSelected(MusicStyleCompactBtn, _settings.MusicViewStyle == "CompactStrip");

            SettingUi.SetIsSelected(TodoStyleFramelessBtn, _settings.TodoViewStyle == "Frameless");
            SettingUi.SetIsSelected(TodoStyleFooterBtn, _settings.TodoViewStyle == "ProgressFooter");
            SettingUi.SetIsSelected(TodoStyleCompactBtn, _settings.TodoViewStyle == "CompactFocus");

            SettingUi.SetIsSelected(NotesStyleMinimalBtn, _settings.NotesViewStyle == "Minimal");
            SettingUi.SetIsSelected(NotesStyleBoxedBtn, _settings.NotesViewStyle == "Boxed");
            SettingUi.SetIsSelected(NotesStyleFocusBtn, _settings.NotesViewStyle == "FocusClean");

            SettingUi.SetIsSelected(TimerStyleRingBtn, _settings.TimerViewStyle == "Ring");
            SettingUi.SetIsSelected(TimerStyleBarBtn, _settings.TimerViewStyle == "DigitalBar");

            SettingUi.SetIsSelected(ShelfStyleTilesBtn, _settings.ShelfViewStyle == "Tiles");
            SettingUi.SetIsSelected(ShelfStyleCompactBtn, _settings.ShelfViewStyle == "CompactList");

            SettingUi.SetIsSelected(StatsStyleCardsBtn, _settings.SystemStatsViewStyle == "FourCards");
            SettingUi.SetIsSelected(StatsStyleFlatBtn, _settings.SystemStatsViewStyle == "MinimalFlat");
            SettingUi.SetIsSelected(StatsStyleBarsBtn, _settings.SystemStatsViewStyle == "CompactBars");

            SettingUi.SetIsSelected(NotifStyleFramelessBtn, _settings.NotificationViewStyle == "Frameless");
            SettingUi.SetIsSelected(NotifStyleCompactBtn, _settings.NotificationViewStyle == "Compact");
            SettingUi.SetIsSelected(NotifStyleCardsBtn, _settings.NotificationViewStyle == "Cards");

            UpdateLiveVisualPreviews();
        }

        private static bool TryParseHexColor(string? hex, out Color color)
        {
            color = Colors.Black;
            if (string.IsNullOrWhiteSpace(hex)) return false;
            string clean = hex.Trim();
            if (!clean.StartsWith('#')) clean = "#" + clean;
            if (clean.Length != 7 && clean.Length != 9) return false;
            try
            {
                color = (Color)ColorConverter.ConvertFromString(clean);
                return true;
            }
            catch
            {
                return false;
            }
        }

        private static SolidColorBrush CreateFrozenBrush(Color color)
        {
            var b = new SolidColorBrush(color);
            b.Freeze();
            return b;
        }

        private void UpdateLiveVisualPreviews()
        {
            if (_settings == null) return;
            Color bgCol = TryParseHexColor(_settings.BackgroundHex, out var parsedBg) ? parsedBg : Colors.Black;
            Color accentCol = TryParseHexColor(_settings.AccentHex, out var parsedAcc) ? parsedAcc : Color.FromRgb(0x60, 0xA5, 0xFA);
            var bgBrush = CreateFrozenBrush(bgCol);
            var accentBrush = CreateFrozenBrush(accentCol);
            var accentSoftBrush = CreateFrozenBrush(Color.FromArgb(0x28, accentCol.R, accentCol.G, accentCol.B));
            var rimBrush = CreateFrozenBrush(Color.FromArgb(0x55, accentCol.R, accentCol.G, accentCol.B));

            if (CustomBgSwatch != null) CustomBgSwatch.Background = bgBrush;
            if (CustomAccentSwatch != null) CustomAccentSwatch.Background = accentBrush;

            if (LivePreviewNotchBox != null)
            {
                bool attached = _settings.DisplayMode == NotchDisplayMode.AttachedNotch;
                double previewW = Math.Clamp(_settings.CollapsedWidth * 0.9, 100, 210);
                double previewH = Math.Clamp(_settings.CollapsedHeight * 0.85, 20, 36);
                double topGap = attached ? 0 : Math.Clamp(_settings.PillTopMargin * 0.65, 2, 14);

                LivePreviewNotchBox.Width = previewW;
                LivePreviewNotchBox.Height = previewH;
                LivePreviewNotchBox.Background = bgBrush;
                LivePreviewNotchBox.BorderBrush = rimBrush;
                LivePreviewNotchBox.CornerRadius = attached ? new CornerRadius(0, 0, 12, 12) : new CornerRadius(previewH / 2.0);
                LivePreviewNotchBox.Margin = new Thickness(0, topGap, 0, 0);
                LivePreviewAccentDot.Fill = accentBrush;
                LivePreviewEq1.Background = accentBrush;
                LivePreviewEq2.Background = accentBrush;
                LivePreviewEq3.Background = accentBrush;

                string modeLabel = attached ? "Attached Notch" : $"Floating Pill ({_settings.PillTopMargin:0} px)";
                LivePreviewSummaryText.Text = $"{modeLabel} • {_settings.ThemeName} • Mini {_settings.CollapsedWidth:0}×{_settings.CollapsedHeight:0} → {_settings.ExpandedWidth:0}×{_settings.ExpandedHeight:0}";
            }

            if (BezelLensPreviewCard != null && TotalHidePreviewCard != null)
            {
                bool showLens = _settings.ShowAutoHideTopLine;
                var activeBorder = CreateFrozenBrush(Color.FromRgb(0x60, 0xA5, 0xFA));
                var inactiveBorder = CreateFrozenBrush(Color.FromRgb(0x22, 0x28, 0x36));
                BezelLensPreviewCard.BorderBrush = showLens ? activeBorder : inactiveBorder;
                BezelLensPreviewCard.BorderThickness = new Thickness(showLens ? 1.4 : 1.0);
                BezelLensPreviewCard.Opacity = showLens ? 1.0 : 0.62;

                TotalHidePreviewCard.BorderBrush = !showLens ? activeBorder : inactiveBorder;
                TotalHidePreviewCard.BorderThickness = new Thickness(!showLens ? 1.4 : 1.0);
                TotalHidePreviewCard.Opacity = !showLens ? 1.0 : 0.62;
            }

            if (LiveNotifBannerPreview != null)
            {
                LiveNotifBannerPreview.Background = bgBrush;
                LiveNotifBannerPreview.BorderBrush = rimBrush;
                LiveNotifBannerPreview.Opacity = _settings.EnableNotificationPopup ? 1.0 : 0.42;
                LiveNotifPreviewBadge.Background = accentSoftBrush;
                LiveNotifPreviewDot.Fill = accentBrush;
            }
        }

        private void RebuildTabOrderUi()
        {
            if (TabOrderListPanel == null || TabPreviewWrapPanel == null || TabCountSummaryText == null) return;

            var normalizedOrder = NotchSettings.NormalizeTabOrder(_settings.TabOrder);
            _settings.TabOrder = normalizedOrder;

            int enabledCount = normalizedOrder.Count(k => _settings.IsTabEnabled(k));
            TabCountSummaryText.Text = $"{enabledCount} dari {normalizedOrder.Count} tab aktif";

            // Highlight Recommended vs Classic order preset button
            bool isRecommended = normalizedOrder.SequenceEqual(NotchSettings.RecommendedTabOrder, StringComparer.Ordinal);
            bool isClassic = normalizedOrder.SequenceEqual(NotchSettings.ClassicTabOrder, StringComparer.Ordinal);
            SettingUi.SetIsSelected(UseRecommendedTabsBtn, isRecommended);
            SettingUi.SetIsSelected(UseClassicTabsBtn, isClassic);

            // Rebuild Preview Dock
            TabPreviewWrapPanel.Children.Clear();
            int activeRank = 1;
            foreach (string key in normalizedOrder)
            {
                if (!_settings.IsTabEnabled(key) || !TabMetadata.TryGetValue(key, out var meta)) continue;

                var previewPill = new Border
                {
                    Background = new SolidColorBrush(Color.FromArgb(0x22, 0x60, 0xA5, 0xFA)),
                    BorderBrush = new SolidColorBrush(Color.FromArgb(0x55, 0x60, 0xA5, 0xFA)),
                    BorderThickness = new Thickness(1),
                    CornerRadius = new CornerRadius(7),
                    Padding = new Thickness(8, 5, 9, 5),
                    Margin = new Thickness(0, 2, 6, 2),
                    ToolTip = $"Posisi #{activeRank}: {meta.Title}"
                };

                var inner = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
                inner.Children.Add(new TextBlock
                {
                    Text = $"#{activeRank}",
                    Foreground = new SolidColorBrush(Color.FromRgb(0x93, 0xC5, 0xFD)),
                    FontSize = 10.5,
                    FontWeight = FontWeights.Bold,
                    VerticalAlignment = VerticalAlignment.Center,
                    Margin = new Thickness(0, 0, 5, 0)
                });

                var glyph = BuildTabGlyph(key, Brushes.White, 12, 11);
                glyph.Margin = new Thickness(0, 0, 5, 0);
                inner.Children.Add(glyph);

                inner.Children.Add(new TextBlock
                {
                    Text = meta.ShortLabel,
                    Foreground = Brushes.White,
                    FontSize = 11.5,
                    FontWeight = FontWeights.Medium,
                    VerticalAlignment = VerticalAlignment.Center
                });

                previewPill.Child = inner;
                TabPreviewWrapPanel.Children.Add(previewPill);
                activeRank++;
            }

            // Rebuild Reorder List
            TabOrderListPanel.Children.Clear();
            var switchStyle = TryFindResource("CompactSwitchStyle") as Style;
            var stepBtnStyle = TryFindResource("ReorderStepButtonStyle") as Style;

            for (int i = 0; i < normalizedOrder.Count; i++)
            {
                int index = i;
                string key = normalizedOrder[i];
                if (!TabMetadata.TryGetValue(key, out var meta)) continue;

                bool enabled = _settings.IsTabEnabled(key);

                var rowCard = new Border
                {
                    Background = new SolidColorBrush(enabled ? Color.FromRgb(0x12, 0x15, 0x1C) : Color.FromRgb(0x10, 0x12, 0x17)),
                    BorderBrush = new SolidColorBrush(enabled ? Color.FromRgb(0x28, 0x2E, 0x3D) : Color.FromRgb(0x1D, 0x20, 0x29)),
                    BorderThickness = new Thickness(1),
                    CornerRadius = new CornerRadius(9),
                    Padding = new Thickness(12, 9, 10, 9),
                    Margin = new Thickness(0, 0, 0, 7),
                    Opacity = enabled ? 1.0 : 0.62
                };

                var rowGrid = new Grid();
                rowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto }); // Rank
                rowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto }); // Icon
                rowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) }); // Title + Desc
                rowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto }); // Toggle Switch
                rowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto }); // Up/Down

                // 0. Rank pill
                var rankBadge = new Border
                {
                    Width = 26,
                    Height = 26,
                    CornerRadius = new CornerRadius(7),
                    Background = new SolidColorBrush(enabled ? Color.FromArgb(0x26, 0x60, 0xA5, 0xFA) : Color.FromRgb(0x1D, 0x20, 0x29)),
                    BorderBrush = new SolidColorBrush(enabled ? Color.FromArgb(0x55, 0x60, 0xA5, 0xFA) : Color.FromRgb(0x2A, 0x2E, 0x3A)),
                    BorderThickness = new Thickness(1),
                    Margin = new Thickness(0, 0, 10, 0),
                    VerticalAlignment = VerticalAlignment.Center
                };
                rankBadge.Child = new TextBlock
                {
                    Text = $"{i + 1}",
                    Foreground = enabled ? new SolidColorBrush(Color.FromRgb(0x93, 0xC5, 0xFD)) : new SolidColorBrush(Color.FromRgb(0x6B, 0x72, 0x80)),
                    FontSize = 11.5,
                    FontWeight = FontWeights.Bold,
                    HorizontalAlignment = HorizontalAlignment.Center,
                    VerticalAlignment = VerticalAlignment.Center
                };
                Grid.SetColumn(rankBadge, 0);
                rowGrid.Children.Add(rankBadge);

                // 1. Tab Icon Box
                var iconBox = new Border
                {
                    Width = 30,
                    Height = 30,
                    CornerRadius = new CornerRadius(8),
                    Background = new SolidColorBrush(Color.FromRgb(0x1A, 0x1E, 0x28)),
                    BorderBrush = new SolidColorBrush(Color.FromRgb(0x2C, 0x33, 0x44)),
                    BorderThickness = new Thickness(1),
                    Margin = new Thickness(0, 0, 11, 0),
                    VerticalAlignment = VerticalAlignment.Center,
                    Child = BuildTabGlyph(key, enabled ? Brushes.White : new SolidColorBrush(Color.FromRgb(0x9C, 0xA3, 0xAF)), 15, 14)
                };
                Grid.SetColumn(iconBox, 1);
                rowGrid.Children.Add(iconBox);

                // 2. Title & Description
                var infoStack = new StackPanel
                {
                    VerticalAlignment = VerticalAlignment.Center,
                    Margin = new Thickness(0, 0, 12, 0)
                };
                infoStack.Children.Add(new TextBlock
                {
                    Text = meta.Title,
                    Foreground = enabled ? new SolidColorBrush(Color.FromRgb(0xF3, 0xF4, 0xF6)) : new SolidColorBrush(Color.FromRgb(0x9C, 0xA3, 0xAF)),
                    FontSize = 12.5,
                    FontWeight = FontWeights.SemiBold,
                    TextWrapping = TextWrapping.Wrap
                });
                infoStack.Children.Add(new TextBlock
                {
                    Text = meta.Description,
                    Foreground = new SolidColorBrush(Color.FromRgb(0x9C, 0xA3, 0xAF)),
                    FontSize = 11,
                    TextWrapping = TextWrapping.Wrap,
                    Margin = new Thickness(0, 2, 0, 0)
                });
                Grid.SetColumn(infoStack, 2);
                rowGrid.Children.Add(infoStack);

                // 3. Toggle Switch (prevent disabling the last remaining enabled tab)
                bool canDisable = !(enabled && enabledCount <= 1);
                var toggle = new CheckBox
                {
                    IsChecked = enabled,
                    IsEnabled = canDisable,
                    Style = switchStyle,
                    Margin = new Thickness(0, 0, 8, 0),
                    ToolTip = canDisable
                        ? (enabled ? $"Sembunyikan tab {meta.ShortLabel} dari dock notch." : $"Tampilkan kembali tab {meta.ShortLabel} di dock notch.")
                        : "Minimal 1 tab harus tetap aktif agar notch selalu dapat digunakan."
                };
                toggle.Checked += (_, _) => SetTabEnabledFromUi(key, true);
                toggle.Unchecked += (_, _) => SetTabEnabledFromUi(key, false);
                Grid.SetColumn(toggle, 3);
                rowGrid.Children.Add(toggle);

                // 4. Move Up / Move Down buttons
                var movePanel = new StackPanel
                {
                    Orientation = Orientation.Horizontal,
                    VerticalAlignment = VerticalAlignment.Center
                };
                var upBtn = new Button
                {
                    Content = "↑",
                    Style = stepBtnStyle,
                    IsEnabled = i > 0,
                    ToolTip = i > 0 ? $"Geser {meta.ShortLabel} lebih ke kiri (#{i})." : "Sudah berada di posisi paling kiri."
                };
                upBtn.Click += (_, _) => MoveTabInOrder(index, index - 1);

                var downBtn = new Button
                {
                    Content = "↓",
                    Style = stepBtnStyle,
                    IsEnabled = i < normalizedOrder.Count - 1,
                    ToolTip = i < normalizedOrder.Count - 1 ? $"Geser {meta.ShortLabel} lebih ke kanan (#{i + 2})." : "Sudah berada di posisi paling kanan."
                };
                downBtn.Click += (_, _) => MoveTabInOrder(index, index + 1);

                movePanel.Children.Add(upBtn);
                movePanel.Children.Add(downBtn);
                Grid.SetColumn(movePanel, 4);
                rowGrid.Children.Add(movePanel);

                rowCard.Child = rowGrid;
                TabOrderListPanel.Children.Add(rowCard);
            }
        }

        private static Viewbox BuildTabGlyph(string tabKey, Brush strokeBrush, double width, double height)
        {
            var canvas = new Canvas { Width = 12, Height = 11 };

            switch (tabKey)
            {
                case "TabMusic":
                    canvas.Children.Add(new System.Windows.Shapes.Path
                    {
                        Data = Geometry.Parse("M 4.2,8.4 V 2.3 L 9.8,1.3 V 7.2"),
                        Stroke = strokeBrush,
                        StrokeThickness = 1.35,
                        StrokeStartLineCap = PenLineCap.Round,
                        StrokeEndLineCap = PenLineCap.Round,
                        StrokeLineJoin = PenLineJoin.Round
                    });
                    var dot1 = new Ellipse { Width = 3, Height = 2.6, Fill = strokeBrush };
                    Canvas.SetLeft(dot1, 1.6);
                    Canvas.SetTop(dot1, 7.1);
                    canvas.Children.Add(dot1);
                    var dot2 = new Ellipse { Width = 3, Height = 2.6, Fill = strokeBrush };
                    Canvas.SetLeft(dot2, 7.2);
                    Canvas.SetTop(dot2, 6.0);
                    canvas.Children.Add(dot2);
                    break;

                case "TabSystem":
                    canvas.Children.Add(new System.Windows.Shapes.Path
                    {
                        Data = Geometry.Parse("M 1,5.5 H 3.1 L 4.7,2.0 L 6.9,9.0 L 8.5,5.5 H 11"),
                        Stroke = strokeBrush,
                        StrokeThickness = 1.35,
                        StrokeStartLineCap = PenLineCap.Round,
                        StrokeEndLineCap = PenLineCap.Round,
                        StrokeLineJoin = PenLineJoin.Round
                    });
                    break;

                case "TabTimer":
                    var ring = new Ellipse { Width = 8, Height = 8, Stroke = strokeBrush, StrokeThickness = 1.3 };
                    Canvas.SetLeft(ring, 2);
                    Canvas.SetTop(ring, 2.5);
                    canvas.Children.Add(ring);
                    canvas.Children.Add(new System.Windows.Shapes.Path
                    {
                        Data = Geometry.Parse("M 4.5,1 H 7.5 M 6,1 V 2.4 M 6,4.4 V 6.5 L 7.6,7.4"),
                        Stroke = strokeBrush,
                        StrokeThickness = 1.25,
                        StrokeStartLineCap = PenLineCap.Round,
                        StrokeEndLineCap = PenLineCap.Round
                    });
                    break;

                case "TabShelf":
                    canvas.Children.Add(new System.Windows.Shapes.Path
                    {
                        Data = Geometry.Parse("M 1.5,3.0 A 1,1 0 0 1 2.5,2.0 H 4.8 L 5.8,3.3 H 9.5 A 1,1 0 0 1 10.5,4.3 V 8.5 A 1,1 0 0 1 9.5,9.5 H 2.5 A 1,1 0 0 1 1.5,8.5 Z"),
                        Stroke = strokeBrush,
                        StrokeThickness = 1.25,
                        Fill = Brushes.Transparent,
                        StrokeLineJoin = PenLineJoin.Round
                    });
                    break;

                case "TabNotes":
                    canvas.Children.Add(new System.Windows.Shapes.Path
                    {
                        Data = Geometry.Parse("M 2.5,1.4 H 9.5 A 1,1 0 0 1 10.5,2.4 V 8.6 A 1,1 0 0 1 9.5,9.6 H 2.5 A 1,1 0 0 1 1.5,8.6 V 2.4 A 1,1 0 0 1 2.5,1.4 Z M 3.7,4.1 H 8.3 M 3.7,6.0 H 8.3 M 3.7,7.9 H 6.5"),
                        Stroke = strokeBrush,
                        StrokeThickness = 1.2,
                        Fill = Brushes.Transparent,
                        StrokeStartLineCap = PenLineCap.Round,
                        StrokeEndLineCap = PenLineCap.Round,
                        StrokeLineJoin = PenLineJoin.Round
                    });
                    break;

                case "TabTodo":
                    canvas.Children.Add(new System.Windows.Shapes.Path
                    {
                        Data = Geometry.Parse("M 1.5,3.3 L 2.7,4.5 L 4.7,2.1 M 6.2,3.4 H 10.5 M 1.5,7.6 L 2.7,8.8 L 4.7,6.4 M 6.2,7.7 H 10.5"),
                        Stroke = strokeBrush,
                        StrokeThickness = 1.3,
                        Fill = Brushes.Transparent,
                        StrokeStartLineCap = PenLineCap.Round,
                        StrokeEndLineCap = PenLineCap.Round,
                        StrokeLineJoin = PenLineJoin.Round
                    });
                    break;

                case "TabNotifications":
                    canvas.Children.Add(new System.Windows.Shapes.Path
                    {
                        Data = Geometry.Parse("M 6,1.3 C 4.2,1.3 3.0,2.7 3.0,4.6 V 7.0 L 1.8,8.4 H 10.2 L 9.0,7.0 V 4.6 C 9.0,2.7 7.8,1.3 6,1.3 Z M 4.8,9.3 A 1.2,1.2 0 0 0 7.2,9.3"),
                        Stroke = strokeBrush,
                        StrokeThickness = 1.25,
                        Fill = Brushes.Transparent,
                        StrokeStartLineCap = PenLineCap.Round,
                        StrokeEndLineCap = PenLineCap.Round,
                        StrokeLineJoin = PenLineJoin.Round
                    });
                    break;
            }

            return new Viewbox
            {
                Width = width,
                Height = height,
                VerticalAlignment = VerticalAlignment.Center,
                HorizontalAlignment = HorizontalAlignment.Center,
                Child = canvas
            };
        }

        private void MoveTabInOrder(int fromIndex, int toIndex)
        {
            var order = NotchSettings.NormalizeTabOrder(_settings.TabOrder);
            if (fromIndex < 0 || fromIndex >= order.Count || toIndex < 0 || toIndex >= order.Count || fromIndex == toIndex)
            {
                return;
            }

            string item = order[fromIndex];
            order.RemoveAt(fromIndex);
            order.Insert(toIndex, item);

            _settings.TabOrder = order;
            _settings.Save();
            RebuildTabOrderUi();
            FeatureSettingsChanged?.Invoke();
        }

        private void SetTabEnabledFromUi(string tabKey, bool enabled)
        {
            if (_isInitializing) return;

            var order = NotchSettings.NormalizeTabOrder(_settings.TabOrder);
            if (!enabled)
            {
                int remaining = order.Count(k => k != tabKey && _settings.IsTabEnabled(k));
                if (remaining == 0)
                {
                    RebuildTabOrderUi();
                    return;
                }
            }

            _settings.SetTabEnabled(tabKey, enabled);
            _settings.Save();
            RebuildTabOrderUi();
            FeatureSettingsChanged?.Invoke();
        }

        private void ApplyRecommendedTabOrder_Click(object sender, RoutedEventArgs e)
        {
            _settings.TabOrder = new List<string>(NotchSettings.RecommendedTabOrder);
            _settings.Save();
            RebuildTabOrderUi();
            FeatureSettingsChanged?.Invoke();
        }

        private void ApplyClassicTabOrder_Click(object sender, RoutedEventArgs e)
        {
            _settings.TabOrder = new List<string>(NotchSettings.ClassicTabOrder);
            _settings.Save();
            RebuildTabOrderUi();
            FeatureSettingsChanged?.Invoke();
        }

        private void EnableAllTabs_Click(object sender, RoutedEventArgs e)
        {
            foreach (string key in NotchSettings.RecommendedTabOrder)
            {
                _settings.SetTabEnabled(key, true);
            }
            _settings.Save();
            RebuildTabOrderUi();
            FeatureSettingsChanged?.Invoke();
        }

        private void GoToTabsSection_Click(object sender, RoutedEventArgs e)
        {
            SelectSection("Tabs");
        }

        private void UpdateAboutRuntimeInfo()
        {
            bool isAdmin = HardwareMonitorService.CheckIsAdministrator();
            string renderModeLabel = _settings.LowRamSoftwareRender
                ? "Hemat RAM (CPU Software Render)"
                : "GPU Hardware Acceleration";
            AboutRuntimeStatusText.Text =
                $"Hak akses: {(isAdmin ? "Administrator" : "Standard User")}  •  Render: {renderModeLabel}\n" +
                $"Folder konfigurasi: {NotchSettings.SettingsDirectory}";
            AboutRunAdminButton.Visibility = Visibility.Collapsed;
        }

        private void SidebarNav_Checked(object sender, RoutedEventArgs e)
        {
            if (GeneralPage == null || AutoHidePage == null || TabsPage == null ||
                FeaturesPage == null || NotificationsPage == null || AboutPage == null)
            {
                return;
            }

            if (sender is not RadioButton rb) return;

            if (!string.IsNullOrEmpty(SettingsSearchBox.Text))
            {
                SettingsSearchBox.Text = string.Empty;
            }

            GeneralPage.Visibility = rb.Name == "NavGeneral" ? Visibility.Visible : Visibility.Collapsed;
            AutoHidePage.Visibility = rb.Name == "NavAutoHide" ? Visibility.Visible : Visibility.Collapsed;
            TabsPage.Visibility = rb.Name == "NavTabs" ? Visibility.Visible : Visibility.Collapsed;
            FeaturesPage.Visibility = rb.Name == "NavFeatures" ? Visibility.Visible : Visibility.Collapsed;
            NotificationsPage.Visibility = rb.Name == "NavNotifications" ? Visibility.Visible : Visibility.Collapsed;
            AboutPage.Visibility = rb.Name == "NavAbout" ? Visibility.Visible : Visibility.Collapsed;
            SettingsScrollViewer?.ScrollToHome();
        }

        private void SettingsWindow_PreviewKeyDown(object sender, System.Windows.Input.KeyEventArgs e)
        {
            if (e.Key == System.Windows.Input.Key.F &&
                (System.Windows.Input.Keyboard.Modifiers & System.Windows.Input.ModifierKeys.Control) == System.Windows.Input.ModifierKeys.Control)
            {
                SettingsSearchBox.Focus();
                SettingsSearchBox.SelectAll();
                e.Handled = true;
            }
            else if (e.Key == System.Windows.Input.Key.Escape && SettingsSearchBox.IsKeyboardFocusWithin && !string.IsNullOrEmpty(SettingsSearchBox.Text))
            {
                SettingsSearchBox.Text = string.Empty;
                e.Handled = true;
            }
        }

        private void SettingsSearchBox_TextChanged(object sender, TextChangedEventArgs e)
        {
            string query = SettingsSearchBox.Text ?? string.Empty;
            bool hasText = !string.IsNullOrEmpty(query);
            SettingsSearchPlaceholder.Visibility = hasText ? Visibility.Collapsed : Visibility.Visible;
            ClearSearchButton.Visibility = hasText ? Visibility.Visible : Visibility.Collapsed;
            ApplySettingsSearchFilter(query);
        }

        private void ClearSearch_Click(object sender, RoutedEventArgs e)
        {
            SettingsSearchBox.Text = string.Empty;
            SettingsSearchBox.Focus();
        }

        private void ApplySettingsSearchFilter(string rawQuery)
        {
            if (GeneralPage == null || AutoHidePage == null || TabsPage == null ||
                FeaturesPage == null || NotificationsPage == null || AboutPage == null)
            {
                return;
            }

            string[] tokens = (rawQuery ?? string.Empty)
                .Split(' ', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);
            bool isSearching = tokens.Length > 0;

            var pages = new (RadioButton Nav, StackPanel Page)[]
            {
                (NavGeneral, GeneralPage),
                (NavAutoHide, AutoHidePage),
                (NavTabs, TabsPage),
                (NavFeatures, FeaturesPage),
                (NavNotifications, NotificationsPage),
                (NavAbout, AboutPage)
            };

            int totalMatches = 0;

            foreach (var (nav, page) in pages)
            {
                int pageVisibleCards = 0;

                foreach (UIElement child in page.Children)
                {
                    if (child is Border card && card.Child is StackPanel cardStack)
                    {
                        var rowFlags = new List<bool>(cardStack.Children.Count);
                        int cardMatches = 0;

                        foreach (UIElement item in cardStack.Children)
                        {
                            string kw = SettingUi.GetSearchKeywords(item);
                            if (!string.IsNullOrWhiteSpace(kw))
                            {
                                bool match = !isSearching || MatchesAllTokens(CollectSearchableText(item, kw), tokens);
                                item.Visibility = match ? Visibility.Visible : Visibility.Collapsed;
                                rowFlags.Add(match);
                                if (match)
                                {
                                    cardMatches++;
                                    totalMatches++;
                                }
                            }
                            else
                            {
                                rowFlags.Add(false);
                            }
                        }

                        // Pass 2: manage card title & smart divider visibility without leaving orphan dividers
                        for (int i = 0; i < cardStack.Children.Count; i++)
                        {
                            UIElement item = cardStack.Children[i];
                            if (item is Border div && div.Tag as string == "RowDivider")
                            {
                                if (!isSearching)
                                {
                                    div.Visibility = Visibility.Visible;
                                }
                                else
                                {
                                    bool anyBefore = false;
                                    for (int b = i - 1; b >= 0; b--)
                                    {
                                        if (rowFlags[b]) { anyBefore = true; break; }
                                    }
                                    bool anyAfter = false;
                                    for (int a = i + 1; a < rowFlags.Count; a++)
                                    {
                                        if (rowFlags[a]) { anyAfter = true; break; }
                                    }
                                    div.Visibility = (anyBefore && anyAfter) ? Visibility.Visible : Visibility.Collapsed;
                                }
                            }
                            else if (item is TextBlock headerTb && headerTb.Tag as string == "CardTitle")
                            {
                                headerTb.Visibility = (!isSearching || cardMatches > 0) ? Visibility.Visible : Visibility.Collapsed;
                            }
                        }

                        bool showCard = !isSearching || cardMatches > 0;
                        card.Visibility = showCard ? Visibility.Visible : Visibility.Collapsed;
                        if (showCard) pageVisibleCards++;
                    }
                    else if (child is Border nonCardBanner)
                    {
                        nonCardBanner.Visibility = isSearching ? Visibility.Collapsed : Visibility.Visible;
                    }
                }

                // Update page title & subtitle visibility
                foreach (UIElement child in page.Children)
                {
                    if (child is TextBlock tb)
                    {
                        if (tb.Tag as string == "PageSub")
                        {
                            tb.Visibility = isSearching ? Visibility.Collapsed : Visibility.Visible;
                        }
                        else
                        {
                            tb.Visibility = (!isSearching || pageVisibleCards > 0) ? Visibility.Visible : Visibility.Collapsed;
                        }
                    }
                }

                page.Visibility = isSearching
                    ? (pageVisibleCards > 0 ? Visibility.Visible : Visibility.Collapsed)
                    : (nav.IsChecked == true ? Visibility.Visible : Visibility.Collapsed);
            }

            if (isSearching)
            {
                SearchResultStatusText.Text = totalMatches > 0
                    ? $"Ditemukan {totalMatches} pengaturan cocok untuk \"{rawQuery!.Trim()}\""
                    : $"Tidak ada hasil untuk \"{rawQuery!.Trim()}\"";
                SearchResultStatusText.Visibility = Visibility.Visible;
                SearchEmptyState.Visibility = totalMatches == 0 ? Visibility.Visible : Visibility.Collapsed;
            }
            else
            {
                SearchResultStatusText.Visibility = Visibility.Collapsed;
                SearchEmptyState.Visibility = Visibility.Collapsed;
            }
        }

        private static bool MatchesAllTokens(string haystack, string[] tokens)
        {
            foreach (string token in tokens)
            {
                if (!haystack.Contains(token, StringComparison.OrdinalIgnoreCase))
                {
                    return false;
                }
            }
            return true;
        }

        private static string CollectSearchableText(DependencyObject root, string keywords)
        {
            var sb = new System.Text.StringBuilder(keywords);
            sb.Append(' ');

            void Walk(DependencyObject obj)
            {
                if (obj is TextBlock tb && !string.IsNullOrEmpty(tb.Text))
                {
                    sb.Append(tb.Text).Append(' ');
                }
                else if (obj is Button btn && btn.Content is string btnText)
                {
                    sb.Append(btnText).Append(' ');
                }
                else if (obj is FrameworkElement fe && fe.ToolTip is string tipText)
                {
                    sb.Append(tipText).Append(' ');
                }

                foreach (object child in LogicalTreeHelper.GetChildren(obj))
                {
                    if (child is DependencyObject depChild)
                    {
                        Walk(depChild);
                    }
                }
            }

            Walk(root);
            return sb.ToString();
        }

        private void DisplayMode_Click(object sender, RoutedEventArgs e)
        {
            if (sender is not Button btn || btn.Tag is not string mode) return;
            _settings.DisplayMode = mode == "AttachedNotch"
                ? NotchDisplayMode.AttachedNotch
                : NotchDisplayMode.FloatingPill;
            _settings.Save();
            UpdateAllOptionHighlights();
            GeneralSettingsChanged?.Invoke();
        }

        private void TopMargin_Click(object sender, RoutedEventArgs e)
        {
            if (sender is not Button btn || btn.Tag is not string raw) return;
            if (double.TryParse(raw, out double margin))
            {
                _settings.PillTopMargin = margin;
                _settings.Save();
                UpdateAllOptionHighlights();
                GeneralSettingsChanged?.Invoke();
            }
        }

        private void ThemePreset_Click(object sender, RoutedEventArgs e)
        {
            if (sender is not Button btn || btn.Tag is not string preset) return;

            _isCustomThemeMode = preset == "Custom";

            switch (preset)
            {
                case "Obsidian":
                    _settings.ThemeName = "Obsidian";
                    _settings.BackgroundHex = "#FF000000";
                    _settings.AccentHex = "#60A5FA";
                    break;
                case "Midnight":
                    _settings.ThemeName = "Midnight";
                    _settings.BackgroundHex = "#F5091024";
                    _settings.AccentHex = "#38BDF8";
                    break;
                case "Emerald":
                    _settings.ThemeName = "Emerald";
                    _settings.BackgroundHex = "#F5061510";
                    _settings.AccentHex = "#34D399";
                    break;
                case "Crimson":
                    _settings.ThemeName = "Crimson";
                    _settings.BackgroundHex = "#F5160810";
                    _settings.AccentHex = "#F472B6";
                    break;
                case "Custom":
                    _settings.ThemeName = "Custom";
                    break;
            }

            bool prevInit = _isInitializing;
            _isInitializing = true;
            if (CustomBgHexBox != null) CustomBgHexBox.Text = _settings.BackgroundHex;
            if (CustomAccentHexBox != null) CustomAccentHexBox.Text = _settings.AccentHex;
            _isInitializing = prevInit;

            _settings.Save();
            UpdateAllOptionHighlights();
            GeneralSettingsChanged?.Invoke();
        }

        private void QuickBgColor_Click(object sender, RoutedEventArgs e)
        {
            if (sender is not Button btn || btn.Tag is not string hex) return;
            _isCustomThemeMode = true;
            _settings.ThemeName = "Custom";
            _settings.BackgroundHex = hex;
            if (CustomBgHexBox != null) CustomBgHexBox.Text = hex;
            _settings.Save();
            UpdateAllOptionHighlights();
            GeneralSettingsChanged?.Invoke();
        }

        private void QuickAccentColor_Click(object sender, RoutedEventArgs e)
        {
            if (sender is not Button btn || btn.Tag is not string hex) return;
            _isCustomThemeMode = true;
            _settings.ThemeName = "Custom";
            _settings.AccentHex = hex;
            if (CustomAccentHexBox != null) CustomAccentHexBox.Text = hex;
            _settings.Save();
            UpdateAllOptionHighlights();
            GeneralSettingsChanged?.Invoke();
        }

        private void CustomThemeHex_TextChanged(object sender, TextChangedEventArgs e)
        {
            if (_isInitializing || _settings == null || CustomBgHexBox == null || CustomAccentHexBox == null) return;

            bool changed = false;
            if (TryParseHexColor(CustomBgHexBox.Text, out _))
            {
                string normBg = CustomBgHexBox.Text.Trim();
                if (!normBg.StartsWith('#')) normBg = "#" + normBg;
                _settings.BackgroundHex = normBg.ToUpperInvariant();
                changed = true;
            }
            if (TryParseHexColor(CustomAccentHexBox.Text, out _))
            {
                string normAcc = CustomAccentHexBox.Text.Trim();
                if (!normAcc.StartsWith('#')) normAcc = "#" + normAcc;
                _settings.AccentHex = normAcc.ToUpperInvariant();
                changed = true;
            }

            if (changed)
            {
                _isCustomThemeMode = true;
                _settings.ThemeName = "Custom";
                _settings.Save();
                UpdateLiveVisualPreviews();
                GeneralSettingsChanged?.Invoke();
            }
        }

        private void SizePreset_Click(object sender, RoutedEventArgs e)
        {
            if (sender is not Button btn || btn.Tag is not string preset) return;

            _isCustomSizeMode = preset == "Custom";

            switch (preset)
            {
                case "Compact":
                    _settings.CollapsedWidth = 130;
                    _settings.CollapsedHeight = 24;
                    _settings.ExpandedWidth = 380;
                    _settings.ExpandedHeight = 126;
                    break;
                case "Standard":
                    _settings.CollapsedWidth = 150;
                    _settings.CollapsedHeight = 30;
                    _settings.ExpandedWidth = 420;
                    _settings.ExpandedHeight = 140;
                    break;
                case "Wide":
                    _settings.CollapsedWidth = 170;
                    _settings.CollapsedHeight = 32;
                    _settings.ExpandedWidth = 460;
                    _settings.ExpandedHeight = 152;
                    break;
            }

            bool prevInit = _isInitializing;
            _isInitializing = true;
            SyncCustomThemeAndSizeControls();
            _isInitializing = prevInit;

            _settings.Save();
            UpdateAllOptionHighlights();
            GeneralSettingsChanged?.Invoke();
        }

        private void CustomSizeSlider_ValueChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
        {
            if (_isInitializing || _settings == null || CustomCwSlider == null || CustomChSlider == null || CustomEwSlider == null || CustomEhSlider == null) return;

            _isCustomSizeMode = true;
            _settings.CollapsedWidth = Math.Round(CustomCwSlider.Value);
            _settings.CollapsedHeight = Math.Round(CustomChSlider.Value);
            _settings.ExpandedWidth = Math.Round(CustomEwSlider.Value);
            _settings.ExpandedHeight = Math.Round(CustomEhSlider.Value);

            UpdateCustomSizeLabels();
            _settings.Save();
            UpdateLiveVisualPreviews();
            GeneralSettingsChanged?.Invoke();
        }

        private void AnimSpeed_Click(object sender, RoutedEventArgs e)
        {
            if (sender is not Button btn || btn.Tag is not string speed) return;
            switch (speed)
            {
                case "Fast":
                    _settings.ExpandDurationMs = 150;
                    _settings.CollapseDurationMs = 130;
                    break;
                case "Normal":
                    _settings.ExpandDurationMs = 240;
                    _settings.CollapseDurationMs = 200;
                    break;
                case "Smooth":
                    _settings.ExpandDurationMs = 360;
                    _settings.CollapseDurationMs = 300;
                    break;
            }
            _settings.Save();
            UpdateAllOptionHighlights();
            GeneralSettingsChanged?.Invoke();
        }

        private void HoverDelay_Click(object sender, RoutedEventArgs e)
        {
            if (sender is not Button btn || btn.Tag is not string raw) return;
            if (int.TryParse(raw, out int ms))
            {
                _settings.HoverCollapseDelayMs = ms;
                _settings.Save();
                UpdateAllOptionHighlights();
                GeneralSettingsChanged?.Invoke();
            }
        }

        private void VisibilityMode_Click(object sender, RoutedEventArgs e)
        {
            if (sender is not Button btn || btn.Tag is not string raw) return;
            if (Enum.TryParse<NotchVisibilityMode>(raw, out var mode))
            {
                _settings.VisibilityMode = mode;
                _settings.Save();
                UpdateAllOptionHighlights();
                GeneralSettingsChanged?.Invoke();
            }
        }

        private void AutoHideDelay_Click(object sender, RoutedEventArgs e)
        {
            if (sender is not Button btn || btn.Tag is not string raw) return;
            if (int.TryParse(raw, out int ms))
            {
                _settings.AutoHideIdleDelayMs = ms;
                _settings.Save();
                UpdateAllOptionHighlights();
                GeneralSettingsChanged?.Invoke();
            }
        }

        private void HotkeyPreset_Click(object sender, RoutedEventArgs e)
        {
            if (sender is not Button btn || btn.Tag is not string preset) return;
            _settings.GlobalHotkeyPreset = preset;
            _settings.Save();
            UpdateAllOptionHighlights();
            GeneralSettingsChanged?.Invoke();
        }

        private void AutoHideCheckBox_Changed(object sender, RoutedEventArgs e)
        {
            if (_isInitializing) return;
            _settings.HideInFullscreenApps = HideFullscreenCheckBox.IsChecked == true;
            _settings.AutoDodgeMaximizedTopBar = AutoDodgeTopBarCheckBox.IsChecked == true;
            _settings.HideInMaximizedApps = HideMaximizedCheckBox.IsChecked == true;
            _settings.KeepMiniOnMediaOrTimer = KeepMiniOnMediaOrTimerCheckBox.IsChecked == true;
            _settings.ShowAutoHideTopLine = ShowTopLineCheckBox.IsChecked == true;
            _settings.Save();
            UpdateLiveVisualPreviews();
            GeneralSettingsChanged?.Invoke();
        }

        private void RefreshRunningApps_Click(object sender, RoutedEventArgs e)
        {
            RefreshAutoHideRuleControls();
        }

        private void AddPresetExcludedBrowsers_Click(object sender, RoutedEventArgs e)
        {
            foreach (var proc in new[] { "chrome", "msedge", "firefox", "brave", "opera" })
            {
                _settings.SetAppAutoHideRule(proc, "exclude");
            }
            _settings.Save();
            RefreshAutoHideRuleControls();
            GeneralSettingsChanged?.Invoke();
        }

        private void AddPresetExcludedEditors_Click(object sender, RoutedEventArgs e)
        {
            foreach (var proc in new[] { "antigravity", "code", "cursor", "notepad", "notepad++", "sublime_text", "windowsterminal" })
            {
                _settings.SetAppAutoHideRule(proc, "exclude");
            }
            _settings.Save();
            RefreshAutoHideRuleControls();
            GeneralSettingsChanged?.Invoke();
        }

        private void CustomAppProcessBox_TextChanged(object sender, TextChangedEventArgs e)
        {
            if (CustomAppPlaceholder != null)
            {
                CustomAppPlaceholder.Visibility = string.IsNullOrEmpty(CustomAppProcessBox.Text)
                    ? Visibility.Visible
                    : Visibility.Collapsed;
            }
        }

        private void AddCustomAppRule(string rule)
        {
            string raw = CustomAppProcessBox.Text ?? string.Empty;
            var entries = raw.Split(new[] { ',', ';', '\n' }, StringSplitOptions.RemoveEmptyEntries);
            bool anyAdded = false;
            foreach (string entry in entries)
            {
                string norm = NotchSettings.NormalizeProcessName(entry);
                if (!string.IsNullOrEmpty(norm))
                {
                    _settings.SetAppAutoHideRule(norm, rule);
                    anyAdded = true;
                }
            }

            if (anyAdded)
            {
                CustomAppProcessBox.Text = string.Empty;
                _settings.Save();
                RefreshAutoHideRuleControls();
                GeneralSettingsChanged?.Invoke();
            }
        }

        private void AddCustomExcludeApp_Click(object sender, RoutedEventArgs e) => AddCustomAppRule("exclude");
        private void AddCustomForceHideApp_Click(object sender, RoutedEventArgs e) => AddCustomAppRule("force");

        private void StartPinnedCheckBox_Changed(object sender, RoutedEventArgs e)
        {
            if (_isInitializing) return;
            _settings.StartPinned = StartPinnedCheckBox.IsChecked == true;
            _settings.Save();
            GeneralSettingsChanged?.Invoke();
        }

        private void LowRamSoftwareRenderCheckBox_Changed(object sender, RoutedEventArgs e)
        {
            if (_isInitializing) return;
            bool lowRam = LowRamSoftwareRenderCheckBox.IsChecked == true;
            _settings.LowRamSoftwareRender = lowRam;
            System.Windows.Media.RenderOptions.ProcessRenderMode = lowRam
                ? System.Windows.Interop.RenderMode.SoftwareOnly
                : System.Windows.Interop.RenderMode.Default;
            _settings.Save();
            UpdateAboutRuntimeInfo();
            GeneralSettingsChanged?.Invoke();
        }

        private void AutoStartCheckBox_Changed(object sender, RoutedEventArgs e)
        {
            if (_isInitializing) return;
            bool enable = AutoStartCheckBox.IsChecked == true;
            if (AutoStartService.SetEnabled(enable))
            {
                _settings.AutoStartWithWindows = enable;
                _settings.Save();
            }
            else
            {
                _isInitializing = true;
                AutoStartCheckBox.IsChecked = AutoStartService.IsEnabled();
                _isInitializing = false;
            }
        }

        private void ResetDefaults_Click(object sender, RoutedEventArgs e)
        {
            _isCustomThemeMode = false;
            _isCustomSizeMode = false;
            _settings.ResetDefaults();
            System.Windows.Media.RenderOptions.ProcessRenderMode = _settings.LowRamSoftwareRender
                ? System.Windows.Interop.RenderMode.SoftwareOnly
                : System.Windows.Interop.RenderMode.Default;
            _settings.Save();
            LoadControlsFromSettings();
            UpdateAboutRuntimeInfo();
            GeneralSettingsChanged?.Invoke();
            FeatureSettingsChanged?.Invoke();
        }

        private void ApplyViewStyleChoice(object sender, Action<string> assign)
        {
            if (sender is not Button btn || btn.Tag is not string styleKey) return;
            assign(styleKey);
            _settings.Save();
            UpdateAllOptionHighlights();
            FeatureSettingsChanged?.Invoke();
        }

        private void MusicViewStyle_Click(object sender, RoutedEventArgs e) =>
            ApplyViewStyleChoice(sender, s => _settings.MusicViewStyle = s);

        private void TodoViewStyle_Click(object sender, RoutedEventArgs e) =>
            ApplyViewStyleChoice(sender, s => _settings.TodoViewStyle = s);

        private void NotesViewStyle_Click(object sender, RoutedEventArgs e) =>
            ApplyViewStyleChoice(sender, s => _settings.NotesViewStyle = s);

        private void TimerViewStyle_Click(object sender, RoutedEventArgs e) =>
            ApplyViewStyleChoice(sender, s => _settings.TimerViewStyle = s);

        private void ShelfViewStyle_Click(object sender, RoutedEventArgs e) =>
            ApplyViewStyleChoice(sender, s => _settings.ShelfViewStyle = s);

        private void StatsViewStyle_Click(object sender, RoutedEventArgs e) =>
            ApplyViewStyleChoice(sender, s => _settings.SystemStatsViewStyle = s);

        private void NotifViewStyle_Click(object sender, RoutedEventArgs e) =>
            ApplyViewStyleChoice(sender, s => _settings.NotificationViewStyle = s);

        private void FeatureCheckBox_Changed(object sender, RoutedEventArgs e)
        {
            if (_isInitializing) return;

            _settings.ShowMediaInCollapsedPill = ShowMediaCollapsedCheckBox.IsChecked == true;
            _settings.EnableAsianLyricsSources = EnableAsianLyricsCheckBox.IsChecked == true;
            _settings.PlaySoundOnTimerFinish = TimerSoundCheckBox.IsChecked == true;
            _settings.AutoExpandOnTimerFinish = TimerAutoExpandCheckBox.IsChecked == true;
            _settings.AutoExpandOnFileDrop = ShelfAutoExpandCheckBox.IsChecked == true;
            _settings.EnableNotificationPopup = PopupEnabledCheckBox.IsChecked == true;
            _settings.ShowNotificationsInFullscreen = ShowNotifFullscreenCheckBox.IsChecked == true;
            _settings.EnableSystemOsd = EnableSystemOsdCheckBox.IsChecked == true;
            _settings.TakeOverVolumeKeys = TakeOverVolumeKeysCheckBox.IsChecked == true;
            _settings.SuppressWindowsNativeOsd = SuppressNativeOsdCheckBox.IsChecked == true;
            _settings.ShowKeyLockOsd = ShowKeyLockOsdCheckBox.IsChecked == true;
            _settings.ShowPowerOsd = ShowPowerOsdCheckBox.IsChecked == true;

            _settings.Save();
            UpdateAllOptionHighlights();
            FeatureSettingsChanged?.Invoke();
        }

        private void MonitorInterval_Click(object sender, RoutedEventArgs e)
        {
            if (sender is not Button btn || btn.Tag is not string raw) return;
            if (int.TryParse(raw, out int ms))
            {
                _settings.MonitorIntervalMs = ms;
                _settings.Save();
                UpdateAllOptionHighlights();
                FeatureSettingsChanged?.Invoke();
            }
        }

        private void NotifDuration_Click(object sender, RoutedEventArgs e)
        {
            if (sender is not Button btn || btn.Tag is not string raw) return;
            if (int.TryParse(raw, out int ms))
            {
                _settings.NotificationPopupDurationMs = ms;
                _settings.Save();
                UpdateAllOptionHighlights();
            }
        }

        private async void RequestNotifAccess_Click(object sender, RoutedEventArgs e)
        {
            await _notificationService.InitializeOnUiThreadAsync();
        }

        private void OpenWinNotifSettings_Click(object sender, RoutedEventArgs e)
        {
            NotificationListenerService.OpenWindowsNotificationSettings();
        }

        private void OpenAppDataFolder_Click(object sender, RoutedEventArgs e)
        {
            try
            {
                Directory.CreateDirectory(NotchSettings.SettingsDirectory);
                Process.Start(new ProcessStartInfo("explorer.exe", NotchSettings.SettingsDirectory)
                {
                    UseShellExecute = true
                });
            }
            catch { }
        }

        private void AboutRunAdmin_Click(object sender, RoutedEventArgs e)
        {
            if (HardwareMonitorService.RestartAsAdministrator())
            {
                Application.Current.Shutdown();
            }
        }
    }
}
