using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Shapes;
using System.Windows.Threading;
using Microsoft.Win32;
using PillNotch.Config;
using PillNotch.Interop;
using PillNotch.Services;
using PillNotch.Views;

namespace PillNotch
{
    public partial class MainWindow : Window
    {
        private enum IslandVisualState
        {
            Collapsed,
            NotificationPeek,
            SystemOsdPeek,
            Expanded
        }

        private readonly NotchSettings _settings;
        private readonly DispatcherTimer _collapseDelayTimer;
        private readonly DispatcherTimer _notificationPopupTimer;
        private readonly DispatcherTimer _systemOsdTimer;
        private readonly DispatcherTimer _clockTimer;
        private readonly DispatcherTimer _mascotEyesTimer;
        private readonly DispatcherTimer _collapsedEqTimer;
        private readonly DispatcherTimer _lyricsTickTimer;
        private readonly DispatcherTimer _visibilityTimer;

        private readonly MediaControlService _mediaService;
        private readonly LyricsService _lyricsService;
        private readonly HardwareMonitorService _hardwareService;
        private readonly NotificationListenerService _notificationService;
        private readonly SystemOsdService _systemOsdService;

        private readonly OverviewView _overviewView;
        private readonly SystemStatsView _systemStatsView;
        private readonly TimerView _timerView;
        private readonly FileShelfView _fileShelfView;
        private readonly NotesView _notesView;
        private readonly TodoView _todoView;
        private readonly NotificationsView _notificationsView;

        private readonly Dictionary<string, (Button Button, UserControl Page)> _tabRegistry;
        private readonly List<string> _orderedTabKeys = new();
        private UserControl[] _pages = Array.Empty<UserControl>();
        private int _currentPageIndex = 0;
        private string _currentTabKey = "TabMusic";

        private SettingsWindow? _settingsWindow;
        private IslandVisualState _visualState = IslandVisualState.Collapsed;
        private SystemOsdKind _currentOsdKind = SystemOsdKind.Volume;
        private bool _isDraggingOsdSlider;
        private bool _isBrowsingShelfFiles;
        private bool _isClosed;
        private bool _isAutoHidden;
        private bool _isAutoHideFullscreen;
        private bool _isUsingCurvedLens;
        private bool _isFirstSpringFrame;
        private const double HiddenLensWidth = 116.0;
        private const double HiddenLensHeight = 8.5;
        private const double HiddenLensRadius = 11.0;
        private DateTime _topBarDodgeEnterSinceUtc = DateTime.MinValue;
        private DateTime _topBarDodgeExitSinceUtc = DateTime.MinValue;
        private bool _hasActiveTimer;
        private bool _wasTimerFinished;
        private bool _manualForceVisible;
        private bool _hotkeyRegistered;
        private System.Windows.Interop.HwndSource? _hwndSource;
        private const int GlobalHotkeyId = 9001;
        private DateTime _idleSinceUtc = DateTime.MinValue;
        private DateTime _topEdgeHoldUntilUtc = DateTime.MinValue;
        private DateTime _fullscreenTopDwellStartUtc = DateTime.MinValue;
        private string _lastExternalProcessName = string.Empty;
        private int _mascotTick;
        private int _eqTick;

        private string _activeTrackKey = string.Empty;
        private CancellationTokenSource? _lyricsCts;
        private LyricsResult? _currentLyrics;
        private string _lastCollapsedDisplayText = string.Empty;

        // Smooth VSync spring physics state (Width, Height, CornerRadius)
        private double _animWidth = 150;
        private double _animHeight = 30;
        private double _animRadius = 14;
        private double _velWidth;
        private double _velHeight;
        private double _velRadius;
        private double _targetWidth = 150;
        private double _targetHeight = 30;
        private double _targetRadius = 14;
        private bool _springIsExpanding;
        private bool _isSpringActive;
        private long _lastSpringTicks;

        public bool IsPinned { get; private set; }

        public event Action<bool, bool, bool>? StateChangedCustom;

        public MainWindow(NotchSettings settings)
        {
            InitializeComponent();
            _settings = settings;
            IsPinned = _settings.StartPinned;

            _mediaService = new MediaControlService();
            _lyricsService = new LyricsService();
            _hardwareService = new HardwareMonitorService(_settings.MonitorIntervalMs);
            _notificationService = new NotificationListenerService();
            _systemOsdService = new SystemOsdService(Dispatcher);
            _systemOsdService.Configure(
                _settings.EnableSystemOsd,
                _settings.TakeOverVolumeKeys,
                _settings.SuppressWindowsNativeOsd,
                _settings.ShowKeyLockOsd,
                _settings.ShowPowerOsd);

            _overviewView = new OverviewView(_mediaService);
            _systemStatsView = new SystemStatsView();
            _timerView = new TimerView();
            _fileShelfView = new FileShelfView();
            _notesView = new NotesView();
            _todoView = new TodoView();
            _notificationsView = new NotificationsView(_notificationService);

            _tabRegistry = new Dictionary<string, (Button, UserControl)>(StringComparer.Ordinal)
            {
                ["TabMusic"] = (TabBtn0, _overviewView),
                ["TabSystem"] = (TabBtn1, _systemStatsView),
                ["TabTimer"] = (TabBtn2, _timerView),
                ["TabShelf"] = (TabBtn3, _fileShelfView),
                ["TabNotes"] = (TabBtn4, _notesView),
                ["TabTodo"] = (TabBtn5, _todoView),
                ["TabNotifications"] = (TabBtn6, _notificationsView)
            };

            _settings.TabOrder = NotchSettings.NormalizeTabOrder(_settings.TabOrder);
            RebuildTabOrderAndVisibility();

            _collapseDelayTimer = new DispatcherTimer
            {
                Interval = TimeSpan.FromMilliseconds(_settings.HoverCollapseDelayMs)
            };
            _collapseDelayTimer.Tick += CollapseDelayTimer_Tick;

            _notificationPopupTimer = new DispatcherTimer
            {
                Interval = TimeSpan.FromMilliseconds(_settings.NotificationPopupDurationMs)
            };
            _notificationPopupTimer.Tick += NotificationPopupTimer_Tick;

            _systemOsdTimer = new DispatcherTimer
            {
                Interval = TimeSpan.FromMilliseconds(1550)
            };
            _systemOsdTimer.Tick += SystemOsdTimer_Tick;

            _clockTimer = new DispatcherTimer
            {
                Interval = TimeSpan.FromSeconds(1)
            };
            _clockTimer.Tick += (_, _) => UpdateClock();

            _mascotEyesTimer = new DispatcherTimer
            {
                Interval = TimeSpan.FromMilliseconds(2400)
            };
            _mascotEyesTimer.Tick += MascotEyesTimer_Tick;
            _mascotEyesTimer.Start();

            _collapsedEqTimer = new DispatcherTimer
            {
                Interval = TimeSpan.FromMilliseconds(160)
            };
            _collapsedEqTimer.Tick += CollapsedEqTimer_Tick;

            _lyricsTickTimer = new DispatcherTimer
            {
                Interval = TimeSpan.FromMilliseconds(200)
            };
            _lyricsTickTimer.Tick += LyricsTickTimer_Tick;

            _visibilityTimer = new DispatcherTimer
            {
                Interval = TimeSpan.FromMilliseconds(90)
            };
            _visibilityTimer.Tick += (_, _) => EvaluateAutoVisibility();

            WireModuleEvents();

            SourceInitialized += MainWindow_SourceInitialized;
            Loaded += MainWindow_Loaded;
            Deactivated += MainWindow_Deactivated;
            Closed += MainWindow_Closed;
            PreviewKeyDown += MainWindow_PreviewKeyDown;
        }

        private void WireModuleEvents()
        {
            _timerView.TimerStateChanged += (isRunning, formatted, isFinished) =>
            {
                bool showTimer = isRunning || isFinished;
                _hasActiveTimer = showTimer;
                var timerColor = isFinished
                    ? new SolidColorBrush(Color.FromRgb(0xF8, 0x71, 0x71))
                    : GetAccentBrush();

                CollapsedTimerBadge.Text = formatted;
                CollapsedTimerBadge.Visibility = showTimer ? Visibility.Visible : Visibility.Collapsed;
                CollapsedTimerBadge.Foreground = timerColor;

                IdleTimerBadge.Text = formatted;
                IdleTimerBadge.Foreground = timerColor;
                UpdateIdleBadgesAndLayout();

                if (_visualState == IslandVisualState.Collapsed)
                {
                    AnimateCollapsedDimensions();
                }

                if (isFinished && !_wasTimerFinished)
                {
                    _notificationService.PublishInternalNotification(
                        "PillNotch Timer",
                        "Timer Selesai",
                        "Waktu hitung mundur telah berakhir.");
                }
                _wasTimerFinished = isFinished;

                if (isFinished && _settings.AutoExpandOnTimerFinish)
                {
                    _manualForceVisible = true;
                    SetAutoHidden(false);
                    NavigateToTab("TabTimer");
                    TransitionToState(IslandVisualState.Expanded);
                }

                UpdateAutoHideIndicatorDots();
                EvaluateAutoVisibility();
            };

            _todoView.ActiveCountChanged += _ =>
            {
                UpdateIdleBadgesAndLayout();
                if (_visualState == IslandVisualState.Collapsed)
                {
                    AnimateCollapsedDimensions();
                }
            };

            _notificationService.UnreadCountChanged += count =>
            {
                if (_isClosed) return;
                Dispatcher.BeginInvoke(() =>
                {
                    if (_isClosed) return;
                    TabNotifDot.Visibility = count > 0 ? Visibility.Visible : Visibility.Collapsed;
                    UpdateIdleBadgesAndLayout();
                    UpdateAutoHideIndicatorDots();
                    if (_visualState == IslandVisualState.Collapsed)
                    {
                        AnimateCollapsedDimensions();
                    }
                });
            };

            Action<bool> modalHoldHandler = isHolding =>
            {
                _isBrowsingShelfFiles = isHolding;
                if (isHolding)
                {
                    _collapseDelayTimer.Stop();
                }
                else if (!IsPinned && !IslandBorder.IsMouseOver && !Win32Helper.IsCursorOverElement(IslandBorder) && _visualState == IslandVisualState.Expanded)
                {
                    _collapseDelayTimer.Stop();
                    _collapseDelayTimer.Start();
                }
            };

            _fileShelfView.BrowseStateChanged += modalHoldHandler;
            _notesView.BrowseStateChanged += modalHoldHandler;
            _overviewView.RetryLyricsRequested += RetryCurrentTrackLyrics;

            _mediaService.MediaStateChanged += state =>
            {
                if (_isClosed) return;
                Dispatcher.BeginInvoke(() =>
                {
                    if (_isClosed) return;
                    _overviewView.ApplyMediaState(state);
                    HandleMediaTrackLyricsCheck(state);
                    UpdateCollapsedMediaBar(state);
                    UpdateAutoHideIndicatorDots();
                    EvaluateAutoVisibility();
                });
            };

            _hardwareService.SnapshotUpdated += snap =>
            {
                if (_isClosed) return;
                Dispatcher.BeginInvoke(() =>
                {
                    if (_isClosed) return;
                    _overviewView.ApplyHardwareSnapshot(snap);
                    _systemStatsView.ApplyHardwareSnapshot(snap);
                });
            };

            _notificationService.StatusChanged += (msg, _) =>
            {
                if (_isClosed) return;
                Dispatcher.BeginInvoke(() =>
                {
                    if (_isClosed) return;
                    _settingsWindow?.UpdateNotificationStatus(msg);
                });
            };

            _notificationService.NotificationReceived += item =>
            {
                if (_isClosed) return;
                Dispatcher.BeginInvoke(() =>
                {
                    if (_isClosed) return;
                    _notificationService.AddToHistoryOnUiThread(item);
                    ShowNotificationPopup(item);
                });
            };

            _systemOsdService.OsdTriggered += evt =>
            {
                if (_isClosed) return;
                ShowSystemOsd(evt);
            };

            ApplyFeatureSettings();
            NavigateToFirstEnabledTab();
        }

        private bool? _lastAsianLyricsSetting;

        private void ApplyFeatureSettings()
        {
            _timerView.PlaySoundOnFinish = _settings.PlaySoundOnTimerFinish;
            _hardwareService.SetIntervalMs(_settings.MonitorIntervalMs);
            _overviewView.SetAsianLyricsSourcesEnabled(_settings.EnableAsianLyricsSources);
            if (_lastAsianLyricsSetting.HasValue && _lastAsianLyricsSetting.Value != _settings.EnableAsianLyricsSources)
            {
                if (_mediaService.CurrentState.HasSession)
                {
                    RetryCurrentTrackLyrics();
                }
            }
            _lastAsianLyricsSetting = _settings.EnableAsianLyricsSources;
            RebuildTabOrderAndVisibility();

            _systemOsdService.Configure(
                _settings.EnableSystemOsd,
                _settings.TakeOverVolumeKeys,
                _settings.SuppressWindowsNativeOsd,
                _settings.ShowKeyLockOsd,
                _settings.ShowPowerOsd);
            _settingsWindow?.UpdateSystemOsdStatus(_systemOsdService.GetCapabilitiesSummary());

            UpdateIdleBadgesAndLayout();
            UpdateAutoHideIndicatorDots();
            UpdateCollapsedMediaBar(_mediaService.CurrentState);
            if (IsLoaded)
            {
                EvaluateAutoVisibility();
            }
        }

