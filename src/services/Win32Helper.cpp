#include "services/Win32Helper.hpp"
#include "core/JsonLite.hpp"

#include <dwmapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <unordered_set>

#ifndef DWMWA_USE_IMMUTABLE_DARK_MODE
#define DWMWA_USE_IMMUTABLE_DARK_MODE 20
#endif

namespace pn {

namespace {

bool EqualsIgnoreCaseA(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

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

bool IsPrimaryMonitorFullscreenCandidate(HWND hWnd, HWND selfHwnd, const ScreenBounds& primary, bool shBusy, bool& isFullscreen) {
    isFullscreen = false;
    if (!hWnd || hWnd == selfHwnd || !IsWindowVisible(hWnd) || IsIconic(hWnd)) return false;
    if (IsCloakedWindow(hWnd) || IsIgnoredShellClass(hWnd)) return false;

    HMONITOR hMon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMon, &mi)) return false;

    if (std::abs(mi.rcMonitor.left - primary.left) > 4 || std::abs(mi.rcMonitor.top - primary.top) > 4) {
        return false;
    }

    RECT frame{};
    if (FAILED(DwmGetWindowAttribute(hWnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame)))) {
        if (!GetWindowRect(hWnd, &frame)) return false;
    }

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
    if (!hWnd || hWnd == selfHwnd || !IsWindowVisible(hWnd) || IsIconic(hWnd)) return false;
    LONG_PTR exStyle = GetWindowLongPtrW(hWnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) != 0 || (exStyle & WS_EX_TRANSPARENT) != 0) return false;
    if (IsCloakedWindow(hWnd) || IsIgnoredShellClass(hWnd)) return false;

    HMONITOR hMon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMon, &mi)) return false;
    if (std::abs(mi.rcMonitor.left - primary.left) > 4 || std::abs(mi.rcMonitor.top - primary.top) > 4) return false;

    RECT frame{};
    if (FAILED(DwmGetWindowAttribute(hWnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame)))) {
        if (!GetWindowRect(hWnd, &frame)) return false;
    }

    if (frame.right - frame.left < 40 || frame.bottom - frame.top < 30) return false;
    if (IsZoomed(hWnd)) return true;

    double topStripPx = mi.rcMonitor.top + (38.0 * primary.scaleY);
    return frame.top <= topStripPx &&
           frame.bottom > mi.rcMonitor.top + 4 &&
           frame.left < centerX + bandHalfPx &&
           frame.right > centerX - bandHalfPx;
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
    ScreenBounds b;
    POINT zero{0, 0};
    HMONITOR hMon = MonitorFromPoint(zero, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(hMon, &mi)) {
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

bool Win32Helper::TryGetCursorPosition(POINT& pt) {
    return GetCursorPos(&pt) != FALSE;
}

bool Win32Helper::IsCursorInTopCenterTriggerZone(HWND hwnd, double halfWidthDip, double triggerHeightDip) {
    POINT cursor{};
    if (!GetCursorPos(&cursor)) return false;
    ScreenBounds primary = GetPrimaryScreenBounds(hwnd);
    double centerX = primary.left + (primary.width / 2.0);
    double halfPx = halfWidthDip * primary.scaleX;
    double heightPx = triggerHeightDip * primary.scaleY;
    return cursor.x >= (centerX - halfPx) && cursor.x <= (centerX + halfPx) &&
           cursor.y >= (primary.top - 2) && cursor.y <= (primary.top + heightPx);
}

bool Win32Helper::IsCursorOverRect(HWND hwnd, int leftDip, int topDip, int widthDip, int heightDip) {
    if (!hwnd) return false;
    POINT cursor{};
    if (!GetCursorPos(&cursor)) return false;
    RECT wr{};
    if (!GetWindowRect(hwnd, &wr)) return false;
    ScreenBounds sc = GetPrimaryScreenBounds(hwnd);
    int pxLeft = wr.left + static_cast<int>(std::floor(leftDip * sc.scaleX));
    int pxTop = wr.top + static_cast<int>(std::floor(topDip * sc.scaleY));
    int pxRight = wr.left + static_cast<int>(std::ceil((leftDip + widthDip) * sc.scaleX));
    int pxBottom = wr.top + static_cast<int>(std::ceil((topDip + heightDip) * sc.scaleY));
    return cursor.x >= pxLeft && cursor.x <= pxRight && cursor.y >= pxTop && cursor.y <= pxBottom;
}

std::string Win32Helper::GetProcessNameForWindow(HWND hWnd) {
    if (!hWnd) return "";
    DWORD pid = 0;
    GetWindowThreadProcessId(hWnd, &pid);
    if (pid == 0) return "";
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return "";

    wchar_t path[512]{};
    DWORD sz = 512;
    std::string result;
    if (QueryFullProcessImageNameW(hProc, 0, path, &sz) && sz > 0) {
        std::wstring ws(path, sz);
        size_t slash = ws.find_last_of(L"\\/");
        if (slash != std::wstring::npos) ws = ws.substr(slash + 1);
        size_t dot = ws.find_last_of(L'.');
        if (dot != std::wstring::npos) ws = ws.substr(0, dot);
        result = WideToUtf8(ws);
        for (char& c : result) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    CloseHandle(hProc);
    return result;
}

std::string Win32Helper::GetWindowTitleText(HWND hWnd) {
    if (!hWnd) return "";
    wchar_t buf[256]{};
    int len = GetWindowTextW(hWnd, buf, 256);
    if (len <= 0) return "";
    return WideToUtf8(std::wstring(buf, len));
}

std::string Win32Helper::GetForegroundUserAppProcessName(HWND selfHwnd) {
    HWND fg = GetForegroundWindow();
    if (!fg || fg == selfHwnd || !IsWindowVisible(fg) || IsCloakedWindow(fg) || IsIgnoredShellClass(fg)) {
        return "";
    }
    std::string proc = GetProcessNameForWindow(fg);
    return EqualsIgnoreCaseA(proc, "pillnotch") ? "" : proc;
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

        std::string title = GetWindowTitleText(hWnd);
        if (title.empty()) return TRUE;

        std::string proc = GetProcessNameForWindow(hWnd);
        if (proc.empty() ||
            EqualsIgnoreCaseA(proc, "pillnotch") ||
            EqualsIgnoreCaseA(proc, "applicationframehost") ||
            EqualsIgnoreCaseA(proc, "textinputhost")) {
            return TRUE;
        }

        if (c->seen.insert(proc).second) {
            c->results.push_back({proc, title});
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    std::sort(ctx.results.begin(), ctx.results.end(), [](const RunningAppInfo& a, const RunningAppInfo& b) {
        return a.processName < b.processName;
    });
    return ctx.results;
}

WindowObstructionState Win32Helper::DetectPrimaryTopObstruction(HWND selfHwnd, double notchBandHalfWidthDip) {
    WindowObstructionState out;
    ScreenBounds primary = GetPrimaryScreenBounds(selfHwnd);
    if (primary.width <= 0 || primary.height <= 0) return out;

    QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
    bool shBusy = SUCCEEDED(SHQueryUserNotificationState(&quns)) &&
                  (quns == QUNS_BUSY || quns == QUNS_RUNNING_D3D_FULL_SCREEN || quns == QUNS_PRESENTATION_MODE);

    HWND fg = GetForegroundWindow();
    POINT cursorPt{};
    bool hasCursor = GetCursorPos(&cursorPt) != FALSE;

    if (hasCursor) {
        double headerBottomPx = primary.top + (44.0 * primary.scaleY);
        out.isCursorInTopHeaderBand =
            cursorPt.x >= primary.left && cursorPt.x <= (primary.left + primary.width) &&
            cursorPt.y >= (primary.top - 2) && cursorPt.y <= headerBottomPx;
    }

    double centerX = primary.left + (primary.width / 2.0);
    double bandHalfPx = notchBandHalfWidthDip * primary.scaleX;

    bool fgFullscreen = false;
    if (IsPrimaryMonitorFullscreenCandidate(fg, selfHwnd, primary, shBusy, fgFullscreen) && fgFullscreen) {
        out.isFullscreen = true;
        out.isExclusiveFullscreen = shBusy;
        out.isMaximizedOrCoveringTopCenter = true;
        out.activeProcessName = GetProcessNameForWindow(fg);
        out.activeWindowTitle = GetWindowTitleText(fg);
        return out;
    }

    struct CoverCtx {
        HWND selfHwnd;
        ScreenBounds primary;
        double centerX;
        double bandHalfPx;
        HWND coveringHwnd = nullptr;
    } cov{selfHwnd, primary, centerX, bandHalfPx, nullptr};

    EnumWindows([](HWND hWnd, LPARAM lParam) -> BOOL {
        auto* c = reinterpret_cast<CoverCtx*>(lParam);
        if (IsVisibleAppCoveringTopCenter(hWnd, c->selfHwnd, c->primary, c->centerX, c->bandHalfPx)) {
            c->coveringHwnd = hWnd;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&cov));

    out.isMaximizedOrCoveringTopCenter = (cov.coveringHwnd != nullptr);
    if (cov.coveringHwnd) {
        out.activeProcessName = GetProcessNameForWindow(cov.coveringHwnd);
        out.activeWindowTitle = GetWindowTitleText(cov.coveringHwnd);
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
