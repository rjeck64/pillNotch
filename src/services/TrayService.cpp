#include "services/TrayService.hpp"

#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace pn {

namespace {

constexpr UINT kWmTrayCallback = WM_APP + 1;
constexpr UINT kCmdToggleExpand = 1;
constexpr UINT kCmdTogglePin = 2;
constexpr UINT kCmdToggleMode = 3;
constexpr UINT kCmdToggleAutoHide = 4;
constexpr UINT kCmdSettings = 5;
constexpr UINT kCmdRecenter = 6;
constexpr UINT kCmdExit = 7;

double SdfRoundedBox(double px, double py, double cx, double cy, double halfW, double halfH, double r) {
    double qx = std::abs(px - cx) - (halfW - r);
    double qy = std::abs(py - cy) - (halfH - r);
    double mx = std::max(qx, 0.0);
    double my = std::max(qy, 0.0);
    return std::sqrt(mx * mx + my * my) + std::min(std::max(qx, qy), 0.0) - r;
}

void BlendPixel(std::vector<uint32_t>& buf, int idx, double cov, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (cov <= 0.0) return;
    cov = std::clamp(cov, 0.0, 1.0);
    double sa = (a / 255.0) * cov;
    uint32_t dst = buf[idx];
    double da = ((dst >> 24) & 0xFF) / 255.0;
    double dr = ((dst >> 16) & 0xFF) / 255.0;
    double dg = ((dst >> 8) & 0xFF) / 255.0;
    double db = (dst & 0xFF) / 255.0;

    double outA = sa + da * (1.0 - sa);
    double outR = (r / 255.0) * sa + dr * (1.0 - sa);
    double outG = (g / 255.0) * sa + dg * (1.0 - sa);
    double outB = (b / 255.0) * sa + db * (1.0 - sa);

    uint8_t fb = static_cast<uint8_t>(std::clamp(std::lround(outB * 255.0), 0L, 255L));
    uint8_t fg = static_cast<uint8_t>(std::clamp(std::lround(outG * 255.0), 0L, 255L));
    uint8_t fr = static_cast<uint8_t>(std::clamp(std::lround(outR * 255.0), 0L, 255L));
    uint8_t fa = static_cast<uint8_t>(std::clamp(std::lround(outA * 255.0), 0L, 255L));
    buf[idx] = (static_cast<uint32_t>(fa) << 24) | (static_cast<uint32_t>(fr) << 16) |
               (static_cast<uint32_t>(fg) << 8) | fb;
}

} // namespace

TrayService::~TrayService() {
    Shutdown();
}

bool TrayService::Initialize(HINSTANCE hInstance) {
    if (_hwnd) return true;
    _icon = CreatePillTrayIconHandle();
    _taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProcStatic;
    wc.hInstance = hInstance;
    wc.lpszClassName = L"PillNotchTraySinkClass";
    RegisterClassExW(&wc);

    // Top-level hidden message sink (HWND_MESSAGE never receives TaskbarCreated broadcasts)
    _hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"PillNotchTraySinkClass", L"PillNotchTraySink",
                            WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, hInstance, this);
    if (!_hwnd) return false;

    AddOrRefreshIcon();
    return true;
}

void TrayService::Shutdown() {
    if (_iconAdded && _hwnd) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = _hwnd;
        nid.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        _iconAdded = false;
    }
    if (_hwnd) {
        DestroyWindow(_hwnd);
        _hwnd = nullptr;
    }
    if (_icon) {
        DestroyIcon(_icon);
        _icon = nullptr;
    }
}

void TrayService::UpdateState(bool isPinned, bool isNotchMode, bool isAutoHideActive) {
    _isPinned = isPinned;
    _isNotchMode = isNotchMode;
    _isAutoHideActive = isAutoHideActive;
}

void TrayService::AddOrRefreshIcon() {
    if (!_hwnd) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = _hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kWmTrayCallback;
    nid.hIcon = _icon;
    wcscpy_s(nid.szTip, L"PillNotch — Dynamic Island (Native C++)");
    _iconAdded = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
}

