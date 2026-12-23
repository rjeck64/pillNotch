#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

#include "config/NotchSettings.hpp"
#include "services/DeviceBatteryService.hpp"
#include "services/HardwareMonitorService.hpp"
#include "services/LyricsService.hpp"
#include "services/MediaControlService.hpp"
#include "services/NotificationListenerService.hpp"
#include "services/PersistenceServices.hpp"
#include "services/SystemOsdService.hpp"
#include "services/Win32Helper.hpp"
#include "ui/D2DRenderer.hpp"
#include "ui/OwnedTextPopup.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace pn {

enum class IslandVisualState {
    Collapsed = 0,
    NotificationPeek = 1,
    SystemOsdPeek = 2,
    Expanded = 3
};

struct UiHitTarget {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    std::string action;
    std::string arg;
    int index = -1;
};

class NotchWindow {
public:
    std::function<void(bool isPinned, bool isNotchMode, bool isAutoHide)> onStateChanged;
    std::function<void(const std::string&)> onOpenSettings;
    std::function<void()> onExitRequested;

    explicit NotchWindow(NotchSettings& settings);
    ~NotchWindow();

    bool Create(HINSTANCE hInstance);
    void Destroy();
    HWND Handle() const { return _hwnd; }
    bool IsPinned() const { return _isPinned; }

    void ToggleExpandFromTray();
    void TogglePin();
    void ToggleDisplayMode();
    void ToggleAutoHideMode();
    void RecenterWindow();
    void ApplySettings();

    void TriggerNotificationPreview() { _notif.TriggerTestNotification(); }
    static D2D1_COLOR_F ResolveNotifAccentColor(const std::string& appName, float alpha = 1.0f);

private:
    enum class InlinePopupKind {
        None = 0,
        TodoAdd = 1,
        TodoEdit = 2,
        TimerCustom = 3
    };

    static LRESULT CALLBACK WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void UpdateWindowPlacementAndSurface();
    void ComputeFullWindowDims(double& outW, double& outH) const;
    bool EnsureSurfaceForTarget(double targetW, double targetH);
    void TryShrinkSurfaceToCompact();
    ScreenBounds ResolveTargetScreenBounds() const;
    void GetTargetDimensions(IslandVisualState state, double& outW, double& outH) const;
    double GetTargetCornerRadius(IslandVisualState state) const;
    void TransitionToState(IslandVisualState targetState, bool animate = true);
    void StartSpring(double w, double h, double r, bool isExpanding, bool hidePopupsOnShrink = true);
    void TriggerBubblePulse(double dvW, double dvH, double dvR = 0.0);
    void StopSpring();
    bool IsAnyAnimActive() const;
    void EnsureAnimLoopStarted();
    void SetAnimLoopActive(bool active);
    void StepAnimationTick();
    bool ComputeDockHover(double dipX, double dipY) const;

    void Render();
    void EvaluateAutoVisibility();
    void UpdateIdleMascotState();
    void SetAutoHidden(bool hidden, bool isFullscreen = false, bool deferStateTransition = false);
    bool ComputeAutoVisibilityDecision(const WindowObstructionState& obs, std::chrono::steady_clock::time_point now, bool cursorInNotch) const;
    void ScheduleWorkingSetTrim(int delayMs);

    void RegisterGlobalHotkey();
    void UnregisterGlobalHotkey();
    void ShowContextMenu(int screenX, int screenY);

    void OnMouseMove(int xPx, int yPx);
    void OnMouseLeave();
    void OnLeftButtonDown(int xPx, int yPx);
    void OnLeftButtonUp(int xPx, int yPx);
    void OnLeftButtonDoubleClick(int xPx, int yPx);
    void OnRightButtonUp(int xPx, int yPx);
    void OnMouseWheel(int delta, int xPx, int yPx);
    void OnDropFiles(HDROP hDrop);

    static void StepSpringValue(double& value, double& velocity, double target, double omega, double zeta, double dt);

