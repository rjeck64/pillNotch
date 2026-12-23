#include "ui/NotchWindow.hpp"
#include "core/JsonLite.hpp"

#include <dbt.h>
#include <dwmapi.h>
#include <mmsystem.h>
#include <shellapi.h>
extern "C" {
#include <hidsdi.h>
}
#include <algorithm>
#include <cmath>
#include <memory>

namespace pn {

namespace {

constexpr UINT_PTR kTimerVisibility = 2;
constexpr UINT_PTR kTimerCollapseDelay = 3;
constexpr UINT_PTR kTimerMascot = 4;
constexpr UINT_PTR kTimerBlinkAnim = 5;
constexpr UINT_PTR kTimerTrimMem = 6;
constexpr UINT_PTR kTimerEqualizer = 7;
constexpr UINT_PTR kTimerPlaybackProgress = 8;
constexpr UINT_PTR kTimerCountdown = 9;
constexpr UINT_PTR kTimerNotifPeekTimeout = 10;
constexpr UINT_PTR kTimerOsdPeekTimeout = 11;
constexpr UINT_PTR kTimerNotesAutoSave = 12;

constexpr UINT kWmMediaChanged = WM_APP + 101;
constexpr UINT kWmLyricsChanged = WM_APP + 102;
constexpr UINT kWmHardwareUpdated = WM_APP + 103;
constexpr UINT kWmNotifListChanged = WM_APP + 104;
constexpr UINT kWmNotifPopup = WM_APP + 105;
constexpr UINT kWmOsdEvent = WM_APP + 106;
constexpr UINT kWmDevicesUpdated = WM_APP + 107;
constexpr UINT kWmDeviceOsd = WM_APP + 108;
constexpr UINT kWmAnimTick = WM_APP + 109;

constexpr int kGlobalHotkeyId = 9001;

constexpr double kHiddenLensWidth = 116.0;
constexpr double kHiddenLensHeight = 8.5;
constexpr double kHiddenLensRadius = 11.0;
constexpr double kDockExtraHeight = 22.0;

} // namespace

NotchWindow::NotchWindow(NotchSettings& settings) : _settings(settings) {
    QueryPerformanceFrequency(&_qpcFreq);
    _isPinned = _settings.startPinned;
    _cpuHistory.assign(24, 0.0);
    _ramHistory.assign(24, 0.0);
    ApplySettings();
}

NotchWindow::~NotchWindow() {
    Destroy();
}

bool NotchWindow::Create(HINSTANCE hInstance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProcStatic;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"PillNotchOverlayWindow";
    RegisterClassExW(&wc);

    _screen = ResolveTargetScreenBounds();
    ComputeFullWindowDims(_winW, _winH);

    int pxW = static_cast<int>(std::ceil(_winW * _screen.scaleX));
    int pxH = static_cast<int>(std::ceil(_winH * _screen.scaleY));
    int pxX = _screen.left + (_screen.width - pxW) / 2;
    int pxY = _screen.top;

    _hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        wc.lpszClassName,
        L"PillNotch",
        WS_POPUP,
        pxX, pxY, pxW, pxH,
        nullptr, nullptr, hInstance, this);

    if (!_hwnd) return false;
    if (!_d2d.Initialize()) return false;
    if (!_d2d.ResizeSurface(pxW, pxH, _screen.scaleX)) return false;

