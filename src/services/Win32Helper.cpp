#include "services/Win32Helper.hpp"
#include "core/JsonLite.hpp"
#include "core/StringUtil.hpp"

#include <dwmapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <unordered_set>

#ifndef DWMWA_USE_IMMUTABLE_DARK_MODE
#define DWMWA_USE_IMMUTABLE_DARK_MODE 20
#endif

namespace pn {

namespace {

bool IsIgnoredShellClass(HWND hWnd) {
    wchar_t cls[128]{};
    GetClassNameW(hWnd, cls, 128);
    static const wchar_t* kIgnored[] = {
        L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
        L"NotifyIconOverflowWindow", L"XamlExplorerHostIslandWindow",
        L"Windows.UI.Core.CoreWindow", L"tooltips_class32"
    };
    for (const wchar_t* name : kIgnored) {
        if (_wcsicmp(cls, name) == 0) return true;
    }
    return false;
}

bool IsCloakedWindow(HWND hWnd) {
    BOOL cloaked = FALSE;
    return SUCCEEDED(DwmGetWindowAttribute(hWnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != FALSE;
}

std::string GetWindowTitleTextInternal(HWND hWnd) {
    if (!hWnd) return "";
    wchar_t buf[256]{};
    int len = GetWindowTextW(hWnd, buf, 256);
    if (len <= 0) return "";
    return WideToUtf8(std::wstring_view(buf, static_cast<size_t>(len)));
}

bool TryGetWindowMonitorAndFrame(HWND hWnd, HWND selfHwnd, const ScreenBounds& targetScreen, MONITORINFO& outMi, RECT& outFrame) {
    if (!hWnd || hWnd == selfHwnd || !IsWindowVisible(hWnd) || IsIconic(hWnd)) return false;
    if (IsCloakedWindow(hWnd) || IsIgnoredShellClass(hWnd)) return false;

    HMONITOR hMon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
    outMi.cbSize = sizeof(outMi);
    if (!GetMonitorInfoW(hMon, &outMi)) return false;

    if (std::abs(outMi.rcMonitor.left - targetScreen.left) > 4 ||
        std::abs(outMi.rcMonitor.top - targetScreen.top) > 4) {
        return false;
    }

    if (FAILED(DwmGetWindowAttribute(hWnd, DWMWA_EXTENDED_FRAME_BOUNDS, &outFrame, sizeof(outFrame)))) {
        if (!GetWindowRect(hWnd, &outFrame)) return false;
    }
    return true;
}

bool IsPrimaryMonitorFullscreenCandidate(HWND hWnd, HWND selfHwnd, const ScreenBounds& primary, bool shBusy, bool& isFullscreen) {
    isFullscreen = false;
    MONITORINFO mi{};
    RECT frame{};
    if (!TryGetWindowMonitorAndFrame(hWnd, selfHwnd, primary, mi, frame)) return false;

    bool coversFullMonitor =
        frame.left <= mi.rcMonitor.left + 2 &&
        frame.top <= mi.rcMonitor.top + 2 &&
        frame.right >= mi.rcMonitor.right - 2 &&
        frame.bottom >= mi.rcMonitor.bottom - 2;

    if (!coversFullMonitor) return true;

    bool clientCoversFullMonitor = false;
    RECT clientRect{};
    if (GetClientRect(hWnd, &clientRect)) {
        POINT ptZero{0, 0};
        if (ClientToScreen(hWnd, &ptZero)) {
            int clientRight = ptZero.x + (clientRect.right - clientRect.left);
            int clientBottom = ptZero.y + (clientRect.bottom - clientRect.top);
            clientCoversFullMonitor =
                ptZero.x <= mi.rcMonitor.left + 2 &&
                ptZero.y <= mi.rcMonitor.top + 2 &&
                clientRight >= mi.rcMonitor.right - 2 &&
                clientBottom >= mi.rcMonitor.bottom - 2;
        }
    }

    LONG_PTR style = GetWindowLongPtrW(hWnd, GWL_STYLE);
    bool hasCaption = (style & WS_CAPTION) == WS_CAPTION;
    bool hasTaskbarSpace = mi.rcWork.bottom < mi.rcMonitor.bottom - 2 ||
                           mi.rcWork.top > mi.rcMonitor.top + 2 ||
                           mi.rcWork.left > mi.rcMonitor.left + 2 ||
                           mi.rcWork.right < mi.rcMonitor.right - 2;
    bool coversTaskbar = hasTaskbarSpace && coversFullMonitor;

    bool isZoomed = IsZoomed(hWnd) != FALSE;
    isFullscreen = shBusy || coversTaskbar || (!isZoomed && (!hasCaption || clientCoversFullMonitor));
    return true;
}

bool IsVisibleAppCoveringTopCenter(HWND hWnd, HWND selfHwnd, const ScreenBounds& primary, double centerX, double bandHalfPx) {
    if (!hWnd || hWnd == selfHwnd) return false;
    LONG_PTR exStyle = GetWindowLongPtrW(hWnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) != 0 || (exStyle & WS_EX_TRANSPARENT) != 0) return false;

    MONITORINFO mi{};
    RECT frame{};
    if (!TryGetWindowMonitorAndFrame(hWnd, selfHwnd, primary, mi, frame)) return false;

    if (frame.right - frame.left < 40 || frame.bottom - frame.top < 30) return false;
    if (IsZoomed(hWnd)) return true;

    double topStripPx = mi.rcMonitor.top + (38.0 * primary.scaleY);
    return frame.top <= topStripPx &&
           frame.bottom > mi.rcMonitor.top + 4 &&
           frame.left < centerX + bandHalfPx &&
           frame.right > centerX - bandHalfPx;
}

ScreenBounds ScreenBoundsFromHMonitor(HMONITOR hMon, HWND referenceHwnd) {
    ScreenBounds b;
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (hMon && GetMonitorInfoW(hMon, &mi)) {
        b.left = mi.rcMonitor.left;
        b.top = mi.rcMonitor.top;
        b.width = mi.rcMonitor.right - mi.rcMonitor.left;
        b.height = mi.rcMonitor.bottom - mi.rcMonitor.top;
    } else {
        b.width = GetSystemMetrics(SM_CXSCREEN);
        b.height = GetSystemMetrics(SM_CYSCREEN);
    }

    UINT dpiX = 96, dpiY = 96;
    if (hMon && SUCCEEDED(GetDpiForMonitor(hMon, MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) {
        b.scaleX = std::max(1.0, dpiX / 96.0);
        b.scaleY = std::max(1.0, dpiY / 96.0);
    } else if (referenceHwnd) {
        UINT d = GetDpiForWindow(referenceHwnd);
        if (d > 0) {
            b.scaleX = std::max(1.0, d / 96.0);
            b.scaleY = b.scaleX;
        }
    }
    return b;
}

} // namespace

void Win32Helper::EnableDarkTitleBar(HWND hwnd) {
    if (!hwnd) return;
    BOOL useDark = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMUTABLE_DARK_MODE, &useDark, sizeof(useDark));
}

void Win32Helper::HideFromAltTab(HWND hwnd) {
    if (!hwnd) return;
    LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    exStyle |= WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    exStyle &= ~WS_EX_APPWINDOW;
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle);
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void Win32Helper::SetWindowClickThrough(HWND hwnd, bool clickThrough) {
    if (!hwnd) return;
    LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    bool currentlyTransparent = (exStyle & WS_EX_TRANSPARENT) != 0;
    if (currentlyTransparent == clickThrough) return;
    if (clickThrough) exStyle |= WS_EX_TRANSPARENT;
    else exStyle &= ~WS_EX_TRANSPARENT;
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle);
}

void Win32Helper::TrimProcessWorkingSet() {
    SetProcessWorkingSetSizeEx(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
}

ScreenBounds Win32Helper::GetPrimaryScreenBounds(HWND referenceHwnd) {
    POINT zero{0, 0};
    HMONITOR hMon = MonitorFromPoint(zero, MONITOR_DEFAULTTOPRIMARY);
    return ScreenBoundsFromHMonitor(hMon, referenceHwnd);
}

std::vector<MonitorInfoEx> Win32Helper::EnumerateMonitors() {
    std::vector<MonitorInfoEx> list;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hMon, HDC, LPRECT, LPARAM lParam) -> BOOL {
        auto* outList = reinterpret_cast<std::vector<MonitorInfoEx>*>(lParam);
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(hMon, &mi)) {
            MonitorInfoEx item;
            item.deviceName = WideToUtf8(mi.szDevice);
            item.isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
            item.bounds = ScreenBoundsFromHMonitor(hMon, nullptr);
            outList->push_back(std::move(item));
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&list));