    // Implemented in NotchTabs.cpp
    const std::string& CurrentTabKey() const;
    void SwitchToTabIndex(int newIdx, int directionHint = 0);
    void SwitchToTabKey(const std::string& key);
    void SyncLyricsPanelAnim(bool animate = true);
    void StartNotifPeekAnim(int durationMs);
    void SyncHardwareDemandMode();
    void SyncAnimatedTimers();
    void EnsureNotesPopup();
    void EnsureFindPopup();
    void EnsureInlinePopup();
    void SyncPopupEditors(bool forceHide = false);
    void OpenInlinePopup(InlinePopupKind kind, const std::string& initialText, const std::string& targetId,
                         float dipX, float dipY, float dipW, float dipH);
    void CloseInlinePopup(bool commit);
    bool IsEditingText() const;
    void TickTimerStopwatch();
    void ResetTimer(int presetSec);
    bool IsPointInRect(double x, double y, float rx, float ry, float rw, float rh) const {
        return x >= rx && x <= rx + rw && y >= ry && y <= ry + rh;
    }

    void RenderAutoHideBezelDots(ID2D1DCRenderTarget* rt, float ox, float oy, float w, float alpha, uint32_t accentArgb);
    void RenderCollapsedContent(ID2D1DCRenderTarget* rt, float ox, float oy, float w, float h, float alpha, uint32_t accentArgb);
    void RenderNotificationPeek(ID2D1DCRenderTarget* rt, float ox, float oy, float w, float h, float alpha, uint32_t accentArgb);
    void RenderSystemOsdPeek(ID2D1DCRenderTarget* rt, float ox, float oy, float w, float h, float alpha, uint32_t accentArgb);
    void RenderExpandedTabContent(ID2D1DCRenderTarget* rt, float ox, float oy, float w, float h, float alpha, uint32_t accentArgb);

    bool DispatchHitAction(const UiHitTarget& hit, double dipX, double dipY, bool isDoubleClick, bool isRightClick);
    void ApplySliderDragAt(double dipX);

    winrt::com_ptr<ID2D1Bitmap> EnsureMediaArtBitmap();
    winrt::com_ptr<ID2D1Bitmap> EnsureNotifAvatarBitmap();
    winrt::com_ptr<ID2D1Bitmap> EnsureFileIconBitmap(const std::string& pathUtf8);
    double MeasureTextWidthDip(const std::string& utf8, IDWriteTextFormat* fmt, double maxW = 600.0) const;
    std::string GetCollapsedMediaBannerText(bool& outIsSyncedLyric) const;
    bool ShouldShowMediaInCollapsedPill() const;
    bool ShouldShowMusicLyricsPanel() const;
    void AddShelfFiles(const std::vector<std::string>& paths, bool allowAutoExpand);
    void PasteFilesOrTextToShelf();

    NotchSettings& _settings;
    HWND _hwnd = nullptr;
    D2DRenderer _d2d;
    ScreenBounds _screen{};

    // Text Formats
    winrt::com_ptr<IDWriteTextFormat> _clockFmt;
    winrt::com_ptr<IDWriteTextFormat> _tabLabelFmt;
    winrt::com_ptr<IDWriteTextFormat> _titleFmt;
    winrt::com_ptr<IDWriteTextFormat> _subFmt;
    winrt::com_ptr<IDWriteTextFormat> _smallLeftFmt;
    winrt::com_ptr<IDWriteTextFormat> _smallBoldLeftFmt;
    winrt::com_ptr<IDWriteTextFormat> _smallRightFmt;
    winrt::com_ptr<IDWriteTextFormat> _bigDigitalFmt;
    winrt::com_ptr<IDWriteTextFormat> _statNumFmt;
    winrt::com_ptr<IDWriteTextFormat> _microFmt;
    winrt::com_ptr<IDWriteTextFormat> _collapsedLyricFmt;
    winrt::com_ptr<IDWriteTextFormat> _titleLeftFmt;
    winrt::com_ptr<IDWriteTextFormat> _lyricActiveFmt;
    winrt::com_ptr<IDWriteTextFormat> _netDownFmt;
    winrt::com_ptr<IDWriteTextFormat> _centeredSmallFmt;
    winrt::com_ptr<IDWriteTextFormat> _timerDigitalFmt;
    winrt::com_ptr<IDWriteTextFormat> _collapsedTimerNumFmt;