    _clockFmt = _d2d.CreateTextFormat(L"Segoe UI", 9.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    _tabLabelFmt = _d2d.CreateTextFormat(L"Segoe UI", 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    _titleFmt = _d2d.CreateTextFormat(L"Segoe UI", 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    _subFmt = _d2d.CreateTextFormat(L"Segoe UI", 9.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
    _smallLeftFmt = _d2d.CreateTextFormat(L"Segoe UI", 9.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    _smallBoldLeftFmt = _d2d.CreateTextFormat(L"Segoe UI", 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    _smallRightFmt = _d2d.CreateTextFormat(L"Segoe UI", 9.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING);
    _bigDigitalFmt = _d2d.CreateTextFormat(L"Segoe UI", 23.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    _statNumFmt = _d2d.CreateTextFormat(L"Segoe UI", 15.5f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    _microFmt = _d2d.CreateTextFormat(L"Segoe UI", 8.2f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    _collapsedLyricFmt = _d2d.CreateTextFormat(L"Segoe UI", 10.2f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    _titleLeftFmt = _d2d.CreateTextFormat(L"Segoe UI", 10.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    _lyricActiveFmt = _d2d.CreateTextFormat(L"Segoe UI", 11.2f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    _netDownFmt = _d2d.CreateTextFormat(L"Segoe UI", 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    _centeredSmallFmt = _d2d.CreateTextFormat(L"Segoe UI", 8.8f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
    _timerDigitalFmt = _d2d.CreateTextFormat(L"Segoe UI", 20.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    _collapsedTimerNumFmt = _d2d.CreateTextFormat(L"Segoe UI", 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING);

    DragAcceptFiles(_hwnd, TRUE);
    Win32Helper::HideFromAltTab(_hwnd);
    ShowWindow(_hwnd, SW_SHOWNOACTIVATE);

    // Load persisted user data
    _todos = TodoService::Load();
    _notesData = NotesService::Load();
    _shelfPaths = ShortcutsService::Load();

    // Start core background/COM/WinRT services (HardwareMonitor & text popups start lazily on demand)
    _media.InitializeAsync(_hwnd, kWmMediaChanged);
    _lyrics.Initialize(_hwnd, kWmLyricsChanged);

    HWND hwndCapture = _hwnd;
    _hw.SetIntervalMs(_settings.monitorIntervalMs);
    _hw.onSnapshotUpdated = [hwndCapture](const HardwareSnapshot&) {
        if (hwndCapture && IsWindow(hwndCapture)) {
            PostMessageW(hwndCapture, kWmHardwareUpdated, 0, 0);
        }
    };

    _notif.Initialize(_hwnd, kWmNotifListChanged, kWmNotifPopup, _settings.enableNotificationsModule);

    _osd.Initialize(
        _hwnd, kWmOsdEvent,
        _settings.enableSystemOsd,
        _settings.takeOverVolumeKeys,
        _settings.suppressWindowsNativeOsd,
        _settings.showKeyLockOsd,
        _settings.showPowerOsd);

    _laptopBatt = DeviceBatteryService::ReadLaptopBatterySync();
    _devices.SetOsdPreferences(_settings.showDeviceConnectOsd, _settings.showLowBatteryAlert);
    _devices.SetBackgroundScanEnabled(_settings.enableDevicesModule || _settings.showDeviceConnectOsd || _settings.showLowBatteryAlert);
    _devices.Initialize(_hwnd, kWmDevicesUpdated, kWmDeviceOsd);

    GUID hidGuid{};
    HidD_GetHidGuid(&hidGuid);
    DEV_BROADCAST_DEVICEINTERFACE_W dbi{};
    dbi.dbcc_size = sizeof(dbi);
    dbi.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    dbi.dbcc_classguid = hidGuid;
    _devNotifyHid = RegisterDeviceNotificationW(_hwnd, &dbi, DEVICE_NOTIFY_WINDOW_HANDLE);

    _animStop = false;
    _animRunning.store(false);
    _animTickPending.store(false);
    _animThread = std::thread([this]() {
        bool timerResActive = false;
        while (true) {
            {
                std::unique_lock<std::mutex> lk(_animMutex);
                if (!_animRunning.load() && timerResActive) {
                    timeEndPeriod(1);
                    timerResActive = false;
                }
                _animCv.wait(lk, [this]() { return _animStop || _animRunning.load(); });
                if (_animStop) break;
                if (!timerResActive) {
                    timeBeginPeriod(1);
                    timerResActive = true;
                }
            }
            if (FAILED(DwmFlush())) {
                Sleep(7);
            }
            if (_animStop) break;
            if (_animRunning.load() && _hwnd && IsWindow(_hwnd)) {
                if (!_animTickPending.exchange(true)) {
                    if (!PostMessageW(_hwnd, kWmAnimTick, 0, 0)) {
                        _animTickPending.store(false);
                    }
                }
            }
        }
        if (timerResActive) {
            timeEndPeriod(1);
        }
    });

    TransitionToState(_isPinned ? IslandVisualState::Expanded : IslandVisualState::Collapsed, false);
    RegisterGlobalHotkey();
    SyncLyricsPanelAnim(false);
    SyncHardwareDemandMode();
    SyncAnimatedTimers();

    SetTimer(_hwnd, kTimerVisibility, 130, nullptr);
    SetTimer(_hwnd, kTimerMascot, 2400, nullptr);
    ScheduleWorkingSetTrim(2500);
    return true;
}

void NotchWindow::Destroy() {
    {
        std::lock_guard<std::mutex> lk(_animMutex);
        _animStop = true;
        _animRunning.store(false);
    }
    _animCv.notify_all();
    if (_animThread.joinable()) {
        _animThread.join();
    }

    if (_notesDirty) {
        NotesService::Save(_notesData);
        _notesDirty = false;
    }

    _inlinePopup.Destroy();
    _findPopup.Destroy();
    _notesPopup.Destroy();

    if (_devNotifyHid) {
        UnregisterDeviceNotification(_devNotifyHid);
        _devNotifyHid = nullptr;
    }
    _devices.Shutdown();
    _osd.Shutdown();
    _notif.Shutdown();
    _hw.Stop();
    _lyrics.Shutdown();
    _media.Shutdown();

    _fileIconCache.clear();
    _collapsedLyricFmt = nullptr;
    _titleLeftFmt = nullptr;
    _lyricActiveFmt = nullptr;
    _netDownFmt = nullptr;
    _centeredSmallFmt = nullptr;
    _timerDigitalFmt = nullptr;
    _collapsedTimerNumFmt = nullptr;
    _cachedArtBitmap = nullptr;
    _cachedArtVersion = 0;
    _cachedFillGeom = nullptr;
    _cachedRimGeom = nullptr;

    if (_hwnd) {
        for (UINT_PTR id = 2; id <= 12; ++id) KillTimer(_hwnd, id);
        UnregisterGlobalHotkey();
        DestroyWindow(_hwnd);
        _hwnd = nullptr;
    }

    _clockFmt = nullptr;
    _tabLabelFmt = nullptr;
    _titleFmt = nullptr;
    _subFmt = nullptr;
    _smallLeftFmt = nullptr;
    _smallBoldLeftFmt = nullptr;
    _smallRightFmt = nullptr;
    _bigDigitalFmt = nullptr;
    _statNumFmt = nullptr;
    _microFmt = nullptr;
    _d2d.Shutdown();
}

void NotchWindow::ApplySettings() {
    _visibleTabs.clear();
    auto order = NotchSettings::NormalizeTabOrder(_settings.tabOrder);
    for (const auto& k : order) {
        if (_settings.IsTabEnabled(k)) _visibleTabs.push_back(k);
    }
    if (_visibleTabs.empty()) _visibleTabs.push_back("TabMusic");
    if (_currentTabIdx >= static_cast<int>(_visibleTabs.size())) _currentTabIdx = 0;
    _prevTabKey.clear();
    _prevTabIdx = -1;
    _tabAnim = 1.0;
    _tabAnimVel = 0.0;
    _tabAnimActive = false;

    _cachedBgArgb = 0xFF000000u;
    _cachedAccentArgb = 0xFF60A5FAu;
    NotchSettings::ParseHexColor(_settings.backgroundHex, _cachedBgArgb);
    NotchSettings::ParseHexColor(_settings.accentHex, _cachedAccentArgb);

    _hw.SetIntervalMs(_settings.monitorIntervalMs);
    _devices.SetOsdPreferences(_settings.showDeviceConnectOsd, _settings.showLowBatteryAlert);
    _devices.SetBackgroundScanEnabled(_settings.enableDevicesModule || _settings.showDeviceConnectOsd || _settings.showLowBatteryAlert);
    _notif.SetEnabled(_settings.enableNotificationsModule);
    _osd.UpdateSettings(
        _settings.enableSystemOsd,
        _settings.takeOverVolumeKeys,
        _settings.suppressWindowsNativeOsd,
        _settings.showKeyLockOsd,
        _settings.showPowerOsd);

    _collapsedBannerCacheKey.clear();
    SyncLyricsPanelAnim(false);
    if (_hwnd) {
        UpdateWindowPlacementAndSurface();
        RegisterGlobalHotkey();
        SyncHardwareDemandMode();
        SyncAnimatedTimers();
        Render();
    }
}

void NotchWindow::ComputeFullWindowDims(double& outW, double& outH) const {
    outW = std::max(680.0, _settings.expandedWidth + 140.0);
    outH = std::max(270.0, _settings.expandedHeight + kDockExtraHeight + _settings.pillTopMargin + 64.0);
}

bool NotchWindow::EnsureSurfaceForTarget(double targetW, double targetH) {
    if (!_hwnd) return false;
    double fullW = 0.0, fullH = 0.0;
    ComputeFullWindowDims(fullW, fullH);
    double needW = targetW + 90.0;
    double needH = targetH + _settings.pillTopMargin + 36.0;
    if (needW > _winW || needH > _winH) {
        _winW = std::max(_winW, std::max(fullW, needW));
        _winH = std::max(_winH, std::max(fullH, needH));
        int pxW = static_cast<int>(std::ceil(_winW * _screen.scaleX));
        int pxH = static_cast<int>(std::ceil(_winH * _screen.scaleY));
        return _d2d.ResizeSurface(pxW, pxH, _screen.scaleX);
    }
    return false;
}

void NotchWindow::TryShrinkSurfaceToCompact() {
    if (!_hwnd || IsAnyAnimActive()) return;
    if (!_isAutoHidden && _visualState != IslandVisualState::Collapsed) return;

    double fullW = 0.0, fullH = 0.0;
    ComputeFullWindowDims(fullW, fullH);
    double compactW = std::max(196.0, std::ceil(std::max(_animW, _targetW)) + 76.0);
    double compactH = std::clamp(std::ceil(std::max(_animH, _targetH) + _settings.pillTopMargin) + 28.0, 44.0, fullH);

    int pxW = static_cast<int>(std::ceil(compactW * _screen.scaleX));
    int pxH = static_cast<int>(std::ceil(compactH * _screen.scaleY));
    int curArea = _d2d.SurfaceWidthPx() * _d2d.SurfaceHeightPx();
    if (pxW * pxH < (curArea * 3) / 4) {
        _winW = compactW;
        _winH = compactH;
        _d2d.ResizeSurface(pxW, pxH, _screen.scaleX);
        Render();
        ScheduleWorkingSetTrim(2000);
    }
}

ScreenBounds NotchWindow::ResolveTargetScreenBounds() const {
    switch (_settings.monitorMode) {
        case MonitorPlacementMode::FollowCursor: {
            POINT pt{};
            if (GetCursorPos(&pt)) {
                return Win32Helper::GetMonitorBoundsForPoint(pt, _hwnd);
            }
            return Win32Helper::GetPrimaryScreenBounds(_hwnd);
        }
        case MonitorPlacementMode::FollowActiveWindow:
            return Win32Helper::GetMonitorBoundsForForegroundWindow(_hwnd);
        case MonitorPlacementMode::SelectedMonitor:
        default:
            return _settings.targetMonitorName.empty()
                ? Win32Helper::GetPrimaryScreenBounds(_hwnd)
                : Win32Helper::GetMonitorBoundsByDeviceName(_settings.targetMonitorName, _hwnd);
    }
}

void NotchWindow::UpdateWindowPlacementAndSurface() {
    if (!_hwnd) return;
    _screen = ResolveTargetScreenBounds();
    double fullW = 0.0, fullH = 0.0;
    ComputeFullWindowDims(fullW, fullH);
    if (!IsAnyAnimActive() && (_isAutoHidden || _visualState == IslandVisualState::Collapsed)) {
        double tw = _targetW, th = _targetH;
        if (_visualState == IslandVisualState::Collapsed && !_isAutoHidden) {
            GetTargetDimensions(IslandVisualState::Collapsed, tw, th);
        }
        double refW = std::max({ _animW, _targetW, tw });
        double refH = std::max({ _animH, _targetH, th });
        _winW = std::max(196.0, std::ceil(refW) + 76.0);
        _winH = std::clamp(std::ceil(refH + _settings.pillTopMargin) + 28.0, 44.0, fullH);
    } else {
        _winW = std::max(fullW, std::ceil(std::max(_animW, _targetW)) + 90.0);
        _winH = fullH;
    }

    int pxW = static_cast<int>(std::ceil(_winW * _screen.scaleX));
    int pxH = static_cast<int>(std::ceil(_winH * _screen.scaleY));
    int pxX = _screen.left + (_screen.width - pxW) / 2;
    int pxY = _screen.top;

    SetWindowPos(_hwnd, HWND_TOPMOST, pxX, pxY, pxW, pxH, SWP_NOACTIVATE);
    _d2d.ResizeSurface(pxW, pxH, _screen.scaleX);
}

void NotchWindow::RecenterWindow() {
    UpdateWindowPlacementAndSurface();
    Render();
}

void NotchWindow::ToggleExpandFromTray() {
    if (_visualState == IslandVisualState::Expanded && !_isAutoHidden) {
        _manualForceVisible = false;
        if (_isPinned) {
            _isPinned = false;
            _settings.startPinned = false;
            _settings.Save();
        }
        TransitionToState(IslandVisualState::Collapsed);
    } else {
        _manualForceVisible = true;
        SetAutoHidden(false, false, true);
        TransitionToState(IslandVisualState::Expanded);
    }
    if (onStateChanged) onStateChanged(_isPinned, _settings.displayMode == NotchDisplayMode::AttachedNotch, _settings.visibilityMode != NotchVisibilityMode::AlwaysVisible);
}

void NotchWindow::TogglePin() {
    _isPinned = !_isPinned;
    _settings.startPinned = _isPinned;
    _settings.Save();
    if (_isPinned) {
        KillTimer(_hwnd, kTimerCollapseDelay);
        _manualForceVisible = true;
        SetAutoHidden(false);
        TransitionToState(IslandVisualState::Expanded);
    } else if (!_isMouseOver && !IsEditingText()) {
        _manualForceVisible = false;
        TransitionToState(IslandVisualState::Collapsed);
    } else {
        Render();
    }
    if (onStateChanged) onStateChanged(_isPinned, _settings.displayMode == NotchDisplayMode::AttachedNotch, _settings.visibilityMode != NotchVisibilityMode::AlwaysVisible);
}

void NotchWindow::ToggleDisplayMode() {
    _settings.displayMode = _settings.displayMode == NotchDisplayMode::FloatingPill
        ? NotchDisplayMode::AttachedNotch
        : NotchDisplayMode::FloatingPill;
    _settings.Save();
    TransitionToState(_visualState, true);
    if (onStateChanged) onStateChanged(_isPinned, _settings.displayMode == NotchDisplayMode::AttachedNotch, _settings.visibilityMode != NotchVisibilityMode::AlwaysVisible);
}

void NotchWindow::ToggleAutoHideMode() {
    _settings.visibilityMode = _settings.visibilityMode == NotchVisibilityMode::AlwaysVisible
        ? NotchVisibilityMode::SmartAutoHide
        : NotchVisibilityMode::AlwaysVisible;
    _settings.Save();
    EvaluateAutoVisibility();
    if (onStateChanged) onStateChanged(_isPinned, _settings.displayMode == NotchDisplayMode::AttachedNotch, _settings.visibilityMode != NotchVisibilityMode::AlwaysVisible);
}

double NotchWindow::MeasureTextWidthDip(const std::string& utf8, IDWriteTextFormat* fmt, double maxW) const {
    if (utf8.empty() || !fmt || !_d2d.DWrite()) return 0.0;
    std::wstring wtext = Utf8ToWide(utf8);
    if (wtext.empty()) return 0.0;
    winrt::com_ptr<IDWriteTextLayout> layout;
    if (FAILED(_d2d.DWrite()->CreateTextLayout(wtext.c_str(), static_cast<UINT32>(wtext.size()),
                                               fmt, static_cast<float>(maxW), 32.0f, layout.put())) || !layout) {
        return 0.0;
    }
    DWRITE_TEXT_METRICS tm{};
    if (FAILED(layout->GetMetrics(&tm))) return 0.0;
    return static_cast<double>(tm.widthIncludingTrailingWhitespace);
}

std::string NotchWindow::GetCollapsedMediaBannerText(bool& outIsSyncedLyric) const {
    outIsSyncedLyric = false;
    if (!_mediaState.hasSession) return "";
    if (_lyricsResult.isSynced && !_lyricsResult.lines.empty()) {
        double posSec = _mediaState.GetEstimatedPositionSec();
        int activeIdx = LyricsService::FindActiveLineIndex(_lyricsResult.lines, posSec);
        if (activeIdx >= 0 && activeIdx < static_cast<int>(_lyricsResult.lines.size())) {
            const std::string& lineText = _lyricsResult.lines[static_cast<size_t>(activeIdx)].text;
            if (!lineText.empty()) {
                outIsSyncedLyric = true;
                return lineText;
            }
        }
    }
    return _mediaState.title;
}

bool NotchWindow::ShouldShowMediaInCollapsedPill() const {
    if (!_settings.enableMediaModule || !_settings.showMediaInCollapsedPill || !_mediaState.hasSession) {
        return false;
    }
    if (_mediaState.isPlaying) return true;
    return !_collapsedMediaTimedOut;
}

bool NotchWindow::ShouldShowMusicLyricsPanel() const {
    const std::string& style = _settings.musicViewStyle;
    if (style == "PlayerFocus") {
        return _musicUserPinnedLyrics;
    }
    if (_musicUserPinnedLyrics) return true;
    if (_musicUserHidLyrics) return false;
    return !_lyricsResult.lines.empty();
}

void NotchWindow::GetTargetDimensions(IslandVisualState state, double& outW, double& outH) const {
    if (state == IslandVisualState::Expanded) {
        outW = _settings.expandedWidth;
        outH = _settings.expandedHeight + (_dockTargetOpen ? kDockExtraHeight : 0.0);
        return;
    }
    if (state == IslandVisualState::NotificationPeek) {
        outW = std::min(_settings.expandedWidth, 372.0);
        outH = 64.0;
        return;
    }
    if (state == IslandVisualState::SystemOsdPeek) {
        if (_activeOsd.kind == SystemOsdKind::DeviceBattery) {
            outW = std::min(_settings.expandedWidth, 304.0);
            outH = 54.0;
        } else {
            outW = std::min(_settings.expandedWidth, 282.0);
            outH = 48.0;
        }
        return;
    }
    double cw = _settings.collapsedWidth;
    bool showTimer = _timerRunning || _timerFinished;
    double maxAllowedW = _settings.expandedWidth;

    if (ShouldShowMediaInCollapsedPill()) {
        bool isSynced = false;
        std::string banner = GetCollapsedMediaBannerText(isSynced);
        IDWriteTextFormat* bannerFmt = _collapsedLyricFmt ? _collapsedLyricFmt.get() : _titleFmt.get();
        if (banner != _collapsedBannerCacheKey) {
            _collapsedBannerCacheKey = banner;
            _collapsedBannerWidth = MeasureTextWidthDip(banner, bannerFmt, 4096.0);
        }
        double artSize = std::min(17.0, std::max(12.0, _settings.collapsedHeight - 10.0));
        double leftChrome = 10.0 + artSize + 6.0;
        double rightChrome = 10.0 + 16.0 + 6.0;
        double timerChrome = 0.0;
        if (showTimer) {
            double sec = _timerModeStopwatch
                ? _stopwatchElapsedSec
                : (_timerRunning ? std::ceil(std::max(0.0, _timerRemainingSec) - 0.02) : _timerRemainingSec);
            int totalSec = std::max(0, static_cast<int>(std::floor(sec + 0.001)));
            int hPart = totalSec / 3600;
            size_t len = (hPart >= 10) ? 8 : (hPart > 0 ? 7 : 5);
            double timerW = std::max(34.0, static_cast<double>(len) * 6.0 + 4.0);
            timerChrome = timerW + 5.0;
        }
        double textBoxW = (_collapsedBannerWidth > 0.5) ? (std::ceil(_collapsedBannerWidth) + 4.0) : 0.0;
        double desired = std::max(std::max(180.0, _settings.collapsedWidth), leftChrome + textBoxW + rightChrome + timerChrome);
        double screenDipW = (_screen.scaleX > 0.1 && _screen.width > 0)
            ? (_screen.width / _screen.scaleX)
            : 1280.0;
        maxAllowedW = std::max(_settings.expandedWidth, std::min(screenDipW * 0.78, screenDipW - 96.0));
        cw = std::max(cw, std::min(maxAllowedW, desired));
    } else if (showTimer) {
        double timerTargetW = _timerModeStopwatch
            ? (_stopwatchElapsedSec >= 3600.0 ? 222.0 : (_stopwatchLaps.empty() ? 194.0 : 210.0))
            : ((_timerRemainingSec >= 3599.0 || _timerPresetSec >= 3600) ? 206.0 : 188.0);
        cw = std::max(cw, timerTargetW);
    }
    outW = std::min(maxAllowedW, cw);
    outH = _settings.collapsedHeight;
}

double NotchWindow::GetTargetCornerRadius(IslandVisualState state) const {
    if (_settings.displayMode == NotchDisplayMode::AttachedNotch) {
        switch (state) {
            case IslandVisualState::Expanded: return 26.0;
            case IslandVisualState::NotificationPeek: return 19.0;
            case IslandVisualState::SystemOsdPeek: return 17.0;
            default: return 15.0;
        }
    }
    double cw = 0, ch = 0;
    GetTargetDimensions(IslandVisualState::Collapsed, cw, ch);
    switch (state) {
        case IslandVisualState::Expanded: return 26.0;
        case IslandVisualState::NotificationPeek: return 19.0;
        case IslandVisualState::SystemOsdPeek: return 17.0;
        default: return ch * 0.5;
    }
}

void NotchWindow::TransitionToState(IslandVisualState targetState, bool animate) {
    if (targetState == IslandVisualState::SystemOsdPeek &&
        _visualState == IslandVisualState::NotificationPeek && _hasPeekNotif) {
        _queuedPeekNotif = _peekNotif;
        _hasQueuedPeekNotif = true;
    }
    if (targetState != IslandVisualState::NotificationPeek) {
        KillTimer(_hwnd, kTimerNotifPeekTimeout);
        _hasPeekNotif = false;
        _notifPeekAnimActive = false;
        _notifPeekPulse = 0.0;
        _cachedNotifAvatarBitmap = nullptr;
        _cachedNotifAvatarPath.clear();
    }
    if (targetState != IslandVisualState::SystemOsdPeek) {
        KillTimer(_hwnd, kTimerOsdPeekTimeout);
        _hasActiveOsd = false;
    }
    if (targetState != IslandVisualState::NotificationPeek && targetState != IslandVisualState::SystemOsdPeek) {
        _peekTimeoutPaused = false;
    }
    if (targetState != IslandVisualState::Expanded) {
        SyncPopupEditors(true);
        _dockTargetOpen = false;
        _dockAnim = 0.0;
        _dockAnimVel = 0.0;
        _dockAnimActive = false;
        _lastDockHover = false;
        _prevTabKey.clear();
        _prevTabIdx = -1;
        _tabAnim = 1.0;
        _tabAnimVel = 0.0;
        _tabAnimActive = false;
    }

    _visualState = targetState;
    if (targetState == IslandVisualState::Collapsed) {
        _manualForceVisible = false;
        if (!_isAutoHidden) ScheduleWorkingSetTrim(3500);
    } else {
        _idleMascotTarget = 0.0;
        _idleMascotAnim = 0.0;
        _idleMascotVel = 0.0;
        _idleMascotAnimActive = false;
        _eyeLookAnimActive = false;
        _mascotSleepy = false;
        _mascotHappy = false;
        _eyeTargetShiftX = 0.0f;
        _eyeTargetShiftY = 0.0f;
    }

    SyncLyricsPanelAnim(false);
    SyncHardwareDemandMode();
    SyncAnimatedTimers();

    if (_isAutoHidden) return;

    double w = 0, h = 0;
    GetTargetDimensions(targetState, w, h);
    double r = GetTargetCornerRadius(targetState);

    if (!animate) {
        StopSpring();
        _animW = _targetW = w;
        _animH = _targetH = h;
        _animR = _targetR = r;
        _velW = _velH = _velR = 0.0;
        EnsureSurfaceForTarget(w, h);
        Render();
        TryShrinkSurfaceToCompact();
        return;
    }
    StartSpring(w, h, r, targetState != IslandVisualState::Collapsed);
}

bool NotchWindow::IsAnyAnimActive() const {
    return _springActive || _dockAnimActive || _tabAnimActive || _lyricsPanelAnimActive || _notifPeekAnimActive || _idleMascotAnimActive || _eyeLookAnimActive;
}

void NotchWindow::StartNotifPeekAnim(int durationMs) {
    _notifPeekStart = std::chrono::steady_clock::now();
    _notifPeekDurationSec = std::max(0.8, durationMs / 1000.0);
    _notifPeekResumeBase = 1.0;
    _notifPeekRemainRatio = 1.0;
    _notifPeekPulse = 1.0;
    if (!_notifPeekAnimActive && _hwnd) {
        EnsureAnimLoopStarted();
        _notifPeekAnimActive = true;
        SetAnimLoopActive(true);
    }
}

void NotchWindow::SyncLyricsPanelAnim(bool animate) {
    double target = ShouldShowMusicLyricsPanel() ? 1.0 : 0.0;
    _lyricsPanelTarget = target;
    if (!animate || _visualState != IslandVisualState::Expanded || CurrentTabKey() != "TabMusic") {
        _lyricsPanelAnim = target;
        _lyricsPanelVel = 0.0;
        _lyricsPanelAnimActive = false;
        return;
    }
    if (std::abs(_lyricsPanelAnim - target) > 0.002 || std::abs(_lyricsPanelVel) > 0.02) {
        if (!_lyricsPanelAnimActive && _hwnd) {
            EnsureAnimLoopStarted();
            _lyricsPanelAnimActive = true;
            SetAnimLoopActive(true);
        }
    } else {
        _lyricsPanelAnim = target;
        _lyricsPanelVel = 0.0;
        _lyricsPanelAnimActive = false;
    }
}

void NotchWindow::EnsureAnimLoopStarted() {
    if (!IsAnyAnimActive()) {
        QueryPerformanceCounter(&_lastSpringTicks);
    }
}

void NotchWindow::SetAnimLoopActive(bool active) {
    {
        std::lock_guard<std::mutex> lk(_animMutex);
        _animRunning.store(active);
    }
    _animCv.notify_all();
}

void NotchWindow::StartSpring(double w, double h, double r, bool isExpanding, bool hidePopupsOnShrink) {
    double dw = w - _animW;
    double dh = h - _animH;
    _targetW = w;
    _targetH = h;
    _targetR = r;
    _springIsExpanding = isExpanding;
    if (isExpanding && !_isAutoHidden && (std::abs(dw) > 12.0 || std::abs(dh) > 8.0)) {
        _velW = std::clamp(_velW + dw * 1.25, -420.0, 420.0);
        _velH = std::clamp(_velH + dh * 0.55, -220.0, 220.0);
    }
    if (!isExpanding && hidePopupsOnShrink) {
        SyncPopupEditors(true);
    }
    if (EnsureSurfaceForTarget(w, h)) Render();
    if (!_springActive && _hwnd) {
        EnsureAnimLoopStarted();
        _springActive = true;
        SetAnimLoopActive(true);
    }
}

void NotchWindow::TriggerBubblePulse(double dvW, double dvH, double dvR) {
    if (!_hwnd || _isAutoHidden || IsEditingText()) return;
    _velW = std::clamp(_velW + dvW, -420.0, 420.0);
    _velH = std::clamp(_velH + dvH, -240.0, 240.0);
    _velR = std::clamp(_velR + dvR, -45.0, 45.0);
    _springIsExpanding = true;
    if (EnsureSurfaceForTarget(_targetW, _targetH)) Render();
    if (!_springActive) {
        EnsureAnimLoopStarted();
        _springActive = true;
        SetAnimLoopActive(true);
    }
}

void NotchWindow::StopSpring() {
    _springActive = false;
    if (!IsAnyAnimActive()) {
        SetAnimLoopActive(false);
    }
    SyncPopupEditors(false);
}

void NotchWindow::StepSpringValue(double& value, double& velocity, double target, double omega, double zeta, double dt) {
    double accel = (omega * omega * (target - value)) - (2.0 * zeta * omega * velocity);
    velocity += accel * dt;
    value += velocity * dt;
}

void NotchWindow::StepAnimationTick() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    double dt = std::clamp((now.QuadPart - _lastSpringTicks.QuadPart) / static_cast<double>(_qpcFreq.QuadPart), 0.001, 0.025);
    _lastSpringTicks = now;

    int steps = std::max(1, static_cast<int>(std::ceil(dt / 0.004)));
    double stepDt = dt / steps;

    if (_springActive) {
        int refMs = _springIsExpanding ? _settings.expandDurationMs : _settings.collapseDurationMs;
        double speedScale = std::clamp(240.0 / std::max(80.0, static_cast<double>(refMs)), 0.65, 1.75);

        double omegaW = (_springIsExpanding ? 22.0 : 24.0) * speedScale;
        double zetaW  = _springIsExpanding ? 0.56 : (_isAutoHidden ? 0.72 : 0.60);
        double omegaH = (_springIsExpanding ? 18.8 : 21.0) * speedScale;
        double zetaH  = _springIsExpanding ? 0.54 : (_isAutoHidden ? 0.80 : 0.58);
        double omegaR = (_springIsExpanding ? 20.0 : 22.5) * speedScale;
        double zetaR  = _springIsExpanding ? 0.58 : (_isAutoHidden ? 0.76 : 0.62);

        for (int i = 0; i < steps; ++i) {
            StepSpringValue(_animW, _velW, _targetW, omegaW, zetaW, stepDt);
            StepSpringValue(_animH, _velH, _targetH, omegaH, zetaH, stepDt);
            StepSpringValue(_animR, _velR, _targetR, omegaR, zetaR, stepDt);
        }

        bool settled =
            std::abs(_targetW - _animW) < 0.08 && std::abs(_velW) < 0.8 &&
            std::abs(_targetH - _animH) < 0.08 && std::abs(_velH) < 0.8 &&
            std::abs(_targetR - _animR) < 0.08 && std::abs(_velR) < 0.8;

        if (settled) {
            _animW = _targetW;
            _animH = _targetH;
            _animR = _targetR;
            _velW = _velH = _velR = 0.0;
            StopSpring();
        }
    }

    if (_dockAnimActive) {
        double target = _dockTargetOpen ? 1.0 : 0.0;
        double omegaD = _dockTargetOpen ? 23.0 : 25.0;
        double zetaD = _dockTargetOpen ? 0.58 : 0.72;
        for (int i = 0; i < steps; ++i) {
            StepSpringValue(_dockAnim, _dockAnimVel, target, omegaD, zetaD, stepDt);
        }
        _dockAnim = std::clamp(_dockAnim, -0.03, 1.12);
        if (std::abs(target - _dockAnim) < 0.008 && std::abs(_dockAnimVel) < 0.05) {
            _dockAnim = target;
            _dockAnimVel = 0.0;
            _dockAnimActive = false;
        }
    }

    if (_tabAnimActive) {
        double speedScale = std::clamp(240.0 / std::max(80.0, static_cast<double>(_settings.expandDurationMs)), 0.75, 1.65);
        double omegaT = 23.5 * speedScale;
        double zetaT = 0.64;
        for (int i = 0; i < steps; ++i) {
            StepSpringValue(_tabAnim, _tabAnimVel, 1.0, omegaT, zetaT, stepDt);
        }
        _tabAnim = std::clamp(_tabAnim, 0.0, 1.10);
        if (std::abs(1.0 - _tabAnim) < 0.006 && std::abs(_tabAnimVel) < 0.05) {
            _tabAnim = 1.0;
            _tabAnimVel = 0.0;
            _tabAnimActive = false;
            _prevTabKey.clear();
            _prevTabIdx = -1;
            SyncPopupEditors(false);
        }
    }

    if (_lyricsPanelAnimActive) {
        double speedScale = std::clamp(240.0 / std::max(80.0, static_cast<double>(_settings.expandDurationMs)), 0.75, 1.65);
        double omegaL = (_lyricsPanelTarget > 0.5 ? 21.0 : 23.5) * speedScale;
        double zetaL = _lyricsPanelTarget > 0.5 ? 0.68 : 0.78;
        for (int i = 0; i < steps; ++i) {
            StepSpringValue(_lyricsPanelAnim, _lyricsPanelVel, _lyricsPanelTarget, omegaL, zetaL, stepDt);
        }
        _lyricsPanelAnim = std::clamp(_lyricsPanelAnim, 0.0, 1.06);
        if (std::abs(_lyricsPanelTarget - _lyricsPanelAnim) < 0.004 && std::abs(_lyricsPanelVel) < 0.04) {
            _lyricsPanelAnim = _lyricsPanelTarget;
            _lyricsPanelVel = 0.0;
            _lyricsPanelAnimActive = false;
        }
    }

    if (_notifPeekAnimActive) {
        if (_visualState != IslandVisualState::NotificationPeek) {
            _notifPeekAnimActive = false;
            _notifPeekPulse = 0.0;
        } else {
            _notifPeekPulse = std::max(0.0, _notifPeekPulse - dt * 1.25);
            if (!_peekTimeoutPaused) {
                double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - _notifPeekStart).count();
                double frac = std::clamp(1.0 - (elapsed / std::max(0.1, _notifPeekDurationSec)), 0.0, 1.0);
                _notifPeekRemainRatio = std::clamp(_notifPeekResumeBase * frac, 0.0, 1.0);
            } else if (_notifPeekPulse <= 0.001) {
                _notifPeekAnimActive = false;
            }
        }
    }

    if (_idleMascotAnimActive) {
        for (int i = 0; i < steps; ++i) {
            StepSpringValue(_idleMascotAnim, _idleMascotVel, _idleMascotTarget, 18.5, 0.56, stepDt);
        }
        _idleMascotAnim = std::clamp(_idleMascotAnim, 0.0, 1.12);
        if (std::abs(_idleMascotTarget - _idleMascotAnim) < 0.006 && std::abs(_idleMascotVel) < 0.04) {
            _idleMascotAnim = _idleMascotTarget;
            _idleMascotVel = 0.0;
            _idleMascotAnimActive = false;
        }
    }

    if (_eyeLookAnimActive) {
        float damp = static_cast<float>(std::min(1.0, dt * 11.0));
        _eyeShiftX += (_eyeTargetShiftX - _eyeShiftX) * damp;
        _eyeShiftY += (_eyeTargetShiftY - _eyeShiftY) * damp;
        if (std::abs(_eyeTargetShiftX - _eyeShiftX) < 0.04f &&
            std::abs(_eyeTargetShiftY - _eyeShiftY) < 0.04f) {
            _eyeShiftX = _eyeTargetShiftX;
            _eyeShiftY = _eyeTargetShiftY;
            _eyeLookAnimActive = false;
        }
    }

    if (!IsAnyAnimActive()) {
        SetAnimLoopActive(false);
    }

    Render();
    TryShrinkSurfaceToCompact();
}

void NotchWindow::Render() {
    if (!_hwnd) return;
    auto* rt = _d2d.BeginDraw(_screen.scaleX);
    if (!rt) return;

    _hits.clear();

    float w = static_cast<float>(std::max(48.0, _animW));
    float h = static_cast<float>(std::max(7.0, _animH));

    double ch = _settings.collapsedHeight;
    double morphBandHigh = std::max(18.0, ch - 2.0);
    double rawLens = std::clamp((morphBandHigh - h) / (morphBandHigh - kHiddenLensHeight), 0.0, 1.0);
    double lensRatio = _isUsingCurvedLens ? (rawLens * rawLens * (3.0 - 2.0 * rawLens)) : 0.0;

    float maxR = std::min(h * 0.5f + 4.0f, 34.0f);
    float velBulge = (_springActive && !_isAutoHidden && lensRatio < 0.05)
        ? std::clamp(static_cast<float>(_velH * 0.008 - _velW * 0.0025), -2.5f, 3.5f)
        : 0.0f;
    float clampedR = std::clamp(static_cast<float>(_animR) + velBulge, 3.0f, std::max(3.5f, maxR));
    float topRadius = 0.0f;
    float topMargin = 0.0f;

    if (_settings.displayMode == NotchDisplayMode::FloatingPill) {
        float openRatio = _isUsingCurvedLens ? static_cast<float>(1.0 - lensRatio) : 1.0f;
        topRadius = clampedR * openRatio;
        float bobY = (_springActive && !_isAutoHidden && lensRatio < 0.05)
            ? std::clamp(static_cast<float>(_velH * 0.0045), -3.0f, 4.0f) * openRatio
            : 0.0f;
        topMargin = std::max(0.5f, static_cast<float>(_settings.pillTopMargin * openRatio) + bobY);
    }

    if (!_isAutoHidden && lensRatio <= 0.001) {
        _isUsingCurvedLens = false;
    }

    float ox = static_cast<float>((_winW - w) * 0.5);
    float oy = topMargin;

    bool fullyHidden = _isAutoHidden && _isAutoHideFullscreen && !_settings.showAutoHideTopLine && h <= 8.5f;
    if (!fullyHidden) {
        float earW = (_settings.displayMode == NotchDisplayMode::AttachedNotch)
            ? std::clamp(h * 0.14f, 10.0f, 18.0f)
            : 0.0f;
        float lensF = static_cast<float>(lensRatio);
        auto nearEq = [](float a, float b) { return std::abs(a - b) <= 0.005f; };
        if (!_cachedFillGeom ||
            !nearEq(_cachedContourOx, ox) || !nearEq(_cachedContourOy, oy) ||
            !nearEq(_cachedContourW, w) || !nearEq(_cachedContourH, h) ||
            !nearEq(_cachedContourTopR, topRadius) || !nearEq(_cachedContourBotR, clampedR) ||
            !nearEq(_cachedContourLens, lensF) || !nearEq(_cachedContourEarW, earW)) {
            _cachedFillGeom = nullptr;
            _cachedRimGeom = nullptr;
            _d2d.BuildNotchContour(ox, oy, w, h, topRadius, clampedR, lensF, _cachedFillGeom, _cachedRimGeom, earW);
            _cachedContourOx = ox;
            _cachedContourOy = oy;
            _cachedContourW = w;
            _cachedContourH = h;
            _cachedContourTopR = topRadius;
            _cachedContourBotR = clampedR;
            _cachedContourLens = lensF;
            _cachedContourEarW = earW;
        }

        uint32_t bgArgb = _cachedBgArgb;
        uint32_t accentArgb = _cachedAccentArgb;

        float masterAlpha = _isAutoHidden && (_isAutoHideFullscreen || !_settings.showAutoHideTopLine)
            ? std::clamp(static_cast<float>((h - 7.5f) / 14.0f), 0.0f, 1.0f)
            : 1.0f;

        if (masterAlpha > 0.01f && _cachedFillGeom) {
            // Lightweight single-pass soft shadow beneath the notch / pill
            if (h >= 18.0f && lensRatio < 0.5 && masterAlpha > 0.05f) {
                float shadowStrength = static_cast<float>(1.0 - lensRatio * 2.0) * masterAlpha;
                if (auto* shBr = _d2d.SolidBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.16f * shadowStrength), 0)) {
                    rt->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, 3.0f));
                    rt->FillGeometry(_cachedFillGeom.get(), shBr);
                    rt->SetTransform(D2D1::Matrix3x2F::Identity());
                }
            }

            ID2D1SolidColorBrush* bgBrush = _d2d.SolidBrush(ArgbToColorF(bgArgb, masterAlpha), 1);
            ID2D1SolidColorBrush* edgeBrush = _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, static_cast<float>(0.11 * (1.0 - lensRatio) * masterAlpha)), 2);

            if (bgBrush) rt->FillGeometry(_cachedFillGeom.get(), bgBrush);
            if (_visualState == IslandVisualState::NotificationPeek && lensRatio < 0.25 && h >= 36.0f) {
                float pAlpha = masterAlpha * std::clamp((h - 36.0f) / 14.0f, 0.0f, 1.0f);
                float pulse = static_cast<float>(_notifPeekPulse);
                D2D1_COLOR_F nCol = ResolveNotifAccentColor(_peekNotif.appName, 1.0f);

                // Smooth feathered left-to-right ambient gradient clipped cleanly to the exact pill contour
                D2D1_GRADIENT_STOP stops[3] = {
                    { 0.00f, D2D1::ColorF(nCol.r, nCol.g, nCol.b, (0.17f + 0.14f * pulse) * pAlpha) },
                    { 0.44f, D2D1::ColorF(nCol.r, nCol.g, nCol.b, (0.05f + 0.05f * pulse) * pAlpha) },
                    { 1.00f, D2D1::ColorF(nCol.r, nCol.g, nCol.b, 0.0f) }
                };
                winrt::com_ptr<ID2D1GradientStopCollection> stopCol;
                winrt::com_ptr<ID2D1LinearGradientBrush> gradBr;
                if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 3, stopCol.put())) && stopCol &&
                    SUCCEEDED(rt->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(ox, oy + h * 0.5f),
                                                            D2D1::Point2F(ox + w * 0.62f, oy + h * 0.5f)),
                        stopCol.get(), gradBr.put())) && gradBr) {
                    rt->FillGeometry(_cachedFillGeom.get(), gradBr.get());
                }

                if (auto* haloBr = _d2d.SolidBrush(D2D1::ColorF(nCol.r, nCol.g, nCol.b, (0.14f + 0.22f * pulse) * pAlpha), 3)) {
                    rt->DrawGeometry(_cachedFillGeom.get(), haloBr, 3.4f);
                }
                if (auto* rimBr = _d2d.SolidBrush(D2D1::ColorF(nCol.r, nCol.g, nCol.b, (0.48f + 0.42f * pulse) * pAlpha), 4)) {
                    rt->DrawGeometry(_cachedFillGeom.get(), rimBr, 1.25f);
                }
            } else if (_settings.displayMode == NotchDisplayMode::FloatingPill && edgeBrush && lensRatio < 0.2) {
                rt->DrawGeometry(_cachedFillGeom.get(), edgeBrush, 0.8f);
            }

            if (lensRatio > 0.45 && _isAutoHidden && !_isAutoHideFullscreen && _settings.showAutoHideTopLine) {
                RenderAutoHideBezelDots(rt, ox, oy, w, static_cast<float>(lensRatio * masterAlpha), accentArgb);
            }

            rt->PushAxisAlignedClip(D2D1::RectF(ox + 2.0f, oy, ox + w - 2.0f, oy + h - 1.5f), D2D1_ANTIALIAS_MODE_ALIASED);

            if (lensRatio < 0.35 && _visualState == IslandVisualState::Collapsed && h >= 18.0f) {
                float cAlpha = masterAlpha * std::clamp(static_cast<float>((0.35 - lensRatio) / 0.35), 0.0f, 1.0f);
                RenderCollapsedContent(rt, ox, oy, w, h, cAlpha, accentArgb);
            } else if (lensRatio < 0.25 && _visualState == IslandVisualState::NotificationPeek && h >= 36.0f) {
                float cAlpha = masterAlpha * std::clamp((h - 36.0f) / 14.0f, 0.0f, 1.0f);
                RenderNotificationPeek(rt, ox, oy, w, h, cAlpha, accentArgb);
            } else if (lensRatio < 0.25 && _visualState == IslandVisualState::SystemOsdPeek && h >= 30.0f) {
                float cAlpha = masterAlpha * std::clamp((h - 30.0f) / 12.0f, 0.0f, 1.0f);
                RenderSystemOsdPeek(rt, ox, oy, w, h, cAlpha, accentArgb);
            } else if (lensRatio < 0.20 && _visualState == IslandVisualState::Expanded && h >= 90.0f) {
                float cAlpha = masterAlpha * std::clamp((h - 90.0f) / 52.0f, 0.0f, 1.0f);
                RenderExpandedTabContent(rt, ox, oy, w, h, cAlpha, accentArgb);
            }

            rt->PopAxisAlignedClip();
        }
    }

    int pxX = _screen.left + (_screen.width - _d2d.SurfaceWidthPx()) / 2;
    int pxY = _screen.top;
    _d2d.EndDrawAndPresent(_hwnd, pxX, pxY);
    if (!_springActive && !_tabAnimActive) {
        SyncPopupEditors(false);
    }
}

void NotchWindow::EvaluateAutoVisibility() {
    if (!_hwnd) return;
    if (_settings.monitorMode != MonitorPlacementMode::SelectedMonitor &&
        !IsEditingText() && _draggingSliderAction.empty() &&
        !(_visualState == IslandVisualState::Expanded && _isMouseOver)) {
        ScreenBounds desired = ResolveTargetScreenBounds();
        if (desired.left != _screen.left || desired.top != _screen.top ||
            desired.width != _screen.width || desired.height != _screen.height ||
            std::abs(desired.scaleX - _screen.scaleX) > 0.01) {
            UpdateWindowPlacementAndSurface();
            Render();
        }
    }
    auto obs = Win32Helper::DetectTopObstructionOnScreen(_hwnd, _screen, std::max(100.0, _animW * 0.5 + 24.0));
    auto now = std::chrono::steady_clock::now();

    // Revert collapsed pill back to idle Mascot Eyes after media stays paused/inactive (>= 15s)
    if (_mediaState.hasSession && _mediaState.isPlaying) {
        _lastMediaActiveTime = now;
        if (_collapsedMediaTimedOut) {
            _collapsedMediaTimedOut = false;
            _collapsedBannerCacheKey.clear();
            if (_visualState == IslandVisualState::Collapsed && !_isAutoHidden) {
                double w = 0, h = 0;
                GetTargetDimensions(IslandVisualState::Collapsed, w, h);
                StartSpring(w, h, GetTargetCornerRadius(IslandVisualState::Collapsed), false);
            }
            SyncAnimatedTimers();
            Render();
        }
    } else if (!_collapsedMediaTimedOut && _mediaState.hasSession && !_mediaState.isPlaying) {
        bool timedOut = (_lastMediaActiveTime == std::chrono::steady_clock::time_point{}) ||
            (std::chrono::duration_cast<std::chrono::seconds>(now - _lastMediaActiveTime).count() >= 15);
        if (timedOut) {
            _collapsedMediaTimedOut = true;
            _collapsedBannerCacheKey.clear();
            if (_visualState == IslandVisualState::Collapsed && !_isAutoHidden) {
                double w = 0, h = 0;
                GetTargetDimensions(IslandVisualState::Collapsed, w, h);
                StartSpring(w, h, GetTargetCornerRadius(IslandVisualState::Collapsed), false);
            }
            SyncAnimatedTimers();
            Render();
        }
    }

    bool isEffectivelyFullscreen = obs.isFullscreen &&
        (obs.isExclusiveFullscreen ||
         (_settings.hideInFullscreenApps && !_settings.IsAppAutoHideExcluded(obs.activeProcessName)));

    bool cursorInTrigger = Win32Helper::IsCursorInTopCenterTriggerZone(
        _screen,
        _isAutoHidden ? (isEffectivelyFullscreen ? 58.0 : 64.0) : std::max(90.0, _animW * 0.5 + 10.0),
        isEffectivelyFullscreen ? 2.5 : (_isAutoHidden ? 5.0 : 6.0));

    bool fullscreenDwellTriggered = false;
    bool autoHideDwellTriggered = false;
    if (obs.isForegroundMovingOrSizing) {
        _fullscreenTopDwellStart = {};
        _autoHideTopDwellStart = {};
        cursorInTrigger = false;
    } else if (isEffectivelyFullscreen && cursorInTrigger) {
        _autoHideTopDwellStart = {};
        if (_fullscreenTopDwellStart == std::chrono::steady_clock::time_point{}) {
            _fullscreenTopDwellStart = now;
        }
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - _fullscreenTopDwellStart).count();
        fullscreenDwellTriggered = ms >= 240;
    } else if (_isAutoHidden && !isEffectivelyFullscreen && cursorInTrigger) {
        _fullscreenTopDwellStart = {};
        if (_autoHideTopDwellStart == std::chrono::steady_clock::time_point{}) {
            _autoHideTopDwellStart = now;
        }
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - _autoHideTopDwellStart).count();
        autoHideDwellTriggered = ms >= 120;
    } else {
        _fullscreenTopDwellStart = {};
        _autoHideTopDwellStart = {};
    }