    std::sort(list.begin(), list.end(), [](const MonitorInfoEx& a, const MonitorInfoEx& b) {
        if (a.bounds.left != b.bounds.left) return a.bounds.left < b.bounds.left;
        return a.bounds.top < b.bounds.top;
    });
    for (size_t i = 0; i < list.size(); ++i) {
        list[i].index = static_cast<int>(i) + 1;
    }
    return list;
}

ScreenBounds Win32Helper::GetMonitorBoundsByDeviceName(const std::string& deviceName, HWND fallbackHwnd) {
    if (!deviceName.empty()) {
        struct FindMonCtx {
            std::wstring target;
            HWND fallbackHwnd;
            bool found = false;
            ScreenBounds bounds{};
        } ctx{Utf8ToWide(deviceName), fallbackHwnd, false, {}};

        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hMon, HDC, LPRECT, LPARAM lParam) -> BOOL {
            auto* c = reinterpret_cast<FindMonCtx*>(lParam);
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(hMon, &mi) && _wcsicmp(mi.szDevice, c->target.c_str()) == 0) {
                c->bounds = ScreenBoundsFromHMonitor(hMon, c->fallbackHwnd);
                c->found = true;
                return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&ctx));

        if (ctx.found) return ctx.bounds;
    }
    return GetPrimaryScreenBounds(fallbackHwnd);
}

