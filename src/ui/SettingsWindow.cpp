#include "ui/SettingsWindow.hpp"
#include "config/AppVersion.hpp"
#include "ui/VectorIcons.hpp"
#include "core/JsonLite.hpp"

#include <commctrl.h>
#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <thread>

namespace pn {

namespace {

constexpr UINT kEditSearchId = 2001;
constexpr UINT kWmUpdateCheckResult = WM_APP + 210;

struct UpdateCheckOutcome {
    SettingsWindow::UpdateCheckStatus status = SettingsWindow::UpdateCheckStatus::Error;
    std::wstring subtitle;
    std::wstring latestTag;
    std::wstring releaseUrl;
};

std::array<int, 3> ParseSemVerTriple(const std::string& raw) {
    std::array<int, 3> v{ 0, 0, 0 };
    std::string s = raw;
    while (!s.empty() && (s.front() == 'v' || s.front() == 'V' || s.front() == ' ')) {
        s.erase(s.begin());
    }
    size_t pos = 0;
    for (int i = 0; i < 3 && pos < s.size(); ++i) {
        size_t end = pos;
        while (end < s.size() && std::isdigit(static_cast<unsigned char>(s[end]))) ++end;
        if (end > pos) {
            try { v[i] = std::stoi(s.substr(pos, end - pos)); } catch (...) {}
        }
        if (end < s.size() && s[end] == '.') pos = end + 1;
        else break;
    }
    return v;
}

int CompareSemVerStrings(const std::string& a, const std::string& b) {
    auto va = ParseSemVerTriple(a);
    auto vb = ParseSemVerTriple(b);
    for (int i = 0; i < 3; ++i) {
        if (va[i] != vb[i]) return va[i] < vb[i] ? -1 : 1;
    }
    return 0;
}

struct ThemePreset {
    const char* name;
    const char* bgHex;
    const char* accentHex;
};

const ThemePreset kThemes[] = {
    { "Nusa Obsidian",    "#FF000000", "#60A5FA" },
    { "Midnight Emerald", "#FF081210", "#34D399" },
    { "Amber Onyx",       "#FF100C08", "#F59E0B" },
    { "Rose Graphite",    "#FF120C14", "#F472B6" },
    { "Arctic Slate",     "#FF0F172A", "#38BDF8" }
};

const wchar_t* kPageNames[] = {
    L"Tampilan & Bentuk",
    L"Auto-Hide & Kontrol",
    L"Kustomisasi Modul",
    L"Media, Timer & File",
    L"Notifikasi & OSD",
    L"Umum & Tentang"
};

std::string LowerAsciiCopy(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::wstring TabTitleFull(const std::string& key) {
    if (key == "TabMusic") return L"Musik & Lirik";
    if (key == "TabNotifications") return L"Notifikasi";
    if (key == "TabTodo") return L"To-Do List";
    if (key == "TabTimer") return L"Timer & Stopwatch";
    if (key == "TabShelf") return L"File Shelf";
    if (key == "TabNotes") return L"Catatan Cepat";
    if (key == "TabSystem") return L"Monitor Sistem";
    return Utf8ToWide(key);
}

VectorIconId TabIconForKey(const std::string& key) {
    if (key == "TabMusic") return VectorIconId::TabMusic;
    if (key == "TabNotifications") return VectorIconId::TabNotifications;
    if (key == "TabTodo") return VectorIconId::TabTodo;
    if (key == "TabTimer") return VectorIconId::TabTimer;
    if (key == "TabShelf") return VectorIconId::TabShelf;
    if (key == "TabNotes") return VectorIconId::TabNotes;
    if (key == "TabSystem") return VectorIconId::TabSystem;
    return VectorIconId::TabMusic;
}

} // namespace

SettingsWindow::SettingsWindow(NotchSettings& settings)
    : _settings(settings),
      _updateSubtitle(L"Terpasang v" PILLNOTCH_VERSION_WSTR L" \x2022 Cek rilis terbaru di GitHub (rjeck64/pillNotch)") {}

SettingsWindow::~SettingsWindow() {
    Close();
}

void SettingsWindow::SelectSectionName(const std::string& section) {
    std::string low = LowerAsciiCopy(section);
    if (low.find("auto") != std::string::npos || low.find("control") != std::string::npos) _activePage = 1;
    else if (low.find("feat") != std::string::npos || low.find("mod") != std::string::npos || low.find("layout") != std::string::npos) _activePage = 2;
    else if (low.find("media") != std::string::npos || low.find("mon") != std::string::npos || low.find("timer") != std::string::npos) _activePage = 3;
    else if (low.find("notif") != std::string::npos || low.find("osd") != std::string::npos) _activePage = 4;
    else if (low.find("about") != std::string::npos) _activePage = 5;
    else _activePage = 0;
    _scrollY = 0.0f;
}

void SettingsWindow::RefreshRunningApps() {
    _runningApps = Win32Helper::GetRunningTopLevelWindowApps(_hwnd);
}

void SettingsWindow::StartUpdateCheck() {
    if (_updateStatus == UpdateCheckStatus::Checking || !_hwnd) return;
    _updateStatus = UpdateCheckStatus::Checking;
    _updateSubtitle = L"Memeriksa rilis terbaru di GitHub...";
    InvalidateRect(_hwnd, nullptr, FALSE);

    HWND hwnd = _hwnd;
    auto alive = _aliveToken;
    std::thread([hwnd, alive]() {
        auto* out = new UpdateCheckOutcome{};
        out->status = UpdateCheckStatus::Error;
        out->subtitle = L"Gagal menghubungi GitHub Releases (cek koneksi internet)";
        out->releaseUrl = PILLNOTCH_RELEASES_URL;

        HINTERNET hSession = WinHttpOpen(
            L"PillNotch-Updater/" PILLNOTCH_VERSION_WSTR,
            WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0);
        if (hSession) {
            WinHttpSetTimeouts(hSession, 4500, 5000, 6000, 7500);
            HINTERNET hConnect = WinHttpConnect(hSession, PILLNOTCH_REPO_HOST, INTERNET_DEFAULT_HTTPS_PORT, 0);
            if (hConnect) {
                HINTERNET hReq = WinHttpOpenRequest(
                    hConnect, L"GET", PILLNOTCH_REPO_API_PATH,
                    nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
                if (hReq) {
                    const wchar_t* hdrs = L"Accept: application/vnd.github+json\r\nUser-Agent: PillNotch/" PILLNOTCH_VERSION_WSTR L"\r\n";
                    WinHttpAddRequestHeaders(hReq, hdrs, static_cast<DWORD>(wcslen(hdrs)),
                                             WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
                    if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                        WinHttpReceiveResponse(hReq, nullptr)) {
                        DWORD statusCode = 0;
                        DWORD sz = sizeof(statusCode);
                        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &sz, WINHTTP_NO_HEADER_INDEX);
                        if (statusCode == 404) {
                            out->status = UpdateCheckStatus::UpToDate;
                            out->subtitle = L"Versi v" PILLNOTCH_VERSION_WSTR L" aktif (belum ada tag rilis publik di GitHub)";
                        } else if (statusCode >= 200 && statusCode < 300) {
                            std::string body;
                            DWORD avail = 0;
                            char buf[8192];
                            while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                                DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
                                DWORD read = 0;
                                if (!WinHttpReadData(hReq, buf, toRead, &read) || read == 0) break;
                                body.append(buf, read);
                                if (body.size() > 512 * 1024) break;
                            }
                            JsonValue root;
                            if (ParseJson(body, root)) {
                                std::string tag = root.GetString("tag_name", "");
                                std::string htmlUrl = root.GetString("html_url", "");
                                if (!htmlUrl.empty()) out->releaseUrl = Utf8ToWide(htmlUrl);
                                if (!tag.empty()) {
                                    out->latestTag = Utf8ToWide(tag);
                                    if (CompareSemVerStrings(tag, PILLNOTCH_VERSION_STR) > 0) {
                                        out->status = UpdateCheckStatus::Available;
                                        out->subtitle = L"Versi baru tersedia: " + out->latestTag + L" (terpasang v" PILLNOTCH_VERSION_WSTR L")";
                                    } else {
                                        out->status = UpdateCheckStatus::UpToDate;
                                        out->subtitle = L"Anda sudah menggunakan versi terbaru (v" PILLNOTCH_VERSION_WSTR L")";
                                    }
                                }
                            }
                        }
                    }
                    WinHttpCloseHandle(hReq);
                }
                WinHttpCloseHandle(hConnect);
            }
            WinHttpCloseHandle(hSession);
        }

        if (!alive || !alive->load() || !IsWindow(hwnd) ||
            !PostMessageW(hwnd, kWmUpdateCheckResult, 0, reinterpret_cast<LPARAM>(out))) {
            delete out;
        }
    }).detach();
}

void SettingsWindow::ApplyChange(bool notifyNotch) {
    _settings.Save();
    if (notifyNotch && onSettingsChanged) {
        onSettingsChanged();
    }
    if (_hwnd) InvalidateRect(_hwnd, nullptr, FALSE);
}

void SettingsWindow::Show(HINSTANCE hInstance, const std::string& section) {
    SelectSectionName(section);

    if (_hwnd && IsWindow(_hwnd)) {
        ShowWindow(_hwnd, SW_SHOWNORMAL);
        SetForegroundWindow(_hwnd);
        InvalidateRect(_hwnd, nullptr, FALSE);
        return;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProcStatic;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"PillNotchSettingsWindow";
    RegisterClassExW(&wc);

    ScreenBounds scr = Win32Helper::GetPrimaryScreenBounds();
    _dpiScale = std::max(1.0, scr.scaleX);
    int winWpx = static_cast<int>(std::llround(840.0 * _dpiScale));
    int winHpx = static_cast<int>(std::llround(600.0 * _dpiScale));
    int x = scr.left + (scr.width - winWpx) / 2;
    int y = scr.top + (scr.height - winHpx) / 2;

    _hwnd = CreateWindowExW(
        0,
        wc.lpszClassName,
        L"Pengaturan PillNotch",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        x, y, winWpx, winHpx,
        nullptr, nullptr, hInstance, this);

    if (!_hwnd) return;
    Win32Helper::EnableDarkTitleBar(_hwnd);

    _d2d.Initialize();
    RECT cr{};
    GetClientRect(_hwnd, &cr);
    _clientDipW = static_cast<int>(std::round(cr.right / _dpiScale));
    _clientDipH = static_cast<int>(std::round(cr.bottom / _dpiScale));
    _d2d.ResizeSurface(std::max<int>(1, cr.right), std::max<int>(1, cr.bottom), _dpiScale);

    _h1Fmt = _d2d.CreateTextFormat(L"Segoe UI", 17.5f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    _h2Fmt = _d2d.CreateTextFormat(L"Segoe UI", 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    _bodyFmt = _d2d.CreateTextFormat(L"Segoe UI", 11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    _subFmt = _d2d.CreateTextFormat(L"Segoe UI", 10.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    _centerFmt = _d2d.CreateTextFormat(L"Segoe UI", 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    _chipFmt = _d2d.CreateTextFormat(L"Segoe UI", 10.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);

    _searchBgBrush = CreateSolidBrush(RGB(22, 27, 38));
    _searchFont = CreateFontW(-static_cast<int>(std::llround(12.5 * _dpiScale)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    _searchEdit = CreateWindowExW(
        0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_LEFT | ES_AUTOHSCROLL,
        static_cast<int>(std::llround(16 * _dpiScale)),
        static_cast<int>(std::llround(18 * _dpiScale)),
        static_cast<int>(std::llround(156 * _dpiScale)),
        static_cast<int>(std::llround(24 * _dpiScale)),
        _hwnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditSearchId)), hInstance, nullptr);
    if (_searchEdit) {
        SendMessageW(_searchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(_searchFont), TRUE);
        SendMessageW(_searchEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(6, 6));
        SendMessageW(_searchEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Cari pengaturan..."));
    }

    _hexPopup.Create(_hwnd, false, false);
    _hexPopup.SetFontSizePt(10.5, _dpiScale);
    _hexPopup.onSubmitted = [this](const std::string& val) {
        uint32_t parsed = 0;
        if (NotchSettings::ParseHexColor(val, parsed)) {
            if (_editingHexTarget == "bg") {
                _settings.backgroundHex = val;
                _settings.themeName = "Kustom";
            } else if (_editingHexTarget == "accent") {
                _settings.accentHex = val;
                _settings.themeName = "Kustom";
            }
            ApplyChange(true);
        }
        _editingHexTarget.clear();
        _hexPopup.Hide();
    };
    _hexPopup.onCancelled = [this]() {
        _editingHexTarget.clear();
        _hexPopup.Hide();
    };

    RefreshRunningApps();
    _aliveToken = std::make_shared<std::atomic<bool>>(true);
    ShowWindow(_hwnd, SW_SHOWNORMAL);
    UpdateWindow(_hwnd);
}

void SettingsWindow::Close() {
    if (_aliveToken) {
        _aliveToken->store(false);
        _aliveToken.reset();
    }
    _hexPopup.Destroy();
    if (_searchEdit) {
        DestroyWindow(_searchEdit);
        _searchEdit = nullptr;
    }
    if (_searchFont) {
        DeleteObject(_searchFont);
        _searchFont = nullptr;
    }
    if (_searchBgBrush) {
        DeleteObject(_searchBgBrush);
        _searchBgBrush = nullptr;
    }
    if (_hwnd) {
        DestroyWindow(_hwnd);
        _hwnd = nullptr;
    }
    _h1Fmt = nullptr;
    _h2Fmt = nullptr;
    _bodyFmt = nullptr;
    _subFmt = nullptr;
    _centerFmt = nullptr;
    _chipFmt = nullptr;
    _d2d.Shutdown();
    Win32Helper::TrimProcessWorkingSet();
}

float SettingsWindow::DrawModuleWireframeCard(
    ID2D1DCRenderTarget* rt, float x, float y, float w, float h,
    const std::string& moduleKey, const std::string& styleKey, const wchar_t* label, bool selected,
    ID2D1Brush* whiteBrush, ID2D1Brush* mutedBrush, ID2D1Brush* accentBrush,
    ID2D1Brush* cardBrush, ID2D1Brush* chipBrush) {

    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), 9, 9), cardBrush);
    if (selected) {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), 9, 9), accentBrush, 1.8f);
    } else {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), 9, 9), chipBrush, 1.0f);
    }

    // Mini wireframe preview region at top of card
    float vx = x + 10.0f;
    float vy = y + 8.0f;
    float vw = w - 20.0f;
    float vh = h - 30.0f;
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx, vy, vx + vw, vy + vh), 6, 6), chipBrush);

    if (moduleKey == "Music") {
        if (styleKey == "SplitLyrics") {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 5, vy + 5, vx + 23, vy + 23), 3, 3), accentBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 28, vy + 6, vx + vw - 6, vy + 10), 2, 2), whiteBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 28, vy + 14, vx + vw - 14, vy + 18), 2, 2), mutedBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 28, vy + 22, vx + vw - 10, vy + 26), 2, 2), accentBrush);
        } else if (styleKey == "PlayerFocus") {
            float sq = 20.0f;
            float cx = vx + vw * 0.5f;
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - sq * 0.5f, vy + 4, cx + sq * 0.5f, vy + 4 + sq), 4, 4), accentBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 24, vy + 27, cx + 24, vy + 30), 1.5f, 1.5f), whiteBrush);
        } else {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 5, vy + 5, vx + 17, vy + 17), 3, 3), accentBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 22, vy + 9, vx + vw - 6, vy + 13), 2, 2), whiteBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 5, vy + 22, vx + vw - 5, vy + 29), 3, 3), accentBrush);
        }
    } else if (moduleKey == "Notif" || moduleKey == "Todo") {
        for (int r = 0; r < 3; ++r) {
            float ry = vy + 5 + r * 9.0f;
            if (styleKey == "Cards" || styleKey == "Frameless") {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 5, ry, vx + vw - 5, ry + 6), 2, 2), r == 0 ? accentBrush : whiteBrush);
            } else if (styleKey == "ProgressFooter" && r == 2) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 5, ry + 2, vx + vw - 16, ry + 5), 2, 2), accentBrush);
            } else {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(vx + 8, ry + 3), 2, 2), r == 0 ? accentBrush : mutedBrush);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 13, ry + 1, vx + vw - 8, ry + 5), 1.5f, 1.5f), whiteBrush);
            }
        }
    } else if (moduleKey == "Notes") {
        if (styleKey == "Boxed") {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 5, vy + 4, vx + vw - 5, vy + vh - 4), 3, 3), accentBrush, 1.2f);
        }
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 9, vy + 9, vx + vw - 14, vy + 12), 1.5f, 1.5f), whiteBrush);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 9, vy + 16, vx + vw - 22, vy + 19), 1.5f, 1.5f), mutedBrush);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 9, vy + 23, vx + vw - 18, vy + 26), 1.5f, 1.5f), mutedBrush);
    } else if (moduleKey == "Sys") {
        if (styleKey == "FourCards") {
            float cw = (vw - 14) * 0.5f;
            float ch = (vh - 12) * 0.5f;
            for (int r = 0; r < 2; ++r) {
                for (int c = 0; c < 2; ++c) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 5 + c * (cw + 4), vy + 4 + r * (ch + 4), vx + 5 + c * (cw + 4) + cw, vy + 4 + r * (ch + 4) + ch), 2.5f, 2.5f),
                                             (r == 0 && c == 0) ? accentBrush : mutedBrush);
                }
            }
        } else if (styleKey == "MinimalFlat") {
            float cw = (vw - 14) * 0.5f;
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 5, vy + 5, vx + 5 + cw, vy + vh - 5), 3, 3), accentBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 9 + cw, vy + 5, vx + vw - 5, vy + vh - 5), 3, 3), mutedBrush);
        } else {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6, vy + 8, vx + vw - 14, vy + 14), 2.5f, 2.5f), accentBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6, vy + 20, vx + vw - 24, vy + 26), 2.5f, 2.5f), whiteBrush);
        }
    } else if (moduleKey == "Timer") {
        if (styleKey == "Ring") {
            float cx = vx + vw * 0.5f;
            float cy = vy + vh * 0.5f;
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 11, 11), accentBrush, 2.2f);
        } else {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 16, vy + 9, vx + vw - 16, vy + 16), 2, 2), whiteBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 10, vy + 22, vx + vw - 10, vy + 26), 2, 2), accentBrush);
        }
    } else if (moduleKey == "Shelf") {
        if (styleKey == "Tiles") {
            float tw = (vw - 18) / 3.0f;
            for (int c = 0; c < 3; ++c) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 5 + c * (tw + 4), vy + 6, vx + 5 + c * (tw + 4) + tw, vy + vh - 6), 3, 3), c == 0 ? accentBrush : mutedBrush);
            }
        } else {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6, vy + 6, vx + vw - 6, vy + 14), 2, 2), accentBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6, vy + 18, vx + vw - 6, vy + 26), 2, 2), mutedBrush);
        }
    }

    if (_chipFmt) {
        rt->DrawTextW(label, static_cast<UINT32>(wcslen(label)), _chipFmt.get(),
            D2D1::RectF(x + 6, y + h - 22, x + w - 6, y + h - 3), selected ? accentBrush : whiteBrush);
    }
    return h;
}