        private void RetryCurrentTrackLyrics()
        {
            var state = _mediaService.CurrentState;
            if (!state.HasSession) return;
            _lyricsService.InvalidateTrackCache(state.Title, state.Artist);
            _activeTrackKey = string.Empty;
            HandleMediaTrackLyricsCheck(state);
        }

        #region Multi-Source Lyrics Sync
        private void HandleMediaTrackLyricsCheck(NotchMediaState state)
        {
            if (!state.HasSession)
            {
                _activeTrackKey = string.Empty;
                _lyricsCts?.Cancel();
                _currentLyrics = null;
                _lyricsTickTimer.Stop();
                _overviewView.SetLyricsState(null, isLoading: false);
                return;
            }

            string trackKey = LyricsService.BuildTrackKey(state.Title, state.Artist);
            bool trackChanged = !string.Equals(trackKey, _activeTrackKey, StringComparison.OrdinalIgnoreCase);

            if (trackChanged)
            {
                _activeTrackKey = trackKey;
                _currentLyrics = null;
                _lyricsCts?.Cancel();
                _lyricsCts = new CancellationTokenSource();
                var ct = _lyricsCts.Token;

                _overviewView.NotifyTrackChanged();
                _overviewView.SetLyricsState(null, isLoading: true);
                _ = FetchLyricsForTrackAsync(trackKey, state.Title, state.Artist, state.Duration, _settings.EnableAsianLyricsSources, ct);
            }

            if (state.IsPlaying)
            {
                if (!_lyricsTickTimer.IsEnabled) _lyricsTickTimer.Start();
            }
            else
            {
                _lyricsTickTimer.Stop();
            }
        }

        private async Task FetchLyricsForTrackAsync(
            string expectedTrackKey,
            string title,
            string artist,
            TimeSpan duration,
            bool includeAsianSources,
            CancellationToken ct)
        {
            try
            {
                var result = await _lyricsService.GetLyricsAsync(title, artist, duration, ct, includeAsianSources);
                if (ct.IsCancellationRequested || _isClosed) return;

                await Dispatcher.InvokeAsync(() =>
                {
                    if (_isClosed || !string.Equals(_activeTrackKey, expectedTrackKey, StringComparison.OrdinalIgnoreCase))
                    {
                        return;
                    }

                    _currentLyrics = result;
                    _overviewView.SetLyricsState(result, isLoading: false);

                    if (_mediaService.CurrentState.IsPlaying)
                    {
                        UpdateSyncedLyricDisplay(_mediaService.CurrentState);
                    }
                });
            }
            catch (OperationCanceledException) { }
            catch
            {
                if (!ct.IsCancellationRequested && !_isClosed)
                {
                    await Dispatcher.InvokeAsync(() => _overviewView.SetLyricsState(null, isLoading: false));
                }
            }
        }

        private void LyricsTickTimer_Tick(object? sender, EventArgs e)
        {
            var state = _mediaService.CurrentState;
            if (!state.HasSession || !state.IsPlaying) return;
            UpdateSyncedLyricDisplay(state);
        }

        private void UpdateSyncedLyricDisplay(NotchMediaState state)
        {
            var estPos = state.GetEstimatedPosition();
            _overviewView.UpdateActiveLyricLine(estPos);

            if (_settings.ShowMediaInCollapsedPill && state.HasSession && state.IsPlaying)
            {
                string displayLine = ResolveCollapsedDisplayText(state, estPos);
                SetCollapsedDisplayText(displayLine);
            }
        }

        private string ResolveCollapsedDisplayText(NotchMediaState state, TimeSpan estPos)
        {
            if (_currentLyrics != null && _currentLyrics.HasLyrics && _currentLyrics.IsSynced)
            {
                int idx = _currentLyrics.GetActiveLineIndex(estPos);
                if (idx >= 0 && idx < _currentLyrics.Lines.Count)
                {
                    string lyric = _currentLyrics.Lines[idx].Text;
                    if (!string.IsNullOrWhiteSpace(lyric))
                    {
                        return lyric;
                    }
                }
            }

            return state.Title;
        }
        #endregion

        #region Page Navigation (Arrows, Wheel & Vector Tab Icons)
        private void RebuildTabOrderAndVisibility()
        {
            var normalized = NotchSettings.NormalizeTabOrder(_settings.TabOrder);
            _settings.TabOrder = normalized;

            _orderedTabKeys.Clear();
            var pagesList = new List<UserControl>(normalized.Count);
            TabIconsPanel.Children.Clear();

            foreach (string key in normalized)
            {
                if (!_tabRegistry.TryGetValue(key, out var entry)) continue;
                _orderedTabKeys.Add(key);
                pagesList.Add(entry.Page);

                entry.Button.Tag = key;
                entry.Button.Visibility = _settings.IsTabEnabled(key) ? Visibility.Visible : Visibility.Collapsed;
                TabIconsPanel.Children.Add(entry.Button);
            }

            _pages = pagesList.ToArray();

            if (!_settings.IsTabEnabled(_currentTabKey))
            {
                NavigateToFirstEnabledTab();
            }
            else
            {
                int idx = _orderedTabKeys.IndexOf(_currentTabKey);
                if (idx >= 0)
                {
                    _currentPageIndex = idx;
                    ModuleHost.Content = _pages[_currentPageIndex];
                }
                UpdatePaginationIcons();
            }
        }

        private void NavigateToFirstEnabledTab()
        {
            foreach (string key in _orderedTabKeys)
            {
                if (_settings.IsTabEnabled(key))
                {
                    NavigateToTab(key);
                    return;
                }
            }

            if (_orderedTabKeys.Count > 0)
            {
                NavigateToPage(0);
            }
        }

        public void NavigateToPage(int index)
        {
            if (index < 0 || index >= _orderedTabKeys.Count) return;

            string key = _orderedTabKeys[index];
            if (!_settings.IsTabEnabled(key) && _orderedTabKeys.Exists(k => _settings.IsTabEnabled(k)))
            {
                NavigateToFirstEnabledTab();
                return;
            }

            _currentPageIndex = index;
            _currentTabKey = key;
            ModuleHost.Content = _pages[_currentPageIndex];
            UpdatePaginationIcons();

            if (string.Equals(_currentTabKey, "TabNotifications", StringComparison.Ordinal) &&
                _visualState == IslandVisualState.Expanded)
            {
                _notificationService.MarkAllAsRead();
            }
        }

        public void NavigateNext()
        {
            if (_orderedTabKeys.Count == 0) return;
            for (int step = 1; step <= _orderedTabKeys.Count; step++)
            {
                int next = (_currentPageIndex + step) % _orderedTabKeys.Count;
                if (_settings.IsTabEnabled(_orderedTabKeys[next]))
                {
                    NavigateToPage(next);
                    return;
                }
            }
        }

        public void NavigatePrevious()
        {
            if (_orderedTabKeys.Count == 0) return;
            for (int step = 1; step <= _orderedTabKeys.Count; step++)
            {
                int prev = (_currentPageIndex - step + _orderedTabKeys.Count) % _orderedTabKeys.Count;
                if (_settings.IsTabEnabled(_orderedTabKeys[prev]))
                {
                    NavigateToPage(prev);
                    return;
                }
            }
        }

        private void UpdatePaginationIcons()
        {
            Brush activeBg = new SolidColorBrush(Color.FromArgb(0x28, 0xFF, 0xFF, 0xFF));
            Brush activeFg = Brushes.White;
            Brush inactiveFg = new SolidColorBrush(Color.FromArgb(0x5A, 0xFF, 0xFF, 0xFF));

            foreach (var kv in _tabRegistry)
            {
                string key = kv.Key;
                Button btn = kv.Value.Button;
                bool active = string.Equals(key, _currentTabKey, StringComparison.Ordinal);
                btn.Background = active ? activeBg : Brushes.Transparent;
                Brush fg = active ? activeFg : inactiveFg;

                switch (key)
                {
                    case "TabMusic":
                        TabPath0.Stroke = fg;
                        TabMusicDot1.Fill = fg;
                        TabMusicDot2.Fill = fg;
                        break;
                    case "TabSystem":
                        TabPath1.Stroke = fg;
                        break;
                    case "TabTimer":
                        TabTimerRing.Stroke = fg;
                        TabPath2.Stroke = fg;
                        break;
                    case "TabShelf":
                        TabPath3.Stroke = fg;
                        break;
                    case "TabNotes":
                        TabPath4.Stroke = fg;
                        break;
                    case "TabTodo":
                        TabPath5.Stroke = fg;
                        break;
                    case "TabNotifications":
                        TabPath6.Stroke = fg;
                        break;
                }
            }
        }

        private void PrevPage_Click(object sender, RoutedEventArgs e) => NavigatePrevious();
        private void NextPage_Click(object sender, RoutedEventArgs e) => NavigateNext();

        private void TabIcon_Click(object sender, RoutedEventArgs e)
        {
            if (sender is FrameworkElement fe && fe.Tag is string tabKey && _tabRegistry.ContainsKey(tabKey))
            {
                NavigateToTab(tabKey);
            }
        }

        private void IslandBorder_PreviewMouseWheel(object sender, MouseWheelEventArgs e)
        {
            if (_visualState == IslandVisualState.SystemOsdPeek)
            {
                if (_currentOsdKind == SystemOsdKind.Volume)
                {
                    _systemOsdService.AdjustVolumeStep(e.Delta > 0 ? 4 : -4);
                    e.Handled = true;
                    return;
                }
                if (_currentOsdKind == SystemOsdKind.Brightness)
                {
                    _systemOsdService.AdjustBrightnessStep(e.Delta > 0 ? 5 : -5);
                    e.Handled = true;
                    return;
                }
            }

            if (_visualState == IslandVisualState.Expanded)
            {
                // Avoid hijacking scroll inside scrollable controls (Lyrics, Shortcuts, Notepad, To-Do, Notifs)
                if (_currentTabKey == "TabMusic" && _overviewView.IsPointerOverLyrics) return;
                if (_currentTabKey == "TabShelf" && _fileShelfView.IsPointerOverScrollableStrip) return;
                if (_currentTabKey == "TabNotes" && _notesView.IsPointerOverEditor) return;
                if (_currentTabKey == "TabTodo" && _todoView.IsPointerOverList) return;
                if (_currentTabKey == "TabNotifications" && _notificationsView.IsPointerOverList) return;

                if (e.Delta < 0)
                {
                    NavigateNext();
                }
                else if (e.Delta > 0)
                {
                    NavigatePrevious();
                }
                e.Handled = true;
            }
        }
        #endregion

        public void OpenSettings(string section = "General")
        {
            if (_settingsWindow != null)
            {
                _settingsWindow.SelectSection(section);
                if (_settingsWindow.WindowState == WindowState.Minimized)
                {
                    _settingsWindow.WindowState = WindowState.Normal;
                }
                _settingsWindow.Activate();
                return;
            }

            _settingsWindow = new SettingsWindow(_settings, _notificationService, _systemOsdService, section);
            _settingsWindow.GeneralSettingsChanged += () =>
            {
                _collapseDelayTimer.Interval = TimeSpan.FromMilliseconds(_settings.HoverCollapseDelayMs);
                IsPinned = _settings.StartPinned;
                ApplyThemeSettings();
                RecenterWindow();
                ApplyDisplayModeVisuals(animate: true);
                ApplyGlobalHotkey();
                TransitionToState(_visualState, animate: true);
                NotifyStateChanged();
                EvaluateAutoVisibility();
            };
            _settingsWindow.FeatureSettingsChanged += ApplyFeatureSettings;
            _settingsWindow.Closed += (_, _) => _settingsWindow = null;
            _settingsWindow.Show();
            _settingsWindow.Activate();
        }