ScreenBounds Win32Helper::GetMonitorBoundsForPoint(POINT pt, HWND fallbackHwnd) {
    HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    return ScreenBoundsFromHMonitor(hMon, fallbackHwnd);
}

ScreenBounds Win32Helper::GetMonitorBoundsForForegroundWindow(HWND selfHwnd) {
    HWND fg = GetForegroundWindow();
    if (fg && fg != selfHwnd && IsWindowVisible(fg) && !IsCloakedWindow(fg) && !IsIgnoredShellClass(fg)) {
        HMONITOR hMon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
        if (hMon) return ScreenBoundsFromHMonitor(hMon, selfHwnd);
    }
    POINT pt{};
    if (GetCursorPos(&pt)) {
        return GetMonitorBoundsForPoint(pt, selfHwnd);
    }
    return GetPrimaryScreenBounds(selfHwnd);
}

bool Win32Helper::IsCursorInTopCenterTriggerZone(const ScreenBounds& screen, double halfWidthDip, double triggerHeightDip) {
    POINT cursor{};
    if (!GetCursorPos(&cursor)) return false;
    double centerX = screen.left + (screen.width / 2.0);
    double halfPx = halfWidthDip * screen.scaleX;
    double heightPx = triggerHeightDip * screen.scaleY;
    return cursor.x >= (centerX - halfPx) && cursor.x <= (centerX + halfPx) &&
           cursor.y >= (screen.top - 2) && cursor.y <= (screen.top + heightPx);
}

bool Win32Helper::IsCursorOverRect(HWND hwnd, const ScreenBounds& screen, int leftDip, int topDip, int widthDip, int heightDip) {
    if (!hwnd) return false;
    POINT cursor{};
    if (!GetCursorPos(&cursor)) return false;
    RECT wr{};
    if (!GetWindowRect(hwnd, &wr)) return false;
    int pxLeft = wr.left + static_cast<int>(std::floor(leftDip * screen.scaleX));
    int pxTop = wr.top + static_cast<int>(std::floor(topDip * screen.scaleY));
    int pxRight = wr.left + static_cast<int>(std::ceil((leftDip + widthDip) * screen.scaleX));
    int pxBottom = wr.top + static_cast<int>(std::ceil((topDip + heightDip) * screen.scaleY));
    return cursor.x >= pxLeft && cursor.x <= pxRight && cursor.y >= pxTop && cursor.y <= pxBottom;
}