LRESULT CALLBACK TrayService::WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    TrayService* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<TrayService*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<TrayService*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->WndProc(hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT TrayService::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (_taskbarCreatedMsg != 0 && msg == _taskbarCreatedMsg) {
        AddOrRefreshIcon();
        return 0;
    }

    if (msg == kWmTrayCallback) {
        UINT mouseMsg = LOWORD(lParam);
        if (mouseMsg == WM_LBUTTONDBLCLK) {
            if (onToggleExpand) onToggleExpand();
            return 0;
        }
        if (mouseMsg == WM_RBUTTONUP || mouseMsg == WM_CONTEXTMENU) {
            ShowContextMenu();
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void TrayService::ShowContextMenu() {
    if (!_hwnd) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, kCmdToggleExpand, L"Buka / Tutup Notch");
    AppendMenuW(menu, MF_STRING | (_isPinned ? MF_CHECKED : 0), kCmdTogglePin, L"Pin (Tetap Terbuka)");
    AppendMenuW(menu, MF_STRING, kCmdToggleMode,
        _isNotchMode ? L"Mode: Attached Notch (klik untuk Pill)" : L"Mode: Floating Pill (klik untuk Notch)");
    AppendMenuW(menu, MF_STRING | (_isAutoHideActive ? MF_CHECKED : 0), kCmdToggleAutoHide, L"Auto-Hide Cerdas");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdSettings, L"Settings...");
    AppendMenuW(menu, MF_STRING, kCmdRecenter, L"Posisikan Ulang (Tengah Atas)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Keluar");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(_hwnd);
    UINT cmd = TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, _hwnd, nullptr);
    PostMessageW(_hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (cmd) {
        case kCmdToggleExpand: if (onToggleExpand) onToggleExpand(); break;
        case kCmdTogglePin: if (onTogglePin) onTogglePin(); break;
        case kCmdToggleMode: if (onToggleMode) onToggleMode(); break;
        case kCmdToggleAutoHide: if (onToggleAutoHide) onToggleAutoHide(); break;
        case kCmdSettings: if (onOpenSettings) onOpenSettings("General"); break;
        case kCmdRecenter: if (onRecenter) onRecenter(); break;
        case kCmdExit: if (onExit) onExit(); break;
        default: break;
    }
}

HICON TrayService::CreatePillTrayIconHandle() {
    constexpr int size = 32;
    std::vector<uint32_t> pixels(size * size, 0);

    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            int idx = y * size + x;
            double px = x + 0.5;
            double py = y + 0.5;

            double bgDist = SdfRoundedBox(px, py, 16.0, 16.0, 15.0, 7.5, 7.5);
            if (bgDist < 0.8) {
                BlendPixel(pixels, idx, 0.8 - bgDist, 14, 14, 18, 225);
            }

            double pillDist = SdfRoundedBox(px, py, 8.5, 16.0, 4.5, 3.0, 3.0);
            if (pillDist < 0.7) {
                BlendPixel(pixels, idx, 0.7 - pillDist, 255, 255, 255, 255);
            }

            for (int i = 0; i < 4; ++i) {
                double dx = px - (17.1 + i * 3.6);
                double dy = py - 16.0;
                double dist = std::sqrt(dx * dx + dy * dy) - 1.6;
                if (dist < 0.7) {
                    BlendPixel(pixels, idx, 0.7 - dist, 175, 175, 180, 220);
                }
            }
        }
    }

    BITMAPINFOHEADER bmi{};
    bmi.biSize = sizeof(bmi);
    bmi.biWidth = size;
    bmi.biHeight = -size;
    bmi.biPlanes = 1;
    bmi.biBitCount = 32;
    bmi.biCompression = BI_RGB;

    void* bitsPtr = nullptr;
    HBITMAP hbmColor = CreateDIBSection(nullptr, reinterpret_cast<BITMAPINFO*>(&bmi), DIB_RGB_COLORS, &bitsPtr, nullptr, 0);
    if (!hbmColor || !bitsPtr) return nullptr;

    memcpy(bitsPtr, pixels.data(), pixels.size() * sizeof(uint32_t));
    BYTE maskBits[size * (size / 8)]{};
    HBITMAP hbmMask = CreateBitmap(size, size, 1, 1, maskBits);

    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = hbmMask;
    ii.hbmColor = hbmColor;
    HICON hIcon = CreateIconIndirect(&ii);

    DeleteObject(hbmColor);
    if (hbmMask) DeleteObject(hbmMask);
    return hIcon;
}

} // namespace pn