        private void ShowNotificationPopup(NotchNotificationItem item)
        {
            if (!_settings.EnableNotificationPopup) return;

            NotifBannerAppTitleText.Text = string.IsNullOrWhiteSpace(item.Title)
                ? $"{item.AppName} • {item.TimeDisplay}"
                : $"{item.AppName} • {item.Title}";
            NotifBannerBodyText.Text = string.IsNullOrWhiteSpace(item.Body)
                ? "Notifikasi baru diterima"
                : item.Body;
            NotifBannerBadgeBorder.Background = item.BadgeBackgroundBrush;
            NotifBannerBellIcon.Stroke = item.BadgeBrush;

            var obstruction = IsLoaded ? Win32Helper.GetPrimaryWindowObstructionState(this, Math.Max(85, _animWidth / 2.0 + 10)) : default;
            bool fullscreenPermittedForApp = obstruction.IsFullscreen &&
                                             !obstruction.IsExclusiveFullscreen &&
                                             _settings.IsAppAutoHideExcluded(obstruction.ActiveProcessName);
            if (obstruction.IsFullscreen && !_settings.ShowNotificationsInFullscreen && !fullscreenPermittedForApp)
            {
                return;
            }

            if (_visualState != IslandVisualState.Expanded)
            {
                _notificationPopupTimer.Stop();
                _notificationPopupTimer.Interval = TimeSpan.FromMilliseconds(_settings.NotificationPopupDurationMs);
                SetAutoHidden(false, deferStateTransition: true);
                TransitionToState(IslandVisualState.NotificationPeek);
                _notificationPopupTimer.Start();
            }
        }

        private void NotificationPopupTimer_Tick(object? sender, EventArgs e)
        {
            _notificationPopupTimer.Stop();
            if (_visualState == IslandVisualState.NotificationPeek && !IslandBorder.IsMouseOver && !IsPinned)
            {
                TransitionToState(IslandVisualState.Collapsed);
                EvaluateAutoVisibility();
            }
        }

        public void ShowSystemOsd(SystemOsdEvent evt)
        {
            if (!_settings.EnableSystemOsd || _isClosed) return;

            _currentOsdKind = evt.Kind;
            OsdLabelText.Text = evt.Label;
            OsdValueText.Text = evt.ValueText;

            Color accent;
            Color badgeBg;
            string svgData;

            switch (evt.Kind)
            {
                case SystemOsdKind.Volume:
                    if (evt.IsMuted || evt.Percent == 0)
                    {
                        accent = Color.FromRgb(0xF8, 0x71, 0x71);
                        badgeBg = Color.FromArgb(0x28, 0xEF, 0x44, 0x44);
                        svgData = "M 1.5,4.5 H 3.8 L 6.8,2.0 V 10.0 L 3.8,7.5 H 1.5 Z M 8.3,4.2 L 11.2,7.8 M 11.2,4.2 L 8.3,7.8";
                    }
                    else
                    {
                        accent = Color.FromRgb(0x60, 0xA5, 0xFA);
                        badgeBg = Color.FromArgb(0x28, 0x60, 0xA5, 0xFA);
                        svgData = evt.Percent <= 45
                            ? "M 1.5,4.5 H 3.8 L 6.8,2.0 V 10.0 L 3.8,7.5 H 1.5 Z M 8.6,3.8 A 3.2,3.2 0 0 1 8.6,8.2"
                            : "M 1.5,4.5 H 3.8 L 6.8,2.0 V 10.0 L 3.8,7.5 H 1.5 Z M 8.4,3.8 A 3.2,3.2 0 0 1 8.4,8.2 M 10.1,2.4 A 5.2,5.2 0 0 1 10.1,9.6";
                    }
                    break;
                case SystemOsdKind.Brightness:
                    accent = Color.FromRgb(0xFB, 0xBF, 0x24);
                    badgeBg = Color.FromArgb(0x28, 0xFB, 0xBF, 0x24);
                    svgData = "M 6,3.6 A 2.4,2.4 0 1 0 6,8.4 A 2.4,2.4 0 1 0 6,3.6 M 6,1 V 2.2 M 6,9.8 V 11 M 1,6 H 2.2 M 9.8,6 H 11 M 2.5,2.5 L 3.4,3.4 M 8.6,8.6 L 9.5,9.5 M 9.5,2.5 L 8.6,3.4 M 3.4,8.6 L 2.5,9.5";
                    break;
                case SystemOsdKind.Power:
                    accent = evt.IsActive ? Color.FromRgb(0x34, 0xD3, 0x99) : Color.FromRgb(0xFB, 0xBF, 0x24);
                    badgeBg = Color.FromArgb(0x28, accent.R, accent.G, accent.B);
                    svgData = "M 6.8,1.2 L 2.8,6.5 H 5.8 L 5.0,10.8 L 9.2,5.3 H 6.1 Z";
                    break;
                default: // KeyLock
                    accent = evt.IsActive ? Color.FromRgb(0x34, 0xD3, 0x99) : Color.FromRgb(0x94, 0xA3, 0xB8);
                    badgeBg = Color.FromArgb(0x28, accent.R, accent.G, accent.B);
                    svgData = "M 3.2,5.4 V 3.8 A 2.8,2.8 0 0 1 8.8,3.8 V 5.4 M 2.4,5.4 H 9.6 V 10.4 H 2.4 Z";
                    break;
            }

            var accentBrush = new SolidColorBrush(accent);
            OsdIconBorder.Background = new SolidColorBrush(badgeBg);
            OsdIconBorder.Cursor = evt.Kind == SystemOsdKind.Volume ? Cursors.Hand : Cursors.Arrow;
            OsdIconPath.Stroke = accentBrush;
            OsdIconPath.Data = Geometry.Parse(svgData);
            OsdValueText.Foreground = accentBrush;
            OsdFillBorder.Background = accentBrush;

            bool showBar = evt.Kind != SystemOsdKind.KeyLock;
            OsdBarContainer.Visibility = showBar ? Visibility.Visible : Visibility.Collapsed;
            OsdBarContainer.IsHitTestVisible = evt.IsInteractiveSlider;
            OsdBarContainer.Cursor = evt.IsInteractiveSlider ? Cursors.Hand : Cursors.Arrow;

            if (showBar)
            {
                double trackW = OsdTrackBorder.ActualWidth > 20 ? OsdTrackBorder.ActualWidth : 220.0;
                double pct = Math.Clamp(evt.IsMuted ? 0 : evt.Percent, 0, 100);
                OsdFillBorder.Width = Math.Round(trackW * (pct / 100.0), 1);
            }

            if (_visualState != IslandVisualState.Expanded)
            {
                _notificationPopupTimer.Stop();
                _systemOsdTimer.Stop();
                _systemOsdTimer.Interval = TimeSpan.FromMilliseconds(evt.IsInteractiveSlider ? 1650 : 1400);
                SetAutoHidden(false, isFullscreen: _isAutoHideFullscreen, deferStateTransition: true);
                TransitionToState(IslandVisualState.SystemOsdPeek);
                if (!IslandBorder.IsMouseOver && !_isDraggingOsdSlider)
                {
                    _systemOsdTimer.Start();
                }
            }
        }

        private void SystemOsdTimer_Tick(object? sender, EventArgs e)
        {
            _systemOsdTimer.Stop();
            if (_visualState == IslandVisualState.SystemOsdPeek &&
                !IslandBorder.IsMouseOver &&
                !_isDraggingOsdSlider &&
                !IsPinned)
            {
                TransitionToState(IslandVisualState.Collapsed);
                EvaluateAutoVisibility();
            }
        }

        private void OsdIconBorder_Click(object sender, MouseButtonEventArgs e)
        {
            if (_currentOsdKind == SystemOsdKind.Volume)
            {
                _systemOsdService.ToggleMute();
                e.Handled = true;
            }
        }

        private void OsdBarContainer_MouseLeftButtonDown(object sender, MouseButtonEventArgs e)
        {
            if (_visualState != IslandVisualState.SystemOsdPeek ||
                (_currentOsdKind != SystemOsdKind.Volume && _currentOsdKind != SystemOsdKind.Brightness))
            {
                return;
            }

            _isDraggingOsdSlider = true;
            _systemOsdTimer.Stop();
            OsdBarContainer.CaptureMouse();
            ApplyOsdSliderFromPoint(e.GetPosition(OsdTrackBorder).X);
            e.Handled = true;
        }

        private void OsdBarContainer_MouseMove(object sender, MouseEventArgs e)
        {
            if (!_isDraggingOsdSlider) return;
            ApplyOsdSliderFromPoint(e.GetPosition(OsdTrackBorder).X);
            e.Handled = true;
        }

        private void OsdBarContainer_MouseLeftButtonUp(object sender, MouseButtonEventArgs e)
        {
            if (!_isDraggingOsdSlider) return;
            ApplyOsdSliderFromPoint(e.GetPosition(OsdTrackBorder).X);
            _isDraggingOsdSlider = false;
            OsdBarContainer.ReleaseMouseCapture();
            if (!IslandBorder.IsMouseOver)
            {
                _systemOsdTimer.Stop();
                _systemOsdTimer.Interval = TimeSpan.FromMilliseconds(950);
                _systemOsdTimer.Start();
            }
            e.Handled = true;
        }

        private void ApplyOsdSliderFromPoint(double x)
        {
            double width = OsdTrackBorder.ActualWidth > 20 ? OsdTrackBorder.ActualWidth : 220.0;
            int pct = Math.Clamp((int)Math.Round((x / width) * 100.0), 0, 100);
            if (_currentOsdKind == SystemOsdKind.Volume)
            {
                _systemOsdService.SetVolumePercent(pct);
            }
            else if (_currentOsdKind == SystemOsdKind.Brightness)
            {
                _systemOsdService.SetBrightnessPercent(pct);
            }
        }

        #region Mascot Eyes, Equalizer & Collapsed Single-Line Lyric Marquee
        private void MascotEyesTimer_Tick(object? sender, EventArgs e)
        {
            if (_visualState != IslandVisualState.Collapsed || (_settings.ShowMediaInCollapsedPill && _mediaService.CurrentState.IsPlaying))
            {
                return;
            }

            _mascotTick++;

            var blinkAnim = new DoubleAnimationUsingKeyFrames();
            blinkAnim.KeyFrames.Add(new LinearDoubleKeyFrame(7.5, KeyTime.FromTimeSpan(TimeSpan.Zero)));
            blinkAnim.KeyFrames.Add(new LinearDoubleKeyFrame(0.8, KeyTime.FromTimeSpan(TimeSpan.FromMilliseconds(70))));
            blinkAnim.KeyFrames.Add(new LinearDoubleKeyFrame(7.5, KeyTime.FromTimeSpan(TimeSpan.FromMilliseconds(160))));

            LeftEye.BeginAnimation(HeightProperty, blinkAnim);
            RightEye.BeginAnimation(HeightProperty, blinkAnim);

            if (_mascotTick % 4 == 0)
            {
                var shiftAnim = new ThicknessAnimationUsingKeyFrames();
                shiftAnim.KeyFrames.Add(new LinearThicknessKeyFrame(new Thickness(0, 0, 4, 0), KeyTime.FromTimeSpan(TimeSpan.Zero)));
                shiftAnim.KeyFrames.Add(new LinearThicknessKeyFrame(new Thickness(2, 0, 2, 0), KeyTime.FromTimeSpan(TimeSpan.FromMilliseconds(120))));
                shiftAnim.KeyFrames.Add(new LinearThicknessKeyFrame(new Thickness(0, 0, 4, 0), KeyTime.FromTimeSpan(TimeSpan.FromMilliseconds(650))));
                LeftEye.BeginAnimation(MarginProperty, shiftAnim);
            }
        }

        private void CollapsedEqTimer_Tick(object? sender, EventArgs e)
        {
            _eqTick++;
            double[] heights = (_eqTick % 5) switch
            {
                0 => new[] { 3.0, 8.0, 4.5, 9.5, 5.0 },
                1 => new[] { 7.0, 3.5, 9.5, 4.5, 8.0 },
                2 => new[] { 9.5, 6.5, 3.5, 8.0, 3.0 },
                3 => new[] { 4.5, 9.5, 6.5, 3.0, 7.0 },
                _ => new[] { 7.0, 4.5, 8.5, 6.5, 9.5 }
            };

            CEq1.Height = heights[0];
            CEq2.Height = heights[1];
            CEq3.Height = heights[2];
            CEq4.Height = heights[3];
            CEq5.Height = heights[4];
        }

        private void UpdateIdleBadgesAndLayout()
        {
            bool mediaPlaying = _settings.ShowMediaInCollapsedPill && _mediaService.CurrentState.HasSession && _mediaService.CurrentState.IsPlaying;
            bool showTimer = !mediaPlaying && CollapsedTimerBadge.Visibility == Visibility.Visible;
            int activeTodos = _todoView.ActiveCount;
            bool showTodo = !mediaPlaying && _settings.EnableTodoModule && activeTodos > 0;
            int unreadNotifs = _notificationService.UnreadCount;
            bool showNotif = !mediaPlaying && _settings.EnableNotificationsModule && unreadNotifs > 0;

            IdleTodoCountText.Text = activeTodos.ToString();
            IdleTodoBadge.Visibility = showTodo ? Visibility.Visible : Visibility.Collapsed;

            IdleNotifCountText.Text = unreadNotifs > 99 ? "99+" : unreadNotifs.ToString();
            IdleNotifBadge.Visibility = showNotif ? Visibility.Visible : Visibility.Collapsed;
            IdleNotifBadge.Margin = showTodo ? new Thickness(4, 0, 0, 0) : new Thickness(0);

            IdleTimerBadge.Visibility = showTimer ? Visibility.Visible : Visibility.Collapsed;

            double leftW = (showTodo ? 36.0 : 0.0) + (showNotif ? 38.0 : 0.0) + (showTodo && showNotif ? 4.0 : 0.0);
            double rightW = showTimer ? 44.0 : 0.0;
            double offset = Math.Clamp((leftW - rightW) * 0.55, -34.0, 34.0);
            if (showTimer && !showTodo && !showNotif)
            {
                offset = -34.0;
            }
            else if (showTodo && !showTimer && !showNotif)
            {
                offset = 12.0;
            }

            MascotEyesPanel.Margin = offset >= 0
                ? new Thickness(offset, 0, 0, 0)
                : new Thickness(0, 0, -offset, 0);
        }

