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

struct MonitorInfoEx {
    std::string deviceName;
    int index = 1;
    bool isPrimary = false;
    ScreenBounds bounds{};
};

struct WindowObstructionState {
    bool isFullscreen = false;
    bool isExclusiveFullscreen = false;
    bool isMaximizedOrCoveringTopCenter = false;
    bool isCursorInTopHeaderBand = false;
    bool isForegroundMovingOrSizing = false;
    bool isCursorNearTopForSnap = false;
    std::string activeProcessName;
};

struct RunningAppInfo {
    std::string processName;
    std::string sampleTitle;
};

class Win32Helper {
public:
    static void EnableDarkTitleBar(HWND hwnd);
    static void HideFromAltTab(HWND hwnd);
    static void SetWindowClickThrough(HWND hwnd, bool clickThrough);
    static void TrimProcessWorkingSet();

    static ScreenBounds GetPrimaryScreenBounds(HWND referenceHwnd = nullptr);
    static std::vector<MonitorInfoEx> EnumerateMonitors();
    static ScreenBounds GetMonitorBoundsByDeviceName(const std::string& deviceName, HWND fallbackHwnd = nullptr);
    static ScreenBounds GetMonitorBoundsForPoint(POINT pt, HWND fallbackHwnd = nullptr);
    static ScreenBounds GetMonitorBoundsForForegroundWindow(HWND selfHwnd);
    static bool IsCursorInTopCenterTriggerZone(const ScreenBounds& screen, double halfWidthDip, double triggerHeightDip);
    static bool IsCursorOverRect(HWND hwnd, const ScreenBounds& screen, int leftDip, int topDip, int widthDip, int heightDip);

    static std::string GetProcessNameForWindow(HWND hWnd);
    static std::vector<RunningAppInfo> GetRunningTopLevelWindowApps(HWND selfHwnd);

    static WindowObstructionState DetectTopObstructionOnScreen(HWND selfHwnd, const ScreenBounds& screen, double notchBandHalfWidthDip = 120.0);

    static bool IsAutoStartEnabled();
    static bool SetAutoStartEnabled(bool enable);
};

} // namespace pn