    if ((!_isAutoHidden && !isEffectivelyFullscreen && cursorInTrigger) || autoHideDwellTriggered || fullscreenDwellTriggered) {
        _topEdgeHoldUntil = now + std::chrono::milliseconds(850);
        if (fullscreenDwellTriggered) _manualForceVisible = true;
        bool wasHiddenOrCollapsed = _isAutoHidden || _visualState == IslandVisualState::Collapsed;
        SetAutoHidden(false, isEffectivelyFullscreen, wasHiddenOrCollapsed);
        if (wasHiddenOrCollapsed) TransitionToState(IslandVisualState::Expanded);
        _idleSince = {};
        return;
    }

    int ox = static_cast<int>((_winW - _animW) * 0.5);
    int oy = _settings.displayMode == NotchDisplayMode::FloatingPill ? static_cast<int>(_settings.pillTopMargin) : 0;
    bool cursorInNotch = !_isAutoHidden && (_isMouseOver || IsEditingText() ||
        Win32Helper::IsCursorOverRect(_hwnd, _screen, ox, oy, static_cast<int>(_animW), static_cast<int>(_animH)));
    bool shouldHide = ComputeAutoVisibilityDecision(obs, now, cursorInNotch);
    SetAutoHidden(shouldHide, isEffectivelyFullscreen);
}