        private void UpdateCollapsedMediaBar(NotchMediaState state)
        {
            bool isPlaying = _settings.ShowMediaInCollapsedPill && state.HasSession && state.IsPlaying;

            if (isPlaying)
            {
                MascotEyesPanel.Visibility = Visibility.Collapsed;
                IdleTimerBadge.Visibility = Visibility.Collapsed;
                IdleTodoBadge.Visibility = Visibility.Collapsed;
                IdleNotifBadge.Visibility = Visibility.Collapsed;
                MiniStatusPanel.Visibility = Visibility.Visible;
                CollapsedAlbumArtBorder.Visibility = Visibility.Visible;
                CollapsedWaveform.Visibility = Visibility.Visible;

                CollapsedAlbumArtImage.Source = state.AlbumArt;

                string text = ResolveCollapsedDisplayText(state, state.GetEstimatedPosition());
                SetCollapsedDisplayText(text, triggerResize: false);

                if (!_collapsedEqTimer.IsEnabled) _collapsedEqTimer.Start();
            }
            else
            {
                MascotEyesPanel.Visibility = Visibility.Visible;
                MiniStatusPanel.Visibility = Visibility.Collapsed;
                CollapsedWaveform.Visibility = Visibility.Collapsed;
                CollapsedAlbumArtImage.Source = null;
                CollapsedTitleText.Text = string.Empty;
                _lastCollapsedDisplayText = string.Empty;
                _collapsedEqTimer.Stop();
                UpdateIdleBadgesAndLayout();
            }

            if (_visualState == IslandVisualState.Collapsed)
            {
                AnimateCollapsedDimensions();
            }
        }

        private void SetCollapsedDisplayText(string text, bool triggerResize = true)
        {
            if (string.IsNullOrWhiteSpace(text)) return;
            if (string.Equals(text, _lastCollapsedDisplayText, StringComparison.Ordinal))
            {
                return;
            }

            _lastCollapsedDisplayText = text;
            CollapsedTitleText.Text = text;

            if (triggerResize && _visualState == IslandVisualState.Collapsed)
            {
                AnimateCollapsedDimensions();
            }
        }

        private double MeasureTextWidth(string text)
        {
            try
            {
                var dpi = VisualTreeHelper.GetDpi(this).PixelsPerDip;
                var formatted = new FormattedText(
                    text,
                    CultureInfo.CurrentUICulture,
                    FlowDirection.LeftToRight,
                    new Typeface(CollapsedTitleText.FontFamily, CollapsedTitleText.FontStyle, CollapsedTitleText.FontWeight, CollapsedTitleText.FontStretch),
                    CollapsedTitleText.FontSize,
                    Brushes.White,
                    dpi);
                return formatted.WidthIncludingTrailingWhitespace;
            }
            catch
            {
                return text.Length * 6.0;
            }
        }

        private void AnimateCollapsedDimensions()
        {
            SyncInnerViewCanvasDimensions();
            if (_isAutoHidden)
            {
                return;
            }

            var (targetW, targetH) = GetCollapsedTargetDimensions();
            double targetR = GetTargetCornerRadiusValue(IslandVisualState.Collapsed);
            StartSpringTo(targetW, targetH, targetR, isExpanding: targetW > _animWidth);
        }

        private void SyncInnerViewCanvasDimensions()
        {
            var (cw, ch) = GetCollapsedTargetDimensions();
            CollapsedView.Width = cw;
            CollapsedView.Height = ch;
            Canvas.SetLeft(CollapsedView, -cw / 2.0);
            Canvas.SetTop(CollapsedView, 0);

            var (ew, eh) = GetTargetDimensions(IslandVisualState.Expanded);
            ExpandedView.Width = ew;
            ExpandedView.Height = eh;
            Canvas.SetLeft(ExpandedView, -ew / 2.0);
            Canvas.SetTop(ExpandedView, 0);
        }

        private (double width, double height) GetCollapsedTargetDimensions()
        {
            bool isPlaying = _settings.ShowMediaInCollapsedPill && _mediaService.CurrentState.HasSession && _mediaService.CurrentState.IsPlaying;

            if (isPlaying)
            {
                string displayText = !string.IsNullOrWhiteSpace(_lastCollapsedDisplayText)
                    ? _lastCollapsedDisplayText
                    : _mediaService.CurrentState.Title;

                double textWidth = string.IsNullOrWhiteSpace(displayText) ? 80.0 : MeasureTextWidth(displayText);
                double timerChrome = CollapsedTimerBadge.Visibility == Visibility.Visible
                    ? Math.Ceiling(MeasureTextWidth(CollapsedTimerBadge.Text)) + 10.0
                    : 0.0;

                // 10(padL) + 17(art) + 7(gap) + 7(gap) + 19(eq) + 10(padR) + 14(subpixel breathing room) = 84
                double neededW = Math.Ceiling(textWidth + 84.0 + timerChrome);
                double minW = Math.Max(_settings.CollapsedWidth, 198.0);
                double maxScreenW = SystemParameters.PrimaryScreenWidth > 320 ? SystemParameters.PrimaryScreenWidth - 120.0 : 560.0;
                double maxW = Math.Max(minW, Math.Min(maxScreenW, 560.0));
                double w = Math.Clamp(neededW, minW, maxW);

                return (w, Math.Max(_settings.CollapsedHeight, 30));
            }
            bool hasTodo = IdleTodoBadge.Visibility == Visibility.Visible;
            bool hasNotif = IdleNotifBadge.Visibility == Visibility.Visible;
            bool hasTimer = IdleTimerBadge.Visibility == Visibility.Visible;
            if (hasTodo || hasNotif || hasTimer)
            {
                double minWidth = 138.0;
                if (hasTodo) minWidth += 36.0;
                if (hasNotif) minWidth += 40.0;
                if (hasTimer) minWidth += 42.0;
                if ((hasTodo || hasNotif) && hasTimer) minWidth += 18.0;
                return (Math.Max(_settings.CollapsedWidth, minWidth), Math.Max(_settings.CollapsedHeight, 30));
            }
            return (_settings.CollapsedWidth, _settings.CollapsedHeight);
        }
        #endregion

        private SolidColorBrush GetAccentBrush()
        {
            try
            {
                var color = (Color)ColorConverter.ConvertFromString(_settings.AccentHex);
                return new SolidColorBrush(color);
            }
            catch
            {
                return new SolidColorBrush(Color.FromRgb(0x60, 0xA5, 0xFA));
            }
        }

        private void ApplyThemeSettings()
        {
            try
            {
                var bgColor = (Color)ColorConverter.ConvertFromString(_settings.BackgroundHex);
                var bgBrush = new SolidColorBrush(bgColor);
                NotchBodyPath.Fill = bgBrush;
                IslandBorder.Background = Brushes.Transparent;
                Application.Current.Resources["IslandBackgroundBrush"] = bgBrush;
            }
            catch { }

            var accentBrush = GetAccentBrush();
            Application.Current.Resources["IslandAccentBrush"] = accentBrush;
            UpdatePinVisuals();
        }

        private void MainWindow_SourceInitialized(object? sender, EventArgs e)
        {
            Win32Helper.HideFromAltTab(this);
            RecenterWindow();

            var hwnd = new System.Windows.Interop.WindowInteropHelper(this).Handle;
            _hwndSource = System.Windows.Interop.HwndSource.FromHwnd(hwnd);
            _hwndSource?.AddHook(WndProc);
            ApplyGlobalHotkey();

            SystemEvents.DisplaySettingsChanged += SystemEvents_DisplaySettingsChanged;
        }

        private async void MainWindow_Loaded(object sender, RoutedEventArgs e)
        {
            ApplyThemeSettings();
            ApplyDisplayModeVisuals(animate: false);
            UpdatePinVisuals();
            UpdateClock();
            _clockTimer.Start();

            if (IsPinned)
            {
                TransitionToState(IslandVisualState.Expanded, animate: false);
            }

            _visibilityTimer.Start();
            EvaluateAutoVisibility();

            _systemOsdService.Initialize();
            _hardwareService.Start();
            await _mediaService.InitializeAsync();
            await _notificationService.InitializeOnUiThreadAsync();
        }

        private void MainWindow_Deactivated(object? sender, EventArgs e)
        {
            if (IsPinned || _isBrowsingShelfFiles || IslandBorder.IsMouseOver || IslandBorder.ContextMenu?.IsOpen == true)
            {
                return;
            }
            if (_visualState == IslandVisualState.Expanded)
            {
                _manualForceVisible = false;
                TransitionToState(IslandVisualState.Collapsed);
            }
        }

        private void MainWindow_Closed(object? sender, EventArgs e)
        {
            _isClosed = true;
            _visibilityTimer.Stop();
            UnregisterGlobalHotkey();
            if (_hwndSource != null)
            {
                _hwndSource.RemoveHook(WndProc);
                _hwndSource = null;
            }
            StopSpringLoop();
            _lyricsCts?.Cancel();
            _settingsWindow?.Close();
            _notesView.SaveNow();
            _todoView.SaveNow();
            _lyricsService.Dispose();
            _mediaService.Dispose();
            _hardwareService.Dispose();
            _notificationService.Dispose();
            _systemOsdService.Dispose();
            SystemEvents.DisplaySettingsChanged -= SystemEvents_DisplaySettingsChanged;
            _collapseDelayTimer.Stop();
            _notificationPopupTimer.Stop();
            _systemOsdTimer.Stop();
            _clockTimer.Stop();
            _mascotEyesTimer.Stop();
            _collapsedEqTimer.Stop();
            _lyricsTickTimer.Stop();
        }

        private void SystemEvents_DisplaySettingsChanged(object? sender, EventArgs e)
        {
            Dispatcher.Invoke(RecenterWindow);
        }

        public void RecenterWindow()
        {
            double maxDynamicWidth = Math.Max(_settings.ExpandedWidth, 560);
            Width = Math.Max(640, maxDynamicWidth + 80);
            Height = Math.Max(190, _settings.ExpandedHeight + _settings.PillTopMargin + 40);
            Win32Helper.PositionTopCenterOnPrimaryScreen(this, topOffsetDip: 0);
        }

        public void TogglePin()
        {
            IsPinned = !IsPinned;
            _settings.StartPinned = IsPinned;
            UpdatePinVisuals();

            if (IsPinned)
            {
                _collapseDelayTimer.Stop();
                _notificationPopupTimer.Stop();
                _manualForceVisible = true;
                SetAutoHidden(false);
                TransitionToState(IslandVisualState.Expanded);
            }
            else if (!IslandBorder.IsMouseOver)
            {
                _manualForceVisible = false;
                TransitionToState(IslandVisualState.Collapsed);
            }

            NotifyStateChanged();
            EvaluateAutoVisibility();
        }

        public void ToggleDisplayMode()
        {
            _settings.DisplayMode = _settings.DisplayMode == NotchDisplayMode.FloatingPill
                ? NotchDisplayMode.AttachedNotch
                : NotchDisplayMode.FloatingPill;

            _settings.Save();
            ApplyDisplayModeVisuals(animate: true);
            NotifyStateChanged();
            EvaluateAutoVisibility();
        }

        public void ToggleExpandFromTray()
        {
            if (_visualState == IslandVisualState.Expanded && !_isAutoHidden)
            {
                _manualForceVisible = false;
                if (IsPinned)
                {
                    IsPinned = false;
                    _settings.StartPinned = false;
                    UpdatePinVisuals();
                    NotifyStateChanged();
                }
                TransitionToState(IslandVisualState.Collapsed);
            }
            else
            {
                _manualForceVisible = true;
                _topEdgeHoldUntilUtc = DateTime.UtcNow.AddMilliseconds(900);
                SetAutoHidden(false, deferStateTransition: true);
                TransitionToState(IslandVisualState.Expanded);
            }
            EvaluateAutoVisibility();
        }

        public void NavigateToTab(string tabName)
        {
            int idx = _orderedTabKeys.IndexOf(tabName);
            if (idx < 0) idx = 0;
            NavigateToPage(idx);
        }