    // Native Core Services
    MediaControlService _media;
    LyricsService _lyrics;
    HardwareMonitorService _hw;
    DeviceBatteryService _devices;
    NotificationListenerService _notif;
    SystemOsdService _osd;
    HDEVNOTIFY _devNotifyHid = nullptr;

    // Animation & Island State
    IslandVisualState _visualState = IslandVisualState::Collapsed;
    bool _isPinned = false;
    bool _isMouseOver = false;
    bool _isAutoHidden = false;
    bool _isAutoHideFullscreen = false;
    bool _isUsingCurvedLens = false;
    bool _manualForceVisible = false;
    bool _hotkeyRegistered = false;

    double _winW = 640.0;
    double _winH = 220.0;
    double _animW = 150.0;
    double _animH = 30.0;
    double _animR = 14.0;
    double _velW = 0.0;
    double _velH = 0.0;
    double _velR = 0.0;
    double _targetW = 150.0;
    double _targetH = 30.0;
    double _targetR = 14.0;
    bool _springActive = false;
    bool _springIsExpanding = false;
    double _dockAnim = 0.0;
    double _dockAnimVel = 0.0;
    bool _dockTargetOpen = false;
    bool _dockAnimActive = false;
    std::thread _animThread;
    std::mutex _animMutex;
    std::condition_variable _animCv;
    bool _animStop = false;
    std::atomic<bool> _animRunning{false};
    std::atomic<bool> _animTickPending{false};
    LARGE_INTEGER _lastSpringTicks{};
    LARGE_INTEGER _qpcFreq{};

    std::vector<std::string> _visibleTabs;
    int _currentTabIdx = 0;
    std::string _prevTabKey;
    int _prevTabIdx = -1;
    int _tabTransitionDir = 0;
    double _tabAnim = 1.0;
    double _tabAnimVel = 0.0;
    bool _tabAnimActive = false;

    // Mascot & Marquee / Equalizer
    int _mascotTick = 0;
    float _eyeScaleY = 1.0f;
    float _eyeShiftX = 0.0f;
    float _eyeShiftY = 0.0f;
    float _eyeTargetShiftX = 0.0f;
    float _eyeTargetShiftY = 0.0f;
    int _blinkStep = 0;
    bool _mascotDoubleBlink = false;
    bool _mascotSleepy = false;
    bool _mascotHappy = false;
    double _idleMascotAnim = 0.0;
    double _idleMascotVel = 0.0;
    double _idleMascotTarget = 0.0;
    bool _idleMascotAnimActive = false;
    bool _eyeLookAnimActive = false;
    int _eqTick = 0;
    bool _eqTimerActive = false;
    bool _playbackTickActive = false;
    int _lastClockMinute = -1;
    mutable int _cachedStatusMinute = -1;
    mutable std::wstring _cachedStatusDate;
    mutable std::wstring _cachedStatusTime;
    mutable float _cachedStatusDateW = 0.0f;
    mutable float _cachedStatusTimeW = 0.0f;

    // Visibility debounce timers
    mutable std::chrono::steady_clock::time_point _idleSince{};
    mutable std::chrono::steady_clock::time_point _topBarDodgeEnterSince{};
    mutable std::chrono::steady_clock::time_point _topBarDodgeExitSince{};
    std::chrono::steady_clock::time_point _topEdgeHoldUntil{};
    std::chrono::steady_clock::time_point _fullscreenTopDwellStart{};
    std::chrono::steady_clock::time_point _autoHideTopDwellStart{};
    std::chrono::steady_clock::time_point _trackPeekUntil{};

    // Peek States (with collision queue so OSD and Notifications never drop each other)
    bool _hasPeekNotif = false;
    NotificationItem _peekNotif{};
    bool _hasQueuedPeekNotif = false;
    NotificationItem _queuedPeekNotif{};
    bool _hasActiveOsd = false;
    SystemOsdEvent _activeOsd{};
    bool _peekTimeoutPaused = false;
    std::chrono::steady_clock::time_point _notifPeekStart{};
    double _notifPeekDurationSec = 4.2;
    double _notifPeekResumeBase = 1.0;
    double _notifPeekRemainRatio = 1.0;
    double _notifPeekPulse = 0.0;
    bool _notifPeekAnimActive = false;
    std::string _cachedNotifAvatarPath;
    winrt::com_ptr<ID2D1Bitmap> _cachedNotifAvatarBitmap;
    std::string _draggingSliderAction;
    UiHitTarget _draggingSliderRect{};