void NotchWindow::UpdateIdleMascotState() {
    if (!_hwnd) return;
    bool eligible = !_isAutoHidden && _visualState == IslandVisualState::Collapsed &&
                    !ShouldShowMediaInCollapsedPill() && !_timerRunning && !_timerFinished;
    if (!eligible) {
        if (_idleMascotTarget > 0.0 || _idleMascotAnim > 0.01) {
            _idleMascotTarget = 0.0;
            _mascotSleepy = false;
            _mascotHappy = false;
            EnsureAnimLoopStarted();
            _idleMascotAnimActive = true;
            SetAnimLoopActive(true);
        }
        return;
    }

    LASTINPUTINFO lii{ sizeof(LASTINPUTINFO), 0 };
    DWORD idleMs = 0;
    if (GetLastInputInfo(&lii)) {
        idleMs = static_cast<DWORD>(GetTickCount() - lii.dwTime);
    }

    double newTarget = (idleMs >= 5500) ? 1.0 : 0.0;
    bool newSleepy = (idleMs >= 35000);

    if (newTarget != _idleMascotTarget) {
        if (newTarget < 0.5 && _idleMascotAnim > 0.25) {
            POINT pt{};
            if (GetCursorPos(&pt)) {
                double notchCenterX = _screen.left + _screen.width * 0.5;
                double notchCenterY = _screen.top + 16.0;
                float nx = static_cast<float>(std::clamp((pt.x - notchCenterX) / std::max(260.0, _screen.width * 0.35), -1.0, 1.0));
                float ny = static_cast<float>(std::clamp((pt.y - notchCenterY) / std::max(240.0, _screen.height * 0.45), -0.3, 1.0));
                _eyeTargetShiftX = nx * 5.0f;
                _eyeTargetShiftY = ny * 1.6f;
                _eyeScaleY = 1.0f;
                _mascotHappy = false;
                EnsureAnimLoopStarted();
                _eyeLookAnimActive = true;
            }
        }
        _idleMascotTarget = newTarget;
        EnsureAnimLoopStarted();
        _idleMascotAnimActive = true;
        SetAnimLoopActive(true);
    }

    if (newSleepy != _mascotSleepy) {
        _mascotSleepy = newSleepy;
        if (_mascotSleepy) {
            _mascotHappy = false;
            _eyeTargetShiftX = 0.0f;
            _eyeTargetShiftY = 0.5f;
            EnsureAnimLoopStarted();
            _eyeLookAnimActive = true;
            SetAnimLoopActive(true);
        } else {
            _eyeScaleY = 1.0f;
            Render();
        }
    }
}