        private void UpdateClock()
        {
            CollapsedClockText.Text = DateTime.Now.ToString("HH:mm");
        }

        private void UpdatePinVisuals()
        {
            PinButton.Background = IsPinned
                ? GetAccentBrush()
                : new SolidColorBrush(Color.FromArgb(0x14, 0xFF, 0xFF, 0xFF));
            PinIconPath.Stroke = IsPinned
                ? Brushes.White
                : new SolidColorBrush(Color.FromRgb(0x9C, 0xA3, 0xAF));
            PinIconPath.Fill = IsPinned
                ? new SolidColorBrush(Color.FromArgb(0x60, 0xFF, 0xFF, 0xFF))
                : Brushes.Transparent;
        }

        private void ApplyDisplayModeVisuals(bool animate)
        {
            IslandBorder.BorderThickness = new Thickness(0);
            SyncInnerViewCanvasDimensions();

            double w;
            double h;
            double r;
            if (_isAutoHidden)
            {
                var hiddenTarget = GetAutoHideVisualTarget(_isAutoHideFullscreen);
                w = hiddenTarget.Width;
                h = hiddenTarget.Height;
                r = hiddenTarget.Radius;
            }
            else
            {
                (w, h) = GetTargetDimensions(_visualState);
                r = GetTargetCornerRadiusValue(_visualState);
            }

            if (!animate)
            {
                StopSpringLoop();
                _animWidth = _targetWidth = w;
                _animHeight = _targetHeight = h;
                _animRadius = _targetRadius = r;
                _velWidth = _velHeight = _velRadius = 0;

                ApplyBorderGeometry(w, h, r);
            }
            else
            {
                StartSpringTo(w, h, r, isExpanding: !_isAutoHidden && _visualState != IslandVisualState.Collapsed);
            }
        }

        private (double width, double height) GetTargetDimensions(IslandVisualState state)
        {
            if (state == IslandVisualState.Expanded)
            {
                return (_settings.ExpandedWidth, _settings.ExpandedHeight);
            }

            if (state == IslandVisualState.NotificationPeek)
            {
                return (Math.Min(_settings.ExpandedWidth, 310), 54);
            }

            if (state == IslandVisualState.SystemOsdPeek)
            {
                return (Math.Min(_settings.ExpandedWidth, 276), 46);
            }

            return GetCollapsedTargetDimensions();
        }

        private double GetTargetCornerRadiusValue(IslandVisualState state)
        {
            bool isNotch = _settings.DisplayMode == NotchDisplayMode.AttachedNotch;
            if (isNotch)
            {
                return state switch
                {
                    IslandVisualState.Expanded => 26.0,
                    IslandVisualState.NotificationPeek => 16.0,
                    IslandVisualState.SystemOsdPeek => 15.0,
                    _ => 14.0
                };
            }

            var (_, collapsedH) = GetCollapsedTargetDimensions();
            return state switch
            {
                IslandVisualState.Expanded => 24.0,
                IslandVisualState.NotificationPeek => 16.0,
                IslandVisualState.SystemOsdPeek => 15.0,
                _ => collapsedH / 2.0
            };
        }

        private void ApplyBorderGeometry(double width, double height, double radius)
        {
            double clampedW = Math.Max(48.0, width);
            double clampedH = Math.Max(7.0, height);
            IslandBorder.Width = clampedW;
            IslandBorder.Height = clampedH;

            double collapsedH = GetCollapsedTargetDimensions().height;
            double morphBandHigh = Math.Max(18.0, collapsedH - 2.0);
            double rawLens = Math.Clamp((morphBandHigh - clampedH) / (morphBandHigh - HiddenLensHeight), 0.0, 1.0);
            double lensRatio = _isUsingCurvedLens ? (rawLens * rawLens * (3.0 - 2.0 * rawLens)) : 0.0;

            double maxR = Math.Min(clampedH / 2.0 + 4.0, 34.0);
            double clampedR = Math.Clamp(radius, 3.0, Math.Max(3.5, maxR));
            double topRadius;

            if (_settings.DisplayMode == NotchDisplayMode.AttachedNotch)
            {
                topRadius = 0.0;
                IslandBorder.Margin = new Thickness(0);
            }
            else
            {
                double openRatio = _isUsingCurvedLens ? (1.0 - lensRatio) : 1.0;
                topRadius = clampedR * openRatio;
                double topMargin = Math.Round(_settings.PillTopMargin * openRatio, 2);
                IslandBorder.Margin = new Thickness(0, topMargin, 0, 0);
            }

            var (fillGeom, rimGeom) = BuildNotchContourGeometry(clampedW, clampedH, topRadius, clampedR, lensRatio);
            NotchBodyPath.Data = fillGeom;
            IslandContentHost.Clip = fillGeom;

            if (_isUsingCurvedLens)
            {
                if (rimGeom != null)
                {
                    AutoHideLensRim.Data = rimGeom;
                }
                AutoHideLensRim.Opacity = Math.Round(lensRatio * 0.98, 3);

                double dotsOpacity = Math.Clamp((lensRatio - 0.35) / 0.65, 0.0, 1.0);
                if (dotsOpacity > 0.01)
                {
                    if (AutoHideDotsPanel.Visibility != Visibility.Visible)
                    {
                        AutoHideDotsPanel.Visibility = Visibility.Visible;
                    }
                    AutoHideDotsPanel.Opacity = Math.Round(dotsOpacity, 3);
                }
                else if (AutoHideDotsPanel.Visibility == Visibility.Visible)
                {
                    AutoHideDotsPanel.Opacity = 0.0;
                    AutoHideDotsPanel.Visibility = Visibility.Collapsed;
                }

                if (!_isAutoHidden && lensRatio <= 0.001)
                {
                    _isUsingCurvedLens = false;
                    AutoHideLensRim.Opacity = 0.0;
                    AutoHideDotsPanel.Opacity = 0.0;
                    AutoHideDotsPanel.Visibility = Visibility.Collapsed;
                }
            }
            else
            {
                AutoHideLensRim.Opacity = 0.0;
                if (AutoHideDotsPanel.Visibility == Visibility.Visible)
                {
                    AutoHideDotsPanel.Opacity = 0.0;
                    AutoHideDotsPanel.Visibility = Visibility.Collapsed;
                }
            }
        }

        private static (Geometry Fill, Geometry? Rim) BuildNotchContourGeometry(
            double w,
            double h,
            double rTop,
            double rBot,
            double lensRatio)
        {
            const double k = 0.5522847498;
            static double Lerp(double a, double b, double t) => a + ((b - a) * t);

            double rT = Math.Clamp(rTop, 0.0, Math.Min(w / 2.0 - 0.5, h / 2.0 - 0.5)) * (1.0 - lensRatio);
            double rB = Math.Clamp(rBot, 0.0, Math.Min(w / 2.0 - 0.5, h - rT - 0.25));

            double ySideRight = Lerp(h - rB, rT, lensRatio);
            double xBotRight = Lerp(w - rB, w * 0.5, lensRatio);
            double xBotLeft = w - xBotRight;

            var brCp1 = new Point(
                Lerp(w, w - (w * 0.16), lensRatio),
                Lerp(h - rB + (rB * k), Math.Max(0.2, h * 0.03), lensRatio));
            var brCp2 = new Point(
                Lerp(w - rB + (rB * k), (w * 0.5) + (w * 0.27), lensRatio),
                h);
            var blCp1 = new Point(w - brCp2.X, h);
            var blCp2 = new Point(w - brCp1.X, brCp1.Y);

            var fillGeom = new StreamGeometry();
            using (var ctx = fillGeom.Open())
            {
                ctx.BeginFigure(new Point(rT, 0), isFilled: true, isClosed: true);
                ctx.LineTo(new Point(w - rT, 0), isStroked: false, isSmoothJoin: false);

                if (rT > 0.1)
                {
                    ctx.BezierTo(
                        new Point(w - rT + (rT * k), 0),
                        new Point(w, rT - (rT * k)),
                        new Point(w, rT),
                        isStroked: false,
                        isSmoothJoin: true);
                }

                if (ySideRight > rT + 0.05)
                {
                    ctx.LineTo(new Point(w, ySideRight), isStroked: false, isSmoothJoin: true);
                }

                ctx.BezierTo(brCp1, brCp2, new Point(xBotRight, h), isStroked: false, isSmoothJoin: true);

                if (xBotRight > xBotLeft + 0.1)
                {
                    ctx.LineTo(new Point(xBotLeft, h), isStroked: false, isSmoothJoin: true);
                }

                ctx.BezierTo(blCp1, blCp2, new Point(0, ySideRight), isStroked: false, isSmoothJoin: true);

                if (ySideRight > rT + 0.05)
                {
                    ctx.LineTo(new Point(0, rT), isStroked: false, isSmoothJoin: true);
                }

                if (rT > 0.1)
                {
                    ctx.BezierTo(
                        new Point(0, rT - (rT * k)),
                        new Point(rT - (rT * k), 0),
                        new Point(rT, 0),
                        isStroked: false,
                        isSmoothJoin: true);
                }
            }
            fillGeom.Freeze();

            StreamGeometry? rimGeom = null;
            if (lensRatio > 0.001)
            {
                double hRim = Math.Max(1.0, h - 0.45);
                double ySideRim = Math.Max(0.35, ySideRight);
                rimGeom = new StreamGeometry();
                using (var ctx = rimGeom.Open())
                {
                    ctx.BeginFigure(new Point(w - 0.45, ySideRim), isFilled: false, isClosed: false);
                    ctx.BezierTo(
                        new Point(Math.Min(w - 0.45, brCp1.X), Math.Max(0.35, brCp1.Y - 0.25)),
                        new Point(brCp2.X, hRim),
                        new Point(xBotRight, hRim),
                        isStroked: true,
                        isSmoothJoin: true);

                    if (xBotRight > xBotLeft + 0.1)
                    {
                        ctx.LineTo(new Point(xBotLeft, hRim), isStroked: true, isSmoothJoin: true);
                    }

                    ctx.BezierTo(
                        new Point(blCp1.X, hRim),
                        new Point(Math.Max(0.45, blCp2.X), Math.Max(0.35, blCp2.Y - 0.25)),
                        new Point(0.45, ySideRim),
                        isStroked: true,
                        isSmoothJoin: true);
                }
                rimGeom.Freeze();
            }

            return (fillGeom, rimGeom);
        }

        private void TransitionToState(IslandVisualState targetState, bool animate = true)
        {
            _visualState = targetState;
            SyncInnerViewCanvasDimensions();

            if (targetState == IslandVisualState.Expanded)
            {
                if (string.Equals(_currentTabKey, "TabNotifications", StringComparison.Ordinal))
                {
                    _notificationService.MarkAllAsRead();
                }
            }
            else if (targetState == IslandVisualState.Collapsed)
            {
                _manualForceVisible = false;
                Keyboard.ClearFocus();
                FocusManager.SetFocusedElement(this, null);

                if (_mediaService.CurrentState.IsPlaying)
                {
                    UpdateSyncedLyricDisplay(_mediaService.CurrentState);
                }
            }

            if (_isAutoHidden)
            {
                return;
            }

            bool bloomingFromHidden = _animHeight < 20.0 && targetState != IslandVisualState.Collapsed;
            var (targetWidth, targetHeight) = GetTargetDimensions(targetState);
            double targetRadius = GetTargetCornerRadiusValue(targetState);

            if (!animate)
            {
                StopSpringLoop();
                _animWidth = _targetWidth = targetWidth;
                _animHeight = _targetHeight = targetHeight;
                _animRadius = _targetRadius = targetRadius;
                _velWidth = _velHeight = _velRadius = 0;

                ApplyBorderGeometry(targetWidth, targetHeight, targetRadius);
                ApplyLayerVisibilityImmediate(targetState);
                return;
            }

            StartSpringTo(targetWidth, targetHeight, targetRadius, isExpanding: targetState != IslandVisualState.Collapsed);

            int baseMs = targetState == IslandVisualState.Collapsed
                ? _settings.CollapseDurationMs
                : _settings.ExpandDurationMs;

            var fadeInDuration = TimeSpan.FromMilliseconds(Math.Max(150, baseMs - 15));
            var fadeOutDuration = TimeSpan.FromMilliseconds(110);
            var easing = new CubicEase { EasingMode = EasingMode.EaseOut };

            AnimateLayer(CollapsedView, CollapsedScaleTransform, targetState == IslandVisualState.Collapsed, IslandVisualState.Collapsed, fadeInDuration, fadeOutDuration, easing, delayMs: 0);
            AnimateLayer(NotificationBannerView, NotifScaleTransform, targetState == IslandVisualState.NotificationPeek, IslandVisualState.NotificationPeek, fadeInDuration, fadeOutDuration, easing, delayMs: bloomingFromHidden ? 50 : 25);
            AnimateLayer(SystemOsdView, OsdScaleTransform, targetState == IslandVisualState.SystemOsdPeek, IslandVisualState.SystemOsdPeek, fadeInDuration, fadeOutDuration, easing, delayMs: bloomingFromHidden ? 40 : 15);
            AnimateLayer(ExpandedView, ExpandedScaleTransform, targetState == IslandVisualState.Expanded, IslandVisualState.Expanded, fadeInDuration, fadeOutDuration, easing, delayMs: bloomingFromHidden ? 70 : 35);
        }

