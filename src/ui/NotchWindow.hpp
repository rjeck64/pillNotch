#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

#include "config/NotchSettings.hpp"
#include "services/HardwareMonitorService.hpp"
#include "services/LyricsService.hpp"
#include "services/MediaControlService.hpp"
#include "services/NotificationListenerService.hpp"
#include "services/PersistenceServices.hpp"
#include "services/SystemOsdService.hpp"
#include "services/Win32Helper.hpp"
#include "ui/D2DRenderer.hpp"
#include "ui/OwnedTextPopup.hpp"

#include <chrono>
#include <functional>
#include <string>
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
    void GetTargetDimensions(IslandVisualState state, double& outW, double& outH) const;
    double GetTargetCornerRadius(IslandVisualState state) const;
    void TransitionToState(IslandVisualState targetState, bool animate = true);
    void StartSpring(double w, double h, double r, bool isExpanding);
    void StopSpring();
    void StepSpringTick();

    void Render();
    void EvaluateAutoVisibility();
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
    void SwitchToTabKey(const std::string& key);
    void SyncHardwareDemandMode();
    void SyncAnimatedTimers();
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
    winrt::com_ptr<ID2D1Bitmap> EnsureFileIconBitmap(const std::string& pathUtf8);
    std::string FormatFileMetadataSummary(const std::string& pathUtf8);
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
    NotificationListenerService _notif;
    SystemOsdService _osd;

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
    LARGE_INTEGER _lastSpringTicks{};
    LARGE_INTEGER _qpcFreq{};

    std::vector<std::string> _visibleTabs;
    int _currentTabIdx = 0;

    // Mascot & Marquee / Equalizer
    int _mascotTick = 0;
    float _eyeScaleY = 1.0f;
    float _eyeShiftX = 0.0f;
    int _blinkStep = 0;
    int _eqTick = 0;
    bool _eqTimerActive = false;
    bool _playbackTickActive = false;

    // Visibility debounce timers
    mutable std::chrono::steady_clock::time_point _idleSince{};
    mutable std::chrono::steady_clock::time_point _topBarDodgeEnterSince{};
    mutable std::chrono::steady_clock::time_point _topBarDodgeExitSince{};
    std::chrono::steady_clock::time_point _topEdgeHoldUntil{};
    std::chrono::steady_clock::time_point _fullscreenTopDwellStart{};

    // Peek States (with collision queue so OSD and Notifications never drop each other)
    bool _hasPeekNotif = false;
    NotificationItem _peekNotif{};
    bool _hasQueuedPeekNotif = false;
    NotificationItem _queuedPeekNotif{};
    bool _hasActiveOsd = false;
    SystemOsdEvent _activeOsd{};
    bool _peekTimeoutPaused = false;
    std::string _draggingSliderAction;
    UiHitTarget _draggingSliderRect{};

    // Interactive Hit Targets
    std::vector<UiHitTarget> _hits;
    double _hoverDipX = -1000.0;
    double _hoverDipY = -1000.0;
    std::string _lastHoverKey;
    bool _musicUserPinnedLyrics = false;
    bool _musicUserHidLyrics = false;

    // Media & Lyrics State
    NotchMediaState _mediaState{};
    LyricsResult _lyricsResult{};
    std::string _lastMediaTrackKey;
    std::chrono::steady_clock::time_point _lastMediaActiveTime{};
    bool _collapsedMediaTimedOut = true;
    std::vector<uint8_t> _cachedArtSig;
    winrt::com_ptr<ID2D1Bitmap> _cachedArtBitmap;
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
    std::unordered_map<std::string, std::string> _fileMetaCache;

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
    bool _sysShowProcesses = false;

    // Owned Popups for Real Keyboard Text Entry inside Layered Window
    OwnedTextPopup _notesPopup;
    OwnedTextPopup _findPopup;
    OwnedTextPopup _inlinePopup;
    InlinePopupKind _inlineKind = InlinePopupKind::None;
    std::string _inlineTargetId;
    UiHitTarget _inlineRect{};
};

} // namespace pn