void SettingsWindow::RenderToDc(HDC hdc) {
    auto* rt = _d2d.BeginDraw(_dpiScale);
    if (!rt) return;

    _hits.clear();
    float W = static_cast<float>(_clientDipW);
    float H = static_cast<float>(_clientDipH);

    uint32_t bgArgb = 0xFF000000u;
    uint32_t accentArgb = 0xFF60A5FAu;
    NotchSettings::ParseHexColor(_settings.backgroundHex, bgArgb);
    NotchSettings::ParseHexColor(_settings.accentHex, accentArgb);

    winrt::com_ptr<ID2D1SolidColorBrush> pageBgBrush, sideBgBrush, cardBrush, cardHoverBrush, cardBorderBrush, chipBrush, whiteBrush, mutedBrush, accentBrush, accentTintBrush, accentBorderBrush, redBrush, notchFillBrush, rimBrush, glowBrush;
    D2D1_COLOR_F acCol = ArgbToColorF(accentArgb, 1.0f);
    rt->CreateSolidColorBrush(D2D1::ColorF(0.047f, 0.055f, 0.075f, 1.0f), pageBgBrush.put()); // #0C0E13
    rt->CreateSolidColorBrush(D2D1::ColorF(0.063f, 0.075f, 0.102f, 1.0f), sideBgBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(0.082f, 0.098f, 0.135f, 1.0f), cardBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(0.110f, 0.132f, 0.180f, 1.0f), cardHoverBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(0.145f, 0.175f, 0.235f, 1.0f), cardBorderBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.09f), chipBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(0.95f, 0.96f, 0.98f, 1.0f), whiteBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(0.58f, 0.62f, 0.69f, 1.0f), mutedBrush.put());
    rt->CreateSolidColorBrush(acCol, accentBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(acCol.r, acCol.g, acCol.b, 0.13f), accentTintBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(acCol.r, acCol.g, acCol.b, 0.42f), accentBorderBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(0.92f, 0.30f, 0.30f, 1.0f), redBrush.put());
    rt->CreateSolidColorBrush(ArgbToColorF(bgArgb, 1.0f), notchFillBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.28f), rimBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(0.47f, 0.75f, 1.0f, 0.38f), glowBrush.put());

    rt->Clear(D2D1::ColorF(0.047f, 0.055f, 0.075f, 1.0f));

    auto isHov = [&](float x, float y, float w, float h) {
        return _hoverDipX >= x && _hoverDipX <= x + w && _hoverDipY >= y && _hoverDipY <= y + h;
    };

    // Left Sidebar
    float sideW = 192.0f;
    rt->FillRectangle(D2D1::RectF(0, 0, sideW, H), sideBgBrush.get());
    rt->FillRectangle(D2D1::RectF(sideW, 0, sideW + 1, H), cardBorderBrush.get());
    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(14, 15, sideW - 14, 44), 7, 7), cardBorderBrush.get(), 1.0f);

    float navY = 58.0f;
    for (int i = 0; i < 6; ++i) {
        bool act = (_searchQuery.empty() && _activePage == i);
        bool hov = isHov(12, navY, sideW - 24, 34);
        if (act) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(12, navY, sideW - 12, navY + 34), 7, 7), accentTintBrush.get());
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(12, navY, sideW - 12, navY + 34), 7, 7), accentBorderBrush.get(), 1.0f);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(18, navY + 10, 20.5f, navY + 24), 1.25f, 1.25f), accentBrush.get());
        } else if (hov) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(12, navY, sideW - 12, navY + 34), 7, 7), chipBrush.get());
        }
        if (_bodyFmt) {
            rt->DrawTextW(kPageNames[i], static_cast<UINT32>(wcslen(kPageNames[i])), _bodyFmt.get(),
                D2D1::RectF(act ? 28.0f : 24.0f, navY, sideW - 14, navY + 34), (act || hov) ? whiteBrush.get() : mutedBrush.get());
        }
        _hits.push_back({ 12, navY, sideW - 24, 34, "nav_page", "", i });
        navY += 38.0f;
    }

    // Main Right Content Viewport
    float cx = sideW + 24.0f;
    float cw = std::max(240.0f, W - cx - 26.0f);
    float y = 20.0f - _scrollY;
    float contentStart = y;

    rt->PushAxisAlignedClip(D2D1::RectF(sideW + 2, 0, W, H), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    auto drawHeader = [&](const wchar_t* title, const wchar_t* sub) {
        if (_h1Fmt) rt->DrawTextW(title, static_cast<UINT32>(wcslen(title)), _h1Fmt.get(), D2D1::RectF(cx, y, cx + cw, y + 26), whiteBrush.get());
        if (_subFmt) rt->DrawTextW(sub, static_cast<UINT32>(wcslen(sub)), _subFmt.get(), D2D1::RectF(cx, y + 26, cx + cw, y + 42), mutedBrush.get());
        y += 50.0f;
    };

    auto drawSubSection = [&](const wchar_t* label) {
        if (_h2Fmt) rt->DrawTextW(label, static_cast<UINT32>(wcslen(label)), _h2Fmt.get(), D2D1::RectF(cx, y + 4, cx + cw, y + 24), accentBrush.get());
        y += 28.0f;
    };

    auto drawToggle = [&](const wchar_t* label, const wchar_t* desc, bool on, const std::string& action) {
        if (!_searchQuery.empty()) {
            std::string hay = LowerAsciiCopy(WideToUtf8(label) + " " + WideToUtf8(desc));
            if (hay.find(LowerAsciiCopy(_searchQuery)) == std::string::npos) return;
        }
        float rh = 48.0f;
        bool hov = isHov(cx, y, cw, rh);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + rh), 9, 9), hov ? cardHoverBrush.get() : cardBrush.get());
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + rh), 9, 9), cardBorderBrush.get(), 1.0f);
        if (_bodyFmt && _subFmt) {
            rt->DrawTextW(label, static_cast<UINT32>(wcslen(label)), _bodyFmt.get(), D2D1::RectF(cx + 14, y + 6, cx + cw - 72, y + 25), whiteBrush.get());
            rt->DrawTextW(desc, static_cast<UINT32>(wcslen(desc)), _subFmt.get(), D2D1::RectF(cx + 14, y + 24, cx + cw - 72, y + 42), mutedBrush.get());
        }
        float sx = cx + cw - 54.0f;
        float sy = y + 14.0f;
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx, sy, sx + 40, sy + 20), 10, 10), on ? accentBrush.get() : chipBrush.get());
        float kx = on ? (sx + 29.0f) : (sx + 11.0f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, sy + 10.0f), 7.5f, 7.5f), whiteBrush.get());
        _hits.push_back({ cx, y, cw, rh, action, "", 0 });
        y += rh + 7.0f;
    };

    auto drawStepper = [&](const wchar_t* label, const wchar_t* desc, double val, const wchar_t* fmtStr, const std::string& actionBase) {
        if (!_searchQuery.empty()) {
            std::string hay = LowerAsciiCopy(WideToUtf8(label) + " " + WideToUtf8(desc));
            if (hay.find(LowerAsciiCopy(_searchQuery)) == std::string::npos) return;
        }
        float rh = 48.0f;
        bool hov = isHov(cx, y, cw, rh);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + rh), 9, 9), hov ? cardHoverBrush.get() : cardBrush.get());
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + rh), 9, 9), cardBorderBrush.get(), 1.0f);
        if (_bodyFmt && _subFmt) {
            rt->DrawTextW(label, static_cast<UINT32>(wcslen(label)), _bodyFmt.get(), D2D1::RectF(cx + 14, y + 6, cx + cw - 150, y + 25), whiteBrush.get());
            rt->DrawTextW(desc, static_cast<UINT32>(wcslen(desc)), _subFmt.get(), D2D1::RectF(cx + 14, y + 24, cx + cw - 150, y + 42), mutedBrush.get());
        }
        float bx = cx + cw - 134.0f;
        float by = y + 12.0f;
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, by, bx + 26, by + 24), 6, 6), isHov(bx, by, 26, 24) ? accentTintBrush.get() : chipBrush.get());
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx + 96, by, bx + 122, by + 24), 6, 6), isHov(bx + 96, by, 26, 24) ? accentTintBrush.get() : chipBrush.get());
        wchar_t valStr[32]{};
        swprintf_s(valStr, fmtStr, val);
        if (_centerFmt) {
            rt->DrawTextW(L"\u2212", 1, _centerFmt.get(), D2D1::RectF(bx, by, bx + 26, by + 24), whiteBrush.get());
            rt->DrawTextW(valStr, static_cast<UINT32>(wcslen(valStr)), _centerFmt.get(), D2D1::RectF(bx + 28, by, bx + 94, by + 24), whiteBrush.get());
            rt->DrawTextW(L"+", 1, _centerFmt.get(), D2D1::RectF(bx + 96, by, bx + 122, by + 24), whiteBrush.get());
        }
        _hits.push_back({ bx, by, 26, 24, actionBase, "dec", 0 });
        _hits.push_back({ bx + 96, by, 26, 24, actionBase, "inc", 0 });
        y += rh + 7.0f;
    };

    auto drawActionBtn = [&](const wchar_t* label, const wchar_t* desc, const wchar_t* btnTxt, const std::string& action, bool danger = false) {
        if (!_searchQuery.empty()) {
            std::string hay = LowerAsciiCopy(WideToUtf8(label) + " " + WideToUtf8(desc));
            if (hay.find(LowerAsciiCopy(_searchQuery)) == std::string::npos) return;
        }
        float rh = 48.0f;
        bool hov = isHov(cx, y, cw, rh);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + rh), 9, 9), hov ? cardHoverBrush.get() : cardBrush.get());
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + rh), 9, 9), cardBorderBrush.get(), 1.0f);
        if (_bodyFmt && _subFmt) {
            rt->DrawTextW(label, static_cast<UINT32>(wcslen(label)), _bodyFmt.get(), D2D1::RectF(cx + 14, y + 6, cx + cw - 135, y + 25), whiteBrush.get());
            rt->DrawTextW(desc, static_cast<UINT32>(wcslen(desc)), _subFmt.get(), D2D1::RectF(cx + 14, y + 24, cx + cw - 135, y + 42), mutedBrush.get());
        }
        float bx = cx + cw - 122.0f;
        float by = y + 11.0f;
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, by, bx + 108, by + 26), 7, 7), danger ? redBrush.get() : accentBrush.get());
        if (_chipFmt) rt->DrawTextW(btnTxt, static_cast<UINT32>(wcslen(btnTxt)), _chipFmt.get(), D2D1::RectF(bx, by, bx + 108, by + 26), whiteBrush.get());
        _hits.push_back({ bx, by, 108, 26, action, "", 0 });
        y += rh + 7.0f;
    };

    bool searching = !_searchQuery.empty();
    if (searching) {
        drawHeader(L"Hasil Pencarian", L"Menampilkan pengaturan yang cocok dengan kata kunci");
    }

    // PAGE 0: Appearance & Shape (or included in search)
    if (searching || _activePage == 0) {
        if (!searching) {
            drawHeader(L"Tampilan & Bentuk", L"Sesuaikan bentuk Notch/Pill, tema warna, ukuran & animasi");

            // Interactive Live Shape & Theme Preview Box (Real Bezier Silhouette)
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 102), 11, 11), cardBrush.get());
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 102), 11, 11), cardBorderBrush.get(), 1.0f);
            float halfW = (cw - 28.0f) * 0.5f;
            auto drawShapeCard = [&](int idx, NotchDisplayMode mode, const wchar_t* title) {
                float sx = cx + 10.0f + idx * (halfW + 8.0f);
                float sy = y + 10.0f;
                bool sel = (_settings.displayMode == mode);
                bool hov = isHov(sx, sy, halfW, 82);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx, sy, sx + halfW, sy + 82), 8, 8), sel ? accentTintBrush.get() : (hov ? cardHoverBrush.get() : chipBrush.get()));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx, sy, sx + halfW, sy + 82), 8, 8), sel ? accentBrush.get() : cardBorderBrush.get(), sel ? 1.8f : 1.0f);
                // Simulated wallpaper bezel strip at top
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx + 16, sy + 8, sx + halfW - 16, sy + 48), 5, 5), sideBgBrush.get());
                float nw = 104.0f, nh = 22.0f;
                float nx = sx + (halfW - nw) * 0.5f;
                float ny = (mode == NotchDisplayMode::FloatingPill) ? (sy + 14.0f) : (sy + 8.0f);
                winrt::com_ptr<ID2D1PathGeometry> nFill, nRim;
                if (_d2d.BuildNotchContour(nx, ny, nw, nh, mode == NotchDisplayMode::FloatingPill ? 11.0f : 0.0f, 10.0f, 0.0f, nFill, nRim) && nFill) {
                    rt->FillGeometry(nFill.get(), notchFillBrush.get());
                    if (mode == NotchDisplayMode::FloatingPill) rt->DrawGeometry(nFill.get(), rimBrush.get(), 0.7f);
                }
                // Mini Glowing Mascot Eyes inside live notch preview
                float emx = nx + nw * 0.5f;
                float emy = ny + (nh - 6.0f) * 0.5f;
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(emx - 6.5f, emy - 1.5f, emx - 0.5f, emy + 7.5f), 2.5f, 2.5f), glowBrush.get());
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(emx + 0.5f, emy - 1.5f, emx + 6.5f, emy + 7.5f), 2.5f, 2.5f), glowBrush.get());
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(emx - 5.2f, emy, emx - 2.0f, emy + 6.0f), 1.6f, 1.6f), whiteBrush.get());
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(emx + 2.0f, emy, emx + 5.2f, emy + 6.0f), 1.6f, 1.6f), whiteBrush.get());
                if (_centerFmt) rt->DrawTextW(title, static_cast<UINT32>(wcslen(title)), _centerFmt.get(), D2D1::RectF(sx, sy + 53, sx + halfW, sy + 77), sel ? accentBrush.get() : whiteBrush.get());
                _hits.push_back({ sx, sy, halfW, 82, "set_display_mode", "", static_cast<int>(mode) });
            };
            drawShapeCard(0, NotchDisplayMode::AttachedNotch, L"Attached Notch");
            drawShapeCard(1, NotchDisplayMode::FloatingPill, L"Floating Pill");
            y += 112.0f;

            // Theme swatches
            drawSubSection(L"Tema Warna & Aksen");
            float swW = (cw - 24.0f) / 5.0f;
            for (int i = 0; i < 5; ++i) {
                float sx = cx + i * (swW + 6.0f);
                bool sel = (_settings.themeName == kThemes[i].name);
                uint32_t tBg = 0, tAc = 0;
                NotchSettings::ParseHexColor(kThemes[i].bgHex, tBg);
                NotchSettings::ParseHexColor(kThemes[i].accentHex, tAc);
                winrt::com_ptr<ID2D1SolidColorBrush> b1, b2;
                rt->CreateSolidColorBrush(ArgbToColorF(tBg), b1.put());
                rt->CreateSolidColorBrush(ArgbToColorF(tAc), b2.put());
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx, y, sx + swW, y + 44), 8, 8), cardBrush.get());
                if (sel) rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx, y, sx + swW, y + 44), 8, 8), accentBrush.get(), 1.6f);
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx + swW * 0.5f - 7, y + 15), 7, 7), b1.get());
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx + swW * 0.5f + 7, y + 15), 7, 7), b2.get());
                std::wstring nm = Utf8ToWide(kThemes[i].name);
                if (_chipFmt) rt->DrawTextW(nm.c_str(), static_cast<UINT32>(nm.size()), _chipFmt.get(), D2D1::RectF(sx + 2, y + 24, sx + swW - 2, y + 42), sel ? accentBrush.get() : mutedBrush.get());
                _hits.push_back({ sx, y, swW, 44, "set_theme", "", i });
            }
            y += 52.0f;

            // Custom Hex buttons
            std::wstring bgBtn = L"Warna Latar: " + Utf8ToWide(_settings.backgroundHex);
            std::wstring acBtn = L"Warna Aksen: " + Utf8ToWide(_settings.accentHex);
            float hw = (cw - 8.0f) * 0.5f;
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + hw, y + 28), 7, 7), cardBrush.get());
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + hw + 8, y, cx + cw, y + 28), 7, 7), cardBrush.get());
            if (_chipFmt) {
                rt->DrawTextW(bgBtn.c_str(), static_cast<UINT32>(bgBtn.size()), _chipFmt.get(), D2D1::RectF(cx, y, cx + hw, y + 28), whiteBrush.get());
                rt->DrawTextW(acBtn.c_str(), static_cast<UINT32>(acBtn.size()), _chipFmt.get(), D2D1::RectF(cx + hw + 8, y, cx + cw, y + 28), accentBrush.get());
            }
            _hits.push_back({ cx, y, hw, 28, "edit_hex_bg", "", 0 });
            _hits.push_back({ cx + hw + 8, y, hw, 28, "edit_hex_accent", "", 0 });
            y += 38.0f;
            drawSubSection(L"Dimensi & Animasi");
        }

        drawStepper(L"Lebar Notch Tertutup", L"Lebar minimum pill/notch saat idle", _settings.collapsedWidth, L"%.0f dp", "step_col_w");
        drawStepper(L"Tinggi Notch Tertutup", L"Ketebalan vertikal saat collapsed", _settings.collapsedHeight, L"%.0f dp", "step_col_h");
        drawStepper(L"Lebar Notch Terbuka", L"Lebar panel expanded saat menampilkan tab", _settings.expandedWidth, L"%.0f dp", "step_exp_w");
        drawStepper(L"Tinggi Notch Terbuka", L"Tinggi panel expanded", _settings.expandedHeight, L"%.0f dp", "step_exp_h");
        drawStepper(L"Jarak Atas Floating Pill", L"Jarak pill dari tepi atas layar", _settings.pillTopMargin, L"%.0f dp", "step_pill_m");
        drawStepper(L"Durasi Animasi Buka", L"Kecepatan spring expand (ms)", _settings.expandDurationMs, L"%.0f ms", "step_anim_exp");
    }

    // PAGE 1: Auto-Hide & Controls
    if (searching || _activePage == 1) {
        if (!searching) {
            drawHeader(L"Auto-Hide & Kontrol", L"Prilaku visibilitas pintar, hotkey, dan aturan per aplikasi");

            // Bezel Lens vs Total Hide miniature screen preview (Real Bezier Curved Lens)
            float hw = (cw - 8.0f) * 0.5f;
            auto drawAutoPreview = [&](int idx, bool showBezel, const wchar_t* title) {
                float px = cx + idx * (hw + 8.0f);
                bool sel = (_settings.showAutoHideTopLine == showBezel);
                bool hov = isHov(px, y, hw, 68);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px, y, px + hw, y + 68), 9, 9), sel ? accentTintBrush.get() : (hov ? cardHoverBrush.get() : cardBrush.get()));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px, y, px + hw, y + 68), 9, 9), sel ? accentBrush.get() : cardBorderBrush.get(), sel ? 1.6f : 1.0f);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px + 18, y + 10, px + hw - 18, y + 40), 4, 4), sideBgBrush.get());
                if (showBezel) {
                    float lw = 84.0f, lh = 8.5f;
                    float lx = px + (hw - lw) * 0.5f;
                    winrt::com_ptr<ID2D1PathGeometry> lFill, lRim;
                    if (_d2d.BuildNotchContour(lx, y + 10.0f, lw, lh, 0.0f, 10.0f, 1.0f, lFill, lRim) && lFill) {
                        rt->FillGeometry(lFill.get(), notchFillBrush.get());
                        if (lRim) rt->DrawGeometry(lRim.get(), rimBrush.get(), 1.0f);
                    }
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(px + hw * 0.5f, y + 13.5f), 1.8f, 1.8f), accentBrush.get());
                }
                if (_chipFmt) rt->DrawTextW(title, static_cast<UINT32>(wcslen(title)), _chipFmt.get(), D2D1::RectF(px, y + 42, px + hw, y + 64), sel ? accentBrush.get() : whiteBrush.get());
                _hits.push_back({ px, y, hw, 68, "set_bezel_lens", "", showBezel ? 1 : 0 });
            };
            drawAutoPreview(0, true, L"Bezel Lens Melengkung");
            drawAutoPreview(1, false, L"Sembunyi Total");
            y += 78.0f;

            // Visibility Mode chips
            drawSubSection(L"Mode Visibilitas");
            static const wchar_t* kVisLbls[] = { L"Smart Auto-Hide", L"Trigger Atas", L"Fullscreen Saja", L"Selalu Tampil" };
            float vw = (cw - 18.0f) / 4.0f;
            for (int i = 0; i < 4; ++i) {
                float vx = cx + i * (vw + 6.0f);
                bool sel = (static_cast<int>(_settings.visibilityMode) == i);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx, y, vx + vw, y + 28), 7, 7), sel ? accentBrush.get() : cardBrush.get());
                if (_chipFmt) rt->DrawTextW(kVisLbls[i], static_cast<UINT32>(wcslen(kVisLbls[i])), _chipFmt.get(), D2D1::RectF(vx, y, vx + vw, y + 28), whiteBrush.get());
                _hits.push_back({ vx, y, vw, 28, "set_vis_mode", "", i });
            }
            y += 38.0f;

            // Hotkey preset chips
            drawSubSection(L"Hotkey Buka/Tutup Notch");
            static const char* kHotKeys[] = { "CtrlAltN", "CtrlShiftSpace", "AltOem3", "None" };
            static const wchar_t* kHotLbls[] = { L"Ctrl + Alt + N", L"Ctrl + Shift + Space", L"Alt + `", L"Nonaktif" };
            for (int i = 0; i < 4; ++i) {
                float vx = cx + i * (vw + 6.0f);
                bool sel = (_settings.globalHotkeyPreset == kHotKeys[i]);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx, y, vx + vw, y + 28), 7, 7), sel ? accentBrush.get() : cardBrush.get());
                if (_chipFmt) rt->DrawTextW(kHotLbls[i], static_cast<UINT32>(wcslen(kHotLbls[i])), _chipFmt.get(), D2D1::RectF(vx, y, vx + vw, y + 28), whiteBrush.get());
                _hits.push_back({ vx, y, vw, 28, "set_hotkey", kHotKeys[i], 0 });
            }
            y += 38.0f;
        }

        drawToggle(L"Tetap Tampil Mini Saat Musik / Timer Aktif", L"Mencegah pill bersembunyi saat ada media atau timer berjalan", _settings.keepMiniOnMediaOrTimer, "tog_keep_mini");
        drawToggle(L"Sembunyi Otomatis Saat Aplikasi Fullscreen", L"Menyembunyikan notch sepenuhnya pada game atau video layar penuh", _settings.hideInFullscreenApps, "tog_hide_fs");
        drawToggle(L"Sembunyi Pada Jendela Maximized", L"Gunakan lens/auto-hide saat ada aplikasi dimaksimalkan", _settings.hideInMaximizedApps, "tog_hide_max");
        drawToggle(L"Auto-Dodge Tab & Toolbar Atas", L"Menyingkir sejenak saat kursor menuju tab browser di tepi atas", _settings.autoDodgeMaximizedTopBar, "tog_auto_dodge");
        drawStepper(L"Tunda Auto-Hide", L"Jeda sebelum notch menyusut otomatis", _settings.autoHideIdleDelayMs, L"%.0f ms", "step_autohide_delay");

        if (!searching) {
            drawSubSection(L"Aturan Aplikasi Berjalan (Klik untuk Siklus Aturan)");
            drawActionBtn(L"Segarkan Daftar Aplikasi", L"Deteksi jendela aplikasi aktif saat ini", L"Refresh", "refresh_apps");
            for (size_t i = 0; i < _runningApps.size() && i < 8; ++i) {
                const auto& app = _runningApps[i];
                bool excl = _settings.IsAppAutoHideExcluded(app.processName);
                bool forc = _settings.IsAppAutoHideForced(app.processName);
                const wchar_t* ruleLbl = excl ? L"Selalu Tampil" : (forc ? L"Paksa Sembunyi" : L"Normal");
                std::wstring nm = Utf8ToWide(app.processName + ".exe");
                std::wstring sub = Utf8ToWide(app.sampleTitle);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 34), 7, 7), cardBrush.get());
                if (_bodyFmt && _subFmt) {
                    rt->DrawTextW(nm.c_str(), static_cast<UINT32>(nm.size()), _bodyFmt.get(), D2D1::RectF(cx + 12, y + 2, cx + cw - 125, y + 18), whiteBrush.get());
                    rt->DrawTextW(sub.c_str(), static_cast<UINT32>(sub.size()), _subFmt.get(), D2D1::RectF(cx + 12, y + 16, cx + cw - 125, y + 31), mutedBrush.get());
                }
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + cw - 115, y + 5, cx + cw - 10, y + 29), 6, 6),
                                         excl ? accentBrush.get() : (forc ? redBrush.get() : chipBrush.get()));
                if (_chipFmt) rt->DrawTextW(ruleLbl, static_cast<UINT32>(wcslen(ruleLbl)), _chipFmt.get(), D2D1::RectF(cx + cw - 115, y + 5, cx + cw - 10, y + 29), whiteBrush.get());
                _hits.push_back({ cx + cw - 115, y + 5, 105, 24, "cycle_app_rule", app.processName, 0 });
                y += 38.0f;
            }
        }
    }

    // PAGE 2: Visual Style Customization + Tab Dock Order
    if (searching || _activePage == 2) {
        if (!searching) {
            drawHeader(L"Kustomisasi Tampilan & Modul", L"Pilih gaya tata letak visual dengan pratinjau langsung serta atur urutan tab");

            struct StyleGroup {
                const wchar_t* title;
                const char* moduleKey;
                const char* action;
                std::string current;
                std::vector<std::pair<const char*, const wchar_t*>> opts;
            };
            std::vector<StyleGroup> groups = {
                { L"Tampilan Musik & Lirik", "Music", "set_style_music", _settings.musicViewStyle,
                  {{"SplitLyrics", L"Split Lirik"}, {"PlayerFocus", L"Fokus Album"}, {"CompactStrip", L"Strip Lirik"}} },
                { L"Tampilan Notifikasi", "Notif", "set_style_notif", _settings.notificationViewStyle,
                  {{"Frameless", L"Frameless"}, {"Compact", L"Ringkas"}, {"Cards", L"Kartu"}} },
                { L"Tampilan To-Do", "Todo", "set_style_todo", _settings.todoViewStyle,
                  {{"Frameless", L"Kartu Bersih"}, {"ProgressFooter", L"Progress Bar"}, {"CompactFocus", L"Padat"}} },
                { L"Tampilan Catatan", "Notes", "set_style_notes", _settings.notesViewStyle,
                  {{"Minimal", L"Minimalis"}, {"Boxed", L"Berbingkai"}, {"FocusClean", L"Fokus Bersih"}} },
                { L"Tampilan Monitor Sistem", "Sys", "set_style_sys", _settings.systemStatsViewStyle,
                  {{"FourCards", L"4 Kartu Grafik"}, {"MinimalFlat", L"Top Proses"}, {"CompactBars", L"Dual Bar"}} },
                { L"Tampilan Timer", "Timer", "set_style_timer", _settings.timerViewStyle,
                  {{"Ring", L"Cincin Melingkar"}, {"DigitalBar", L"Digital Bar"}} },
                { L"Tampilan File Shelf", "Shelf", "set_style_shelf", _settings.shelfViewStyle,
                  {{"Tiles", L"Grid Ikon"}, {"CompactList", L"Daftar Baris"}} }
            };

            for (const auto& g : groups) {
                drawSubSection(g.title);
                int cols = static_cast<int>(g.opts.size());
                float cardW = (cw - (cols - 1) * 8.0f) / cols;
                float cardH = 72.0f;
                for (int c = 0; c < cols; ++c) {
                    float gx = cx + c * (cardW + 8.0f);
                    bool sel = (g.current == g.opts[c].first);
                    DrawModuleWireframeCard(rt, gx, y, cardW, cardH, g.moduleKey, g.opts[c].first, g.opts[c].second,
                                            sel, whiteBrush.get(), mutedBrush.get(), accentBrush.get(), cardBrush.get(), chipBrush.get());
                    _hits.push_back({ gx, y, cardW, cardH, g.action, g.opts[c].first, 0 });
                }
                y += cardH + 10.0f;
            }

            // Tab order & enable/disable manager
            drawSubSection(L"Urutan & Aktivasi Tab");
            float pw = (cw - 8.0f) * 0.5f;
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + pw, y + 26), 7, 7), cardBrush.get());
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + pw + 8, y, cx + cw, y + 26), 7, 7), cardBrush.get());
            if (_chipFmt) {
                rt->DrawTextW(L"Preset Urutan Rekomendasi", 25, _chipFmt.get(), D2D1::RectF(cx, y, cx + pw, y + 26), accentBrush.get());
                rt->DrawTextW(L"Preset Urutan Klasik", 20, _chipFmt.get(), D2D1::RectF(cx + pw + 8, y, cx + cw, y + 26), whiteBrush.get());
            }
            _hits.push_back({ cx, y, pw, 26, "tabs_recommended", "", 0 });
            _hits.push_back({ cx + pw + 8, y, pw, 26, "tabs_classic", "", 0 });
            y += 32.0f;

            auto order = NotchSettings::NormalizeTabOrder(_settings.tabOrder);
            for (int i = 0; i < static_cast<int>(order.size()); ++i) {
                const std::string& tk = order[i];
                bool en = _settings.IsTabEnabled(tk);
                bool hov = isHov(cx, y, cw, 34);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 34), 8, 8), hov ? cardHoverBrush.get() : cardBrush.get());
                rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 34), 8, 8), cardBorderBrush.get(), 1.0f);
                DrawVectorIcon(rt, _d2d.Factory(), TabIconForKey(tk), cx + 12, y + 10.5f, 13.0f,
                               en ? acCol : D2D1::ColorF(0.55f, 0.58f, 0.65f, 1.0f), false, 1.35f);
                std::wstring nm = TabTitleFull(tk);
                if (_bodyFmt) rt->DrawTextW(nm.c_str(), static_cast<UINT32>(nm.size()), _bodyFmt.get(), D2D1::RectF(cx + 32, y, cx + cw - 120, y + 34), en ? whiteBrush.get() : mutedBrush.get());
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + cw - 112, y + 6, cx + cw - 86, y + 28), 5, 5), chipBrush.get());
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + cw - 82, y + 6, cx + cw - 56, y + 28), 5, 5), chipBrush.get());
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + cw - 50, y + 7, cx + cw - 12, y + 27), 10, 10), en ? accentBrush.get() : chipBrush.get());
                if (_chipFmt) {
                    rt->DrawTextW(L"\u2191", 1, _chipFmt.get(), D2D1::RectF(cx + cw - 112, y + 6, cx + cw - 86, y + 28), whiteBrush.get());
                    rt->DrawTextW(L"\u2193", 1, _chipFmt.get(), D2D1::RectF(cx + cw - 82, y + 6, cx + cw - 56, y + 28), whiteBrush.get());
                }
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(en ? (cx + cw - 22.0f) : (cx + cw - 40.0f), y + 17.0f), 7, 7), whiteBrush.get());
                _hits.push_back({ cx + cw - 112, y + 4, 26, 24, "tab_up", tk, i });
                _hits.push_back({ cx + cw - 82, y + 4, 26, 24, "tab_down", tk, i });
                _hits.push_back({ cx + cw - 52, y + 4, 42, 24, "tab_toggle", tk, i });
                y += 39.0f;
            }
        }
    }

    // PAGE 3: Media, Timer & Shelf Behavior
    if (searching || _activePage == 3) {
        if (!searching) drawHeader(L"Media, Timer & Monitor", L"Pengaturan kontrol media, sumber lirik, polling sistem & timer");
        drawToggle(L"Tampilkan Media di Pill Tertutup", L"Menampilkan cover & equalizer mini di pill saat musik diputar", _settings.showMediaInCollapsedPill, "tog_collapsed_media");
        drawToggle(L"Aktifkan Sumber Lirik Asia", L"Mengaktifkan KuGou & NetEase sebagai fallback lagu Jepang/Korea/Mandarin", _settings.enableAsianLyricsSources, "tog_asian_lyrics");
        drawStepper(L"Interval Monitor Sistem", L"Jeda pembaruan statistik CPU/RAM/Net/GPU", _settings.monitorIntervalMs, L"%.0f ms", "step_mon_interval");
        drawToggle(L"Suara Saat Timer Selesai", L"Memutar nada notifikasi Windows saat hitung mundur habis", _settings.playSoundOnTimerFinish, "tog_timer_sound");
        drawToggle(L"Buka Notch Saat Timer Selesai", L"Membuka tab Timer secara otomatis saat waktu habis", _settings.autoExpandOnTimerFinish, "tog_timer_expand");
        drawToggle(L"Buka Shelf Saat File Diseret", L"Otomatis membuka tab File Shelf saat drop file baru ke notch", _settings.autoExpandOnFileDrop, "tog_drop_expand");
    }

    // PAGE 4: Notifications & System OSD
    if (searching || _activePage == 4) {
        if (!searching) {
            drawHeader(L"Notifikasi & System OSD", L"Banner notifikasi Windows dan OSD Volume, Kecerahan & Kunci Tombol");

            // Miniature Notification Preview Banner with crisp SVG Bell icon
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 68), 9, 9), cardBrush.get());
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 68), 9, 9), cardBorderBrush.get(), 1.0f);
            float px = cx + cw * 0.5f - 135.0f;
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px, y + 10, px + 270, y + 58), 15, 15), notchFillBrush.get());
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px + 12, y + 21, px + 38, y + 47), 7, 7), accentTintBrush.get());
            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::TabNotifications, px + 18.5f, y + 27.5f, 13.0f, acCol, false, 1.35f);
            if (_bodyFmt && _subFmt) {
                rt->DrawTextW(L"Pratinjau Notifikasi Masuk", 26, _bodyFmt.get(), D2D1::RectF(px + 46, y + 14, px + 258, y + 33), whiteBrush.get());
                rt->DrawTextW(L"Klik banner saat muncul untuk membuka detail", 42, _subFmt.get(), D2D1::RectF(px + 46, y + 32, px + 258, y + 50), mutedBrush.get());
            }
            y += 76.0f;
        }
        drawToggle(L"Tampilkan Popup Notifikasi", L"Memunculkan pill/banner singkat saat ada toast Windows baru", _settings.enableNotificationPopup, "tog_notif_popup");
        drawToggle(L"Notifikasi Saat Fullscreen", L"Tetap tampilkan popup notifikasi meski di aplikasi layar penuh", _settings.showNotificationsInFullscreen, "tog_notif_fs");
        drawStepper(L"Durasi Popup Notifikasi", L"Lama banner notifikasi tampil sebelum menyusut lagi", _settings.notificationPopupDurationMs, L"%.0f ms", "step_notif_dur");
        drawActionBtn(L"Uji Banner Notifikasi", L"Kirim simulasi popup notifikasi ke PillNotch sekarang", L"Tes Notif", "test_notif");

        {
            using Fn = LONG(WINAPI*)(UINT32*, PWSTR);
            static Fn fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetCurrentPackageFullName"));
            UINT32 len = 0;
            bool synced = fn && (fn(&len, nullptr) == ERROR_INSUFFICIENT_BUFFER);
            drawActionBtn(
                L"Sinkronisasi Windows Action Center (Sparse MSIX)",
                synced
                    ? L"Identitas Sparse MSIX aktif \x2014 hapus di PillNotch otomatis menghapus dari Windows"
                    : L"Daftarkan Sparse Package agar Hapus Notifikasi juga menghapus di Action Center Windows",
                synced ? L"Lepas Sync" : L"Aktifkan Sync",
                synced ? "act_unregister_sparse" : "act_register_sparse",
                synced);
        }

        drawToggle(L"System OSD PillNotch", L"Gantikan OSD Volume/Kecerahan ke dalam pill di atas layar", _settings.enableSystemOsd, "tog_osd_master");
        drawToggle(L"Ambil Alih Tombol Volume", L"Menahan OSD bawaan Windows dengan mengendalikan volume langsung", _settings.takeOverVolumeKeys, "tog_osd_volkeys");
        drawToggle(L"Sembunyikan OSD Bawaan Windows", L"Menyembunyikan popup Volume/Brightness standar Windows 10/11", _settings.suppressWindowsNativeOsd, "tog_osd_suppress");
        drawToggle(L"OSD Caps / Num / Scroll Lock", L"Menampilkan status kunci keyboard secara singkat", _settings.showKeyLockOsd, "tog_osd_keylock");
        drawToggle(L"OSD Status Charger", L"Menampilkan animasi singkat saat kabel charger dipasang atau dicabut", _settings.showPowerOsd, "tog_osd_power");
    }

    // PAGE 5: General & About
    if (searching || _activePage == 5) {
        if (!searching) drawHeader(L"Umum & Tentang", L"Startup Windows, reset konfigurasi, info versi & pembaruan");
        drawToggle(L"Mulai Dalam Keadaan Terpin", L"Menjaga notch langsung terbuka saat aplikasi diluncurkan", _settings.startPinned, "tog_start_pinned");
        drawToggle(L"Jalankan Bersama Windows", L"Otomatis aktif saat masuk ke desktop Windows", Win32Helper::IsAutoStartEnabled(), "tog_autostart");
        drawActionBtn(L"Pusatkan Ulang Notch", L"Posisikan ulang notch ke tengah atas monitor utama", L"Pusatkan", "act_recenter");
        drawActionBtn(L"Buka Folder Konfigurasi", L"Buka direktori %AppData%\\PillNotch", L"Buka Folder", "act_open_appdata");
        drawActionBtn(L"Reset Semua Pengaturan", L"Kembalikan seluruh preferensi ke setelan bawaan", L"Reset", "act_reset", true);

        {
            std::wstring updBtn = L"Cek Update";
            std::string updAct = "act_check_update";
            if (_updateStatus == UpdateCheckStatus::Checking) {
                updBtn = L"Memeriksa...";
            } else if (_updateStatus == UpdateCheckStatus::Available) {
                updBtn = _updateLatestTag.empty() ? L"Unduh Rilis" : (L"Unduh " + _updateLatestTag);
                updAct = "act_open_update";
            }
            drawActionBtn(L"Versi & Pembaruan (v" PILLNOTCH_VERSION_WSTR L")", _updateSubtitle.c_str(), updBtn.c_str(), updAct);
        }

        if (!searching) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y + 6, cx + cw, y + 68), 9, 9), cardBrush.get());
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y + 6, cx + cw, y + 68), 9, 9), cardBorderBrush.get(), 1.0f);
            float vBx = cx + cw - 82.0f;
            float vBy = y + 14.0f;
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vBx, vBy, vBx + 68.0f, vBy + 20.0f), 6.0f, 6.0f),
                isHov(vBx, vBy, 68.0f, 20.0f) ? accentBrush.get() : accentTintBrush.get());
            if (_chipFmt) {
                rt->DrawTextW(L"v" PILLNOTCH_VERSION_WSTR, static_cast<UINT32>(wcslen(L"v" PILLNOTCH_VERSION_WSTR)),
                    _chipFmt.get(), D2D1::RectF(vBx, vBy, vBx + 68.0f, vBy + 20.0f),
                    isHov(vBx, vBy, 68.0f, 20.0f) ? whiteBrush.get() : accentBrush.get());
            }
            _hits.push_back({ vBx, vBy, 68.0f, 20.0f, "act_open_releases", "", 0 });
            if (_bodyFmt && _subFmt) {
                const wchar_t* prodTitle = L"PillNotch Native C++20 Edition";
                const wchar_t* prodSub = L"Win32 + Direct2D + C++/WinRT + WinHTTP + WinSQLite3 \x2022 Standalone Single-EXE";
                rt->DrawTextW(prodTitle, static_cast<UINT32>(wcslen(prodTitle)), _bodyFmt.get(), D2D1::RectF(cx + 14, y + 14, vBx - 10, y + 34), whiteBrush.get());
                rt->DrawTextW(prodSub, static_cast<UINT32>(wcslen(prodSub)), _subFmt.get(), D2D1::RectF(cx + 14, y + 36, cx + cw - 14, y + 58), mutedBrush.get());
            }
            y += 78.0f;
        }
    }

    float totalContentH = (y - contentStart);
    _maxScrollY = std::max(0.0f, totalContentH - (H - 36.0f));
    _scrollY = std::clamp(_scrollY, 0.0f, _maxScrollY);

    rt->PopAxisAlignedClip();

    // Custom dark slim scrollbar matching SettingsWindow.xaml
    if (_maxScrollY > 1.0f && totalContentH > H) {
        float trackH = std::max(40.0f, H - 16.0f);
        float thumbH = std::clamp((H / totalContentH) * trackH, 28.0f, trackH * 0.8f);
        float thumbY = 8.0f + (_scrollY / _maxScrollY) * (trackH - thumbH);
        winrt::com_ptr<ID2D1SolidColorBrush> sbBrush;
        rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.20f), sbBrush.put());
        if (sbBrush) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(W - 9.0f, thumbY, W - 4.0f, thumbY + thumbH), 2.5f, 2.5f), sbBrush.get());
        }
    }

    _d2d.EndDrawToDc(hdc);
}

