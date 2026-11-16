#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <functional>
#include <string>

namespace pn {

class TrayService {
public:
    std::function<void()> onToggleExpand;
    std::function<void()> onTogglePin;
    std::function<void()> onToggleMode;
    std::function<void()> onToggleAutoHide;
    std::function<void()> onRecenter;
    std::function<void(const std::string&)> onOpenSettings;
    std::function<void()> onExit;

    TrayService() = default;
    ~TrayService();

    TrayService(const TrayService&) = delete;
    TrayService& operator=(const TrayService&) = delete;

    bool Initialize(HINSTANCE hInstance);
    void Shutdown();
    void UpdateState(bool isPinned, bool isNotchMode, bool isAutoHideActive);

private:
    static LRESULT CALLBACK WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void AddOrRefreshIcon();
    void ShowContextMenu();
    static HICON CreatePillTrayIconHandle();

    HWND _hwnd = nullptr;
    HICON _icon = nullptr;
    UINT _taskbarCreatedMsg = 0;
    bool _iconAdded = false;
    bool _isPinned = false;
    bool _isNotchMode = true;
    bool _isAutoHideActive = true;
};

} // namespace pn