        private void StartSpringTo(double width, double height, double radius, bool isExpanding)
        {
            _targetWidth = width;
            _targetHeight = height;
            _targetRadius = radius;
            _springIsExpanding = isExpanding;

            if (!_isSpringActive)
            {
                _lastSpringTicks = Stopwatch.GetTimestamp();
                _isFirstSpringFrame = true;
                _isSpringActive = true;
                CompositionTarget.Rendering += OnSpringRendering;
            }
        }

        private void StopSpringLoop()
        {
            if (_isSpringActive)
            {
                CompositionTarget.Rendering -= OnSpringRendering;
                _isSpringActive = false;
                _isFirstSpringFrame = false;
            }
        }

        private void OnSpringRendering(object? sender, EventArgs e)
        {
            if (_isClosed)
            {
                StopSpringLoop();
                return;
            }

            long now = Stopwatch.GetTimestamp();
            double dt = _isFirstSpringFrame
                ? 0.006
                : Math.Clamp((now - _lastSpringTicks) / (double)Stopwatch.Frequency, 0.001, 0.025);
            _lastSpringTicks = now;
            _isFirstSpringFrame = false;

            int refMs = _springIsExpanding ? _settings.ExpandDurationMs : _settings.CollapseDurationMs;
            double speedScale = Math.Clamp(240.0 / Math.Max(80.0, refMs), 0.65, 1.75);

            double omegaW = (_springIsExpanding ? 13.8 : 15.5) * speedScale;
            double zetaW = _springIsExpanding ? 0.83 : 0.92;

            double omegaH = (_springIsExpanding ? 14.0 : 16.0) * speedScale;
            double zetaH = _springIsExpanding ? 0.90 : 0.96;

            double omegaR = omegaH;
            double zetaR = _springIsExpanding ? 0.92 : 0.96;

            const double maxSubStep = 0.004;
            int steps = Math.Max(1, (int)Math.Ceiling(dt / maxSubStep));
            double h = dt / steps;

            for (int i = 0; i < steps; i++)
            {
                StepSpring(ref _animWidth, ref _velWidth, _targetWidth, omegaW, zetaW, h);
                StepSpring(ref _animHeight, ref _velHeight, _targetHeight, omegaH, zetaH, h);
                StepSpring(ref _animRadius, ref _velRadius, _targetRadius, omegaR, zetaR, h);
            }

            ApplyBorderGeometry(_animWidth, _animHeight, _animRadius);

            bool settled =
                Math.Abs(_targetWidth - _animWidth) < 0.12 && Math.Abs(_velWidth) < 1.2 &&
                Math.Abs(_targetHeight - _animHeight) < 0.12 && Math.Abs(_velHeight) < 1.2 &&
                Math.Abs(_targetRadius - _animRadius) < 0.10;

            if (settled)
            {
                _animWidth = _targetWidth;
                _animHeight = _targetHeight;
                _animRadius = _targetRadius;
                _velWidth = _velHeight = _velRadius = 0;
                ApplyBorderGeometry(_animWidth, _animHeight, _animRadius);
                StopSpringLoop();
            }
        }

        private static void StepSpring(ref double value, ref double velocity, double target, double omega, double zeta, double dt)
        {
            double accel = (omega * omega * (target - value)) - (2.0 * zeta * omega * velocity);
            velocity += accel * dt;
            value += velocity * dt;
        }

        private void ApplyLayerVisibilityImmediate(IslandVisualState state)
        {
            CollapsedView.BeginAnimation(OpacityProperty, null);
            CollapsedScaleTransform.BeginAnimation(ScaleTransform.ScaleXProperty, null);
            CollapsedScaleTransform.BeginAnimation(ScaleTransform.ScaleYProperty, null);
            CollapsedView.Opacity = state == IslandVisualState.Collapsed ? 1 : 0;
            CollapsedScaleTransform.ScaleX = 1;
            CollapsedScaleTransform.ScaleY = 1;
            CollapsedView.Visibility = state == IslandVisualState.Collapsed ? Visibility.Visible : Visibility.Collapsed;

            NotificationBannerView.BeginAnimation(OpacityProperty, null);
            NotifScaleTransform.BeginAnimation(ScaleTransform.ScaleXProperty, null);
            NotifScaleTransform.BeginAnimation(ScaleTransform.ScaleYProperty, null);
            NotificationBannerView.Opacity = state == IslandVisualState.NotificationPeek ? 1 : 0;
            NotifScaleTransform.ScaleX = 1;
            NotifScaleTransform.ScaleY = 1;
            NotificationBannerView.Visibility = state == IslandVisualState.NotificationPeek ? Visibility.Visible : Visibility.Collapsed;

            SystemOsdView.BeginAnimation(OpacityProperty, null);
            OsdScaleTransform.BeginAnimation(ScaleTransform.ScaleXProperty, null);
            OsdScaleTransform.BeginAnimation(ScaleTransform.ScaleYProperty, null);
            SystemOsdView.Opacity = state == IslandVisualState.SystemOsdPeek ? 1 : 0;
            OsdScaleTransform.ScaleX = 1;
            OsdScaleTransform.ScaleY = 1;
            SystemOsdView.Visibility = state == IslandVisualState.SystemOsdPeek ? Visibility.Visible : Visibility.Collapsed;

            ExpandedView.BeginAnimation(OpacityProperty, null);
            ExpandedScaleTransform.BeginAnimation(ScaleTransform.ScaleXProperty, null);
            ExpandedScaleTransform.BeginAnimation(ScaleTransform.ScaleYProperty, null);
            ExpandedView.Opacity = state == IslandVisualState.Expanded ? 1 : 0;
            ExpandedScaleTransform.ScaleX = 1;
            ExpandedScaleTransform.ScaleY = 1;
            ExpandedView.Visibility = state == IslandVisualState.Expanded ? Visibility.Visible : Visibility.Collapsed;
        }

        private void AnimateLayer(
            UIElement element,
            ScaleTransform scaleTransform,
            bool show,
            IslandVisualState expectedState,
            Duration fadeInDuration,
            Duration fadeOutDuration,
            IEasingFunction easing,
            int delayMs)
        {
            if (show)
            {
                if (element.Visibility != Visibility.Visible)
                {
                    element.Opacity = 0;
                    scaleTransform.ScaleX = 0.88;
                    scaleTransform.ScaleY = 0.86;
                    element.Visibility = Visibility.Visible;
                }

                var beginTime = TimeSpan.FromMilliseconds(delayMs);
                var opAnim = new DoubleAnimation(1, fadeInDuration) { BeginTime = beginTime, EasingFunction = easing };
                var sxAnim = new DoubleAnimation(1.0, fadeInDuration) { BeginTime = beginTime, EasingFunction = easing };
                var syAnim = new DoubleAnimation(1.0, fadeInDuration) { BeginTime = beginTime, EasingFunction = easing };

                Timeline.SetDesiredFrameRate(opAnim, 120);
                Timeline.SetDesiredFrameRate(sxAnim, 120);
                Timeline.SetDesiredFrameRate(syAnim, 120);

                element.BeginAnimation(OpacityProperty, opAnim);
                scaleTransform.BeginAnimation(ScaleTransform.ScaleXProperty, sxAnim);
                scaleTransform.BeginAnimation(ScaleTransform.ScaleYProperty, syAnim);
            }
            else
            {
                if (element.Visibility != Visibility.Visible) return;

                var opAnim = new DoubleAnimation(0, fadeOutDuration) { EasingFunction = easing };
                var sxAnim = new DoubleAnimation(0.90, fadeOutDuration) { EasingFunction = easing };
                var syAnim = new DoubleAnimation(0.88, fadeOutDuration) { EasingFunction = easing };

                Timeline.SetDesiredFrameRate(opAnim, 120);
                Timeline.SetDesiredFrameRate(sxAnim, 120);
                Timeline.SetDesiredFrameRate(syAnim, 120);

                opAnim.Completed += (_, _) =>
                {
                    if (_visualState != expectedState)
                    {
                        element.Visibility = Visibility.Collapsed;
                    }
                };

                element.BeginAnimation(OpacityProperty, opAnim);
                scaleTransform.BeginAnimation(ScaleTransform.ScaleXProperty, sxAnim);
                scaleTransform.BeginAnimation(ScaleTransform.ScaleYProperty, syAnim);
            }
        }

        private void FadeOutAllContentLayers()
        {
            var fadeOut = TimeSpan.FromMilliseconds(85);
            var easing = new CubicEase { EasingMode = EasingMode.EaseOut };

            FadeOutSingleLayer(CollapsedView, CollapsedScaleTransform, fadeOut, easing);
            FadeOutSingleLayer(NotificationBannerView, NotifScaleTransform, fadeOut, easing);
            FadeOutSingleLayer(SystemOsdView, OsdScaleTransform, fadeOut, easing);
            FadeOutSingleLayer(ExpandedView, ExpandedScaleTransform, fadeOut, easing);
        }

        private void FadeOutSingleLayer(UIElement element, ScaleTransform scaleTransform, Duration fadeOut, IEasingFunction easing)
        {
            if (element.Visibility != Visibility.Visible)
            {
                return;
            }

            var opAnim = new DoubleAnimation(0, fadeOut) { EasingFunction = easing };
            var sxAnim = new DoubleAnimation(0.86, fadeOut) { EasingFunction = easing };
            var syAnim = new DoubleAnimation(0.84, fadeOut) { EasingFunction = easing };
            Timeline.SetDesiredFrameRate(opAnim, 120);
            Timeline.SetDesiredFrameRate(sxAnim, 120);
            Timeline.SetDesiredFrameRate(syAnim, 120);

            opAnim.Completed += (_, _) =>
            {
                if (_isAutoHidden)
                {
                    element.Visibility = Visibility.Collapsed;
                }
            };

            element.BeginAnimation(OpacityProperty, opAnim);
            scaleTransform.BeginAnimation(ScaleTransform.ScaleXProperty, sxAnim);
            scaleTransform.BeginAnimation(ScaleTransform.ScaleYProperty, syAnim);
        }

        private void IslandBorder_MouseEnter(object sender, MouseEventArgs e)
        {
            if (_isAutoHidden) return;
            _collapseDelayTimer.Stop();

            if (_visualState == IslandVisualState.NotificationPeek)
            {
                // Pause auto-dismiss while user reads or clicks the notification banner
                _notificationPopupTimer.Stop();
                return;
            }

            if (_visualState == IslandVisualState.SystemOsdPeek)
            {
                // Pause auto-dismiss while user drags or scrolls the Volume/Brightness bar
                _systemOsdTimer.Stop();
                return;
            }

            _notificationPopupTimer.Stop();
            _systemOsdTimer.Stop();
            TransitionToState(IslandVisualState.Expanded);
        }

        private void IslandBorder_MouseLeave(object sender, MouseEventArgs e)
        {
            if (_visualState == IslandVisualState.NotificationPeek)
            {
                _notificationPopupTimer.Stop();
                _notificationPopupTimer.Interval = TimeSpan.FromMilliseconds(Math.Min(1800, _settings.NotificationPopupDurationMs));
                _notificationPopupTimer.Start();
                return;
            }

            if (_visualState == IslandVisualState.SystemOsdPeek)
            {
                if (_isDraggingOsdSlider) return;
                _systemOsdTimer.Stop();
                _systemOsdTimer.Interval = TimeSpan.FromMilliseconds(850);
                _systemOsdTimer.Start();
                return;
            }

            if (IsPinned || _isBrowsingShelfFiles) return;
            _collapseDelayTimer.Stop();
            _collapseDelayTimer.Start();
        }

        private void CollapseDelayTimer_Tick(object? sender, EventArgs e)
        {
            _collapseDelayTimer.Stop();
            if (IsPinned || _isBrowsingShelfFiles || IslandBorder.IsMouseOver || Win32Helper.IsCursorOverElement(IslandBorder) || IslandBorder.ContextMenu?.IsOpen == true)
            {
                return;
            }
            TransitionToState(IslandVisualState.Collapsed);
            EvaluateAutoVisibility();
        }

        private void IslandBorder_PreviewMouseLeftButtonUp(object sender, MouseButtonEventArgs e)
        {
            if (IsPinned || _isBrowsingShelfFiles || _visualState == IslandVisualState.Collapsed) return;
            if (!IslandBorder.IsMouseOver && IslandBorder.ContextMenu?.IsOpen != true)
            {
                _collapseDelayTimer.Stop();
                _collapseDelayTimer.Start();
            }
        }

