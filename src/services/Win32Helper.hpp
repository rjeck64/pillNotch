#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <string>
#include <vector>

namespace pn {

struct ScreenBounds {
    int left = 0;
    int top = 0;
    int width = 0;
    int height = 0;
    double scaleX = 1.0;
    double scaleY = 1.0;
};

struct WindowObstructionState {
    bool isFullscreen = false;
    bool isExclusiveFullscreen = false;
    bool isMaximizedOrCoveringTopCenter = false;
    bool isCursorInTopHeaderBand = false;
    std::string activeProcessName;
    std::string activeWindowTitle;
};

struct RunningAppInfo {
    std::string processName;
    std::string sampleTitle;
};

class Win32Helper {
public:
    static constexpr UINT kWmHotkey = WM_HOTKEY;
    static constexpr UINT kModAlt = MOD_ALT;
    static constexpr UINT kModControl = MOD_CONTROL;
    static constexpr UINT kModShift = MOD_SHIFT;
    static constexpr UINT kModNorepeat = MOD_NOREPEAT;

    static void EnableDarkTitleBar(HWND hwnd);
    static void HideFromAltTab(HWND hwnd);
    static void SetWindowClickThrough(HWND hwnd, bool clickThrough);
    static void TrimProcessWorkingSet();

    static ScreenBounds GetPrimaryScreenBounds(HWND referenceHwnd = nullptr);
    static bool TryGetCursorPosition(POINT& pt);
    static bool IsCursorInTopCenterTriggerZone(HWND hwnd, double halfWidthDip, double triggerHeightDip);
    static bool IsCursorOverRect(HWND hwnd, int leftDip, int topDip, int widthDip, int heightDip);

    static std::string GetProcessNameForWindow(HWND hWnd);
    static std::string GetWindowTitleText(HWND hWnd);
    static std::string GetForegroundUserAppProcessName(HWND selfHwnd);
    static std::vector<RunningAppInfo> GetRunningTopLevelWindowApps(HWND selfHwnd);

    static WindowObstructionState DetectPrimaryTopObstruction(HWND selfHwnd, double notchBandHalfWidthDip = 120.0);

    static bool IsAutoStartEnabled();
    static bool SetAutoStartEnabled(bool enable);
};

} // namespace pn
