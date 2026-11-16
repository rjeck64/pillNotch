#include "ui/NotchWindow.hpp"
#include "core/JsonLite.hpp"

#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <memory>

namespace pn {

namespace {

constexpr UINT_PTR kTimerSpring = 1;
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

constexpr int kGlobalHotkeyId = 9001;

constexpr double kHiddenLensWidth = 116.0;
constexpr double kHiddenLensHeight = 8.5;
constexpr double kHiddenLensRadius = 11.0;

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

    _screen = Win32Helper::GetPrimaryScreenBounds();
    _winW = std::max(640.0, _settings.expandedWidth + 80.0);
    _winH = std::max(210.0, _settings.expandedHeight + _settings.pillTopMargin + 44.0);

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

    // Initialize lightweight owned text popups for Notes, Find, and Todo/Timer input
    _notesPopup.Create(_hwnd, true, _notesData.wordWrap, true);
    _notesPopup.SetFontSizePt(_notesData.fontSize, _screen.scaleX);
    _notesPopup.SetPlaceholder(L"Tulis catatan cepat di sini... (Ctrl+F cari)");
    _notesPopup.SetText(_notesData.content);
    _notesPopup.onScrollChanged = [this]() {
        if (!_springActive) Render();
    };
    _notesPopup.onTextChanged = [this](const std::string& text) {
        if (_notesData.content != text) {
            _notesData.content = text;
            _notesDirty = true;
            _notesStatusMsg = "Menyimpan...";
            SetTimer(_hwnd, kTimerNotesAutoSave, 650, nullptr);
        }
        _notesPopup.GetCaretMetrics(_notesLine, _notesCol, _notesLineCount, _notesCharCount);
        Render();
    };
    _notesPopup.onFocusChanged = [this](bool) {
        Render();
    };
    _notesPopup.GetCaretMetrics(_notesLine, _notesCol, _notesLineCount, _notesCharCount);

    _findPopup.Create(_hwnd, false, false);
    _findPopup.SetFontSizePt(9.5, _screen.scaleX);
    _findPopup.onSubmitted = [this](const std::string& needle) {
        _notesPopup.FindAndSelectNext(needle);
    };
    _findPopup.onCancelled = [this]() {
        _notesShowFind = false;
        _findPopup.Hide();
        Render();
    };

    _inlinePopup.Create(_hwnd, false, false);
    _inlinePopup.SetFontSizePt(9.3, _screen.scaleX);
    _inlinePopup.onSubmitted = [this](const std::string&) {
        CloseInlinePopup(true);
    };
    _inlinePopup.onCancelled = [this]() {
        CloseInlinePopup(false);
    };
    _inlinePopup.onFocusChanged = [this](bool focused) {
        if (!focused && _inlineKind != InlinePopupKind::None) {
            bool commit = false;
            if (_inlineKind == InlinePopupKind::TodoAdd && _hwnd) {
                POINT pt{};
                if (GetCursorPos(&pt) && ScreenToClient(_hwnd, &pt)) {
                    double dx = pt.x / _screen.scaleX;
                    double dy = pt.y / _screen.scaleY;
                    if (dx >= _inlineRect.x + _inlineRect.w - 4.0 &&
                        dx <= _inlineRect.x + _inlineRect.w + 30.0 &&
                        dy >= _inlineRect.y - 4.0 &&
                        dy <= _inlineRect.y + _inlineRect.h + 4.0) {
                        commit = true;
                    }
                }
            }
            CloseInlinePopup(commit);
        }
    };

    // Start core background/COM/WinRT services
    _media.InitializeAsync(_hwnd, kWmMediaChanged);
    _lyrics.Initialize(_hwnd, kWmLyricsChanged);

    HWND hwndCapture = _hwnd;
    _hw.SetIntervalMs(_settings.monitorIntervalMs);
    _hw.onSnapshotUpdated = [hwndCapture](const HardwareSnapshot&) {
        if (hwndCapture && IsWindow(hwndCapture)) {
            PostMessageW(hwndCapture, kWmHardwareUpdated, 0, 0);
        }
    };
    _hw.Start();