        private void IslandContextMenu_Closed(object sender, RoutedEventArgs e)
        {
            if (IsPinned || _isBrowsingShelfFiles || _visualState == IslandVisualState.Collapsed) return;
            if (!IslandBorder.IsMouseOver)
            {
                _collapseDelayTimer.Stop();
                _collapseDelayTimer.Start();
            }
        }

        private void IslandBorder_MouseLeftButtonDown(object sender, MouseButtonEventArgs e)
        {
            if (_visualState == IslandVisualState.Collapsed)
            {
                TransitionToState(IslandVisualState.Expanded);
            }
        }

        private void NotificationBanner_Click(object sender, MouseButtonEventArgs e)
        {
            _notificationPopupTimer.Stop();
            _notificationService.MarkAllAsRead();
            _manualForceVisible = true;
            SetAutoHidden(false);

            if (_settings.EnableNotificationsModule)
            {
                NavigateToTab("TabNotifications");
                TransitionToState(IslandVisualState.Expanded);
            }
            else
            {
                OpenSettings("Features");
            }
        }

        private void DismissNotifBanner_Click(object sender, RoutedEventArgs e)
        {
            e.Handled = true;
            _notificationPopupTimer.Stop();
            _topEdgeHoldUntilUtc = DateTime.MinValue;
            TransitionToState(IslandVisualState.Collapsed);
            EvaluateAutoVisibility();
        }

        #region Smart Auto-Hide Visibility & Global Hotkey
        private void EvaluateAutoVisibility()
        {
            if (_isClosed || !IsLoaded) return;

            if (_settings.VisibilityMode == NotchVisibilityMode.AlwaysVisible)
            {
                _idleSinceUtc = DateTime.MinValue;
                _topBarDodgeEnterSinceUtc = DateTime.MinValue;
                _topBarDodgeExitSinceUtc = DateTime.MinValue;
                _fullscreenTopDwellStartUtc = DateTime.MinValue;
                SetAutoHidden(false, isFullscreen: false);
                return;
            }

            var now = DateTime.UtcNow;
            var obstruction = Win32Helper.GetPrimaryWindowObstructionState(
                this,
                notchBandHalfWidthDip: Math.Max(85, _animWidth / 2.0 + 10),
                topHeaderBandDip: _isAutoHidden ? 52.0 : 44.0);
            string fgApp = !string.IsNullOrEmpty(obstruction.ActiveProcessName)
                ? obstruction.ActiveProcessName
                : Win32Helper.GetForegroundUserAppProcessName(this);
            if (!string.IsNullOrWhiteSpace(fgApp))
            {
                _lastExternalProcessName = fgApp;
            }

            bool isEffectivelyFullscreen = obstruction.IsFullscreen &&
                (obstruction.IsExclusiveFullscreen ||
                 (_settings.HideInFullscreenApps && !_settings.IsAppAutoHideExcluded(obstruction.ActiveProcessName)));

            bool cursorInTrigger = Win32Helper.IsCursorInTopCenterTriggerZone(
                this,
                halfWidthDip: _isAutoHidden
                    ? (isEffectivelyFullscreen ? 58.0 : 64.0)
                    : Math.Max(90, _animWidth / 2.0 + 10),
                triggerHeightDip: isEffectivelyFullscreen ? 2.5 : (_isAutoHidden ? 9.0 : 6.0));

            // Prevent accidental wakeups in fullscreen unless user lingers intentionally at the very top edge (220ms)
            bool fullscreenDwellTriggered = false;
            if (isEffectivelyFullscreen && cursorInTrigger)
            {
                if (_fullscreenTopDwellStartUtc == DateTime.MinValue)
                {
                    _fullscreenTopDwellStartUtc = now;
                }
                fullscreenDwellTriggered = (now - _fullscreenTopDwellStartUtc).TotalMilliseconds >= 220;
            }
            else
            {
                _fullscreenTopDwellStartUtc = DateTime.MinValue;
            }

            if ((!isEffectivelyFullscreen && cursorInTrigger) || fullscreenDwellTriggered)
            {
                _topEdgeHoldUntilUtc = now.AddMilliseconds(850);
                if (fullscreenDwellTriggered)
                {
                    _manualForceVisible = true;
                }

                bool wasHiddenOrCollapsed = _isAutoHidden || _visualState == IslandVisualState.Collapsed;
                SetAutoHidden(false, isEffectivelyFullscreen, deferStateTransition: wasHiddenOrCollapsed);
                if (wasHiddenOrCollapsed)
                {
                    TransitionToState(IslandVisualState.Expanded);
                }
                _idleSinceUtc = DateTime.MinValue;
                return;
            }

            bool cursorInNotch = !_isAutoHidden && (IslandBorder.IsMouseOver || Win32Helper.IsCursorOverElement(IslandBorder));
            bool shouldHide = ComputeAutoVisibilityDecision(obstruction, now, cursorInNotch);
            SetAutoHidden(shouldHide, isEffectivelyFullscreen);
        }

        public bool ComputeAutoVisibilityDecision(WindowObstructionState obstruction, DateTime nowUtc, bool cursorInNotch = false)
        {
            if (_settings.VisibilityMode == NotchVisibilityMode.AlwaysVisible)
            {
                _idleSinceUtc = DateTime.MinValue;
                _topBarDodgeEnterSinceUtc = DateTime.MinValue;
                _topBarDodgeExitSinceUtc = DateTime.MinValue;
                return false;
            }

            bool isInteracting =
                _visualState == IslandVisualState.Expanded ||
                IsPinned ||
                _isBrowsingShelfFiles ||
                _isDraggingOsdSlider ||
                IslandBorder.ContextMenu?.IsOpen == true ||
                cursorInNotch ||
                nowUtc < _topEdgeHoldUntilUtc;

            bool isNotifPeek = _visualState == IslandVisualState.NotificationPeek;
            bool isOsdPeek = _visualState == IslandVisualState.SystemOsdPeek;
            bool hasLiveActivity =
                _settings.KeepMiniOnMediaOrTimer &&
                ((_settings.ShowMediaInCollapsedPill && _mediaService.CurrentState.HasSession && _mediaService.CurrentState.IsPlaying) ||
                 _hasActiveTimer);

            string activeProc = obstruction.ActiveProcessName ?? string.Empty;
            bool appExcluded = !string.IsNullOrEmpty(activeProc) && _settings.IsAppAutoHideExcluded(activeProc);
            bool appForced = !string.IsNullOrEmpty(activeProc) && _settings.IsAppAutoHideForced(activeProc);

            bool shouldHideFullscreen = obstruction.IsFullscreen &&
                (obstruction.IsExclusiveFullscreen ||
                 appForced ||
                 (_settings.HideInFullscreenApps && !appExcluded));

            if (shouldHideFullscreen && !_manualForceVisible && !isInteracting)
            {
                _idleSinceUtc = DateTime.MinValue;
                _topBarDodgeEnterSinceUtc = DateTime.MinValue;
                _topBarDodgeExitSinceUtc = DateTime.MinValue;
                return !((isNotifPeek && _settings.ShowNotificationsInFullscreen) || isOsdPeek);
            }

            if (isInteracting || isNotifPeek || isOsdPeek)
            {
                _idleSinceUtc = DateTime.MinValue;
                _topBarDodgeEnterSinceUtc = DateTime.MinValue;
                _topBarDodgeExitSinceUtc = DateTime.MinValue;
                return false;
            }

            if (appForced && (obstruction.IsMaximizedOrCoveringTopCenter || obstruction.IsFullscreen))
            {
                _topBarDodgeEnterSinceUtc = DateTime.MinValue;
                _topBarDodgeExitSinceUtc = DateTime.MinValue;
                if (_idleSinceUtc == DateTime.MinValue)
                {
                    _idleSinceUtc = nowUtc;
                }
                return (nowUtc - _idleSinceUtc).TotalMilliseconds >= Math.Min(260, _settings.AutoHideIdleDelayMs);
            }

            if (_settings.VisibilityMode == NotchVisibilityMode.HideFullscreenOnly)
            {
                _idleSinceUtc = DateTime.MinValue;
                _topBarDodgeEnterSinceUtc = DateTime.MinValue;
                _topBarDodgeExitSinceUtc = DateTime.MinValue;
                return false;
            }

            if (_settings.VisibilityMode == NotchVisibilityMode.SmartAutoHide)
            {
                if (appExcluded || !obstruction.IsMaximizedOrCoveringTopCenter)
                {
                    _idleSinceUtc = DateTime.MinValue;
                    _topBarDodgeEnterSinceUtc = DateTime.MinValue;
                    _topBarDodgeExitSinceUtc = DateTime.MinValue;
                    return false;
                }

                // Option 1: Smart Top-Bar Cursor Dodge (stays visible in maximized editor/browser content,
                // folds smoothly to curved bezel when cursor moves into the top tab / titlebar strip)
                if (_settings.AutoDodgeMaximizedTopBar)
                {
                    if (obstruction.IsCursorInTopHeaderBand)
                    {
                        _topBarDodgeExitSinceUtc = DateTime.MinValue;
                        if (_isAutoHidden)
                        {
                            return true;
                        }

                        if (_topBarDodgeEnterSinceUtc == DateTime.MinValue)
                        {
                            _topBarDodgeEnterSinceUtc = nowUtc;
                        }
                        if ((nowUtc - _topBarDodgeEnterSinceUtc).TotalMilliseconds >= 80)
                        {
                            return true;
                        }
                    }
                    else
                    {
                        _topBarDodgeEnterSinceUtc = DateTime.MinValue;
                        if (_isAutoHidden && (!_settings.HideInMaximizedApps || hasLiveActivity))
                        {
                            if (_topBarDodgeExitSinceUtc == DateTime.MinValue)
                            {
                                _topBarDodgeExitSinceUtc = nowUtc;
                            }
                            if ((nowUtc - _topBarDodgeExitSinceUtc).TotalMilliseconds < 260)
                            {
                                return true;
                            }
                        }
                        else
                        {
                            _topBarDodgeExitSinceUtc = DateTime.MinValue;
                        }
                    }
                }
                else
                {
                    _topBarDodgeEnterSinceUtc = DateTime.MinValue;
                    _topBarDodgeExitSinceUtc = DateTime.MinValue;
                }

                if (!_settings.HideInMaximizedApps || hasLiveActivity)
                {
                    _idleSinceUtc = DateTime.MinValue;
                    return false;
                }

                if (_idleSinceUtc == DateTime.MinValue)
                {
                    _idleSinceUtc = nowUtc;
                }

                double elapsedMs = (nowUtc - _idleSinceUtc).TotalMilliseconds;
                int requiredMs = Math.Min(260, _settings.AutoHideIdleDelayMs);
                return elapsedMs >= requiredMs;
            }

            // TriggerOnly mode: hide everywhere once idle
            if (_idleSinceUtc == DateTime.MinValue)
            {
                _idleSinceUtc = nowUtc;
            }

            double idleElapsedMs = (nowUtc - _idleSinceUtc).TotalMilliseconds;
            int triggerDelayMs = obstruction.IsMaximizedOrCoveringTopCenter
                ? Math.Min(260, _settings.AutoHideIdleDelayMs)
                : _settings.AutoHideIdleDelayMs;
            return idleElapsedMs >= triggerDelayMs;
        }

        public (bool MorphToLens, bool CompletelyHidden, double Width, double Height, double Radius) GetAutoHideVisualTarget(bool isFullscreen)
        {
            if (isFullscreen || !_settings.ShowAutoHideTopLine)
            {
                return (MorphToLens: false, CompletelyHidden: true, Width: HiddenLensWidth, Height: HiddenLensHeight, Radius: HiddenLensRadius);
            }

            return (MorphToLens: true, CompletelyHidden: false, Width: HiddenLensWidth, Height: HiddenLensHeight, Radius: HiddenLensRadius);
        }

        private void SetAutoHidden(bool hidden, bool isFullscreen = false, bool deferStateTransition = false)
        {
            if (_isAutoHidden == hidden)
            {
                if (hidden)
                {
                    _isAutoHideFullscreen = isFullscreen;
                    AnimateAutoVisibility(show: false, isFullscreen: isFullscreen, deferStateTransition: false);
                }
                return;
            }

            _isAutoHidden = hidden;
            _isAutoHideFullscreen = isFullscreen;

            if (!hidden)
            {
                Win32Helper.SetWindowClickThrough(this, false);
                IslandBorder.IsHitTestVisible = true;
                AnimateAutoVisibility(show: true, isFullscreen: isFullscreen, deferStateTransition: deferStateTransition);
            }
            else
            {
                if (_visualState == IslandVisualState.Expanded && !IsPinned)
                {
                    _visualState = IslandVisualState.Collapsed;
                    _manualForceVisible = false;
                }
                Win32Helper.SetWindowClickThrough(this, true);
                IslandBorder.IsHitTestVisible = false;
                AnimateAutoVisibility(show: false, isFullscreen: isFullscreen, deferStateTransition: false);
            }
        }