std::string Win32Helper::GetProcessNameForWindow(HWND hWnd) {
    if (!hWnd) return "";
    DWORD pid = 0;
    GetWindowThreadProcessId(hWnd, &pid);
    if (pid == 0) return "";

    thread_local HWND s_lastHwnd = nullptr;
    thread_local DWORD s_lastPid = 0;
    thread_local std::string s_lastProc;
    if (hWnd == s_lastHwnd && pid == s_lastPid && !s_lastProc.empty()) {
        return s_lastProc;
    }

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return "";

    wchar_t path[512]{};
    DWORD sz = 512;
    std::string result;
    if (QueryFullProcessImageNameW(hProc, 0, path, &sz) && sz > 0) {
        std::wstring_view wv(path, sz);
        size_t slash = wv.find_last_of(L"\\/");
        if (slash != std::wstring_view::npos) wv = wv.substr(slash + 1);
        size_t dot = wv.find_last_of(L'.');
        if (dot != std::wstring_view::npos) wv = wv.substr(0, dot);
        result = ToLowerAscii(WideToUtf8(wv));
    }
    CloseHandle(hProc);

    s_lastHwnd = hWnd;
    s_lastPid = pid;
    s_lastProc = result;
    return result;
}

std::vector<RunningAppInfo> Win32Helper::GetRunningTopLevelWindowApps(HWND selfHwnd) {
    struct EnumCtx {
        HWND selfHwnd;
        std::vector<RunningAppInfo> results;
        std::unordered_set<std::string> seen;
    } ctx{selfHwnd, {}, {}};

    EnumWindows([](HWND hWnd, LPARAM lParam) -> BOOL {
        auto* c = reinterpret_cast<EnumCtx*>(lParam);
        if (!hWnd || hWnd == c->selfHwnd || !IsWindowVisible(hWnd)) return TRUE;
        LONG_PTR exStyle = GetWindowLongPtrW(hWnd, GWL_EXSTYLE);
        if ((exStyle & WS_EX_TOOLWINDOW) != 0) return TRUE;
        if (IsCloakedWindow(hWnd) || IsIgnoredShellClass(hWnd)) return TRUE;

        std::string title = GetWindowTitleTextInternal(hWnd);
        if (title.empty()) return TRUE;

        std::string proc = GetProcessNameForWindow(hWnd);
        if (proc.empty() ||
            EqualsIgnoreCaseAscii(proc, "pillnotch") ||
            EqualsIgnoreCaseAscii(proc, "applicationframehost") ||
            EqualsIgnoreCaseAscii(proc, "textinputhost")) {
            return TRUE;
        }

        if (c->seen.insert(proc).second) {
            c->results.push_back({proc, std::move(title)});
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    std::sort(ctx.results.begin(), ctx.results.end(), [](const RunningAppInfo& a, const RunningAppInfo& b) {
        return a.processName < b.processName;
    });
    return ctx.results;
}

WindowObstructionState Win32Helper::DetectTopObstructionOnScreen(HWND selfHwnd, const ScreenBounds& screen, double notchBandHalfWidthDip) {
    WindowObstructionState out;
    if (screen.width <= 0 || screen.height <= 0) return out;

    QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
    bool shBusy = SUCCEEDED(SHQueryUserNotificationState(&quns)) &&
                  (quns == QUNS_BUSY || quns == QUNS_RUNNING_D3D_FULL_SCREEN || quns == QUNS_PRESENTATION_MODE);

    HWND fg = GetForegroundWindow();
    if (fg && fg != selfHwnd) {
        DWORD fgTid = GetWindowThreadProcessId(fg, nullptr);
        GUITHREADINFO gti{ sizeof(GUITHREADINFO) };
        if (fgTid != 0 && GetGUIThreadInfo(fgTid, &gti)) {
            out.isForegroundMovingOrSizing = (gti.flags & GUI_INMOVESIZE) != 0;
        }
    }

    double centerX = screen.left + (screen.width / 2.0);
    double bandHalfPx = notchBandHalfWidthDip * screen.scaleX;

    POINT cursorPt{};
    if (GetCursorPos(&cursorPt)) {
        double dodgeHalfPx = (notchBandHalfWidthDip + 95.0) * screen.scaleX;
        double headerTopPx = screen.top + (10.0 * screen.scaleY);
        double headerBottomPx = screen.top + (44.0 * screen.scaleY);
        out.isCursorInTopHeaderBand =
            std::abs(cursorPt.x - centerX) <= dodgeHalfPx &&
            cursorPt.y >= headerTopPx && cursorPt.y <= headerBottomPx;
        out.isCursorNearTopForSnap =
            cursorPt.x >= screen.left && cursorPt.x <= (screen.left + screen.width) &&
            cursorPt.y >= (screen.top - 2) && cursorPt.y <= (screen.top + 160.0 * screen.scaleY);
    }

    bool fgFullscreen = false;
    if (IsPrimaryMonitorFullscreenCandidate(fg, selfHwnd, screen, shBusy, fgFullscreen) && fgFullscreen) {
        out.isFullscreen = true;
        out.isExclusiveFullscreen = shBusy;
        out.isMaximizedOrCoveringTopCenter = true;
        out.activeProcessName = GetProcessNameForWindow(fg);
        return out;
    }

    // Fast path: check foreground window first before scanning all top-level windows
    if (IsVisibleAppCoveringTopCenter(fg, selfHwnd, screen, centerX, bandHalfPx)) {
        out.isMaximizedOrCoveringTopCenter = true;
        out.activeProcessName = GetProcessNameForWindow(fg);
        return out;
    }

    struct CoverCtx {
        HWND selfHwnd;
        ScreenBounds screen;
        double centerX;
        double bandHalfPx;
        HWND coveringHwnd = nullptr;
    } cov{selfHwnd, screen, centerX, bandHalfPx, nullptr};

    EnumWindows([](HWND hWnd, LPARAM lParam) -> BOOL {
        auto* c = reinterpret_cast<CoverCtx*>(lParam);
        if (IsVisibleAppCoveringTopCenter(hWnd, c->selfHwnd, c->screen, c->centerX, c->bandHalfPx)) {
            c->coveringHwnd = hWnd;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&cov));

    out.isMaximizedOrCoveringTopCenter = (cov.coveringHwnd != nullptr);
    if (cov.coveringHwnd) {
        out.activeProcessName = GetProcessNameForWindow(cov.coveringHwnd);
    }
    return out;
}

bool Win32Helper::IsAutoStartEnabled() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t val[512]{};
    DWORD sz = sizeof(val);
    DWORD type = 0;
    bool enabled = (RegQueryValueExW(key, L"PillNotch", nullptr, &type, reinterpret_cast<LPBYTE>(val), &sz) == ERROR_SUCCESS) &&
                   (type == REG_SZ || type == REG_EXPAND_SZ) && val[0] != L'\0';
    RegCloseKey(key);
    return enabled;
}

bool Win32Helper::SetAutoStartEnabled(bool enable) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr, 0, KEY_SET_VALUE | KEY_QUERY_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }

    bool ok = false;
    if (enable) {
        wchar_t exePath[MAX_PATH]{};
        DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            std::wstring quoted = std::wstring(L"\"") + exePath + L"\"";
            DWORD bytes = static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t));
            ok = RegSetValueExW(key, L"PillNotch", 0, REG_SZ, reinterpret_cast<const BYTE*>(quoted.c_str()), bytes) == ERROR_SUCCESS;
        }
    } else {
        LSTATUS st = RegDeleteValueW(key, L"PillNotch");
        ok = (st == ERROR_SUCCESS || st == ERROR_FILE_NOT_FOUND);
    }
    RegCloseKey(key);
    return ok;
}

} // namespace pn