    _notif.Initialize(_hwnd, kWmNotifListChanged, kWmNotifPopup);
    _notif.SetEnabled(_settings.enableNotificationsModule);

    _osd.Initialize(_hwnd, kWmOsdEvent);
    _osd.UpdateSettings(
        _settings.enableSystemOsd,
        _settings.takeOverVolumeKeys,
        _settings.suppressWindowsNativeOsd,
        _settings.showKeyLockOsd,
        _settings.showPowerOsd);

    TransitionToState(_isPinned ? IslandVisualState::Expanded : IslandVisualState::Collapsed, false);
    RegisterGlobalHotkey();
    SyncHardwareDemandMode();
    SyncAnimatedTimers();

    SetTimer(_hwnd, kTimerVisibility, 130, nullptr);
    SetTimer(_hwnd, kTimerMascot, 2400, nullptr);
    ScheduleWorkingSetTrim(2500);
    return true;
}

void NotchWindow::Destroy() {
    if (_notesDirty) {
        _notesData.updatedAt = TodoService::NowIso8601();
        NotesService::Save(_notesData);
        _notesDirty = false;
    }

    _inlinePopup.Destroy();
    _findPopup.Destroy();
    _notesPopup.Destroy();

    _osd.Shutdown();
    _notif.Shutdown();
    _hw.Stop();
    _lyrics.Shutdown();
    _media.Shutdown();

    _fileIconCache.clear();
    _fileMetaCache.clear();
    _collapsedLyricFmt = nullptr;
    _titleLeftFmt = nullptr;
    _lyricActiveFmt = nullptr;
    _netDownFmt = nullptr;
    _centeredSmallFmt = nullptr;
    _timerDigitalFmt = nullptr;
    _collapsedTimerNumFmt = nullptr;
    _cachedArtBitmap = nullptr;
    _cachedArtSig.clear();

    if (_hwnd) {
        for (UINT_PTR id = 1; id <= 12; ++id) KillTimer(_hwnd, id);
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

    _hw.SetIntervalMs(_settings.monitorIntervalMs);
    _notif.SetEnabled(_settings.enableNotificationsModule);
    _osd.UpdateSettings(
        _settings.enableSystemOsd,
        _settings.takeOverVolumeKeys,
        _settings.suppressWindowsNativeOsd,
        _settings.showKeyLockOsd,
        _settings.showPowerOsd);

    if (_hwnd) {
        UpdateWindowPlacementAndSurface();
        RegisterGlobalHotkey();
        SyncHardwareDemandMode();
        SyncAnimatedTimers();
        Render();
    }
}

void NotchWindow::UpdateWindowPlacementAndSurface() {
    if (!_hwnd) return;
    _screen = Win32Helper::GetPrimaryScreenBounds(_hwnd);
    _winW = std::max(640.0, _settings.expandedWidth + 80.0);
    _winH = std::max(210.0, _settings.expandedHeight + _settings.pillTopMargin + 44.0);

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
        outH = _settings.expandedHeight;
        return;
    }
    if (state == IslandVisualState::NotificationPeek) {
        outW = std::min(_settings.expandedWidth, 326.0);
        outH = 56.0;
        return;
    }
    if (state == IslandVisualState::SystemOsdPeek) {
        outW = std::min(_settings.expandedWidth, 282.0);
        outH = 48.0;
        return;
    }
    double cw = _settings.collapsedWidth;
    int unreadNotifs = _settings.enableNotificationsModule ? _notif.UnreadCount() : 0;
    bool showNotif = unreadNotifs > 0;
    bool showTimer = _timerRunning || _timerFinished;

    if (ShouldShowMediaInCollapsedPill()) {
        bool isSynced = false;
        std::string banner = GetCollapsedMediaBannerText(isSynced);
        if (banner != _collapsedBannerCacheKey) {
            _collapsedBannerCacheKey = banner;
            _collapsedBannerWidth = MeasureTextWidthDip(banner, isSynced ? _collapsedLyricFmt.get() : _titleFmt.get(), 220.0);
        }
        double timerChrome = showTimer ? 44.0 : 0.0;
        double notifChrome = showNotif ? 8.0 : 0.0;
        double desired = std::max(212.0, _collapsedBannerWidth + (isSynced ? 62.0 : 68.0) + timerChrome + notifChrome);
        double maxMediaW = (isSynced ? 286.0 : 256.0) + (showTimer ? 42.0 : 0.0);
        cw = std::max(cw, std::min(maxMediaW, desired));
    } else if (showTimer) {
        double timerTargetW = _timerModeStopwatch
            ? (_stopwatchElapsedSec >= 3600.0 ? 222.0 : (_stopwatchLaps.empty() ? 194.0 : 210.0))
            : ((_timerRemainingSec >= 3599.0 || _timerPresetSec >= 3600) ? 206.0 : 188.0);
        cw = std::max(cw, timerTargetW);
    }
    outW = std::min(_settings.expandedWidth, cw);
    outH = _settings.collapsedHeight;
}

double NotchWindow::GetTargetCornerRadius(IslandVisualState state) const {
    if (_settings.displayMode == NotchDisplayMode::AttachedNotch) {
        switch (state) {
            case IslandVisualState::Expanded: return 26.0;
            case IslandVisualState::NotificationPeek: return 17.0;
            case IslandVisualState::SystemOsdPeek: return 15.0;
            default: return 14.0;
        }
    }
    double cw = 0, ch = 0;
    GetTargetDimensions(IslandVisualState::Collapsed, cw, ch);
    switch (state) {
        case IslandVisualState::Expanded: return 24.0;
        case IslandVisualState::NotificationPeek: return 17.0;
        case IslandVisualState::SystemOsdPeek: return 15.0;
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
    }

    _visualState = targetState;
    if (targetState == IslandVisualState::Collapsed) {
        _manualForceVisible = false;
        if (!_isAutoHidden) ScheduleWorkingSetTrim(3500);
    }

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
        Render();
        return;
    }
    StartSpring(w, h, r, targetState != IslandVisualState::Collapsed);
}