        private bool _lastAutoHideShowState = true;
        private bool _lastAutoHideLineSetting;
        private bool _lastAutoHideFsState;

        private void UpdateAutoHideIndicatorDots()
        {
            bool mediaPlaying = _mediaService.CurrentState.HasSession && _mediaService.CurrentState.IsPlaying;
            bool timerActive = _hasActiveTimer;
            bool hasUnreadNotifs = _settings.EnableNotificationsModule && _notificationService.UnreadCount > 0;

            AutoHideMediaDot.Visibility = mediaPlaying ? Visibility.Visible : Visibility.Collapsed;
            AutoHideTimerDot.Visibility = timerActive ? Visibility.Visible : Visibility.Collapsed;
            AutoHideNotifDot.Visibility = hasUnreadNotifs ? Visibility.Visible : Visibility.Collapsed;

            AutoHideTimerDot.Background = _wasTimerFinished
                ? new SolidColorBrush(Color.FromRgb(0xF8, 0x71, 0x71))
                : new SolidColorBrush(Color.FromRgb(0xFB, 0xBF, 0x24));

            AutoHideLensRim.Stroke = hasUnreadNotifs
                ? new SolidColorBrush(Color.FromArgb(0xA8, 0x60, 0xA5, 0xFA))
                : new SolidColorBrush(Color.FromArgb(0x34, 0xFF, 0xFF, 0xFF));
        }

        private void AnimateAutoVisibility(bool show, bool isFullscreen, bool deferStateTransition)
        {
            if (!show && !_lastAutoHideShowState &&
                _lastAutoHideLineSetting == _settings.ShowAutoHideTopLine &&
                _lastAutoHideFsState == isFullscreen)
            {
                if (!isFullscreen && _settings.ShowAutoHideTopLine)
                {
                    UpdateAutoHideIndicatorDots();
                }
                return;
            }

            _lastAutoHideShowState = show;
            _lastAutoHideLineSetting = _settings.ShowAutoHideTopLine;
            _lastAutoHideFsState = isFullscreen;

            if (show)
            {
                var easing = new CubicEase { EasingMode = EasingMode.EaseOut };

                if (_isUsingCurvedLens)
                {
                    IslandBorder.BeginAnimation(OpacityProperty, null);
                    IslandBorder.Opacity = 1.0;
                    VisibilityTranslateTransform.BeginAnimation(TranslateTransform.YProperty, null);
                    VisibilityTranslateTransform.Y = 0;

                    ApplyBorderGeometry(_animWidth, _animHeight, _animRadius);
                }
                else
                {
                    var opAnim = new DoubleAnimation(1.0, TimeSpan.FromMilliseconds(170)) { EasingFunction = easing };
                    var yAnim = new DoubleAnimation(0.0, TimeSpan.FromMilliseconds(170)) { EasingFunction = easing };
                    Timeline.SetDesiredFrameRate(opAnim, 120);
                    Timeline.SetDesiredFrameRate(yAnim, 120);
                    IslandBorder.BeginAnimation(OpacityProperty, opAnim);
                    VisibilityTranslateTransform.BeginAnimation(TranslateTransform.YProperty, yAnim);
                }

                if (!deferStateTransition)
                {
                    TransitionToState(_visualState, animate: true);
                }
            }
            else
            {
                var morphTarget = GetAutoHideVisualTarget(isFullscreen);
                FadeOutAllContentLayers();

                if (morphTarget.MorphToLens)
                {
                    _isUsingCurvedLens = true;
                    UpdateAutoHideIndicatorDots();

                    IslandBorder.BeginAnimation(OpacityProperty, null);
                    IslandBorder.Opacity = 1.0;
                    VisibilityTranslateTransform.BeginAnimation(TranslateTransform.YProperty, null);
                    VisibilityTranslateTransform.Y = 0;

                    ApplyBorderGeometry(_animWidth, _animHeight, _animRadius);
                    StartSpringTo(morphTarget.Width, morphTarget.Height, morphTarget.Radius, isExpanding: false);
                }
                else
                {
                    _isUsingCurvedLens = false;
                    ApplyBorderGeometry(_animWidth, _animHeight, _animRadius);

                    var hideEase = new CubicEase { EasingMode = EasingMode.EaseInOut };
                    double targetY = -(_settings.DisplayMode == NotchDisplayMode.AttachedNotch ? 18.0 : 16.0);
                    var opAnim = new DoubleAnimation(0.0, TimeSpan.FromMilliseconds(140)) { EasingFunction = hideEase };
                    var yAnim = new DoubleAnimation(targetY, TimeSpan.FromMilliseconds(150)) { EasingFunction = hideEase };
                    Timeline.SetDesiredFrameRate(opAnim, 120);
                    Timeline.SetDesiredFrameRate(yAnim, 120);
                    IslandBorder.BeginAnimation(OpacityProperty, opAnim);
                    VisibilityTranslateTransform.BeginAnimation(TranslateTransform.YProperty, yAnim);
                    StartSpringTo(morphTarget.Width, morphTarget.Height, morphTarget.Radius, isExpanding: false);
                }
            }
        }

        private void ApplyGlobalHotkey()
        {
            UnregisterGlobalHotkey();
            var hwnd = new System.Windows.Interop.WindowInteropHelper(this).Handle;
            if (hwnd == IntPtr.Zero) return;

            uint modifiers;
            uint vk;
            switch (_settings.GlobalHotkeyPreset)
            {
                case "None":
                    return;
                case "CtrlShiftSpace":
                    modifiers = Win32Helper.MOD_CONTROL | Win32Helper.MOD_SHIFT | Win32Helper.MOD_NOREPEAT;
                    vk = 0x20; // VK_SPACE
                    break;
                case "AltOem3":
                    modifiers = Win32Helper.MOD_ALT | Win32Helper.MOD_NOREPEAT;
                    vk = 0xC0; // VK_OEM_3 (`)
                    break;
                default: // "CtrlAltN"
                    modifiers = Win32Helper.MOD_CONTROL | Win32Helper.MOD_ALT | Win32Helper.MOD_NOREPEAT;
                    vk = 0x4E; // VK_N
                    break;
            }

            _hotkeyRegistered = Win32Helper.RegisterHotKey(hwnd, GlobalHotkeyId, modifiers, vk);
        }

        private void UnregisterGlobalHotkey()
        {
            if (!_hotkeyRegistered) return;
            var hwnd = new System.Windows.Interop.WindowInteropHelper(this).Handle;
            if (hwnd != IntPtr.Zero)
            {
                Win32Helper.UnregisterHotKey(hwnd, GlobalHotkeyId);
            }
            _hotkeyRegistered = false;
        }

        private IntPtr WndProc(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam, ref bool handled)
        {
            if (msg == Win32Helper.WM_HOTKEY && wParam.ToInt32() == GlobalHotkeyId)
            {
                ToggleExpandFromTray();
                handled = true;
            }
            return IntPtr.Zero;
        }
        #endregion

        private void IslandBorder_PreviewDragEnter(object sender, DragEventArgs e)
        {
            if (_settings.EnableShelfModule && FileShelfView.HasSupportedDropData(e.Data))
            {
                _collapseDelayTimer.Stop();
                _notificationPopupTimer.Stop();
                _fileShelfView.SetDropHighlightState(true);

                if (_settings.AutoExpandOnFileDrop)
                {
                    NavigateToTab("TabShelf");
                    TransitionToState(IslandVisualState.Expanded);
                }

                e.Effects = DragDropEffects.Copy;
                e.Handled = true;
            }
        }

        private void IslandBorder_PreviewDragOver(object sender, DragEventArgs e)
        {
            if (_settings.EnableShelfModule && FileShelfView.HasSupportedDropData(e.Data))
            {
                _collapseDelayTimer.Stop();
                _fileShelfView.SetDropHighlightState(true);
                e.Effects = DragDropEffects.Copy;
                e.Handled = true;
            }
        }

        private void IslandBorder_PreviewDragLeave(object sender, DragEventArgs e)
        {
            if (Win32Helper.IsCursorOverElement(IslandBorder))
            {
                return;
            }

            _fileShelfView.SetDropHighlightState(false);
            if (!IsPinned && !_isBrowsingShelfFiles && !IslandBorder.IsMouseOver && _visualState == IslandVisualState.Expanded)
            {
                _collapseDelayTimer.Stop();
                _collapseDelayTimer.Start();
            }
        }

        private void MainWindow_PreviewKeyDown(object sender, KeyEventArgs e)
        {
            if (_currentTabKey == "TabShelf" &&
                _settings.EnableShelfModule &&
                e.Key == Key.V &&
                (Keyboard.Modifiers & ModifierKeys.Control) == ModifierKeys.Control &&
                Keyboard.FocusedElement is not System.Windows.Controls.Primitives.TextBoxBase)
            {
                if (_fileShelfView.PasteFromClipboard())
                {
                    e.Handled = true;
                }
            }
        }

        private void IslandBorder_PreviewDrop(object sender, DragEventArgs e)
        {
            _fileShelfView.SetDropHighlightState(false);

            if (_settings.EnableShelfModule && FileShelfView.TryExtractDropPaths(e.Data, out var files))
            {
                _fileShelfView.AddPaths(files);
                NavigateToTab("TabShelf");
                TransitionToState(IslandVisualState.Expanded);
                e.Handled = true;
            }
        }

        private void PinButton_Click(object sender, RoutedEventArgs e) => TogglePin();
        private void ContextPin_Click(object sender, RoutedEventArgs e) => TogglePin();
        private void ContextMode_Click(object sender, RoutedEventArgs e) => ToggleDisplayMode();

        private void IslandContextMenu_Opened(object sender, RoutedEventArgs e)
        {
            string currentFg = Win32Helper.GetForegroundUserAppProcessName(this);
            if (!string.IsNullOrWhiteSpace(currentFg))
            {
                _lastExternalProcessName = currentFg;
            }

            if (string.IsNullOrWhiteSpace(_lastExternalProcessName))
            {
                ContextAppRuleSep.Visibility = Visibility.Collapsed;
                ContextKeepVisibleAppMenu.Visibility = Visibility.Collapsed;
                ContextForceHideAppMenu.Visibility = Visibility.Collapsed;
                return;
            }

            string app = _lastExternalProcessName;
            ContextAppRuleSep.Visibility = Visibility.Visible;
            ContextKeepVisibleAppMenu.Visibility = Visibility.Visible;
            ContextForceHideAppMenu.Visibility = Visibility.Visible;

            ContextKeepVisibleAppMenu.Tag = app;
            ContextKeepVisibleAppMenu.Header = $"Jangan sembunyikan di \"{app}\"";
            ContextKeepVisibleAppMenu.IsChecked = _settings.IsAppAutoHideExcluded(app);

            ContextForceHideAppMenu.Tag = app;
            ContextForceHideAppMenu.Header = $"Selalu sembunyikan di \"{app}\"";
            ContextForceHideAppMenu.IsChecked = _settings.IsAppAutoHideForced(app);
        }

        private void ContextKeepVisibleApp_Click(object sender, RoutedEventArgs e)
        {
            if (sender is not MenuItem item || item.Tag is not string app || string.IsNullOrWhiteSpace(app)) return;
            bool next = !_settings.IsAppAutoHideExcluded(app);
            _settings.SetAppAutoHideRule(app, next ? "exclude" : "default");
            _settings.Save();
            _settingsWindow?.RefreshAutoHideRuleControls();
            EvaluateAutoVisibility();
        }

        private void ContextForceHideApp_Click(object sender, RoutedEventArgs e)
        {
            if (sender is not MenuItem item || item.Tag is not string app || string.IsNullOrWhiteSpace(app)) return;
            bool next = !_settings.IsAppAutoHideForced(app);
            _settings.SetAppAutoHideRule(app, next ? "force" : "default");
            _settings.Save();
            _settingsWindow?.RefreshAutoHideRuleControls();
            EvaluateAutoVisibility();
        }

        private void ContextSettings_Click(object sender, RoutedEventArgs e) => OpenSettings("General");
        private void ContextExit_Click(object sender, RoutedEventArgs e) => Application.Current.Shutdown();

        public void ToggleAutoHideMode()
        {
            _settings.VisibilityMode = _settings.VisibilityMode == NotchVisibilityMode.AlwaysVisible
                ? NotchVisibilityMode.SmartAutoHide
                : NotchVisibilityMode.AlwaysVisible;

            _settings.Save();
            NotifyStateChanged();
            EvaluateAutoVisibility();
        }

        private void NotifyStateChanged()
        {
            StateChangedCustom?.Invoke(
                IsPinned,
                _settings.DisplayMode == NotchDisplayMode.AttachedNotch,
                _settings.VisibilityMode != NotchVisibilityMode.AlwaysVisible);
        }
    }
}