bool NotchWindow::ComputeAutoVisibilityDecision(const WindowObstructionState& obs, std::chrono::steady_clock::time_point now, bool cursorInNotch) const {
    if (_settings.visibilityMode == NotchVisibilityMode::AlwaysVisible) {
        _idleSince = {};
        _topBarDodgeEnterSince = {};
        _topBarDodgeExitSince = {};
        return false;
    }

    if (obs.isForegroundMovingOrSizing && obs.isCursorNearTopForSnap && !_isPinned && !IsEditingText()) {
        _idleSince = {};
        return true;
    }

    bool activePeek = (_visualState == IslandVisualState::NotificationPeek || _visualState == IslandVisualState::SystemOsdPeek);
    bool keepMiniActive = _settings.keepMiniOnMediaOrTimer &&
        ((_mediaState.hasSession && _mediaState.isPlaying) || _timerRunning);

    bool isInteracting = (_visualState == IslandVisualState::Expanded) || activePeek ||
        _isPinned || IsEditingText() || cursorInNotch || (now < _topEdgeHoldUntil) ||
        (!obs.isFullscreen && now < _trackPeekUntil);

    bool appExcluded = !obs.activeProcessName.empty() && _settings.IsAppAutoHideExcluded(obs.activeProcessName);
    bool appForced = !obs.activeProcessName.empty() && _settings.IsAppAutoHideForced(obs.activeProcessName);

    bool shouldHideFs = obs.isFullscreen && (obs.isExclusiveFullscreen || appForced || (_settings.hideInFullscreenApps && !appExcluded));
    if (shouldHideFs && !_manualForceVisible && !isInteracting) {
        _idleSince = {};
        return true;
    }

    if (isInteracting) {
        _idleSince = {};
        _topBarDodgeEnterSince = {};
        _topBarDodgeExitSince = {};
        return false;
    }

    if (keepMiniActive && !obs.isFullscreen && !appForced) {
        if (!_settings.autoDodgeMaximizedTopBar || !obs.isCursorInTopHeaderBand) {
            _idleSince = {};
            return false;
        }
    }

    if (_settings.visibilityMode == NotchVisibilityMode::HideFullscreenOnly) {
        return false;
    }

    if (_settings.visibilityMode == NotchVisibilityMode::SmartAutoHide) {
        if (appExcluded || !obs.isMaximizedOrCoveringTopCenter) {
            _idleSince = {};
            _topBarDodgeEnterSince = {};
            _topBarDodgeExitSince = {};
            return false;
        }
        if (_settings.autoDodgeMaximizedTopBar) {
            if (obs.isCursorInTopHeaderBand) {
                _topBarDodgeExitSince = {};
                if (_isAutoHidden) return true;
                if (_topBarDodgeEnterSince == std::chrono::steady_clock::time_point{}) _topBarDodgeEnterSince = now;
                if (std::chrono::duration_cast<std::chrono::milliseconds>(now - _topBarDodgeEnterSince).count() >= 160) return true;
            } else {
                _topBarDodgeEnterSince = {};
                if (_isAutoHidden && !_settings.hideInMaximizedApps) {
                    if (_topBarDodgeExitSince == std::chrono::steady_clock::time_point{}) _topBarDodgeExitSince = now;
                    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - _topBarDodgeExitSince).count() < 320) return true;
                } else {
                    _topBarDodgeExitSince = {};
                }
            }
        }
        if (!_settings.hideInMaximizedApps) return false;
    }

    if (_idleSince == std::chrono::steady_clock::time_point{}) _idleSince = now;
    return std::chrono::duration_cast<std::chrono::milliseconds>(now - _idleSince).count() >= _settings.autoHideIdleDelayMs;
}