    // Interactive Hit Targets
    std::vector<UiHitTarget> _hits;
    double _hoverDipX = -1000.0;
    double _hoverDipY = -1000.0;
    std::string _lastHoverKey;
    bool _lastDockHover = false;
    bool _musicUserPinnedLyrics = false;
    bool _musicUserHidLyrics = false;
    double _lyricsPanelAnim = 0.0;
    double _lyricsPanelVel = 0.0;
    double _lyricsPanelTarget = 0.0;
    bool _lyricsPanelAnimActive = false;

    // Media & Lyrics State
    NotchMediaState _mediaState{};
    LyricsResult _lyricsResult{};
    std::string _lastMediaTrackKey;
    double _lastLyricsReqDurSec = 0.0;
    std::chrono::steady_clock::time_point _lastMediaActiveTime{};
    bool _collapsedMediaTimedOut = true;
    uint64_t _cachedArtVersion = 0;
    winrt::com_ptr<ID2D1Bitmap> _cachedArtBitmap;

    uint32_t _cachedBgArgb = 0xFF000000u;
    uint32_t _cachedAccentArgb = 0xFF60A5FAu;
    winrt::com_ptr<ID2D1PathGeometry> _cachedFillGeom;
    winrt::com_ptr<ID2D1PathGeometry> _cachedRimGeom;
    float _cachedContourOx = -1.0f;
    float _cachedContourOy = -1.0f;
    float _cachedContourW = -1.0f;
    float _cachedContourH = -1.0f;
    float _cachedContourTopR = -1.0f;
    float _cachedContourBotR = -1.0f;
    float _cachedContourLens = -1.0f;
    float _cachedContourEarW = -1.0f;

    float _lyricsScrollOffset = 0.0f;
    bool _lyricsManualScroll = false;
    mutable std::string _collapsedBannerCacheKey;
    mutable double _collapsedBannerWidth = 0.0;

    // Notifications Tab State
    std::vector<NotificationItem> _notifications;
    float _notifScrollOffset = 0.0f;

    // To-Do State
    std::vector<TodoItemRecord> _todos;
    float _todoScrollOffset = 0.0f;

    // Timer & Stopwatch State
    bool _timerModeStopwatch = false;
    int _timerPresetSec = 0;
    double _timerRemainingSec = 0.0;
    double _stopwatchElapsedSec = 0.0;
    bool _timerRunning = false;
    bool _timerFinished = false;
    std::chrono::steady_clock::time_point _timerLastTick{};
    std::vector<double> _stopwatchLaps;
    float _stopwatchLapScroll = 0.0f;

    // File Shelf State
    std::vector<std::string> _shelfPaths;
    float _shelfScrollOffset = 0.0f;
    std::unordered_map<std::string, winrt::com_ptr<ID2D1Bitmap>> _fileIconCache;

    // Notes State
    NotesData _notesData{};
    bool _notesDirty = false;
    bool _notesShowFind = false;
    std::string _notesStatusMsg = "Tersimpan otomatis";
    int _notesLine = 1;
    int _notesCol = 1;
    int _notesLineCount = 1;
    int _notesCharCount = 0;

    // System Monitor State
    HardwareSnapshot _hwSnap{};
    std::vector<double> _cpuHistory;
    std::vector<double> _ramHistory;
    std::vector<double> _gpuHistory;
    std::vector<double> _netHistory;
    float _sysScrollOffset = 0.0f;

    // Connected Devices & Battery State
    DeviceBatteryInfo _laptopBatt{};
    std::vector<DeviceBatteryInfo> _deviceList;
    float _devicesScrollOffset = 0.0f;

    // Owned Popups for Real Keyboard Text Entry inside Layered Window
    OwnedTextPopup _notesPopup;
    OwnedTextPopup _findPopup;
    OwnedTextPopup _inlinePopup;
    InlinePopupKind _inlineKind = InlinePopupKind::None;
    std::string _inlineTargetId;
    UiHitTarget _inlineRect{};
};

} // namespace pn