void NotchWindow::StartSpring(double w, double h, double r, bool isExpanding) {
    _targetW = w;
    _targetH = h;
    _targetR = r;
    _springIsExpanding = isExpanding;
    if (!isExpanding) {
        SyncPopupEditors(true);
    }
    if (!_springActive && _hwnd) {
        QueryPerformanceCounter(&_lastSpringTicks);
        _springActive = true;
        SetTimer(_hwnd, kTimerSpring, 8, nullptr);
    }
}

void NotchWindow::StopSpring() {
    if (_springActive && _hwnd) {
        KillTimer(_hwnd, kTimerSpring);
    }
    _springActive = false;
    SyncPopupEditors(false);
}

void NotchWindow::StepSpringValue(double& value, double& velocity, double target, double omega, double zeta, double dt) {
    double accel = (omega * omega * (target - value)) - (2.0 * zeta * omega * velocity);
    velocity += accel * dt;
    value += velocity * dt;
}

void NotchWindow::StepSpringTick() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    double dt = std::clamp((now.QuadPart - _lastSpringTicks.QuadPart) / static_cast<double>(_qpcFreq.QuadPart), 0.001, 0.025);
    _lastSpringTicks = now;

    int refMs = _springIsExpanding ? _settings.expandDurationMs : _settings.collapseDurationMs;
    double speedScale = std::clamp(240.0 / std::max(80.0, static_cast<double>(refMs)), 0.65, 1.75);

    double omegaW = (_springIsExpanding ? 13.8 : 15.5) * speedScale;
    double zetaW = _springIsExpanding ? 0.83 : 0.92;
    double omegaH = (_springIsExpanding ? 14.0 : 16.0) * speedScale;
    double zetaH = _springIsExpanding ? 0.90 : 0.96;
    double omegaR = omegaH;
    double zetaR = _springIsExpanding ? 0.92 : 0.96;

    int steps = std::max(1, static_cast<int>(std::ceil(dt / 0.004)));
    double h = dt / steps;
    for (int i = 0; i < steps; ++i) {
        StepSpringValue(_animW, _velW, _targetW, omegaW, zetaW, h);
        StepSpringValue(_animH, _velH, _targetH, omegaH, zetaH, h);
        StepSpringValue(_animR, _velR, _targetR, omegaR, zetaR, h);
    }

    bool settled =
        std::abs(_targetW - _animW) < 0.12 && std::abs(_velW) < 1.2 &&
        std::abs(_targetH - _animH) < 0.12 && std::abs(_velH) < 1.2 &&
        std::abs(_targetR - _animR) < 0.10;

    if (settled) {
        _animW = _targetW;
        _animH = _targetH;
        _animR = _targetR;
        _velW = _velH = _velR = 0.0;
        StopSpring();
    }

    Render();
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
    float clampedR = std::clamp(static_cast<float>(_animR), 3.0f, std::max(3.5f, maxR));
    float topRadius = 0.0f;
    float topMargin = 0.0f;

    if (_settings.displayMode == NotchDisplayMode::FloatingPill) {
        float openRatio = _isUsingCurvedLens ? static_cast<float>(1.0 - lensRatio) : 1.0f;
        topRadius = clampedR * openRatio;
        topMargin = static_cast<float>(_settings.pillTopMargin * openRatio);
    }

    if (!_isAutoHidden && lensRatio <= 0.001) {
        _isUsingCurvedLens = false;
    }

    float ox = static_cast<float>((_winW - w) * 0.5);
    float oy = topMargin;

    bool fullyHidden = _isAutoHidden && _isAutoHideFullscreen && !_settings.showAutoHideTopLine && h <= 8.5f;
    if (!fullyHidden) {
        winrt::com_ptr<ID2D1PathGeometry> fillGeom, rimGeom;
        _d2d.BuildNotchContour(ox, oy, w, h, topRadius, clampedR, static_cast<float>(lensRatio), fillGeom, rimGeom);

        uint32_t bgArgb = 0xFF000000u;
        uint32_t accentArgb = 0xFF60A5FAu;
        NotchSettings::ParseHexColor(_settings.backgroundHex, bgArgb);
        NotchSettings::ParseHexColor(_settings.accentHex, accentArgb);

        float masterAlpha = _isAutoHidden && (_isAutoHideFullscreen || !_settings.showAutoHideTopLine)
            ? std::clamp(static_cast<float>((h - 7.5f) / 14.0f), 0.0f, 1.0f)
            : 1.0f;

        if (masterAlpha > 0.01f && fillGeom) {
            winrt::com_ptr<ID2D1SolidColorBrush> bgBrush, rimBrush, edgeBrush;
            rt->CreateSolidColorBrush(ArgbToColorF(bgArgb, masterAlpha), bgBrush.put());
            rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, static_cast<float>(0.24 * lensRatio * masterAlpha)), rimBrush.put());
            rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, static_cast<float>(0.11 * (1.0 - lensRatio) * masterAlpha)), edgeBrush.put());

            rt->FillGeometry(fillGeom.get(), bgBrush.get());
            if (rimGeom && lensRatio > 0.01) {
                rt->DrawGeometry(rimGeom.get(), rimBrush.get(), 0.9f);
            } else if (_settings.displayMode == NotchDisplayMode::FloatingPill && edgeBrush && lensRatio < 0.2) {
                rt->DrawGeometry(fillGeom.get(), edgeBrush.get(), 0.8f);
            }

            if (lensRatio > 0.45 && _isAutoHidden && !_isAutoHideFullscreen && _settings.showAutoHideTopLine) {
                RenderAutoHideBezelDots(rt, ox, oy, w, static_cast<float>(lensRatio * masterAlpha), accentArgb);
            }

            winrt::com_ptr<ID2D1Layer> clipLayer;
            bool pushedLayer = SUCCEEDED(rt->CreateLayer(clipLayer.put())) && clipLayer;
            if (pushedLayer) {
                rt->PushLayer(
                    D2D1::LayerParameters(D2D1::InfiniteRect(), fillGeom.get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE),
                    clipLayer.get());
            }

            if (lensRatio < 0.35 && _visualState == IslandVisualState::Collapsed && h >= 18.0f) {
                float cAlpha = masterAlpha * std::clamp(static_cast<float>((0.35 - lensRatio) / 0.35), 0.0f, 1.0f);
                RenderCollapsedContent(rt, ox, oy, w, h, cAlpha, accentArgb);
            } else if (lensRatio < 0.25 && _visualState == IslandVisualState::NotificationPeek && h >= 36.0f) {
                float cAlpha = masterAlpha * std::clamp((h - 36.0f) / 14.0f, 0.0f, 1.0f);
                RenderNotificationPeek(rt, ox, oy, w, h, cAlpha, accentArgb);
            } else if (lensRatio < 0.25 && _visualState == IslandVisualState::SystemOsdPeek && h >= 30.0f) {
                float cAlpha = masterAlpha * std::clamp((h - 30.0f) / 12.0f, 0.0f, 1.0f);
                RenderSystemOsdPeek(rt, ox, oy, w, h, cAlpha, accentArgb);
            } else if (lensRatio < 0.20 && _visualState == IslandVisualState::Expanded && h >= 72.0f) {
                float cAlpha = masterAlpha * std::clamp((h - 72.0f) / 36.0f, 0.0f, 1.0f);
                RenderExpandedTabContent(rt, ox, oy, w, h, cAlpha, accentArgb);
            }

            if (pushedLayer) {
                rt->PopLayer();
            }
        }
    }

    int pxX = _screen.left + (_screen.width - _d2d.SurfaceWidthPx()) / 2;
    int pxY = _screen.top;
    _d2d.EndDrawAndPresent(_hwnd, pxX, pxY);
    SyncPopupEditors(false);
}