void NotchWindow::SetAutoHidden(bool hidden, bool isFullscreen, bool deferStateTransition) {
    if (_isAutoHidden == hidden) {
        if (hidden) _isAutoHideFullscreen = isFullscreen;
        return;
    }

    _isAutoHidden = hidden;
    _isAutoHideFullscreen = isFullscreen;

    if (!hidden) {
        KillTimer(_hwnd, kTimerTrimMem);
        SetTimer(_hwnd, kTimerMascot, 2400, nullptr);
        Win32Helper::SetWindowClickThrough(_hwnd, false);
        SyncAnimatedTimers();
        if (!deferStateTransition) {
            double w = 0, h = 0;
            GetTargetDimensions(_visualState, w, h);
            StartSpring(w, h, GetTargetCornerRadius(_visualState), true);
        }
    } else {
        SyncPopupEditors(true);
        _idleMascotTarget = 0.0;
        _idleMascotAnim = 0.0;
        _idleMascotVel = 0.0;
        _idleMascotAnimActive = false;
        _mascotSleepy = false;
        _mascotHappy = false;
        if (_visualState == IslandVisualState::Expanded && !_isPinned) {
            _visualState = IslandVisualState::Collapsed;
            _manualForceVisible = false;
        }
        SyncHardwareDemandMode();
        SyncAnimatedTimers();
        Win32Helper::SetWindowClickThrough(_hwnd, true);
        bool totalHide = isFullscreen || !_settings.showAutoHideTopLine;
        _isUsingCurvedLens = !totalHide;
        if (totalHide) {
            KillTimer(_hwnd, kTimerMascot);
            StartSpring(96.0, 7.0, 4.0, false);
        } else {
            SetTimer(_hwnd, kTimerMascot, 2600, nullptr);
            StartSpring(kHiddenLensWidth, kHiddenLensHeight, kHiddenLensRadius, false);
        }
        ScheduleWorkingSetTrim(3500);
    }
}

void NotchWindow::ScheduleWorkingSetTrim(int delayMs) {
    if (_hwnd) SetTimer(_hwnd, kTimerTrimMem, std::max(500, delayMs), nullptr);
}

void NotchWindow::RegisterGlobalHotkey() {
    UnregisterGlobalHotkey();
    if (!_hwnd) return;
    UINT mods = 0, vk = 0;
    if (_settings.globalHotkeyPreset == "None") return;
    if (_settings.globalHotkeyPreset == "CtrlShiftSpace") {
        mods = MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT;
        vk = VK_SPACE;
    } else if (_settings.globalHotkeyPreset == "AltOem3") {
        mods = MOD_ALT | MOD_NOREPEAT;
        vk = VK_OEM_3;
    } else {
        mods = MOD_CONTROL | MOD_ALT | MOD_NOREPEAT;
        vk = 'N';
    }
    _hotkeyRegistered = RegisterHotKey(_hwnd, kGlobalHotkeyId, mods, vk) != FALSE;
}

void NotchWindow::UnregisterGlobalHotkey() {
    if (_hotkeyRegistered && _hwnd) {
        UnregisterHotKey(_hwnd, kGlobalHotkeyId);
        _hotkeyRegistered = false;
    }
}

void NotchWindow::ShowContextMenu(int screenX, int screenY) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING | (_isPinned ? MF_CHECKED : 0), 1, _isPinned ? L"Lepas Pin" : L"Pin Notch");
    AppendMenuW(menu, MF_STRING, 2, _settings.displayMode == NotchDisplayMode::AttachedNotch ? L"Ubah ke Floating Pill" : L"Ubah ke Attached Notch");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 3, L"Pengaturan...");
    AppendMenuW(menu, MF_STRING, 4, L"Keluar");

    SetForegroundWindow(_hwnd);
    UINT cmd = TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, screenX, screenY, _hwnd, nullptr);
    PostMessageW(_hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (cmd) {
        case 1: TogglePin(); break;
        case 2: ToggleDisplayMode(); break;
        case 3: if (onOpenSettings) onOpenSettings("General"); break;
        case 4: if (onExitRequested) onExitRequested(); break;
        default: break;
    }
}

bool NotchWindow::ComputeDockHover(double dipX, double dipY) const {
    if (_visualState != IslandVisualState::Expanded || _isAutoHidden || _visibleTabs.empty()) {
        return false;
    }
    double ox = (_winW - _animW) * 0.5;
    double oy = (_settings.displayMode == NotchDisplayMode::FloatingPill ? _settings.pillTopMargin : 0.0);
    int nTabs = static_cast<int>(_visibleTabs.size());
    double dotCenterX = ox + _animW * 0.5;

    if (_dockAnim < 0.15) {
        double dotsTotalW = std::max(0, nTabs - 1) * 10.5 + 14.0;
        double dotLeft = dotCenterX - dotsTotalW * 0.5 - 10.0;
        double dotRight = dotCenterX + dotsTotalW * 0.5 + 10.0;
        double dotTop = oy + _animH - 22.0;
        double dotBot = oy + _animH - 2.0;
        return dipX >= dotLeft && dipX <= dotRight && dipY >= dotTop && dipY <= dotBot;
    }

    double pillW = nTabs * 26.0 + std::max(0, nTabs - 1) * 3.0 + 16.0;
    double pillLeft = dotCenterX - pillW * 0.5 - 6.0;
    double pillRight = dotCenterX + pillW * 0.5 + 6.0;
    double pillTop = oy + _settings.expandedHeight - 18.0;
    double pillBot = oy + _settings.expandedHeight + kDockExtraHeight - 2.0;
    return dipX >= pillLeft && dipX <= pillRight && dipY >= pillTop && dipY <= pillBot;
}

void NotchWindow::OnMouseMove(int xPx, int yPx) {
    if (!_isMouseOver) {
        TRACKMOUSEEVENT tme{sizeof(TRACKMOUSEEVENT), TME_LEAVE, _hwnd, 0};
        TrackMouseEvent(&tme);
        _isMouseOver = true;
    }

    double dipX = xPx / _screen.scaleX;
    double dipY = yPx / _screen.scaleY;
    _hoverDipX = dipX;
    _hoverDipY = dipY;

    if (!_draggingSliderAction.empty()) {
        ApplySliderDragAt(dipX);
        return;
    }

    double ox = (_winW - _animW) * 0.5 * _screen.scaleX;
    double oy = (_settings.displayMode == NotchDisplayMode::FloatingPill ? _settings.pillTopMargin : 0.0) * _screen.scaleY;
    double rw = _animW * _screen.scaleX;
    double rh = _animH * _screen.scaleY;
    bool insideNotch = (xPx >= ox && xPx <= ox + rw && yPx >= oy && yPx <= oy + rh);

    bool dockHover = ComputeDockHover(dipX, dipY);
    if (dockHover != _dockTargetOpen) {
        _dockTargetOpen = dockHover;
        if (!_dockAnimActive) {
            EnsureAnimLoopStarted();
            _dockAnimActive = true;
            SetAnimLoopActive(true);
        }
        if (_visualState == IslandVisualState::Expanded && !_isAutoHidden) {
            double tw = 0, th = 0;
            GetTargetDimensions(IslandVisualState::Expanded, tw, th);
            StartSpring(tw, th, GetTargetCornerRadius(IslandVisualState::Expanded), dockHover, false);
        }
    }

    std::string hoverKey;
    for (int i = static_cast<int>(_hits.size()) - 1; i >= 0; --i) {
        const auto& h = _hits[i];
        if (dipX >= h.x && dipX <= h.x + h.w && dipY >= h.y && dipY <= h.y + h.h) {
            hoverKey = h.action + "|" + h.arg + "|" + std::to_string(h.index);
            break;
        }
    }
    if (hoverKey != _lastHoverKey || dockHover != _lastDockHover) {
        _lastHoverKey = std::move(hoverKey);
        _lastDockHover = dockHover;
        if (!IsAnyAnimActive()) Render();
    }

    if (insideNotch) {
        KillTimer(_hwnd, kTimerCollapseDelay);
        if (_visualState == IslandVisualState::NotificationPeek) {
            if (!_peekTimeoutPaused) {
                KillTimer(_hwnd, kTimerNotifPeekTimeout);
                _peekTimeoutPaused = true;
            }
        } else if (_visualState == IslandVisualState::SystemOsdPeek) {
            if (!_peekTimeoutPaused) {
                KillTimer(_hwnd, kTimerOsdPeekTimeout);
                _peekTimeoutPaused = true;
            }
        } else if (_visualState == IslandVisualState::Collapsed && !_isAutoHidden) {
            TransitionToState(IslandVisualState::Expanded);
        }
    } else {
        if (_visualState == IslandVisualState::NotificationPeek) {
            if (_peekTimeoutPaused) {
                _peekTimeoutPaused = false;
                int resumeMs = std::min(1600, std::max(800, _settings.notificationPopupDurationMs));
                _notifPeekResumeBase = _notifPeekRemainRatio;
                _notifPeekStart = std::chrono::steady_clock::now();
                _notifPeekDurationSec = resumeMs / 1000.0;
                if (!_notifPeekAnimActive && _hwnd) {
                    EnsureAnimLoopStarted();
                    _notifPeekAnimActive = true;
                    SetAnimLoopActive(true);
                }
                SetTimer(_hwnd, kTimerNotifPeekTimeout, resumeMs, nullptr);
            }
        } else if (_visualState == IslandVisualState::SystemOsdPeek) {
            if (_peekTimeoutPaused && _draggingSliderAction.empty()) {
                _peekTimeoutPaused = false;
                SetTimer(_hwnd, kTimerOsdPeekTimeout, 900, nullptr);
            }
        } else if (!_isPinned && _visualState == IslandVisualState::Expanded && !IsEditingText()) {
            SetTimer(_hwnd, kTimerCollapseDelay, _settings.hoverCollapseDelayMs, nullptr);
        }
    }
}

void NotchWindow::OnMouseLeave() {
    _isMouseOver = false;
    _hoverDipX = -1000.0;
    _hoverDipY = -1000.0;
    if (_dockTargetOpen || _dockAnim > 0.001) {
        _dockTargetOpen = false;
        if (!_dockAnimActive) {
            EnsureAnimLoopStarted();
            _dockAnimActive = true;
            SetAnimLoopActive(true);
        }
        if (_visualState == IslandVisualState::Expanded && !_isAutoHidden) {
            double tw = 0, th = 0;
            GetTargetDimensions(IslandVisualState::Expanded, tw, th);
            StartSpring(tw, th, GetTargetCornerRadius(IslandVisualState::Expanded), false, false);
        }
    }
    if (!_lastHoverKey.empty() || _lastDockHover) {
        _lastHoverKey.clear();
        _lastDockHover = false;
        if (!IsAnyAnimActive()) Render();
    }
    if (!_draggingSliderAction.empty()) return;

    if (_visualState == IslandVisualState::NotificationPeek) {
        _peekTimeoutPaused = false;
        int resumeMs = std::min(1600, std::max(800, _settings.notificationPopupDurationMs));
        _notifPeekResumeBase = _notifPeekRemainRatio;
        _notifPeekStart = std::chrono::steady_clock::now();
        _notifPeekDurationSec = resumeMs / 1000.0;
        if (!_notifPeekAnimActive && _hwnd) {
            EnsureAnimLoopStarted();
            _notifPeekAnimActive = true;
            SetAnimLoopActive(true);
        }
        SetTimer(_hwnd, kTimerNotifPeekTimeout, resumeMs, nullptr);
        return;
    }
    if (_visualState == IslandVisualState::SystemOsdPeek) {
        _peekTimeoutPaused = false;
        SetTimer(_hwnd, kTimerOsdPeekTimeout, 900, nullptr);
        return;
    }

    // Do not collapse if cursor moved over our own embedded popup editors
    POINT pt{};
    if (GetCursorPos(&pt)) {
        HWND hUnder = WindowFromPoint(pt);
        if (hUnder && (hUnder == _notesPopup.Handle() || hUnder == _notesPopup.EditHandle() ||
                       hUnder == _findPopup.Handle() || hUnder == _findPopup.EditHandle() ||
                       hUnder == _inlinePopup.Handle() || hUnder == _inlinePopup.EditHandle())) {
            return;
        }
    }

    if (!_isPinned && _visualState == IslandVisualState::Expanded && !IsEditingText()) {
        SetTimer(_hwnd, kTimerCollapseDelay, _settings.hoverCollapseDelayMs, nullptr);
    }
}