LRESULT CALLBACK SettingsWindow::WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->WndProc(hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_CTLCOLOREDIT:
            if (reinterpret_cast<HWND>(lParam) == _searchEdit) {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                SetBkColor(hdc, RGB(22, 27, 38));
                SetTextColor(hdc, RGB(240, 244, 250));
                return reinterpret_cast<LRESULT>(_searchBgBrush);
            }
            break;

        case WM_COMMAND:
            if (LOWORD(wParam) == kEditSearchId && HIWORD(wParam) == EN_CHANGE && _searchEdit) {
                int len = GetWindowTextLengthW(_searchEdit);
                std::wstring w(static_cast<size_t>(std::max(0, len)) + 1, L'\0');
                if (len > 0) GetWindowTextW(_searchEdit, w.data(), len + 1);
                w.resize(static_cast<size_t>(std::max(0, len)));
                _searchQuery = WideToUtf8(w);
                _scrollY = 0.0f;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            break;

        case WM_SIZE: {
            int pw = std::max<int>(1, LOWORD(lParam));
            int ph = std::max<int>(1, HIWORD(lParam));
            _clientDipW = static_cast<int>(std::round(pw / _dpiScale));
            _clientDipH = static_cast<int>(std::round(ph / _dpiScale));
            _d2d.ResizeSurface(pw, ph, _dpiScale);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_DPICHANGED: {
            UINT newDpi = HIWORD(wParam);
            if (newDpi >= 96) _dpiScale = newDpi / 96.0;
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested) {
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left, suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RenderToDc(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            _scrollY = std::clamp(_scrollY + (delta > 0 ? -42.0f : 42.0f), 0.0f, _maxScrollY);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (!_isMouseOver) {
                TRACKMOUSEEVENT tme{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                _isMouseOver = true;
            }
            _hoverDipX = static_cast<short>(LOWORD(lParam)) / _dpiScale;
            _hoverDipY = static_cast<short>(HIWORD(lParam)) / _dpiScale;
            int foundIdx = -1;
            for (int i = static_cast<int>(_hits.size()) - 1; i >= 0; --i) {
                const auto& h = _hits[i];
                if (_hoverDipX >= h.x && _hoverDipX <= h.x + h.w && _hoverDipY >= h.y && _hoverDipY <= h.y + h.h) {
                    foundIdx = i;
                    break;
                }
            }
            if (foundIdx != _lastHoverIdx) {
                _lastHoverIdx = foundIdx;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            _isMouseOver = false;
            _hoverDipX = -1000.0;
            _hoverDipY = -1000.0;
            if (_lastHoverIdx != -1) {
                _lastHoverIdx = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONDOWN: {
            double dipX = static_cast<short>(LOWORD(lParam)) / _dpiScale;
            double dipY = static_cast<short>(HIWORD(lParam)) / _dpiScale;

            for (int i = static_cast<int>(_hits.size()) - 1; i >= 0; --i) {
                const auto& h = _hits[i];
                if (dipX >= h.x && dipX <= h.x + h.w && dipY >= h.y && dipY <= h.y + h.h) {
                    const std::string& a = h.action;
                    if (a == "nav_page") {
                        _searchQuery.clear();
                        if (_searchEdit) SetWindowTextW(_searchEdit, L"");
                        _activePage = h.index;
                        _scrollY = 0.0f;
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                    if (a == "set_display_mode") { _settings.displayMode = static_cast<NotchDisplayMode>(h.index); ApplyChange(); return 0; }
                    if (a == "set_theme" && h.index >= 0 && h.index < 5) {
                        _settings.themeName = kThemes[h.index].name;
                        _settings.backgroundHex = kThemes[h.index].bgHex;
                        _settings.accentHex = kThemes[h.index].accentHex;
                        ApplyChange();
                        return 0;
                    }
                    if (a == "edit_hex_bg" || a == "edit_hex_accent") {
                        _editingHexTarget = (a == "edit_hex_bg") ? "bg" : "accent";
                        POINT pt{ static_cast<LONG>(h.x * _dpiScale), static_cast<LONG>(h.y * _dpiScale) };
                        ClientToScreen(hwnd, &pt);
                        _hexPopup.SetText(_editingHexTarget == "bg" ? _settings.backgroundHex : _settings.accentHex);
                        _hexPopup.ShowAtScreenRect(pt.x, pt.y, static_cast<int>(h.w * _dpiScale), static_cast<int>(h.h * _dpiScale), true, _dpiScale);
                        return 0;
                    }
                    if (a == "set_bezel_lens") { _settings.showAutoHideTopLine = (h.index != 0); ApplyChange(); return 0; }
                    if (a == "set_vis_mode") { _settings.visibilityMode = static_cast<NotchVisibilityMode>(h.index); ApplyChange(); return 0; }
                    if (a == "set_hotkey") { _settings.globalHotkeyPreset = h.arg; ApplyChange(); return 0; }

                    if (a == "step_col_w") { _settings.collapsedWidth = std::clamp(_settings.collapsedWidth + (h.arg == "inc" ? 10 : -10), 110.0, 240.0); ApplyChange(); return 0; }
                    if (a == "step_col_h") { _settings.collapsedHeight = std::clamp(_settings.collapsedHeight + (h.arg == "inc" ? 2 : -2), 22.0, 44.0); ApplyChange(); return 0; }
                    if (a == "step_exp_w") { _settings.expandedWidth = std::clamp(_settings.expandedWidth + (h.arg == "inc" ? 20 : -20), 340.0, 620.0); ApplyChange(); return 0; }
                    if (a == "step_exp_h") { _settings.expandedHeight = std::clamp(_settings.expandedHeight + (h.arg == "inc" ? 10 : -10), 118.0, 220.0); ApplyChange(); return 0; }
                    if (a == "step_pill_m") { _settings.pillTopMargin = std::clamp(_settings.pillTopMargin + (h.arg == "inc" ? 1 : -1), 0.0, 24.0); ApplyChange(); return 0; }
                    if (a == "step_anim_exp") { _settings.expandDurationMs = std::clamp(_settings.expandDurationMs + (h.arg == "inc" ? 20 : -20), 80, 700); ApplyChange(); return 0; }
                    if (a == "step_autohide_delay") { _settings.autoHideIdleDelayMs = std::clamp(_settings.autoHideIdleDelayMs + (h.arg == "inc" ? 200 : -200), 0, 15000); ApplyChange(); return 0; }
                    if (a == "step_mon_interval") { _settings.monitorIntervalMs = std::clamp(_settings.monitorIntervalMs + (h.arg == "inc" ? 250 : -250), 500, 10000); ApplyChange(); return 0; }
                    if (a == "step_notif_dur") { _settings.notificationPopupDurationMs = std::clamp(_settings.notificationPopupDurationMs + (h.arg == "inc" ? 500 : -500), 1500, 12000); ApplyChange(); return 0; }

                    if (a == "tog_keep_mini") { _settings.keepMiniOnMediaOrTimer = !_settings.keepMiniOnMediaOrTimer; ApplyChange(); return 0; }
                    if (a == "tog_hide_fs") { _settings.hideInFullscreenApps = !_settings.hideInFullscreenApps; ApplyChange(); return 0; }
                    if (a == "tog_hide_max") { _settings.hideInMaximizedApps = !_settings.hideInMaximizedApps; ApplyChange(); return 0; }
                    if (a == "tog_auto_dodge") { _settings.autoDodgeMaximizedTopBar = !_settings.autoDodgeMaximizedTopBar; ApplyChange(); return 0; }
                    if (a == "refresh_apps") { RefreshRunningApps(); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
                    if (a == "cycle_app_rule") {
                        bool excl = _settings.IsAppAutoHideExcluded(h.arg);
                        bool forc = _settings.IsAppAutoHideForced(h.arg);
                        _settings.SetAppAutoHideRule(h.arg, (!excl && !forc) ? "exclude" : (excl ? "force" : "normal"));
                        ApplyChange();
                        return 0;
                    }

                    if (a == "set_style_music") { _settings.musicViewStyle = h.arg; ApplyChange(); return 0; }
                    if (a == "set_style_notif") { _settings.notificationViewStyle = h.arg; ApplyChange(); return 0; }
                    if (a == "set_style_todo") { _settings.todoViewStyle = h.arg; ApplyChange(); return 0; }
                    if (a == "set_style_notes") { _settings.notesViewStyle = h.arg; ApplyChange(); return 0; }
                    if (a == "set_style_sys") { _settings.systemStatsViewStyle = h.arg; ApplyChange(); return 0; }
                    if (a == "set_style_timer") { _settings.timerViewStyle = h.arg; ApplyChange(); return 0; }
                    if (a == "set_style_shelf") { _settings.shelfViewStyle = h.arg; ApplyChange(); return 0; }

                    if (a == "tabs_recommended") { _settings.tabOrder = NotchSettings::RecommendedTabOrder(); ApplyChange(); return 0; }
                    if (a == "tabs_classic") { _settings.tabOrder = NotchSettings::ClassicTabOrder(); ApplyChange(); return 0; }
                    if (a == "tab_up" && h.index > 0) {
                        auto order = NotchSettings::NormalizeTabOrder(_settings.tabOrder);
                        std::swap(order[h.index], order[h.index - 1]);
                        _settings.tabOrder = std::move(order);
                        ApplyChange();
                        return 0;
                    }
                    if (a == "tab_down") {
                        auto order = NotchSettings::NormalizeTabOrder(_settings.tabOrder);
                        if (h.index + 1 < static_cast<int>(order.size())) {
                            std::swap(order[h.index], order[h.index + 1]);
                            _settings.tabOrder = std::move(order);
                            ApplyChange();
                        }
                        return 0;
                    }
                    if (a == "tab_toggle") {
                        _settings.SetTabEnabled(h.arg, !_settings.IsTabEnabled(h.arg));
                        ApplyChange();
                        return 0;
                    }

                    if (a == "tog_collapsed_media") { _settings.showMediaInCollapsedPill = !_settings.showMediaInCollapsedPill; ApplyChange(); return 0; }
                    if (a == "tog_asian_lyrics") { _settings.enableAsianLyricsSources = !_settings.enableAsianLyricsSources; ApplyChange(); return 0; }
                    if (a == "tog_timer_sound") { _settings.playSoundOnTimerFinish = !_settings.playSoundOnTimerFinish; ApplyChange(); return 0; }
                    if (a == "tog_timer_expand") { _settings.autoExpandOnTimerFinish = !_settings.autoExpandOnTimerFinish; ApplyChange(); return 0; }
                    if (a == "tog_drop_expand") { _settings.autoExpandOnFileDrop = !_settings.autoExpandOnFileDrop; ApplyChange(); return 0; }

                    if (a == "tog_notif_popup") { _settings.enableNotificationPopup = !_settings.enableNotificationPopup; ApplyChange(); return 0; }
                    if (a == "tog_notif_fs") { _settings.showNotificationsInFullscreen = !_settings.showNotificationsInFullscreen; ApplyChange(); return 0; }
                    if (a == "test_notif") { if (onTestNotificationRequested) onTestNotificationRequested(); return 0; }
                    if (a == "act_register_sparse" || a == "act_unregister_sparse") {
                        wchar_t exePath[MAX_PATH]{};
                        if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) > 0) {
                            std::wstring dir(exePath);
                            size_t sl = dir.find_last_of(L"\\/");
                            if (sl != std::wstring::npos) dir.resize(sl);
                            const wchar_t* rel = (a == "act_register_sparse")
                                ? L"\\packaging\\sparse\\Register-SparseIdentity.ps1"
                                : L"\\packaging\\sparse\\Unregister-SparseIdentity.ps1";
                            const wchar_t* relUp = (a == "act_register_sparse")
                                ? L"\\..\\..\\packaging\\sparse\\Register-SparseIdentity.ps1"
                                : L"\\..\\..\\packaging\\sparse\\Unregister-SparseIdentity.ps1";
                            std::wstring cand1 = dir + rel;
                            std::wstring cand2 = dir + relUp;
                            std::wstring script = (GetFileAttributesW(cand1.c_str()) != INVALID_FILE_ATTRIBUTES) ? cand1 : cand2;
                            if (GetFileAttributesW(script.c_str()) != INVALID_FILE_ATTRIBUTES) {
                                std::wstring args = L"-NoProfile -ExecutionPolicy Bypass -File \"" + script + L"\"";
                                ShellExecuteW(hwnd, L"open", L"powershell.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
                            } else {
                                MessageBoxW(hwnd,
                                    L"Script Sparse MSIX tidak ditemukan di folder packaging\\sparse\\.\n"
                                    L"Notifikasi yang dihapus tetap tersimpan secara lokal di aplikasi.",
                                    L"Sinkronisasi Windows Action Center", MB_OK | MB_ICONINFORMATION);
                            }
                        }
                        return 0;
                    }
                    if (a == "tog_osd_master") { _settings.enableSystemOsd = !_settings.enableSystemOsd; ApplyChange(); return 0; }
                    if (a == "tog_osd_volkeys") { _settings.takeOverVolumeKeys = !_settings.takeOverVolumeKeys; ApplyChange(); return 0; }
                    if (a == "tog_osd_suppress") { _settings.suppressWindowsNativeOsd = !_settings.suppressWindowsNativeOsd; ApplyChange(); return 0; }
                    if (a == "tog_osd_keylock") { _settings.showKeyLockOsd = !_settings.showKeyLockOsd; ApplyChange(); return 0; }
                    if (a == "tog_osd_power") { _settings.showPowerOsd = !_settings.showPowerOsd; ApplyChange(); return 0; }

                    if (a == "tog_start_pinned") { _settings.startPinned = !_settings.startPinned; ApplyChange(); return 0; }
                    if (a == "tog_autostart") {
                        bool cur = Win32Helper::IsAutoStartEnabled();
                        Win32Helper::SetAutoStartEnabled(!cur);
                        _settings.autoStartWithWindows = !cur;
                        ApplyChange(false);
                        return 0;
                    }
                    if (a == "act_recenter") { if (onRecenterRequested) onRecenterRequested(); return 0; }
                    if (a == "act_open_appdata") {
                        CreateDirectoryW(NotchSettings::SettingsDirectory().c_str(), nullptr);
                        ShellExecuteW(hwnd, L"open", NotchSettings::SettingsDirectory().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                        return 0;
                    }
                    if (a == "act_reset") { _settings.ResetDefaults(); ApplyChange(); return 0; }
                    if (a == "act_check_update") { StartUpdateCheck(); return 0; }
                    if (a == "act_open_update") {
                        const wchar_t* url = _updateReleaseUrl.empty() ? PILLNOTCH_RELEASES_URL : _updateReleaseUrl.c_str();
                        ShellExecuteW(hwnd, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
                        return 0;
                    }
                    if (a == "act_open_releases") {
                        ShellExecuteW(hwnd, L"open", PILLNOTCH_RELEASES_URL, nullptr, nullptr, SW_SHOWNORMAL);
                        return 0;
                    }
                }
            }
            return 0;
        }

        case kWmUpdateCheckResult: {
            std::unique_ptr<UpdateCheckOutcome> res(reinterpret_cast<UpdateCheckOutcome*>(lParam));
            if (res) {
                _updateStatus = res->status;
                _updateSubtitle = res->subtitle;
                _updateLatestTag = res->latestTag;
                _updateReleaseUrl = res->releaseUrl;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_CLOSE:
            Close();
            return 0;

        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace pn