void NotchWindow::EvaluateAutoVisibility() {
    if (!_hwnd) return;
    auto obs = Win32Helper::DetectPrimaryTopObstruction(_hwnd, std::max(100.0, _animW * 0.5 + 24.0));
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
        _hwnd,
        _isAutoHidden ? (isEffectivelyFullscreen ? 58.0 : 64.0) : std::max(90.0, _animW * 0.5 + 10.0),
        isEffectivelyFullscreen ? 2.5 : (_isAutoHidden ? 9.0 : 6.0));

    bool fullscreenDwellTriggered = false;
    if (isEffectivelyFullscreen && cursorInTrigger) {
        if (_fullscreenTopDwellStart == std::chrono::steady_clock::time_point{}) {
            _fullscreenTopDwellStart = now;
        }
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - _fullscreenTopDwellStart).count();
        fullscreenDwellTriggered = ms >= 220;
    } else {
        _fullscreenTopDwellStart = {};
    }

    if ((!isEffectivelyFullscreen && cursorInTrigger) || fullscreenDwellTriggered) {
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
        Win32Helper::IsCursorOverRect(_hwnd, ox, oy, static_cast<int>(_animW), static_cast<int>(_animH)));
    bool shouldHide = ComputeAutoVisibilityDecision(obs, now, cursorInNotch);
    SetAutoHidden(shouldHide, isEffectivelyFullscreen);
}