void NotchWindow::OnLeftButtonDown(int xPx, int yPx) {
    double dipX = xPx / _screen.scaleX;
    double dipY = yPx / _screen.scaleY;

    // Reverse scan so later-drawn overlays get hit priority
    for (int i = static_cast<int>(_hits.size()) - 1; i >= 0; --i) {
        const auto& h = _hits[i];
        if (dipX >= h.x && dipX <= h.x + h.w && dipY >= h.y && dipY <= h.y + h.h) {
            if (h.action == "music_seek" || h.action == "osd_slider") {
                _draggingSliderAction = h.action;
                _draggingSliderRect = h;
                SetCapture(_hwnd);
                ApplySliderDragAt(dipX);
                return;
            }
            if (DispatchHitAction(h, dipX, dipY, false, false)) {
                return;
            }
        }
    }
}

void NotchWindow::OnLeftButtonUp(int, int) {
    if (!_draggingSliderAction.empty()) {
        _draggingSliderAction.clear();
        ReleaseCapture();
    }
}

void NotchWindow::OnLeftButtonDoubleClick(int xPx, int yPx) {
    double dipX = xPx / _screen.scaleX;
    double dipY = yPx / _screen.scaleY;
    for (int i = static_cast<int>(_hits.size()) - 1; i >= 0; --i) {
        const auto& h = _hits[i];
        if (dipX >= h.x && dipX <= h.x + h.w && dipY >= h.y && dipY <= h.y + h.h) {
            if (DispatchHitAction(h, dipX, dipY, true, false)) {
                return;
            }
        }
    }
}

void NotchWindow::OnRightButtonUp(int xPx, int yPx) {
    double dipX = xPx / _screen.scaleX;
    double dipY = yPx / _screen.scaleY;
    for (int i = static_cast<int>(_hits.size()) - 1; i >= 0; --i) {
        const auto& h = _hits[i];
        if (dipX >= h.x && dipX <= h.x + h.w && dipY >= h.y && dipY <= h.y + h.h) {
            if (DispatchHitAction(h, dipX, dipY, false, true)) {
                return;
            }
        }
    }
    POINT pt{};
    GetCursorPos(&pt);
    ShowContextMenu(pt.x, pt.y);
}

void NotchWindow::OnMouseWheel(int delta, int xPx, int yPx) {
    if (_visualState == IslandVisualState::SystemOsdPeek && _activeOsd.isInteractiveSlider) {
        int step = delta > 0 ? 4 : -4;
        if (_activeOsd.kind == SystemOsdKind::Volume) _osd.AdjustVolumeStep(step);
        else if (_activeOsd.kind == SystemOsdKind::Brightness) _osd.AdjustBrightnessStep(step);
        return;
    }
    if (_visualState != IslandVisualState::Expanded || _visibleTabs.empty()) return;

    double dipX = xPx / _screen.scaleX;
    double dipY = yPx / _screen.scaleY;
    double oy = (_settings.displayMode == NotchDisplayMode::FloatingPill ? _settings.pillTopMargin : 0.0);
    bool inDockOrHeader = (dipY < oy + 30.0) || (dipY > oy + _settings.expandedHeight - 22.0);

    const std::string& tab = CurrentTabKey();
    float stepPx = (delta > 0 ? -24.0f : 24.0f);

    if (!inDockOrHeader) {
        if (tab == "TabMusic" && ShouldShowMusicLyricsPanel() && _settings.musicViewStyle != "CompactStrip") {
            _lyricsManualScroll = true;
            _lyricsScrollOffset = std::max(0.0f, _lyricsScrollOffset + stepPx);
            Render();
            return;
        }
        if (tab == "TabNotifications" && !_notifications.empty()) {
            _notifScrollOffset = std::max(0.0f, _notifScrollOffset + stepPx);
            Render();
            return;
        }
        if (tab == "TabTodo" && !_todos.empty()) {
            _todoScrollOffset = std::max(0.0f, _todoScrollOffset + stepPx);
            Render();
            return;
        }
        if (tab == "TabShelf" && !_shelfPaths.empty()) {
            _shelfScrollOffset = std::max(0.0f, _shelfScrollOffset + stepPx);
            Render();
            return;
        }
        if (tab == "TabTimer") {
            if (_timerModeStopwatch && !_stopwatchLaps.empty()) {
                _stopwatchLapScroll = std::max(0.0f, _stopwatchLapScroll + stepPx);
                Render();
                return;
            }
            if (!_timerModeStopwatch && !_timerRunning) {
                int stepSec = (GetKeyState(VK_SHIFT) & 0x8000) ? 60 : 10;
                int cur = _timerPresetSec > 0 ? _timerPresetSec : static_cast<int>(std::llround(_timerRemainingSec));
                int nextSec = cur + (delta > 0 ? stepSec : -stepSec);
                if (nextSec <= 0) {
                    _timerPresetSec = 0;
                    ResetTimer(0);
                } else {
                    ResetTimer(std::clamp(nextSec, 5, 35999));
                }
                return;
            }
        }
        if (tab == "TabSystem") {
            _sysScrollOffset = std::max(0.0f, _sysScrollOffset + stepPx);
            Render();
            return;
        }
        if (tab == "TabDevices" && !_deviceList.empty()) {
            size_t devCount = _deviceList.size();
            bool canScroll = (_settings.devicesViewStyle == "AutoGrid") ? (devCount > 8) : (devCount > 3);
            if (canScroll) {
                _devicesScrollOffset = std::max(0.0f, _devicesScrollOffset + stepPx);
                Render();
                return;
            }
        }
    }

    int n = static_cast<int>(_visibleTabs.size());
    int nextIdx = delta < 0 ? (_currentTabIdx + 1) % n : (_currentTabIdx - 1 + n) % n;
    SwitchToTabIndex(nextIdx, delta < 0 ? 1 : -1);
}

void NotchWindow::OnDropFiles(HDROP hDrop) {
    UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
    std::vector<std::string> files;
    files.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
        if (len > 0) {
            std::wstring buf(len + 1, L'\0');
            if (DragQueryFileW(hDrop, i, buf.data(), len + 1) > 0) {
                buf.resize(len);
                files.push_back(WideToUtf8(buf));
            }
        }
    }
    DragFinish(hDrop);
    if (!files.empty()) {
        AddShelfFiles(files, true);
    }
}

