#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "config/NotchSettings.hpp"
#include "services/Win32Helper.hpp"
#include "ui/D2DRenderer.hpp"
#include "ui/OwnedTextPopup.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace pn {

class SettingsWindow {
public:
    enum class UpdateCheckStatus { Idle, Checking, UpToDate, Available, Error };
    std::function<void()> onSettingsChanged;
    std::function<void()> onRecenterRequested;
    std::function<void()> onTestNotificationRequested;

    explicit SettingsWindow(NotchSettings& settings);
    ~SettingsWindow();

    SettingsWindow(const SettingsWindow&) = delete;
    SettingsWindow& operator=(const SettingsWindow&) = delete;

    void Show(HINSTANCE hInstance, const std::string& section = "General");
    void Close();
    bool IsOpen() const { return _hwnd != nullptr && IsWindow(_hwnd); }

private:
    struct SettingHit {
        float x = 0.0f;
        float y = 0.0f;
        float w = 0.0f;
        float h = 0.0f;
        std::string action;
        std::string arg;
        int index = 0;
    };

    static LRESULT CALLBACK WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK SearchEditProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void LayoutSearchEdit();

    void RenderToDc(HDC hdc);
    void SelectSectionName(const std::string& section);
    void RefreshRunningApps();
    void RefreshMonitors();
    void StartUpdateCheck();
    void ApplyChange(bool notifyNotch = true);

    float DrawModuleWireframeCard(ID2D1DCRenderTarget* rt, float x, float y, float w, float h,
                                  const std::string& moduleKey, const std::string& styleKey,
                                  const wchar_t* label, bool selected,
                                  ID2D1Brush* whiteBrush, ID2D1Brush* mutedBrush,
                                  ID2D1Brush* accentBrush, ID2D1Brush* cardBrush, ID2D1Brush* chipBrush,
                                  ID2D1Brush* previewBgBrush, ID2D1Brush* borderBrush);

    NotchSettings& _settings;
    HWND _hwnd = nullptr;
    HWND _searchEdit = nullptr;
    WNDPROC _origSearchEditProc = nullptr;
    HFONT _searchFont = nullptr;
    HBRUSH _searchBgBrush = nullptr;
    D2DRenderer _d2d;
    double _dpiScale = 1.0;
    int _clientDipW = 820;
    int _clientDipH = 580;

    winrt::com_ptr<IDWriteTextFormat> _h1Fmt;
    winrt::com_ptr<IDWriteTextFormat> _h2Fmt;
    winrt::com_ptr<IDWriteTextFormat> _bodyFmt;
    winrt::com_ptr<IDWriteTextFormat> _subFmt;
    winrt::com_ptr<IDWriteTextFormat> _centerFmt;
    winrt::com_ptr<IDWriteTextFormat> _chipFmt;

    int _activePage = 0;
    float _scrollY = 0.0f;
    float _maxScrollY = 0.0f;
    std::string _searchQuery;
    double _hoverDipX = -1000.0;
    double _hoverDipY = -1000.0;
    int _lastHoverIdx = -1;
    bool _isMouseOver = false;

    std::vector<SettingHit> _hits;
    std::vector<RunningAppInfo> _runningApps;
    std::vector<MonitorInfoEx> _monitors;

    OwnedTextPopup _hexPopup;
    std::string _editingHexTarget;

    UpdateCheckStatus _updateStatus = UpdateCheckStatus::Idle;
    std::wstring _updateSubtitle;
    std::wstring _updateLatestTag;
    std::wstring _updateReleaseUrl;
    std::shared_ptr<std::atomic<bool>> _aliveToken;
};

} // namespace pn