bool NotchWindow::ComputeAutoVisibilityDecision(const WindowObstructionState& obs, std::chrono::steady_clock::time_point now, bool cursorInNotch) const {
    if (_settings.visibilityMode == NotchVisibilityMode::AlwaysVisible) {
        _idleSince = {};
        _topBarDodgeEnterSince = {};
        _topBarDodgeExitSince = {};
        return false;
    }

    bool activePeek = (_visualState == IslandVisualState::NotificationPeek || _visualState == IslandVisualState::SystemOsdPeek);
    bool keepMiniActive = _settings.keepMiniOnMediaOrTimer &&
        ((_mediaState.hasSession && _mediaState.isPlaying) || _timerRunning);

    bool isInteracting = (_visualState == IslandVisualState::Expanded) || activePeek ||
        _isPinned || IsEditingText() || cursorInNotch || (now < _topEdgeHoldUntil);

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
                if (std::chrono::duration_cast<std::chrono::milliseconds>(now - _topBarDodgeEnterSince).count() >= 80) return true;
            } else {
                _topBarDodgeEnterSince = {};
                if (_isAutoHidden && !_settings.hideInMaximizedApps) {
                    if (_topBarDodgeExitSince == std::chrono::steady_clock::time_point{}) _topBarDodgeExitSince = now;
                    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - _topBarDodgeExitSince).count() < 260) return true;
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

    std::string hoverKey;
    for (int i = static_cast<int>(_hits.size()) - 1; i >= 0; --i) {
        const auto& h = _hits[i];
        if (dipX >= h.x && dipX <= h.x + h.w && dipY >= h.y && dipY <= h.y + h.h) {
            hoverKey = h.action + "|" + h.arg + "|" + std::to_string(h.index);
            break;
        }
    }
    if (hoverKey != _lastHoverKey) {
        _lastHoverKey = std::move(hoverKey);
        if (!_springActive) Render();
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
                SetTimer(_hwnd, kTimerNotifPeekTimeout, std::min(1600, std::max(800, _settings.notificationPopupDurationMs)), nullptr);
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
    if (!_lastHoverKey.empty()) {
        _lastHoverKey.clear();
        if (!_springActive) Render();
    }
    if (!_draggingSliderAction.empty()) return;

    if (_visualState == IslandVisualState::NotificationPeek) {
        _peekTimeoutPaused = false;
        SetTimer(_hwnd, kTimerNotifPeekTimeout, std::min(1600, std::max(800, _settings.notificationPopupDurationMs)), nullptr);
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
    bool inDockOrHeader = (dipY < oy + 32.0) || (dipY > oy + _animH - 34.0);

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
    }

    int n = static_cast<int>(_visibleTabs.size());
    _currentTabIdx = delta < 0 ? (_currentTabIdx + 1) % n : (_currentTabIdx - 1 + n) % n;
    SyncHardwareDemandMode();
    SyncPopupEditors(false);
    Render();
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
            _cachedArtBitmap = nullptr; // invalidate when art signature changes below
            if (!_mediaState.hasSession) {
                _lastMediaTrackKey.clear();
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
                    _lastMediaTrackKey = key;
                    _lyricsResult = {};
                    _lyricsScrollOffset = 0.0f;
                    _lyricsManualScroll = false;
                    _musicUserPinnedLyrics = false;
                    _musicUserHidLyrics = false;
                    if (_settings.enableMediaModule) {
                        _lyrics.RequestLyrics(_mediaState.title, _mediaState.artist, _mediaState.albumTitle,
                                              _mediaState.durationSec, _settings.enableAsianLyricsSources);
                    }
                }
            }
            if (_visualState == IslandVisualState::Collapsed && !_isAutoHidden) {
                double w = 0, h = 0;
                GetTargetDimensions(IslandVisualState::Collapsed, w, h);
                if (std::abs(w - _targetW) > 1.5 || std::abs(h - _targetH) > 1.5) {
                    StartSpring(w, h, GetTargetCornerRadius(IslandVisualState::Collapsed), false);
                }
            }
            SyncAnimatedTimers();
            Render();
            return 0;
        }

        case kWmLyricsChanged:
            _lyricsResult = _lyrics.CurrentResult();
            _lyricsScrollOffset = 0.0f;
            _lyricsManualScroll = false;
            if (_visualState == IslandVisualState::Collapsed && !_isAutoHidden) {
                double w = 0, h = 0;
                GetTargetDimensions(IslandVisualState::Collapsed, w, h);
                if (std::abs(w - _targetW) > 1.5) {
                    StartSpring(w, h, GetTargetCornerRadius(IslandVisualState::Collapsed), false);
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
                    _peekNotif = *item;
                    _hasPeekNotif = true;
                    _peekTimeoutPaused = false;
                    SetAutoHidden(false, _isAutoHideFullscreen, true);
                    TransitionToState(IslandVisualState::NotificationPeek);
                    SetTimer(hwnd, kTimerNotifPeekTimeout, std::max(1500, _settings.notificationPopupDurationMs), nullptr);
                }
            }
            return 0;
        }

        case kWmOsdEvent: {
            std::unique_ptr<SystemOsdEvent> evt(reinterpret_cast<SystemOsdEvent*>(lParam));
            if (evt && _settings.enableSystemOsd && _visualState != IslandVisualState::Expanded) {
                _activeOsd = *evt;
                _hasActiveOsd = true;
                _peekTimeoutPaused = false;
                SetAutoHidden(false, _isAutoHideFullscreen, true);
                TransitionToState(IslandVisualState::SystemOsdPeek);
                SetTimer(hwnd, kTimerOsdPeekTimeout, 1800, nullptr);
            }
            return 0;
        }

        case WM_POWERBROADCAST:
            _osd.HandlePowerBroadcast(wParam);
            return TRUE;

        case WM_TIMER:
            if (wParam == kTimerSpring) StepSpringTick();
            else if (wParam == kTimerVisibility) EvaluateAutoVisibility();
            else if (wParam == kTimerCollapseDelay) {
                KillTimer(hwnd, kTimerCollapseDelay);
                if (!_isPinned && !_isMouseOver && !IsEditingText() && _visualState == IslandVisualState::Expanded) {
                    TransitionToState(IslandVisualState::Collapsed);
                }
            } else if (wParam == kTimerMascot) {
                if ((!_isAutoHidden && _visualState == IslandVisualState::Collapsed) ||
                    (_isAutoHidden && _isUsingCurvedLens)) {
                    ++_mascotTick;
                    _blinkStep = 1;
                    SetTimer(hwnd, kTimerBlinkAnim, 45, nullptr);
                }
            } else if (wParam == kTimerBlinkAnim) {
                if (_blinkStep == 1) _eyeScaleY = 0.15f;
                else if (_blinkStep == 2) { _eyeScaleY = 1.0f; _eyeShiftX = (_mascotTick % 4 == 0) ? 1.8f : ((_mascotTick % 4 == 2) ? -1.4f : 0.0f); }
                else if (_blinkStep == 3) { _eyeScaleY = 1.0f; _eyeShiftX = (_mascotTick % 4 == 0) ? 1.8f : ((_mascotTick % 4 == 2) ? -1.4f : 0.0f); }
                else {
                    _eyeScaleY = 1.0f;
                    _eyeShiftX = 0.0f;
                    KillTimer(hwnd, kTimerBlinkAnim);
                }
                ++_blinkStep;
                Render();
            } else if (wParam == kTimerTrimMem) {
                KillTimer(hwnd, kTimerTrimMem);
                Win32Helper::TrimProcessWorkingSet();
            } else if (wParam == kTimerEqualizer) {
                ++_eqTick;
                if (_visualState == IslandVisualState::Collapsed && !_isAutoHidden && !_springActive &&
                    ShouldShowMediaInCollapsedPill()) {
                    double w = 0, h = 0;
                    GetTargetDimensions(IslandVisualState::Collapsed, w, h);
                    if (std::abs(w - _targetW) > 6.0) {
                        StartSpring(w, h, GetTargetCornerRadius(IslandVisualState::Collapsed), false);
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
                        _peekNotif = _queuedPeekNotif;
                        _hasPeekNotif = true;
                        _hasQueuedPeekNotif = false;
                        _peekTimeoutPaused = false;
                        TransitionToState(IslandVisualState::NotificationPeek);
                        SetTimer(hwnd, kTimerNotifPeekTimeout, std::max(1500, _settings.notificationPopupDurationMs), nullptr);
                    } else {
                        _hasQueuedPeekNotif = false;
                        TransitionToState(IslandVisualState::Collapsed);
                        EvaluateAutoVisibility();
                    }
                }
            } else if (wParam == kTimerNotesAutoSave) {
                KillTimer(hwnd, kTimerNotesAutoSave);
                if (_notesDirty) {
                    _notesData.updatedAt = TodoService::NowIso8601();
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