LRESULT CALLBACK NotchWindow::WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    NotchWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<NotchWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<NotchWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->WndProc(hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT NotchWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (_osd.HandleInternalMessage(msg, wParam, lParam)) {
        return 0;
    }

    switch (msg) {
        case kWmMediaChanged: {
            _mediaState = _media.CurrentState();
            bool trackChanged = false;
            if (!_mediaState.hasSession) {
                _lastMediaTrackKey.clear();
                _lastLyricsReqDurSec = 0.0;
                _lyricsResult = {};
                _lyrics.Clear();
                _musicUserPinnedLyrics = false;
                _musicUserHidLyrics = false;
                _lastMediaActiveTime = {};
                _collapsedMediaTimedOut = true;
            } else {
                if (_mediaState.isPlaying) {
                    _lastMediaActiveTime = std::chrono::steady_clock::now();
                    _collapsedMediaTimedOut = false;
                }
                std::string key = LyricsService::BuildTrackKey(_mediaState.title, _mediaState.artist);
                if (key != _lastMediaTrackKey) {
                    bool hadTrackBefore = !_lastMediaTrackKey.empty();
                    _lastMediaTrackKey = key;
                    _lastLyricsReqDurSec = _mediaState.durationSec;
                    trackChanged = hadTrackBefore && !key.empty();
                    _lyricsResult = {};
                    _lyricsScrollOffset = 0.0f;
                    _lyricsManualScroll = false;
                    _musicUserPinnedLyrics = false;
                    _musicUserHidLyrics = false;
                    if (_settings.enableMediaModule) {
                        _lyrics.RequestLyrics(_mediaState.title, _mediaState.artist, _mediaState.albumTitle,
                                              _mediaState.durationSec, _settings.enableAsianLyricsSources);
                    }
                    if (hadTrackBefore && !key.empty() && _mediaState.isPlaying &&
                        _isAutoHidden && !_isAutoHideFullscreen &&
                        _settings.enableMediaModule && _settings.showMediaInCollapsedPill) {
                        _trackPeekUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(3200);
                        SetAutoHidden(false, false, false);
                    }
                } else if (_settings.enableMediaModule && _lastLyricsReqDurSec <= 5.0 && _mediaState.durationSec > 5.0) {
                    _lastLyricsReqDurSec = _mediaState.durationSec;
                    if (_lyricsResult.notFound || !_lyricsResult.isSynced || _lyricsResult.durationDiffSec > 3.5) {
                        _lyrics.RequestLyrics(_mediaState.title, _mediaState.artist, _mediaState.albumTitle,
                                              _mediaState.durationSec, _settings.enableAsianLyricsSources, true);
                    }
                }
            }
            if (_visualState == IslandVisualState::Collapsed && !_isAutoHidden) {
                double w = 0, h = 0;
                GetTargetDimensions(IslandVisualState::Collapsed, w, h);
                if (std::abs(w - _targetW) > 1.5 || std::abs(h - _targetH) > 1.5) {
                    StartSpring(w, h, GetTargetCornerRadius(IslandVisualState::Collapsed), false);
                }
                if (trackChanged) {
                    TriggerBubblePulse(44.0, 18.0, 2.5);
                }
            }
            SyncLyricsPanelAnim(true);
            SyncAnimatedTimers();
            Render();
            return 0;
        }

        case kWmLyricsChanged:
            _lyricsResult = _lyrics.CurrentResult();
            _lyricsScrollOffset = 0.0f;
            _lyricsManualScroll = false;
            SyncLyricsPanelAnim(true);
            if (_visualState == IslandVisualState::Collapsed && !_isAutoHidden) {
                double w = 0, h = 0;
                GetTargetDimensions(IslandVisualState::Collapsed, w, h);
                if (std::abs(w - _targetW) > 1.0) {
                    StartSpring(w, h, GetTargetCornerRadius(IslandVisualState::Collapsed), false, false);
                }
            }
            Render();
            return 0;

        case kWmHardwareUpdated: {
            _hwSnap = _hw.LatestSnapshot();
            _cpuHistory.push_back(_hwSnap.cpuPercent);
            if (_cpuHistory.size() > 24) _cpuHistory.erase(_cpuHistory.begin());
            _ramHistory.push_back(_hwSnap.ramPercent);
            if (_ramHistory.size() > 24) _ramHistory.erase(_ramHistory.begin());
            _gpuHistory.push_back(_hwSnap.gpuPercent);
            if (_gpuHistory.size() > 24) _gpuHistory.erase(_gpuHistory.begin());
            _netHistory.push_back(std::max(0.0, _hwSnap.downloadBytesPerSec + _hwSnap.uploadBytesPerSec));
            if (_netHistory.size() > 24) _netHistory.erase(_netHistory.begin());
            if (_visualState == IslandVisualState::Expanded && CurrentTabKey() == "TabSystem") {
                Render();
            }
            return 0;
        }

        case kWmNotifListChanged:
            _notifications = _notif.Notifications();
            Render();
            return 0;

        case kWmNotifPopup: {
            std::unique_ptr<NotificationItem> item(reinterpret_cast<NotificationItem*>(lParam));
            _notifications = _notif.Notifications();
            bool allowNotif = _settings.enableNotificationPopup &&
                (_settings.enableNotificationsModule || (item && item->appName == "PillNotch Timer"));
            if (item && allowNotif && _visualState != IslandVisualState::Expanded) {
                bool suppressFs = _isAutoHideFullscreen && !_settings.showNotificationsInFullscreen;
                if (!suppressFs) {
                    if (_visualState == IslandVisualState::SystemOsdPeek) {
                        _queuedPeekNotif = *item;
                        _hasQueuedPeekNotif = true;
                        return 0;
                    }
                    int durMs = std::max(1500, _settings.notificationPopupDurationMs);
                    bool wasNotifPeek = (_visualState == IslandVisualState::NotificationPeek);
                    _peekNotif = *item;
                    _hasPeekNotif = true;
                    _peekTimeoutPaused = false;
                    SetAutoHidden(false, _isAutoHideFullscreen, true);
                    TransitionToState(IslandVisualState::NotificationPeek);
                    StartNotifPeekAnim(durMs);
                    if (wasNotifPeek) {
                        TriggerBubblePulse(56.0, 24.0, 3.0);
                    }
                    SetTimer(hwnd, kTimerNotifPeekTimeout, durMs, nullptr);
                }
            }
            return 0;
        }

        case kWmOsdEvent: {
            std::unique_ptr<SystemOsdEvent> evt(reinterpret_cast<SystemOsdEvent*>(lParam));
            if (evt && _settings.enableSystemOsd && _visualState != IslandVisualState::Expanded) {
                bool wasOsdPeek = (_visualState == IslandVisualState::SystemOsdPeek);
                _activeOsd = *evt;
                _hasActiveOsd = true;
                _peekTimeoutPaused = false;
                SetAutoHidden(false, _isAutoHideFullscreen, true);
                TransitionToState(IslandVisualState::SystemOsdPeek);
                if (wasOsdPeek) {
                    TriggerBubblePulse(50.0, 20.0, 2.8);
                }
                SetTimer(hwnd, kTimerOsdPeekTimeout, 1800, nullptr);
            }
            return 0;
        }

        case kWmDevicesUpdated:
            _deviceList = _devices.LatestDevices();
            _laptopBatt = _devices.LaptopBattery();
            if (!_isAutoHidden && (_visualState == IslandVisualState::Collapsed || _visualState == IslandVisualState::Expanded)) {
                Render();
            }
            return 0;

        case kWmDeviceOsd: {
            std::unique_ptr<DeviceConnectEvent> devEvt(reinterpret_cast<DeviceConnectEvent*>(lParam));
            if (devEvt && _settings.enableSystemOsd && _visualState != IslandVisualState::Expanded) {
                bool suppressFs = _isAutoHideFullscreen && !_settings.showNotificationsInFullscreen;
                if (!suppressFs) {
                    SystemOsdEvent osdEvt;
                    osdEvt.kind = SystemOsdKind::DeviceBattery;
                    osdEvt.label = devEvt->deviceName;
                    if (devEvt->isLowBatteryAlert) {
                        osdEvt.valueText = "Baterai Lemah";
                    } else if (devEvt->transport == DeviceTransport::Bluetooth) {
                        osdEvt.valueText = "Terhubung \xE2\x80\xA2 Bluetooth";
                    } else if (devEvt->transport == DeviceTransport::Dongle24G) {
                        osdEvt.valueText = "Terhubung \xE2\x80\xA2 2.4 GHz";
                    } else if (devEvt->transport == DeviceTransport::XInput) {
                        osdEvt.valueText = "Terhubung \xE2\x80\xA2 Controller";
                    } else {
                        osdEvt.valueText = "Perangkat Terhubung";
                    }
                    osdEvt.percent = devEvt->batteryPercent;
                    osdEvt.isActive = !devEvt->isLowBatteryAlert;
                    osdEvt.isInteractiveSlider = false;
                    osdEvt.deviceCategory = static_cast<int>(devEvt->category);
                    osdEvt.isCharging = devEvt->isCharging;

                    _activeOsd = std::move(osdEvt);
                    _hasActiveOsd = true;
                    _peekTimeoutPaused = false;
                    SetAutoHidden(false, _isAutoHideFullscreen, true);
                    TransitionToState(IslandVisualState::SystemOsdPeek);
                    SetTimer(hwnd, kTimerOsdPeekTimeout, 2600, nullptr);
                }
            }
            return 0;
        }

        case WM_DEVICECHANGE:
            if (wParam == DBT_DEVNODES_CHANGED || wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE) {
                _devices.TriggerImmediateScan(true);
            }
            return TRUE;

        case WM_POWERBROADCAST:
            _osd.HandlePowerBroadcast(wParam);
            if (wParam == PBT_APMPOWERSTATUSCHANGE) {
                _laptopBatt = DeviceBatteryService::ReadLaptopBatterySync();
                _devices.TriggerImmediateScan(false);
                if (!_isAutoHidden) Render();
            }
            return TRUE;

        case kWmAnimTick:
            _animTickPending.store(false);
            StepAnimationTick();
            return 0;

        case WM_TIMER:
            if (wParam == kTimerVisibility) {
                EvaluateAutoVisibility();
                UpdateIdleMascotState();
                SYSTEMTIME stNow{};
                GetLocalTime(&stNow);
                if (stNow.wMinute != _lastClockMinute) {
                    _lastClockMinute = stNow.wMinute;
                    if (!_isAutoHidden && !_springActive &&
                        (_visualState == IslandVisualState::Collapsed || _visualState == IslandVisualState::Expanded)) {
                        Render();
                    }
                }
            }
            else if (wParam == kTimerCollapseDelay) {
                KillTimer(hwnd, kTimerCollapseDelay);
                if (!_isPinned && !_isMouseOver && !IsEditingText() && _visualState == IslandVisualState::Expanded) {
                    TransitionToState(IslandVisualState::Collapsed);
                }
            } else if (wParam == kTimerMascot) {
                if ((!_isAutoHidden && _visualState == IslandVisualState::Collapsed && _idleMascotAnim > 0.5) ||
                    (_isAutoHidden && _isUsingCurvedLens)) {
                    ++_mascotTick;
                    if (_mascotSleepy && !_isAutoHidden) {
                        Render();
                    } else {
                        if (_settings.enableNotificationsModule && _notif.UnreadCount() > 0 && (_mascotTick % 3 == 1)) {
                            _eyeTargetShiftX = 4.2f;
                            _eyeTargetShiftY = 0.0f;
                        } else {
                            static const float kLookX[5] = { 0.0f, 3.8f, -3.6f, 1.2f, 0.0f };
                            static const float kLookY[5] = { 0.0f, -0.4f, -0.3f, -1.2f, 0.0f };
                            int lk = _mascotTick % 5;
                            _eyeTargetShiftX = kLookX[lk];
                            _eyeTargetShiftY = kLookY[lk];
                        }
                        EnsureAnimLoopStarted();
                        _eyeLookAnimActive = true;
                        SetAnimLoopActive(true);

                        _mascotHappy = (_laptopBatt.isCharging && !_isAutoHidden && (_mascotTick % 4 == 2));
                        _blinkStep = 1;
                        _mascotDoubleBlink = (_mascotTick % 5 == 0);
                        SetTimer(hwnd, kTimerBlinkAnim, 28, nullptr);
                    }
                }
            } else if (wParam == kTimerBlinkAnim) {
                switch (_blinkStep) {
                    case 1: _eyeScaleY = 0.52f; break;
                    case 2: _eyeScaleY = 0.12f; break;
                    case 3: _eyeScaleY = 0.14f; break;
                    case 4: _eyeScaleY = 0.62f; break;
                    case 5:
                        _eyeScaleY = 1.0f;
                        if (_mascotDoubleBlink) {
                            _mascotDoubleBlink = false;
                            _blinkStep = 0;
                        }
                        break;
                    default:
                        _eyeScaleY = 1.0f;
                        _mascotHappy = false;
                        KillTimer(hwnd, kTimerBlinkAnim);
                        break;
                }
                ++_blinkStep;
                if (!IsAnyAnimActive()) {
                    Render();
                }
            } else if (wParam == kTimerTrimMem) {
                KillTimer(hwnd, kTimerTrimMem);
                Win32Helper::TrimProcessWorkingSet();
            } else if (wParam == kTimerEqualizer) {
                ++_eqTick;
                if (_visualState == IslandVisualState::Collapsed && !_isAutoHidden &&
                    ShouldShowMediaInCollapsedPill()) {
                    double w = 0, h = 0;
                    GetTargetDimensions(IslandVisualState::Collapsed, w, h);
                    if (std::abs(w - _targetW) > 1.0) {
                        StartSpring(w, h, GetTargetCornerRadius(IslandVisualState::Collapsed), false, false);
                    }
                }
                Render();
            } else if (wParam == kTimerPlaybackProgress) {
                if (_visualState == IslandVisualState::Expanded && CurrentTabKey() == "TabMusic" && _mediaState.isPlaying) {
                    Render();
                }
            } else if (wParam == kTimerCountdown) {
                TickTimerStopwatch();
            } else if (wParam == kTimerNotifPeekTimeout) {
                KillTimer(hwnd, kTimerNotifPeekTimeout);
                if (_visualState == IslandVisualState::NotificationPeek && !_peekTimeoutPaused) {
                    TransitionToState(IslandVisualState::Collapsed);
                    EvaluateAutoVisibility();
                }
            } else if (wParam == kTimerOsdPeekTimeout) {
                KillTimer(hwnd, kTimerOsdPeekTimeout);
                if (_visualState == IslandVisualState::SystemOsdPeek && !_peekTimeoutPaused && _draggingSliderAction.empty()) {
                    if (_hasQueuedPeekNotif && _settings.enableNotificationPopup &&
                        !(_isAutoHideFullscreen && !_settings.showNotificationsInFullscreen)) {
                        int durMs = std::max(1500, _settings.notificationPopupDurationMs);
                        _peekNotif = _queuedPeekNotif;
                        _hasPeekNotif = true;
                        _hasQueuedPeekNotif = false;
                        _peekTimeoutPaused = false;
                        TransitionToState(IslandVisualState::NotificationPeek);
                        StartNotifPeekAnim(durMs);
                        SetTimer(hwnd, kTimerNotifPeekTimeout, durMs, nullptr);
                    } else {
                        _hasQueuedPeekNotif = false;
                        TransitionToState(IslandVisualState::Collapsed);
                        EvaluateAutoVisibility();
                    }
                }
            } else if (wParam == kTimerNotesAutoSave) {
                KillTimer(hwnd, kTimerNotesAutoSave);
                if (_notesDirty) {
                    NotesService::Save(_notesData);
                    _notesDirty = false;
                    _notesStatusMsg = "Tersimpan otomatis";
                    if (_visualState == IslandVisualState::Expanded && CurrentTabKey() == "TabNotes") {
                        Render();
                    }
                }
            }
            return 0;

        case WM_DROPFILES:
            OnDropFiles(reinterpret_cast<HDROP>(wParam));
            return 0;

        case WM_MOUSEMOVE:
            OnMouseMove(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
            return 0;

        case WM_MOUSELEAVE:
            OnMouseLeave();
            return 0;

        case WM_LBUTTONDOWN:
            OnLeftButtonDown(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
            return 0;

        case WM_LBUTTONUP:
            OnLeftButtonUp(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
            return 0;

        case WM_LBUTTONDBLCLK:
            OnLeftButtonDoubleClick(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
            return 0;

        case WM_RBUTTONUP:
            OnRightButtonUp(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
            return 0;

        case WM_MOUSEWHEEL: {
            POINT pt{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
            ScreenToClient(hwnd, &pt);
            OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam), pt.x, pt.y);
            return 0;
        }

        case WM_HOTKEY:
            if (static_cast<int>(wParam) == kGlobalHotkeyId) {
                ToggleExpandFromTray();
            }
            return 0;

        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            RecenterWindow();
            return 0;

        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

} // namespace pn
