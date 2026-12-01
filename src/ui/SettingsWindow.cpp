#include "ui/SettingsWindow.hpp"
#include "config/AppVersion.hpp"
#include "ui/VectorIcons.hpp"
#include "core/JsonLite.hpp"
#include "core/StringUtil.hpp"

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
    { "Obsidian Blue",    "#FF000000", "#60A5FA" },
    { "Midnight Emerald", "#FF081210", "#34D399" },
    { "Amber Onyx",       "#FF100C08", "#F59E0B" },
    { "Rose Graphite",    "#FF120C14", "#F472B6" },
    { "Arctic Slate",     "#FF0F172A", "#38BDF8" }
};

struct NavPageSpec {
    const wchar_t* title;
    VectorIconId icon;
    uint32_t badgeRgb;
};

const NavPageSpec kNavPages[] = {
    { L"Umum",             VectorIconId::SettingsGear,     0x64748Bu },
    { L"Tampilan",         VectorIconId::SettingsPalette,  0x6366F1u },
    { L"Layar",            VectorIconId::SettingsDisplay,  0x0EA5E9u },
    { L"Auto-Hide",        VectorIconId::SettingsDisplay,  0x3B82F6u },
    { L"Urutan Tab",       VectorIconId::SettingsWidgets,  0x06B6D4u },
    { L"Musik & Lirik",    VectorIconId::TabMusic,         0xF43F5Eu },
    { L"Perangkat",        VectorIconId::TabDevices,       0x10B981u },
    { L"Notifikasi & OSD", VectorIconId::TabNotifications, 0x0EA5E9u },
    { L"Timer",            VectorIconId::TabTimer,         0x8B5CF6u },
    { L"Monitor Sistem",   VectorIconId::TabSystem,        0x14B8A6u },
    { L"File Shelf",       VectorIconId::TabShelf,         0xF59E0Bu },
    { L"To-Do & Catatan",  VectorIconId::TabTodo,          0x22C55Eu },
    { L"Tentang",          VectorIconId::SettingsInfo,     0x52525Bu }
};

std::wstring TabTitleFull(const std::string& key) {
    if (key == "TabMusic") return L"Musik & Lirik";
    if (key == "TabDevices") return L"Baterai & Perangkat";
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
    if (key == "TabDevices") return VectorIconId::TabDevices;
    if (key == "TabNotifications") return VectorIconId::TabNotifications;
    if (key == "TabTodo") return VectorIconId::TabTodo;
    if (key == "TabTimer") return VectorIconId::TabTimer;
    if (key == "TabShelf") return VectorIconId::TabShelf;
    if (key == "TabNotes") return VectorIconId::TabNotes;
    if (key == "TabSystem") return VectorIconId::TabSystem;
    return VectorIconId::TabMusic;
}

uint32_t TabBadgeColor(const std::string& key) {
    if (key == "TabMusic") return 0xF43F5Eu;
    if (key == "TabDevices") return 0x10B981u;
    if (key == "TabNotifications") return 0x0EA5E9u;
    if (key == "TabTodo") return 0x22C55Eu;
    if (key == "TabTimer") return 0x8B5CF6u;
    if (key == "TabShelf") return 0xF59E0Bu;
    if (key == "TabNotes") return 0x3B82F6u;
    if (key == "TabSystem") return 0x06B6D4u;
    return 0x64748Bu;
}

D2D1_COLOR_F RgbColor(uint32_t rgb, float a = 1.0f) {
    return ArgbToColorF(0xFF000000u | rgb, a);
}

enum class GroupRowKind { Toggle, Stepper, Segmented, Action };

struct SegOption {
    const wchar_t* label;
    const char* arg;
};

struct GroupRow {
    GroupRowKind kind = GroupRowKind::Toggle;
    const wchar_t* label = L"";
    const wchar_t* desc = L"";
    std::string action;
    bool toggleOn = false;
    double stepVal = 0.0;
    const wchar_t* stepFmt = L"%.0f";
    std::vector<SegOption> segs;
    std::string activeSeg;
    const wchar_t* btnTxt = L"";
    bool danger = false;
    std::string arg;
};

GroupRow MakeTabToggleRow(const wchar_t* label, const wchar_t* desc, const char* tabKey, bool on) {
    GroupRow r;
    r.kind = GroupRowKind::Toggle;
    r.label = label;
    r.desc = desc;
    r.action = "tab_toggle";
    r.toggleOn = on;
    r.arg = tabKey;
    return r;
}

} // namespace

SettingsWindow::SettingsWindow(NotchSettings& settings)
    : _settings(settings),
      _updateSubtitle(L"Terpasang v" PILLNOTCH_VERSION_WSTR L" \x2022 Cek rilis terbaru di GitHub (rjeck64/pillNotch)") {}

SettingsWindow::~SettingsWindow() {
    Close();
}

void SettingsWindow::SelectSectionName(const std::string& section) {
    std::string low = ToLowerAscii(section);
    if (low.find("auto") != std::string::npos || low.find("control") != std::string::npos || low.find("hide") != std::string::npos) _activePage = 3;
    else if (low.find("tab") != std::string::npos || low.find("order") != std::string::npos || low.find("layout") != std::string::npos ||
             low.find("dock") != std::string::npos || low.find("feat") != std::string::npos || low.find("mod") != std::string::npos) _activePage = 4;
    else if (low.find("music") != std::string::npos || low.find("media") != std::string::npos || low.find("lyric") != std::string::npos) _activePage = 5;
    else if (low.find("dev") != std::string::npos || low.find("batt") != std::string::npos) _activePage = 6;
    else if (low.find("notif") != std::string::npos || low.find("osd") != std::string::npos) _activePage = 7;
    else if (low.find("timer") != std::string::npos || low.find("stop") != std::string::npos) _activePage = 8;
    else if (low.find("sys") != std::string::npos || low.find("stat") != std::string::npos) _activePage = 9;
    else if (low.find("shelf") != std::string::npos || low.find("file") != std::string::npos) _activePage = 10;
    else if (low.find("todo") != std::string::npos || low.find("note") != std::string::npos) _activePage = 11;
    else if (low.find("about") != std::string::npos) _activePage = 12;
    else if (low.find("display") != std::string::npos || low.find("screen") != std::string::npos ||
             low.find("layar") != std::string::npos || low.find("mon") != std::string::npos) _activePage = 2;
    else if (low.find("appear") != std::string::npos || low.find("shape") != std::string::npos || low.find("theme") != std::string::npos) _activePage = 1;
    else _activePage = 0;
    _scrollY = 0.0f;
}

void SettingsWindow::RefreshRunningApps() {
    _runningApps = Win32Helper::GetRunningTopLevelWindowApps(_hwnd);
}

void SettingsWindow::RefreshMonitors() {
    _monitors = Win32Helper::EnumerateMonitors();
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
    int winWpx = static_cast<int>(std::llround(860.0 * _dpiScale));
    int winHpx = static_cast<int>(std::llround(640.0 * _dpiScale));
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

    _h1Fmt = _d2d.CreateTextFormat(L"Segoe UI", 19.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    _h2Fmt = _d2d.CreateTextFormat(L"Segoe UI", 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    _bodyFmt = _d2d.CreateTextFormat(L"Segoe UI", 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    _subFmt = _d2d.CreateTextFormat(L"Segoe UI", 10.2f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    _centerFmt = _d2d.CreateTextFormat(L"Segoe UI", 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    _chipFmt = _d2d.CreateTextFormat(L"Segoe UI", 10.2f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);

    _searchBgBrush = CreateSolidBrush(RGB(31, 33, 38));
    _searchEdit = CreateWindowExW(
        0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_LEFT | ES_AUTOHSCROLL,
        static_cast<int>(std::llround(37.0 * _dpiScale)),
        static_cast<int>(std::llround(21.0 * _dpiScale)),
        static_cast<int>(std::llround(138.0 * _dpiScale)),
        static_cast<int>(std::llround(16.0 * _dpiScale)),
        _hwnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditSearchId)), hInstance, nullptr);
    if (_searchEdit) {
        SetWindowLongPtrW(_searchEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        _origSearchEditProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(_searchEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(SearchEditProcStatic)));
        LayoutSearchEdit();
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
    RefreshMonitors();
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
        if (_origSearchEditProc) {
            SetWindowLongPtrW(_searchEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(_origSearchEditProc));
            _origSearchEditProc = nullptr;
        }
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
    ID2D1Brush* cardBrush, ID2D1Brush* chipBrush, ID2D1Brush* previewBgBrush, ID2D1Brush* borderBrush) {

    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), 10, 10), cardBrush);
    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), 10, 10),
                             selected ? accentBrush : borderBrush, selected ? 1.8f : 1.0f);

    float vx = x + 10.0f;
    float vy = y + 9.0f;
    float vw = w - 20.0f;
    float vh = h - 33.0f;
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx, vy, vx + vw, vy + vh), 7, 7), previewBgBrush);

    if (moduleKey == "Music") {
        if (styleKey == "SplitLyrics") {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6, vy + 6, vx + 24, vy + 24), 4, 4), accentBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 30, vy + 7, vx + vw - 7, vy + 11), 2, 2), whiteBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 30, vy + 15, vx + vw - 15, vy + 19), 2, 2), mutedBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 30, vy + 23, vx + vw - 11, vy + 27), 2, 2), accentBrush);
        } else if (styleKey == "PlayerFocus") {
            float sq = 20.0f;
            float cx = vx + vw * 0.5f;
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - sq * 0.5f, vy + 5, cx + sq * 0.5f, vy + 5 + sq), 4, 4), accentBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 24, vy + 29, cx + 24, vy + 32), 1.5f, 1.5f), whiteBrush);
        } else {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6, vy + 6, vx + 18, vy + 18), 3, 3), accentBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 23, vy + 10, vx + vw - 7, vy + 14), 2, 2), whiteBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6, vy + 23, vx + vw - 6, vy + 30), 3, 3), accentBrush);
        }
    } else if (moduleKey == "Notif" || moduleKey == "Todo") {
        for (int r = 0; r < 3; ++r) {
            float ry = vy + 6 + r * 9.0f;
            if (styleKey == "Cards" || styleKey == "Frameless") {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6, ry, vx + vw - 6, ry + 6), 2, 2), r == 0 ? accentBrush : whiteBrush);
            } else if (styleKey == "ProgressFooter" && r == 2) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6, ry + 2, vx + vw - 16, ry + 5), 2, 2), accentBrush);
            } else {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(vx + 9, ry + 3), 2, 2), r == 0 ? accentBrush : mutedBrush);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 14, ry + 1, vx + vw - 9, ry + 5), 1.5f, 1.5f), whiteBrush);
            }
        }
    } else if (moduleKey == "Notes") {
        if (styleKey == "Boxed") {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6, vy + 5, vx + vw - 6, vy + vh - 5), 3, 3), accentBrush, 1.2f);
        }
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 10, vy + 10, vx + vw - 15, vy + 13), 1.5f, 1.5f), whiteBrush);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 10, vy + 17, vx + vw - 22, vy + 20), 1.5f, 1.5f), mutedBrush);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 10, vy + 24, vx + vw - 18, vy + 27), 1.5f, 1.5f), mutedBrush);
    } else if (moduleKey == "Sys") {
        if (styleKey == "FourCards") {
            float cw = (vw - 16) * 0.5f;
            float ch = (vh - 14) * 0.5f;
            for (int r = 0; r < 2; ++r) {
                for (int c = 0; c < 2; ++c) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6 + c * (cw + 4), vy + 5 + r * (ch + 4), vx + 6 + c * (cw + 4) + cw, vy + 5 + r * (ch + 4) + ch), 2.5f, 2.5f),
                                             (r == 0 && c == 0) ? accentBrush : mutedBrush);
                }
            }
        } else if (styleKey == "MinimalFlat") {
            float cw = (vw - 16) * 0.5f;
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6, vy + 6, vx + 6 + cw, vy + vh - 6), 3, 3), accentBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 10 + cw, vy + 6, vx + vw - 6, vy + vh - 6), 3, 3), mutedBrush);
        } else {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 7, vy + 9, vx + vw - 15, vy + 15), 2.5f, 2.5f), accentBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 7, vy + 21, vx + vw - 25, vy + 27), 2.5f, 2.5f), whiteBrush);
        }
    } else if (moduleKey == "Timer") {
        if (styleKey == "Ring") {
            float cx = vx + vw * 0.5f;
            float cy = vy + vh * 0.5f;
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 11, 11), accentBrush, 2.2f);
        } else {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 16, vy + 10, vx + vw - 16, vy + 17), 2, 2), whiteBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 10, vy + 23, vx + vw - 10, vy + 27), 2, 2), accentBrush);
        }
    } else if (moduleKey == "Shelf") {
        if (styleKey == "Tiles") {
            float tw = (vw - 20) / 3.0f;
            for (int c = 0; c < 3; ++c) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6 + c * (tw + 4), vy + 6, vx + 6 + c * (tw + 4) + tw, vy + vh - 6), 3, 3), c == 0 ? accentBrush : mutedBrush);
            }
        } else {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6, vy + 6, vx + vw - 6, vy + 14), 2, 2), accentBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6, vy + 18, vx + vw - 6, vy + 26), 2, 2), mutedBrush);
        }
    } else if (moduleKey == "Devices") {
        if (styleKey == "AutoGrid") {
            float cw = (vw - 14.0f) * 0.5f;
            float ch = (vh - 10.0f) * 0.5f;
            for (int r = 0; r < 2; ++r) {
                for (int c = 0; c < 2; ++c) {
                    float bx = vx + 5.0f + c * (cw + 4.0f);
                    float by = vy + 3.5f + r * (ch + 3.0f);
                    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, by, bx + cw, by + ch), 3.0f, 3.0f), chipBrush);
                    float cx = bx + 8.0f;
                    float cy = by + ch * 0.5f;
                    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 4.2f, 4.2f), (r == 0 && c == 0) ? accentBrush : whiteBrush, 1.4f);
                    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx + 15.0f, cy - 3.5f, bx + cw - 3.5f, cy - 1.0f), 1.0f, 1.0f), whiteBrush);
                    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx + 15.0f, cy + 1.0f, bx + cw - 8.0f, cy + 3.0f), 1.0f, 1.0f), mutedBrush);
                }
            }
        } else if (styleKey == "Cards") {
            float tw = (vw - 20) / 3.0f;
            for (int c = 0; c < 3; ++c) {
                float bx = vx + 6 + c * (tw + 4);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, vy + 4, bx + tw, vy + vh - 7), 4, 4), chipBrush);
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(bx + tw * 0.5f, vy + (vh - 3) * 0.5f - 1.0f), 5.5f, 5.5f), c == 0 ? accentBrush : whiteBrush, 1.8f);
            }
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + vw * 0.30f, vy + vh - 4.0f, vx + vw * 0.70f, vy + vh - 2.0f), 1, 1), accentBrush);
        } else {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6, vy + 7, vx + vw - 14, vy + 14), 2, 2), accentBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vx + 6, vy + 19, vx + vw - 22, vy + 26), 2, 2), whiteBrush);
        }
    }

    if (_chipFmt) {
        rt->DrawTextW(label, static_cast<UINT32>(wcslen(label)), _chipFmt.get(),
            D2D1::RectF(x + 6, y + h - 24, x + w - 6, y + h - 4), selected ? whiteBrush : mutedBrush);
    }
    if (selected) {
        float cbx = x + w - 16.0f;
        float cby = y + h - 14.0f;
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cbx, cby), 6.0f, 6.0f), accentBrush);
        DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::CheckMark, cbx - 3.5f, cby - 3.5f, 7.0f,
                       D2D1::ColorF(1, 1, 1, 1), false, 1.4f);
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

    ID2D1SolidColorBrush* sideBgBrush = _d2d.SolidBrush(RgbColor(0x111215), 0);
    ID2D1SolidColorBrush* cardBrush = _d2d.SolidBrush(RgbColor(0x1F2126), 1);
    ID2D1SolidColorBrush* cardHoverBrush = _d2d.SolidBrush(RgbColor(0x262930), 2);
    ID2D1SolidColorBrush* cardBorderBrush = _d2d.SolidBrush(RgbColor(0x2C2F37), 3);
    ID2D1SolidColorBrush* dividerBrush = _d2d.SolidBrush(RgbColor(0x2A2D34), 4);
    ID2D1SolidColorBrush* segTrackBrush = _d2d.SolidBrush(RgbColor(0x141519), 5);
    ID2D1SolidColorBrush* segActiveBrush = _d2d.SolidBrush(RgbColor(0x363A44), 6);
    ID2D1SolidColorBrush* chipBrush = _d2d.SolidBrush(RgbColor(0x30333C), 7);
    ID2D1SolidColorBrush* whiteBrush = _d2d.SolidBrush(D2D1::ColorF(0.95f, 0.96f, 0.98f, 1.0f), 8);
    ID2D1SolidColorBrush* mutedBrush = _d2d.SolidBrush(D2D1::ColorF(0.56f, 0.59f, 0.64f, 1.0f), 9);
    ID2D1SolidColorBrush* dimBrush = _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, 0.32f), 10);
    ID2D1SolidColorBrush* selBlueBrush = _d2d.SolidBrush(RgbColor(0x2563EB), 11);
    ID2D1SolidColorBrush* greenSwitchBrush = _d2d.SolidBrush(RgbColor(0x22C55E), 12);
    ID2D1SolidColorBrush* redBrush = _d2d.SolidBrush(RgbColor(0xEF4444), 13);
    ID2D1SolidColorBrush* notchFillBrush = _d2d.SolidBrush(ArgbToColorF(bgArgb, 1.0f), 14);
    ID2D1SolidColorBrush* previewBgBrush = _d2d.SolidBrush(RgbColor(0x293245), 15);
    ID2D1SolidColorBrush* accentBrush = _d2d.SolidBrush(ArgbToColorF(accentArgb, 1.0f), 16);

    // Main Canvas Background (#16171B)
    rt->Clear(RgbColor(0x16171B));

    auto isHov = [&](float x, float y, float w, float h) {
        return _hoverDipX >= x && _hoverDipX <= x + w && _hoverDipY >= y && _hoverDipY <= y + h;
    };

    // =========================================================================
    // LEFT SIDEBAR (#111215, width 212dp, colored rounded-square icon badges)
    // =========================================================================
    float sideW = 212.0f;
    rt->FillRectangle(D2D1::RectF(0, 0, sideW, H), sideBgBrush);
    rt->FillRectangle(D2D1::RectF(sideW, 0, sideW + 1, H), dividerBrush);
    bool searchFocused = (_searchEdit && GetFocus() == _searchEdit);
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(14, 14, sideW - 14, 44), 8, 8), cardBrush);
    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(14, 14, sideW - 14, 44), 8, 8),
                             searchFocused ? selBlueBrush : cardBorderBrush, searchFocused ? 1.3f : 1.0f);
    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::SearchGlass, 22.0f, 23.5f, 11.0f,
                   D2D1::ColorF(0.56f, 0.59f, 0.65f, 1.0f), false, 1.35f);
    _hits.push_back({ 14, 14, sideW - 28, 30, "focus_search", "", 0 });
    if (!_searchQuery.empty()) {
        float cxBtn = sideW - 35.0f;
        float cyBtn = 21.0f;
        bool hovClr = isHov(sideW - 37.0f, 17.0f, 20.0f, 24.0f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cxBtn + 8.0f, cyBtn + 8.0f), 7.5f, 7.5f),
                        hovClr ? segActiveBrush : chipBrush);
        DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::CloseX, cxBtn + 4.5f, cyBtn + 4.5f, 7.0f,
                       D2D1::ColorF(0.92f, 0.94f, 0.97f, 1.0f), false, 1.35f);
        _hits.push_back({ sideW - 37.0f, 17.0f, 20.0f, 24.0f, "clear_search", "", 0 });
    }

    auto drawNavItem = [&](int idx, float ny) {
        bool act = (_searchQuery.empty() && _activePage == idx);
        bool hov = isHov(12, ny, sideW - 24, 30);
        if (act) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(12, ny, sideW - 12, ny + 30), 8, 8), cardHoverBrush);
        } else if (hov) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(12, ny, sideW - 12, ny + 30), 8, 8), cardBrush);
        }
        auto* badgeBr = _d2d.SolidBrush(RgbColor(kNavPages[idx].badgeRgb), 17);
        float bx = 20.0f;
        float by = ny + 5.5f;
        if (badgeBr) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, by, bx + 19, by + 19), 5.5f, 5.5f), badgeBr);
        DrawVectorIcon(rt, _d2d.Factory(), kNavPages[idx].icon, bx + 4.25f, by + 4.25f, 10.5f,
                       D2D1::ColorF(1, 1, 1, 0.96f), false, 1.35f);

        if (_bodyFmt) {
            rt->DrawTextW(kNavPages[idx].title, static_cast<UINT32>(wcslen(kNavPages[idx].title)), _bodyFmt.get(),
                D2D1::RectF(bx + 27.0f, ny, sideW - 14, ny + 30), (act || hov) ? whiteBrush : mutedBrush);
        }
        _hits.push_back({ 12, ny, sideW - 24, 30, "nav_page", "", idx });
    };

    float navY = 54.0f;
    for (int i = 0; i <= 4; ++i) {
        drawNavItem(i, navY);
        navY += 32.0f;
    }

    rt->FillRectangle(D2D1::RectF(16, navY + 3.0f, sideW - 16, navY + 4.0f), dividerBrush);
    navY += 10.0f;

    for (int i = 5; i <= 11; ++i) {
        drawNavItem(i, navY);
        navY += 32.0f;
    }

    // Bottom pinned "Tentang" item
    float aboutY = std::max(navY + 10.0f, H - 44.0f);
    rt->FillRectangle(D2D1::RectF(16, aboutY - 8.0f, sideW - 16, aboutY - 7.0f), dividerBrush);
    drawNavItem(12, aboutY);

    // =========================================================================
    // RIGHT VIEWPORT (#16171B, grouped cards #1F2126)
    // =========================================================================
    float cx = sideW + 28.0f;
    float cw = std::max(260.0f, W - cx - 28.0f);
    float y = 22.0f - _scrollY;
    float contentStart = y;

    rt->PushAxisAlignedClip(D2D1::RectF(sideW + 2, 0, W, H), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    auto drawPageHeader = [&](const wchar_t* title) {
        if (_h1Fmt) rt->DrawTextW(title, static_cast<UINT32>(wcslen(title)), _h1Fmt.get(), D2D1::RectF(cx, y, cx + cw, y + 30), whiteBrush);
        y += 42.0f;
    };

    auto drawSectionLabel = [&](const wchar_t* label) {
        if (_h2Fmt) rt->DrawTextW(label, static_cast<UINT32>(wcslen(label)), _h2Fmt.get(), D2D1::RectF(cx + 2, y, cx + cw, y + 18), mutedBrush);
        y += 22.0f;
    };

    auto drawGroup = [&](const wchar_t* sectionLabel, std::vector<GroupRow> rows) {
        if (!_searchQuery.empty()) {
            std::string q = ToLowerAscii(_searchQuery);
            std::erase_if(rows, [&](const GroupRow& r) {
                std::string hay = ToLowerAscii(WideToUtf8(r.label) + " " + WideToUtf8(r.desc));
                return hay.find(q) == std::string::npos;
            });
        }
        if (rows.empty()) return;

        if (sectionLabel && sectionLabel[0]) {
            drawSectionLabel(sectionLabel);
        }

        auto rowHeightOf = [](const GroupRow& r) -> float {
            if (r.kind == GroupRowKind::Segmented && !r.desc[0]) return 50.0f;
            if (r.kind == GroupRowKind::Segmented) return 76.0f;
            return (r.desc && r.desc[0]) ? 54.0f : 44.0f;
        };

        float totalH = 0.0f;
        for (const auto& r : rows) totalH += rowHeightOf(r);

        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + totalH), 12, 12), cardBrush);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + totalH), 12, 12), cardBorderBrush, 1.0f);

        float ry = y;
        for (size_t i = 0; i < rows.size(); ++i) {
            const auto& r = rows[i];
            float rh = rowHeightOf(r);
            bool hasDesc = (r.desc && r.desc[0]);

            if (r.kind == GroupRowKind::Toggle) {
                bool hov = isHov(cx, ry, cw, rh);
                if (hov) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 2, ry + 2, cx + cw - 2, ry + rh - 2), 9, 9), cardHoverBrush);
                }
                if (_bodyFmt && _subFmt) {
                    if (hasDesc) {
                        rt->DrawTextW(r.label, static_cast<UINT32>(wcslen(r.label)), _bodyFmt.get(), D2D1::RectF(cx + 16, ry + 9, cx + cw - 72, ry + 27), whiteBrush);
                        rt->DrawTextW(r.desc, static_cast<UINT32>(wcslen(r.desc)), _subFmt.get(), D2D1::RectF(cx + 16, ry + 27, cx + cw - 72, ry + 45), mutedBrush);
                    } else {
                        rt->DrawTextW(r.label, static_cast<UINT32>(wcslen(r.label)), _bodyFmt.get(), D2D1::RectF(cx + 16, ry, cx + cw - 72, ry + rh), whiteBrush);
                    }
                }
                float sx = cx + cw - 56.0f;
                float sy = ry + (rh - 22.0f) * 0.5f;
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx, sy, sx + 40, sy + 22), 11, 11),
                                         r.toggleOn ? greenSwitchBrush : chipBrush);
                float kx = r.toggleOn ? (sx + 29.0f) : (sx + 11.0f);
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, sy + 11.0f), 8.0f, 8.0f), whiteBrush);
                _hits.push_back({ cx, ry, cw, rh, r.action, r.arg, 0 });
            } else if (r.kind == GroupRowKind::Stepper) {
                if (_bodyFmt && _subFmt) {
                    if (hasDesc) {
                        rt->DrawTextW(r.label, static_cast<UINT32>(wcslen(r.label)), _bodyFmt.get(), D2D1::RectF(cx + 16, ry + 9, cx + cw - 154, ry + 27), whiteBrush);
                        rt->DrawTextW(r.desc, static_cast<UINT32>(wcslen(r.desc)), _subFmt.get(), D2D1::RectF(cx + 16, ry + 27, cx + cw - 154, ry + 45), mutedBrush);
                    } else {
                        rt->DrawTextW(r.label, static_cast<UINT32>(wcslen(r.label)), _bodyFmt.get(), D2D1::RectF(cx + 16, ry, cx + cw - 154, ry + rh), whiteBrush);
                    }
                }
                float bx = cx + cw - 140.0f;
                float by = ry + (rh - 24.0f) * 0.5f;
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx + 12, by + 12), 12, 12), isHov(bx, by, 24, 24) ? segActiveBrush : chipBrush);
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx + 112, by + 12), 12, 12), isHov(bx + 100, by, 24, 24) ? segActiveBrush : chipBrush);
                wchar_t valStr[32]{};
                swprintf_s(valStr, r.stepFmt, r.stepVal);
                if (_centerFmt) {
                    rt->DrawTextW(L"\u2212", 1, _centerFmt.get(), D2D1::RectF(bx, by, bx + 24, by + 24), whiteBrush);
                    rt->DrawTextW(valStr, static_cast<UINT32>(wcslen(valStr)), _centerFmt.get(), D2D1::RectF(bx + 26, by, bx + 98, by + 24), whiteBrush);
                    rt->DrawTextW(L"+", 1, _centerFmt.get(), D2D1::RectF(bx + 100, by, bx + 124, by + 24), whiteBrush);
                }
                _hits.push_back({ bx, by, 24, 24, r.action, "dec", 0 });
                _hits.push_back({ bx + 100, by, 24, 24, r.action, "inc", 0 });
            } else if (r.kind == GroupRowKind::Segmented) {
                int nSeg = std::max(1, static_cast<int>(r.segs.size()));
                if (!hasDesc) {
                    // Single-line row with segmented control right-aligned
                    float segW = std::min(220.0f, static_cast<float>(nSeg) * 62.0f);
                    float sx = cx + cw - segW - 14.0f;
                    float sy = ry + (rh - 28.0f) * 0.5f;
                    if (_bodyFmt) rt->DrawTextW(r.label, static_cast<UINT32>(wcslen(r.label)), _bodyFmt.get(), D2D1::RectF(cx + 16, ry, sx - 10, ry + rh), whiteBrush);
                    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx, sy, sx + segW, sy + 28), 8, 8), segTrackBrush);
                    float sw = (segW - 4.0f) / static_cast<float>(nSeg);
                    for (int s = 0; s < nSeg; ++s) {
                        float oxs = sx + 2.0f + s * sw;
                        bool sel = (r.activeSeg == r.segs[s].arg);
                        if (sel) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(oxs, sy + 2, oxs + sw, sy + 26), 6, 6), segActiveBrush);
                        if (_chipFmt) rt->DrawTextW(r.segs[s].label, static_cast<UINT32>(wcslen(r.segs[s].label)), _chipFmt.get(),
                                                    D2D1::RectF(oxs, sy + 2, oxs + sw, sy + 26), sel ? whiteBrush : mutedBrush);
                        _hits.push_back({ oxs, sy, sw, 28, r.action, r.segs[s].arg, s });
                    }
                } else {
                    if (_bodyFmt && _subFmt) {
                        rt->DrawTextW(r.label, static_cast<UINT32>(wcslen(r.label)), _bodyFmt.get(), D2D1::RectF(cx + 16, ry + 8, cx + cw - 16, ry + 26), whiteBrush);
                        rt->DrawTextW(r.desc, static_cast<UINT32>(wcslen(r.desc)), _subFmt.get(), D2D1::RectF(cx + 16, ry + 25, cx + cw - 16, ry + 41), mutedBrush);
                    }
                    float sx = cx + 16.0f;
                    float segW = cw - 32.0f;
                    float sy = ry + 44.0f;
                    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx, sy, sx + segW, sy + 24), 7, 7), segTrackBrush);
                    float sw = (segW - 4.0f) / static_cast<float>(nSeg);
                    for (int s = 0; s < nSeg; ++s) {
                        float oxs = sx + 2.0f + s * sw;
                        bool sel = (r.activeSeg == r.segs[s].arg);
                        if (sel) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(oxs, sy + 2, oxs + sw, sy + 22), 5.5f, 5.5f), segActiveBrush);
                        if (_chipFmt) rt->DrawTextW(r.segs[s].label, static_cast<UINT32>(wcslen(r.segs[s].label)), _chipFmt.get(),
                                                    D2D1::RectF(oxs, sy + 2, oxs + sw, sy + 22), sel ? whiteBrush : mutedBrush);
                        _hits.push_back({ oxs, sy, sw, 24, r.action, r.segs[s].arg, s });
                    }
                }
            } else if (r.kind == GroupRowKind::Action) {
                if (_bodyFmt && _subFmt) {
                    if (hasDesc) {
                        rt->DrawTextW(r.label, static_cast<UINT32>(wcslen(r.label)), _bodyFmt.get(), D2D1::RectF(cx + 16, ry + 9, cx + cw - 135, ry + 27), whiteBrush);
                        rt->DrawTextW(r.desc, static_cast<UINT32>(wcslen(r.desc)), _subFmt.get(), D2D1::RectF(cx + 16, ry + 27, cx + cw - 135, ry + 45), mutedBrush);
                    } else {
                        rt->DrawTextW(r.label, static_cast<UINT32>(wcslen(r.label)), _bodyFmt.get(), D2D1::RectF(cx + 16, ry, cx + cw - 135, ry + rh), whiteBrush);
                    }
                }
                float bx = cx + cw - 122.0f;
                float by = ry + (rh - 28.0f) * 0.5f;
                bool hov = isHov(bx, by, 106, 28);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, by, bx + 106, by + 28), 7, 7),
                                         r.danger ? redBrush : (hov ? selBlueBrush : chipBrush));
                if (_chipFmt) rt->DrawTextW(r.btnTxt, static_cast<UINT32>(wcslen(r.btnTxt)), _chipFmt.get(), D2D1::RectF(bx, by, bx + 106, by + 28), whiteBrush);
                _hits.push_back({ bx, by, 106, 28, r.action, "", 0 });
            }

            if (i + 1 < rows.size()) {
                rt->FillRectangle(D2D1::RectF(cx + 16.0f, ry + rh - 0.5f, cx + cw - 16.0f, ry + rh + 0.5f), dividerBrush);
            }
            ry += rh;
        }
        y += totalH + 14.0f;
    };

    auto drawStyleCardRow = [&](const wchar_t* sectionLabel, const char* moduleKey, const char* action,
                                const std::string& current, const std::vector<std::pair<const char*, const wchar_t*>>& opts) {
        if (sectionLabel && sectionLabel[0]) {
            drawSectionLabel(sectionLabel);
        }
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 94), 12, 12), cardBrush);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 94), 12, 12), cardBorderBrush, 1.0f);
        int cols = std::max(1, static_cast<int>(opts.size()));
        float cardW = (cw - 28.0f - (cols - 1) * 8.0f) / static_cast<float>(cols);
        for (int c = 0; c < cols; ++c) {
            float gx = cx + 14.0f + c * (cardW + 8.0f);
            bool sel = (current == opts[c].first);
            DrawModuleWireframeCard(rt, gx, y + 10.0f, cardW, 74.0f, moduleKey, opts[c].first, opts[c].second,
                                    sel, whiteBrush, mutedBrush, selBlueBrush, segTrackBrush, chipBrush,
                                    previewBgBrush, cardBorderBrush);
            _hits.push_back({ gx, y + 10.0f, cardW, 74.0f, action, opts[c].first, 0 });
        }
        y += 106.0f;
    };

    bool searching = !_searchQuery.empty();
    if (searching) {
        drawPageHeader(L"Hasil Pencarian");
    }

    // =========================================================================
    // PAGE 0: UMUM
    // =========================================================================
    if (searching || _activePage == 0) {
        if (!searching) drawPageHeader(L"Umum");

        std::string sizePreset = "custom";
        if (std::abs(_settings.expandedWidth - 410.0) < 2.0 && std::abs(_settings.expandedHeight - 146.0) < 2.0) sizePreset = "compact";
        else if (std::abs(_settings.expandedWidth - 468.0) < 2.0 && std::abs(_settings.expandedHeight - 164.0) < 2.0) sizePreset = "standard";
        else if (std::abs(_settings.expandedWidth - 540.0) < 2.0 && std::abs(_settings.expandedHeight - 192.0) < 2.0) sizePreset = "large";

        drawGroup(L"Startup", {
            { GroupRowKind::Toggle, L"Jalankan bersama Windows", L"Otomatis aktif saat masuk ke desktop Windows", "tog_autostart", Win32Helper::IsAutoStartEnabled() },
            { GroupRowKind::Toggle, L"Mulai dalam keadaan terpin", L"Menjaga notch langsung terbuka saat diluncurkan", "tog_start_pinned", _settings.startPinned }
        });

        drawGroup(L"Notch", {
            { GroupRowKind::Segmented, L"Preset ukuran notch", L"Pilih ukuran kapsul terbuka atau atur manual di menu Tampilan", "set_size_preset", false, 0, L"",
              {{L"Ringkas", "compact"}, {L"Standar", "standard"}, {L"Luas", "large"}}, sizePreset },
            { GroupRowKind::Segmented, L"Hotkey buka / tutup", L"Pintasan keyboard global untuk memanggil PillNotch", "set_hotkey", false, 0, L"",
              {{L"Ctrl+Alt+N", "CtrlAltN"}, {L"Ctrl+Shift+Spasi", "CtrlShiftSpace"}, {L"Alt+`", "AltOem3"}, {L"Nonaktif", "None"}}, _settings.globalHotkeyPreset },
            { GroupRowKind::Action, L"Pusatkan ulang posisi notch", L"Posisikan ulang notch ke tengah atas monitor utama", "act_recenter", false, 0, L"", {}, "", L"Pusatkan" }
        });
    }

    // =========================================================================
    // PAGE 1: TAMPILAN
    // =========================================================================
    if (searching || _activePage == 1) {
        if (!searching) {
            drawPageHeader(L"Tampilan");
            drawSectionLabel(L"Gaya Notch");

            // Visual Style Cards inside grouped outer container
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 132), 12, 12), cardBrush);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 132), 12, 12), cardBorderBrush, 1.0f);
            float halfW = (cw - 36.0f) * 0.5f;
            auto drawShapeCard = [&](int idx, NotchDisplayMode mode, const wchar_t* title, const wchar_t* sub) {
                float sx = cx + 14.0f + idx * (halfW + 8.0f);
                float sy = y + 12.0f;
                bool sel = (_settings.displayMode == mode);
                bool hov = isHov(sx, sy, halfW, 108);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx, sy, sx + halfW, sy + 108), 10, 10), hov ? cardHoverBrush : segTrackBrush);
                rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx, sy, sx + halfW, sy + 108), 10, 10), sel ? selBlueBrush : cardBorderBrush, sel ? 1.8f : 1.0f);

                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx + 10, sy + 8, sx + halfW - 10, sy + 56), 6, 6), previewBgBrush);
                float nw = 104.0f, nh = 22.0f;
                float nx = sx + (halfW - nw) * 0.5f;
                float ny = (mode == NotchDisplayMode::FloatingPill) ? (sy + 14.0f) : (sy + 8.0f);
                winrt::com_ptr<ID2D1PathGeometry> nFill, nRim;
                if (_d2d.BuildNotchContour(nx, ny, nw, nh, mode == NotchDisplayMode::FloatingPill ? 11.0f : 0.0f, 10.0f, 0.0f, nFill, nRim,
                                           mode == NotchDisplayMode::AttachedNotch ? 8.0f : 0.0f) && nFill) {
                    rt->FillGeometry(nFill.get(), notchFillBrush);
                }
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(nx + 16.0f, ny + nh * 0.5f), 4.2f, 4.2f), greenSwitchBrush, 1.6f);
                if (_chipFmt) rt->DrawTextW(L"23:20", 5, _chipFmt.get(), D2D1::RectF(nx + 24, ny, nx + nw - 8, ny + nh), whiteBrush);

                if (_bodyFmt && _subFmt) {
                    rt->DrawTextW(title, static_cast<UINT32>(wcslen(title)), _bodyFmt.get(), D2D1::RectF(sx + 12, sy + 63, sx + halfW - 30, sy + 81), whiteBrush);
                    rt->DrawTextW(sub, static_cast<UINT32>(wcslen(sub)), _subFmt.get(), D2D1::RectF(sx + 12, sy + 82, sx + halfW - 12, sy + 99), mutedBrush);
                }
                if (sel) {
                    float cbx = sx + halfW - 18.0f;
                    float cby = sy + 72.0f;
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cbx, cby), 6.5f, 6.5f), selBlueBrush);
                    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::CheckMark, cbx - 3.5f, cby - 3.5f, 7.0f, D2D1::ColorF(1, 1, 1, 1), false, 1.4f);
                }
                _hits.push_back({ sx, sy, halfW, 108, "set_display_mode", "", static_cast<int>(mode) });
            };
            drawShapeCard(0, NotchDisplayMode::AttachedNotch, L"Attached Notch", L"Menempel rapi di tepi atas layar");
            drawShapeCard(1, NotchDisplayMode::FloatingPill, L"Floating Pill", L"Melayang tepat di bawah tepi atas");
            y += 144.0f;

            drawSectionLabel(L"Tema Warna & Aksen");
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 96), 12, 12), cardBrush);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 96), 12, 12), cardBorderBrush, 1.0f);
            float swW = (cw - 52.0f) / 5.0f;
            for (int i = 0; i < 5; ++i) {
                float sx = cx + 14.0f + i * (swW + 6.0f);
                float sy = y + 10.0f;
                bool sel = (_settings.themeName == kThemes[i].name);
                uint32_t tBg = 0, tAc = 0;
                NotchSettings::ParseHexColor(kThemes[i].bgHex, tBg);
                NotchSettings::ParseHexColor(kThemes[i].accentHex, tAc);
                auto* b1 = _d2d.SolidBrush(ArgbToColorF(tBg), 17);
                auto* b2 = _d2d.SolidBrush(ArgbToColorF(tAc), 18);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx, sy, sx + swW, sy + 42), 8, 8), segTrackBrush);
                if (sel) rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx, sy, sx + swW, sy + 42), 8, 8), selBlueBrush, 1.6f);
                if (b1) rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx + swW * 0.5f - 7, sy + 14), 6.5f, 6.5f), b1);
                if (b2) rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx + swW * 0.5f + 7, sy + 14), 6.5f, 6.5f), b2);
                std::wstring nm = Utf8ToWide(kThemes[i].name);
                if (_chipFmt) rt->DrawTextW(nm.c_str(), static_cast<UINT32>(nm.size()), _chipFmt.get(), D2D1::RectF(sx + 2, sy + 22, sx + swW - 2, sy + 40), sel ? whiteBrush : mutedBrush);
                _hits.push_back({ sx, sy, swW, 42, "set_theme", "", i });
            }
            std::wstring bgBtn = L"Latar: " + Utf8ToWide(_settings.backgroundHex);
            std::wstring acBtn = L"Aksen: " + Utf8ToWide(_settings.accentHex);
            float hw = (cw - 36.0f) * 0.5f;
            float hy = y + 58.0f;
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 14, hy, cx + 14 + hw, hy + 26), 7, 7), segTrackBrush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 22 + hw, hy, cx + cw - 14, hy + 26), 7, 7), segTrackBrush);
            if (_chipFmt) {
                rt->DrawTextW(bgBtn.c_str(), static_cast<UINT32>(bgBtn.size()), _chipFmt.get(), D2D1::RectF(cx + 14, hy, cx + 14 + hw, hy + 26), whiteBrush);
                rt->DrawTextW(acBtn.c_str(), static_cast<UINT32>(acBtn.size()), _chipFmt.get(), D2D1::RectF(cx + 22 + hw, hy, cx + cw - 14, hy + 26), accentBrush);
            }
            _hits.push_back({ cx + 14, hy, hw, 26, "edit_hex_bg", "", 0 });
            _hits.push_back({ cx + 22 + hw, hy, hw, 26, "edit_hex_accent", "", 0 });
            y += 108.0f;
        }

        std::string animPreset = "normal";
        if (_settings.expandDurationMs <= 180) animPreset = "fast";
        else if (_settings.expandDurationMs >= 300) animPreset = "smooth";

        drawGroup(L"Animasi & Dimensi", {
            { GroupRowKind::Segmented, L"Kecepatan animasi", L"", "set_anim_speed", false, 0, L"",
              {{L"Halus", "smooth"}, {L"Normal", "normal"}, {L"Cepat", "fast"}}, animPreset },
            { GroupRowKind::Stepper, L"Lebar notch tertutup", L"Lebar kapsul saat idle", "step_col_w", false, _settings.collapsedWidth, L"%.0f dp" },
            { GroupRowKind::Stepper, L"Tinggi notch tertutup", L"Ketebalan vertikal saat idle", "step_col_h", false, _settings.collapsedHeight, L"%.0f dp" },
            { GroupRowKind::Stepper, L"Lebar notch terbuka", L"Lebar panel expanded", "step_exp_w", false, _settings.expandedWidth, L"%.0f dp" },
            { GroupRowKind::Stepper, L"Tinggi notch terbuka", L"Tinggi panel expanded", "step_exp_h", false, _settings.expandedHeight, L"%.0f dp" },
            { GroupRowKind::Stepper, L"Jarak atas Floating Pill", L"Jarak pill dari tepi atas layar", "step_pill_m", false, _settings.pillTopMargin, L"%.0f dp" }
        });
    }

    // =========================================================================
    // PAGE 2: LAYAR
    // =========================================================================
    if (searching || _activePage == 2) {
        if (!searching) {
            drawPageHeader(L"Layar");
            drawSectionLabel(L"Layar Notch");

            if (_monitors.empty()) RefreshMonitors();

            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 178), 12, 12), cardBrush);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 178), 12, 12), cardBorderBrush, 1.0f);

            const wchar_t* subText = _monitors.size() > 1
                ? L"Klik salah satu layar untuk memindahkan notch ke sana"
                : L"1 layar terdeteksi \x2014 sambungkan layar kedua untuk memindahkan notch";
            if (_bodyFmt && _subFmt) {
                rt->DrawTextW(L"Pilih Layar", 11, _bodyFmt.get(), D2D1::RectF(cx + 16, y + 10, cx + cw - 16, y + 28), whiteBrush);
                rt->DrawTextW(subText, static_cast<UINT32>(wcslen(subText)), _subFmt.get(), D2D1::RectF(cx + 16, y + 28, cx + cw - 16, y + 44), mutedBrush);
            }

            float areaX = cx + 22.0f;
            float areaY = y + 50.0f;
            float areaW = cw - 44.0f;
            float areaH = 112.0f;

            if (!_monitors.empty()) {
                int minX = _monitors[0].bounds.left;
                int minY = _monitors[0].bounds.top;
                int maxX = _monitors[0].bounds.left + _monitors[0].bounds.width;
                int maxY = _monitors[0].bounds.top + _monitors[0].bounds.height;
                for (const auto& m : _monitors) {
                    minX = std::min(minX, m.bounds.left);
                    minY = std::min(minY, m.bounds.top);
                    maxX = std::max(maxX, m.bounds.left + m.bounds.width);
                    maxY = std::max(maxY, m.bounds.top + m.bounds.height);
                }
                float spanW = static_cast<float>(std::max(1, maxX - minX));
                float spanH = static_cast<float>(std::max(1, maxY - minY));
                float scale = std::min((areaW - 16.0f) / spanW, (areaH - 8.0f) / spanH);
                float totalW = spanW * scale;
                float totalH = spanH * scale;
                float offX = areaX + (areaW - totalW) * 0.5f;
                float offY = areaY + (areaH - totalH) * 0.5f;

                auto* selBgBr = _d2d.SolidBrush(RgbColor(0x16251F), 17);

                for (size_t i = 0; i < _monitors.size(); ++i) {
                    const auto& m = _monitors[i];
                    float mx = offX + (m.bounds.left - minX) * scale + 2.0f;
                    float my = offY + (m.bounds.top - minY) * scale + 2.0f;
                    float mw = std::max(54.0f, m.bounds.width * scale - 4.0f);
                    float mh = std::max(44.0f, m.bounds.height * scale - 4.0f);

                    bool isMatchedTarget = _settings.targetMonitorName.empty()
                        ? m.isPrimary
                        : (_stricmp(m.deviceName.c_str(), _settings.targetMonitorName.c_str()) == 0);
                    bool isSel = (_settings.monitorMode != MonitorPlacementMode::SelectedMonitor) || isMatchedTarget;
                    bool hov = isHov(mx, my, mw, mh);

                    ID2D1Brush* fillBr = isSel ? (selBgBr ? static_cast<ID2D1Brush*>(selBgBr) : segTrackBrush)
                                               : (hov ? cardHoverBrush : segTrackBrush);
                    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(mx, my, mx + mw, my + mh), 8, 8), fillBr);
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(mx, my, mx + mw, my + mh), 8, 8),
                                             isSel ? greenSwitchBrush : (hov ? selBlueBrush : cardBorderBrush),
                                             isSel ? 1.5f : 1.0f);

                    if (isSel) {
                        float nw = std::min(30.0f, mw * 0.28f);
                        float nx = mx + (mw - nw) * 0.5f;
                        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(nx, my + 4.0f, nx + nw, my + 8.0f), 2.0f, 2.0f), notchFillBrush);
                    }

                    wchar_t numBuf[12]{};
                    swprintf_s(numBuf, L"%d", m.index);
                    wchar_t resBuf[48]{};
                    if (m.isPrimary) {
                        swprintf_s(resBuf, L"%d\x00D7%d \x2022 Utama", m.bounds.width, m.bounds.height);
                    } else {
                        swprintf_s(resBuf, L"%d\x00D7%d", m.bounds.width, m.bounds.height);
                    }
                    if (_centerFmt) {
                        rt->DrawTextW(numBuf, static_cast<UINT32>(wcslen(numBuf)), _centerFmt.get(),
                                      D2D1::RectF(mx + 4, my + mh * 0.5f - 16.0f, mx + mw - 4, my + mh * 0.5f + 2.0f), whiteBrush);
                    }
                    if (_chipFmt) {
                        rt->DrawTextW(resBuf, static_cast<UINT32>(wcslen(resBuf)), _chipFmt.get(),
                                      D2D1::RectF(mx + 4, my + mh * 0.5f + 1.0f, mx + mw - 4, my + mh * 0.5f + 17.0f), mutedBrush);
                    }
                    _hits.push_back({ mx, my, mw, mh, "select_monitor", m.deviceName, static_cast<int>(i) });
                }
            }
            y += 190.0f;
        }

        std::string monModeStr = std::to_string(static_cast<int>(_settings.monitorMode));
        drawGroup(L"Penempatan Multi-Layar", {
            { GroupRowKind::Segmented, L"Tampilkan notch di layar", L"Pilih tetap di satu layar tertentu atau ikut berpindah otomatis", "set_monitor_mode", false, 0, L"",
              {{L"Layar Tertentu", "0"}, {L"Ikuti Kursor", "1"}, {L"Aplikasi Aktif", "2"}}, monModeStr },
            { GroupRowKind::Action, L"Deteksi ulang daftar layar", L"Perbarui posisi dan resolusi monitor yang terhubung", "refresh_monitors", false, 0, L"", {}, "", L"Segarkan" },
            { GroupRowKind::Action, L"Pusatkan ulang posisi notch", L"Posisikan ulang notch ke tengah atas layar aktif saat ini", "act_recenter", false, 0, L"", {}, "", L"Pusatkan" }
        });
    }

    // =========================================================================
    // PAGE 3: AUTO-HIDE
    // =========================================================================
    if (searching || _activePage == 3) {
        if (!searching) {
            drawPageHeader(L"Auto-Hide");
            drawSectionLabel(L"Gaya Saat Tersembunyi");

            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 106), 12, 12), cardBrush);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 106), 12, 12), cardBorderBrush, 1.0f);
            float hw = (cw - 36.0f) * 0.5f;
            auto drawAutoPreview = [&](int idx, bool showBezel, const wchar_t* title) {
                float px = cx + 14.0f + idx * (hw + 8.0f);
                float py = y + 12.0f;
                bool sel = (_settings.showAutoHideTopLine == showBezel);
                bool hov = isHov(px, py, hw, 82);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px, py, px + hw, py + 82), 10, 10), hov ? cardHoverBrush : segTrackBrush);
                rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px, py, px + hw, py + 82), 10, 10), sel ? selBlueBrush : cardBorderBrush, sel ? 1.8f : 1.0f);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px + 14, py + 8, px + hw - 14, py + 46), 6, 6), previewBgBrush);
                if (showBezel) {
                    float lw = 86.0f, lh = 8.5f;
                    float lx = px + (hw - lw) * 0.5f;
                    winrt::com_ptr<ID2D1PathGeometry> lFill, lRim;
                    if (_d2d.BuildNotchContour(lx, py + 8.0f, lw, lh, 0.0f, 10.0f, 1.0f, lFill, lRim, 0.0f) && lFill) {
                        rt->FillGeometry(lFill.get(), notchFillBrush);
                    }
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(px + hw * 0.5f - 3.0f, py + 11.5f), 1.5f, 1.8f), greenSwitchBrush);
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(px + hw * 0.5f + 3.0f, py + 11.5f), 1.5f, 1.8f), greenSwitchBrush);
                }
                if (_bodyFmt) rt->DrawTextW(title, static_cast<UINT32>(wcslen(title)), _bodyFmt.get(), D2D1::RectF(px + 12, py + 52, px + hw - 28, py + 76), sel ? whiteBrush : mutedBrush);
                if (sel) {
                    float cbx = px + hw - 18.0f;
                    float cby = py + 64.0f;
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cbx, cby), 6.0f, 6.0f), selBlueBrush);
                    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::CheckMark, cbx - 3.5f, cby - 3.5f, 7.0f, D2D1::ColorF(1, 1, 1, 1), false, 1.4f);
                }
                _hits.push_back({ px, py, hw, 82, "set_bezel_lens", "", showBezel ? 1 : 0 });
            };
            drawAutoPreview(0, true, L"Bezel Lens Polos");
            drawAutoPreview(1, false, L"Sembunyi Total");
            y += 118.0f;
        }

        std::string visStr = std::to_string(static_cast<int>(_settings.visibilityMode));
        drawGroup(L"Visibilitas & Perilaku", {
            { GroupRowKind::Segmented, L"Mode visibilitas", L"Kapan PillNotch otomatis bersembunyi di tepi atas", "set_vis_mode", false, 0, L"",
              {{L"Smart", "0"}, {L"Trigger", "1"}, {L"Fullscreen", "2"}, {L"Selalu", "3"}}, visStr },
            { GroupRowKind::Toggle, L"Tetap tampil mini saat musik / timer aktif", L"Mencegah pill bersembunyi saat ada media atau timer berjalan", "tog_keep_mini", _settings.keepMiniOnMediaOrTimer },
            { GroupRowKind::Toggle, L"Sembunyi saat aplikasi fullscreen", L"Menyembunyikan notch sepenuhnya pada game atau video layar penuh", "tog_hide_fs", _settings.hideInFullscreenApps },
            { GroupRowKind::Toggle, L"Sembunyi pada jendela maximized", L"Gunakan lens/auto-hide saat ada jendela dimaksimalkan", "tog_hide_max", _settings.hideInMaximizedApps },
            { GroupRowKind::Toggle, L"Auto-Dodge tab & toolbar atas", L"Menyingkir sejenak saat kursor menuju tab browser di tepi atas", "tog_auto_dodge", _settings.autoDodgeMaximizedTopBar },
            { GroupRowKind::Stepper, L"Tunda auto-hide", L"Jeda sebelum notch menyusut otomatis", "step_autohide_delay", false, static_cast<double>(_settings.autoHideIdleDelayMs), L"%.0f ms" }
        });

        if (!searching) {
            drawGroup(L"Aturan per Aplikasi", {
                { GroupRowKind::Action, L"Segarkan daftar aplikasi berjalan", L"Deteksi jendela aplikasi aktif untuk aturan auto-hide khusus", "refresh_apps", false, 0, L"", {}, "", L"Refresh" }
            });
            for (size_t i = 0; i < _runningApps.size() && i < 8; ++i) {
                const auto& app = _runningApps[i];
                bool excl = _settings.IsAppAutoHideExcluded(app.processName);
                bool forc = _settings.IsAppAutoHideForced(app.processName);
                const wchar_t* ruleLbl = excl ? L"Selalu Tampil" : (forc ? L"Paksa Sembunyi" : L"Normal");
                std::wstring nm = Utf8ToWide(app.processName + ".exe");
                std::wstring sub = Utf8ToWide(app.sampleTitle);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 42), 9, 9), cardBrush);
                rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 42), 9, 9), cardBorderBrush, 1.0f);
                if (_bodyFmt && _subFmt) {
                    rt->DrawTextW(nm.c_str(), static_cast<UINT32>(nm.size()), _bodyFmt.get(), D2D1::RectF(cx + 14, y + 4, cx + cw - 128, y + 21), whiteBrush);
                    rt->DrawTextW(sub.c_str(), static_cast<UINT32>(sub.size()), _subFmt.get(), D2D1::RectF(cx + 14, y + 21, cx + cw - 128, y + 38), mutedBrush);
                }
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + cw - 120, y + 8, cx + cw - 12, y + 34), 7, 7),
                                         excl ? selBlueBrush : (forc ? redBrush : chipBrush));
                if (_chipFmt) rt->DrawTextW(ruleLbl, static_cast<UINT32>(wcslen(ruleLbl)), _chipFmt.get(), D2D1::RectF(cx + cw - 120, y + 8, cx + cw - 12, y + 34), whiteBrush);
                _hits.push_back({ cx + cw - 120, y + 8, 108, 26, "cycle_app_rule", app.processName, 0 });
                y += 47.0f;
            }
        }
    }

    // =========================================================================
    // PAGE 4: URUTAN TAB
    // =========================================================================
    if (_activePage == 4 && !searching) {
        drawPageHeader(L"Urutan Tab");
        drawSectionLabel(L"Urutan & Aktivasi Tab");

        float pw = (cw - 8.0f) * 0.5f;
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + pw, y + 30), 8, 8), cardBrush);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + pw, y + 30), 8, 8), cardBorderBrush, 1.0f);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + pw + 8, y, cx + cw, y + 30), 8, 8), cardBrush);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + pw + 8, y, cx + cw, y + 30), 8, 8), cardBorderBrush, 1.0f);
        if (_chipFmt) {
            rt->DrawTextW(L"Preset Urutan Rekomendasi", 25, _chipFmt.get(), D2D1::RectF(cx, y, cx + pw, y + 30), whiteBrush);
            rt->DrawTextW(L"Preset Urutan Klasik", 20, _chipFmt.get(), D2D1::RectF(cx + pw + 8, y, cx + cw, y + 30), mutedBrush);
        }
        _hits.push_back({ cx, y, pw, 30, "tabs_recommended", "", 0 });
        _hits.push_back({ cx + pw + 8, y, pw, 30, "tabs_classic", "", 0 });
        y += 38.0f;

        auto order = NotchSettings::NormalizeTabOrder(_settings.tabOrder);
        float rowH = 42.0f;
        float groupH = static_cast<float>(order.size()) * rowH;
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + groupH), 12, 12), cardBrush);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + groupH), 12, 12), cardBorderBrush, 1.0f);

        for (int i = 0; i < static_cast<int>(order.size()); ++i) {
            const std::string& tk = order[i];
            bool en = _settings.IsTabEnabled(tk);
            float ry = y + i * rowH;
            if (isHov(cx, ry, cw, rowH)) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 2, ry + 2, cx + cw - 2, ry + rowH - 2), 8, 8), cardHoverBrush);
            }
            auto* tbBr = _d2d.SolidBrush(RgbColor(TabBadgeColor(tk), en ? 1.0f : 0.45f), 17);
            if (tbBr) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 14, ry + 10, cx + 36, ry + 32), 6, 6), tbBr);
            DrawVectorIcon(rt, _d2d.Factory(), TabIconForKey(tk), cx + 19.0f, ry + 15.0f, 12.0f,
                           D2D1::ColorF(1, 1, 1, en ? 0.96f : 0.6f), false, 1.35f);

            std::wstring nm = TabTitleFull(tk);
            if (_bodyFmt) rt->DrawTextW(nm.c_str(), static_cast<UINT32>(nm.size()), _bodyFmt.get(), D2D1::RectF(cx + 46, ry, cx + cw - 130, ry + rowH), en ? whiteBrush : mutedBrush);

            bool hovUp = isHov(cx + cw - 115, ry + 10, 22, 22);
            bool hovDn = isHov(cx + cw - 87, ry + 10, 22, 22);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + cw - 104, ry + 21), 11, 11), hovUp ? segActiveBrush : chipBrush);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + cw - 76, ry + 21), 11, 11), hovDn ? segActiveBrush : chipBrush);
            if (_chipFmt) {
                rt->DrawTextW(L"\u2191", 1, _chipFmt.get(), D2D1::RectF(cx + cw - 115, ry + 10, cx + cw - 93, ry + 32), whiteBrush);
                rt->DrawTextW(L"\u2193", 1, _chipFmt.get(), D2D1::RectF(cx + cw - 87, ry + 10, cx + cw - 65, ry + 32), whiteBrush);
            }
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + cw - 54, ry + 10, cx + cw - 14, ry + 32), 11, 11), en ? greenSwitchBrush : chipBrush);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(en ? (cx + cw - 25.0f) : (cx + cw - 43.0f), ry + 21.0f), 8.0f, 8.0f), whiteBrush);

            _hits.push_back({ cx + cw - 115, ry + 9, 22, 24, "tab_up", tk, i });
            _hits.push_back({ cx + cw - 87, ry + 9, 22, 24, "tab_down", tk, i });
            _hits.push_back({ cx + cw - 56, ry + 9, 44, 24, "tab_toggle", tk, i });
            if (i + 1 < static_cast<int>(order.size())) {
                rt->FillRectangle(D2D1::RectF(cx + 16, ry + rowH - 0.5f, cx + cw - 16, ry + rowH + 0.5f), dividerBrush);
            }
        }
        y += groupH + 14.0f;
    }

    // =========================================================================
    // PAGE 5: MUSIK & LIRIK
    // =========================================================================
    if (searching || _activePage == 5) {
        if (!searching) {
            drawPageHeader(L"Musik & Lirik");
            drawStyleCardRow(L"Gaya Pemutar Musik", "Music", "set_style_music", _settings.musicViewStyle,
                             { {"SplitLyrics", L"Split Lirik"}, {"PlayerFocus", L"Fokus Album"}, {"CompactStrip", L"Strip Lirik"} });
        }

        drawGroup(L"Media & Lirik", {
            MakeTabToggleRow(L"Aktifkan tab Musik & Lirik", L"Tampilkan pemutar media dan lirik tersinkron di dalam notch", "TabMusic", _settings.enableMediaModule),
            { GroupRowKind::Toggle, L"Tampilkan media di pill tertutup", L"Menampilkan cover & equalizer mini di pill saat musik diputar", "tog_collapsed_media", _settings.showMediaInCollapsedPill },
            { GroupRowKind::Toggle, L"Aktifkan sumber lirik Asia", L"Gunakan KuGou & NetEase sebagai fallback lagu Jepang/Korea/Mandarin", "tog_asian_lyrics", _settings.enableAsianLyricsSources }
        });
    }

    // =========================================================================
    // PAGE 6: PERANGKAT & BATERAI
    // =========================================================================
    if (searching || _activePage == 6) {
        if (!searching) {
            drawPageHeader(L"Perangkat & Baterai");
            drawStyleCardRow(L"Tampilan Kartu Perangkat", "Devices", "set_style_devices", _settings.devicesViewStyle,
                             { {"AutoGrid", L"Grid Otomatis"}, {"Cards", L"Kartu Scroll"}, {"CompactList", L"Daftar Baris"} });
        }

        drawGroup(L"Deteksi & Peringatan", {
            MakeTabToggleRow(L"Aktifkan tab Perangkat & Baterai", L"Pantau baterai Laptop, Bluetooth/TWS, mouse 2.4G & gamepad", "TabDevices", _settings.enableDevicesModule),
            { GroupRowKind::Toggle, L"OSD saat perangkat tersambung", L"Tampilkan popup baterai otomatis saat mouse, headset, atau TWS terhubung", "tog_osd_device_connect", _settings.showDeviceConnectOsd },
            { GroupRowKind::Toggle, L"Peringatan baterai lemah (\x2264 15%)", L"Munculkan OSD pengingat saat baterai perangkat wireless hampir habis", "tog_osd_low_batt", _settings.showLowBatteryAlert }
        });
    }

    // =========================================================================
    // PAGE 7: NOTIFIKASI & OSD
    // =========================================================================
    if (searching || _activePage == 7) {
        if (!searching) {
            drawPageHeader(L"Notifikasi & OSD");
            drawStyleCardRow(L"Tampilan Daftar Notifikasi", "Notif", "set_style_notif", _settings.notificationViewStyle,
                             { {"Frameless", L"Frameless"}, {"Compact", L"Ringkas"}, {"Cards", L"Kartu"} });
        }

        using Fn = LONG(WINAPI*)(UINT32*, PWSTR);
        static Fn fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetCurrentPackageFullName"));
        UINT32 pkgLen = 0;
        bool synced = fn && (fn(&pkgLen, nullptr) == ERROR_INSUFFICIENT_BUFFER);

        drawGroup(L"Notifikasi & Popup", {
            MakeTabToggleRow(L"Aktifkan tab Notifikasi", L"Tampilkan riwayat notifikasi Windows di dalam notch", "TabNotifications", _settings.enableNotificationsModule),
            { GroupRowKind::Toggle, L"Tampilkan popup notifikasi", L"Memunculkan banner singkat saat ada toast Windows baru", "tog_notif_popup", _settings.enableNotificationPopup },
            { GroupRowKind::Toggle, L"Notifikasi saat fullscreen", L"Tetap tampilkan popup notifikasi meski di aplikasi layar penuh", "tog_notif_fs", _settings.showNotificationsInFullscreen },
            { GroupRowKind::Stepper, L"Durasi popup notifikasi", L"Lama banner notifikasi tampil sebelum menyusut lagi", "step_notif_dur", false, static_cast<double>(_settings.notificationPopupDurationMs), L"%.0f ms" },
            { GroupRowKind::Action, L"Uji banner notifikasi", L"Kirim simulasi popup notifikasi ke PillNotch sekarang", "test_notif", false, 0, L"", {}, "", L"Tes Notif" },
            { GroupRowKind::Action, L"Sinkronisasi Windows Action Center",
              synced ? L"Identitas Sparse MSIX aktif \x2014 hapus di PillNotch ikut menghapus di Windows"
                     : L"Daftarkan Sparse Package agar Hapus Notifikasi tersinkron dengan Windows",
              synced ? "act_unregister_sparse" : "act_register_sparse", false, 0, L"", {}, "",
              synced ? L"Lepas Sync" : L"Aktifkan", synced }
        });

        drawGroup(L"Indikator System OSD", {
            { GroupRowKind::Toggle, L"System OSD PillNotch", L"Gantikan OSD Volume & Kecerahan di pill bagian atas layar", "tog_osd_master", _settings.enableSystemOsd },
            { GroupRowKind::Toggle, L"Ambil alih tombol volume", L"Menahan OSD bawaan Windows dengan mengendalikan volume langsung", "tog_osd_volkeys", _settings.takeOverVolumeKeys },
            { GroupRowKind::Toggle, L"Sembunyikan OSD bawaan Windows", L"Menyembunyikan popup Volume/Brightness standar Windows 10/11", "tog_osd_suppress", _settings.suppressWindowsNativeOsd },
            { GroupRowKind::Toggle, L"Caps / Num / Scroll Lock", L"Menampilkan status kunci keyboard secara singkat", "tog_osd_keylock", _settings.showKeyLockOsd },
            { GroupRowKind::Toggle, L"Status charger & baterai laptop", L"Menampilkan animasi singkat saat kabel charger dipasang atau dicabut", "tog_osd_power", _settings.showPowerOsd }
        });
    }

    // =========================================================================
    // PAGE 8: TIMER & STOPWATCH
    // =========================================================================
    if (searching || _activePage == 8) {
        if (!searching) {
            drawPageHeader(L"Timer & Stopwatch");
            drawStyleCardRow(L"Tampilan Timer", "Timer", "set_style_timer", _settings.timerViewStyle,
                             { {"Ring", L"Cincin Melingkar"}, {"DigitalBar", L"Digital Bar"} });
        }

        drawGroup(L"Perilaku Timer", {
            MakeTabToggleRow(L"Aktifkan tab Timer & Stopwatch", L"Tampilkan hitung mundur dan stopwatch di dalam notch", "TabTimer", _settings.enableTimerModule),
            { GroupRowKind::Toggle, L"Suara saat timer selesai", L"Memutar nada notifikasi Windows saat hitung mundur habis", "tog_timer_sound", _settings.playSoundOnTimerFinish },
            { GroupRowKind::Toggle, L"Buka notch saat timer selesai", L"Membuka tab Timer secara otomatis saat waktu habis", "tog_timer_expand", _settings.autoExpandOnTimerFinish }
        });
    }

    // =========================================================================
    // PAGE 9: MONITOR SISTEM
    // =========================================================================
    if (searching || _activePage == 9) {
        if (!searching) {
            drawPageHeader(L"Monitor Sistem");
            drawStyleCardRow(L"Tampilan Monitor Sistem", "Sys", "set_style_sys", _settings.systemStatsViewStyle,
                             { {"FourCards", L"4 Kartu Grafik"}, {"MinimalFlat", L"Minimal Flat"}, {"CompactBars", L"Dual Bar"} });
        }

        drawGroup(L"Pembaruan Statistik", {
            MakeTabToggleRow(L"Aktifkan tab Monitor Sistem", L"Pantau penggunaan CPU, RAM, jaringan, dan GPU secara langsung", "TabSystem", _settings.enableMonitorModule),
            { GroupRowKind::Stepper, L"Interval monitor sistem", L"Jeda pembaruan statistik CPU/RAM/Net/GPU", "step_mon_interval", false, static_cast<double>(_settings.monitorIntervalMs), L"%.0f ms" }
        });
    }

    // =========================================================================
    // PAGE 10: FILE SHELF
    // =========================================================================
    if (searching || _activePage == 10) {
        if (!searching) {
            drawPageHeader(L"File Shelf");
            drawStyleCardRow(L"Tampilan File Shelf", "Shelf", "set_style_shelf", _settings.shelfViewStyle,
                             { {"Tiles", L"Grid Ikon"}, {"CompactList", L"Daftar Baris"} });
        }

        drawGroup(L"Perilaku File Shelf", {
            MakeTabToggleRow(L"Aktifkan tab File Shelf", L"Area penyimpanan sementara untuk drag & drop file di notch", "TabShelf", _settings.enableShelfModule),
            { GroupRowKind::Toggle, L"Buka Shelf saat file diseret", L"Otomatis membuka tab File Shelf saat drop file baru ke notch", "tog_drop_expand", _settings.autoExpandOnFileDrop }
        });
    }

    // =========================================================================
    // PAGE 11: TO-DO & CATATAN
    // =========================================================================
    if (searching || _activePage == 11) {
        if (!searching) {
            drawPageHeader(L"To-Do & Catatan");
            drawStyleCardRow(L"To-Do List", "Todo", "set_style_todo", _settings.todoViewStyle,
                             { {"Frameless", L"Kartu Bersih"}, {"ProgressFooter", L"Progress Bar"}, {"CompactFocus", L"Padat"} });
        }

        drawGroup(L"", {
            MakeTabToggleRow(L"Aktifkan tab To-Do List", L"Kelola daftar tugas harian langsung dari notch", "TabTodo", _settings.enableTodoModule)
        });

        if (!searching) {
            drawStyleCardRow(L"Catatan Cepat", "Notes", "set_style_notes", _settings.notesViewStyle,
                             { {"Minimal", L"Minimalis"}, {"Boxed", L"Berbingkai"}, {"FocusClean", L"Fokus Bersih"} });
        }

        drawGroup(L"", {
            MakeTabToggleRow(L"Aktifkan tab Catatan Cepat", L"Tulis dan simpan catatan singkat secara otomatis", "TabNotes", _settings.enableNotesModule)
        });
    }

    // =========================================================================
    // PAGE 12: TENTANG
    // =========================================================================
    if (searching || _activePage == 12) {
        if (!searching) drawPageHeader(L"Tentang");

        std::wstring updBtn = L"Cek Update";
        std::string updAct = "act_check_update";
        if (_updateStatus == UpdateCheckStatus::Checking) updBtn = L"Memeriksa...";
        else if (_updateStatus == UpdateCheckStatus::Available) {
            updBtn = _updateLatestTag.empty() ? L"Unduh Rilis" : (L"Unduh " + _updateLatestTag);
            updAct = "act_open_update";
        }

        drawGroup(L"Pembaruan & Data", {
            { GroupRowKind::Action, L"Versi & pembaruan (v" PILLNOTCH_VERSION_WSTR L")", _updateSubtitle.c_str(), updAct, false, 0, L"", {}, "", updBtn.c_str() },
            { GroupRowKind::Action, L"Buka folder konfigurasi", L"Buka direktori %AppData%\\PillNotch", "act_open_appdata", false, 0, L"", {}, "", L"Buka Folder" },
            { GroupRowKind::Action, L"Reset semua pengaturan", L"Kembalikan seluruh preferensi ke setelan bawaan", "act_reset", false, 0, L"", {}, "", L"Reset", true }
        });

        if (!searching) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 72), 12, 12), cardBrush);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, y, cx + cw, y + 72), 12, 12), cardBorderBrush, 1.0f);
            float vBx = cx + cw - 86.0f;
            float vBy = y + 22.0f;
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(vBx, vBy, vBx + 70.0f, vBy + 26.0f), 7.0f, 7.0f),
                isHov(vBx, vBy, 70.0f, 26.0f) ? selBlueBrush : chipBrush);
            if (_chipFmt) {
                rt->DrawTextW(L"v" PILLNOTCH_VERSION_WSTR, static_cast<UINT32>(wcslen(L"v" PILLNOTCH_VERSION_WSTR)),
                    _chipFmt.get(), D2D1::RectF(vBx, vBy, vBx + 70.0f, vBy + 26.0f), whiteBrush);
            }
            _hits.push_back({ vBx, vBy, 70.0f, 26.0f, "act_open_releases", "", 0 });
            if (_bodyFmt && _subFmt) {
                const wchar_t* prodTitle = L"PillNotch Native C++20 Edition";
                const wchar_t* prodSub = L"Win32 + Direct2D + C++/WinRT + WinHTTP + WinSQLite3 \x2022 Standalone Single-EXE";
                rt->DrawTextW(prodTitle, static_cast<UINT32>(wcslen(prodTitle)), _bodyFmt.get(), D2D1::RectF(cx + 16, y + 14, vBx - 12, y + 34), whiteBrush);
                rt->DrawTextW(prodSub, static_cast<UINT32>(wcslen(prodSub)), _subFmt.get(), D2D1::RectF(cx + 16, y + 36, vBx - 12, y + 58), mutedBrush);
            }
            y += 84.0f;
        }
    }

    float totalContentH = (y - contentStart);
    _maxScrollY = std::max(0.0f, totalContentH - (H - 40.0f));
    _scrollY = std::clamp(_scrollY, 0.0f, _maxScrollY);

    rt->PopAxisAlignedClip();

    if (_maxScrollY > 1.0f && totalContentH > H) {
        float trackH = std::max(40.0f, H - 16.0f);
        float thumbH = std::clamp((H / totalContentH) * trackH, 28.0f, trackH * 0.8f);
        float thumbY = 8.0f + (_scrollY / _maxScrollY) * (trackH - thumbH);
        if (auto* sbBrush = _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, 0.18f), 17)) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(W - 8.0f, thumbY, W - 4.0f, thumbY + thumbH), 2.0f, 2.0f), sbBrush);
        }
    }

    _d2d.EndDrawToDc(hdc);
}

void SettingsWindow::LayoutSearchEdit() {
    if (!_searchEdit) return;
    if (_searchFont) {
        DeleteObject(_searchFont);
        _searchFont = nullptr;
    }
    _searchFont = CreateFontW(
        -static_cast<int>(std::llround(12.5 * _dpiScale)), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    if (_searchFont) {
        SendMessageW(_searchEdit, WM_SETFONT, reinterpret_cast<WPARAM>(_searchFont), TRUE);
    }
    SendMessageW(_searchEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(2, 2));

    int textH = static_cast<int>(std::llround(16.0 * _dpiScale));
    if (HDC hdc = GetDC(_searchEdit)) {
        HGDIOBJ oldFont = _searchFont ? SelectObject(hdc, _searchFont) : nullptr;
        TEXTMETRICW tm{};
        if (GetTextMetricsW(hdc, &tm)) {
            textH = std::max<int>(12, tm.tmHeight + 1);
        }
        if (oldFont) SelectObject(hdc, oldFont);
        ReleaseDC(_searchEdit, hdc);
    }

    int boxTopPx = static_cast<int>(std::llround(14.0 * _dpiScale));
    int boxHPx = static_cast<int>(std::llround(30.0 * _dpiScale));
    int editX = static_cast<int>(std::llround(37.0 * _dpiScale));
    int editW = static_cast<int>(std::llround(138.0 * _dpiScale));
    int editY = boxTopPx + (boxHPx - textH) / 2;
    MoveWindow(_searchEdit, editX, editY, editW, textH, TRUE);
}

LRESULT CALLBACK SettingsWindow::SearchEditProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self || !self->_origSearchEditProc) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (msg == WM_KEYDOWN && wParam == VK_ESCAPE) {
        if (GetWindowTextLengthW(hwnd) > 0) {
            SetWindowTextW(hwnd, L"");
        } else if (self->_hwnd) {
            SetFocus(self->_hwnd);
        }
        return 0;
    }

    LRESULT res = CallWindowProcW(self->_origSearchEditProc, hwnd, msg, wParam, lParam);

    if (msg == WM_PAINT && GetWindowTextLengthW(hwnd) == 0) {
        HideCaret(hwnd);
        if (HDC hdc = GetDC(hwnd)) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            rc.left += 2;
            HGDIOBJ oldFont = self->_searchFont ? SelectObject(hdc, self->_searchFont) : nullptr;
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(128, 134, 146));
            DrawTextW(hdc, L"Cari pengaturan...", -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
            if (oldFont) SelectObject(hdc, oldFont);
            ReleaseDC(hwnd, hdc);
        }
        ShowCaret(hwnd);
    } else if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) {
        InvalidateRect(hwnd, nullptr, FALSE);
        if (self->_hwnd) InvalidateRect(self->_hwnd, nullptr, FALSE);
    }

    return res;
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
                SetBkColor(hdc, RGB(31, 33, 38));
                SetTextColor(hdc, RGB(242, 244, 248));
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
                InvalidateRect(_searchEdit, nullptr, FALSE);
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
            LayoutSearchEdit();
            return 0;
        }

        case WM_DISPLAYCHANGE:
            RefreshMonitors();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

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
                    if (a == "focus_search" && _searchEdit) {
                        SetFocus(_searchEdit);
                        return 0;
                    }
                    if (a == "clear_search" && _searchEdit) {
                        SetWindowTextW(_searchEdit, L"");
                        SetFocus(_searchEdit);
                        return 0;
                    }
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
                    if (a == "set_size_preset") {
                        if (h.arg == "compact") { _settings.expandedWidth = 410.0; _settings.expandedHeight = 146.0; }
                        else if (h.arg == "large") { _settings.expandedWidth = 540.0; _settings.expandedHeight = 192.0; }
                        else { _settings.expandedWidth = 468.0; _settings.expandedHeight = 164.0; }
                        ApplyChange();
                        return 0;
                    }
                    if (a == "set_anim_speed") {
                        if (h.arg == "fast") { _settings.expandDurationMs = 170; _settings.collapseDurationMs = 150; }
                        else if (h.arg == "smooth") { _settings.expandDurationMs = 320; _settings.collapseDurationMs = 260; }
                        else { _settings.expandDurationMs = 240; _settings.collapseDurationMs = 200; }
                        ApplyChange();
                        return 0;
                    }
                    if (a == "set_bezel_lens") { _settings.showAutoHideTopLine = (h.index != 0); ApplyChange(); return 0; }
                    if (a == "select_monitor") {
                        _settings.targetMonitorName = h.arg;
                        _settings.monitorMode = MonitorPlacementMode::SelectedMonitor;
                        ApplyChange();
                        return 0;
                    }
                    if (a == "set_monitor_mode") {
                        _settings.monitorMode = static_cast<MonitorPlacementMode>(std::clamp(h.index, 0, 2));
                        ApplyChange();
                        return 0;
                    }
                    if (a == "refresh_monitors") {
                        RefreshMonitors();
                        InvalidateRect(hwnd, nullptr, FALSE);
                        return 0;
                    }
                    if (a == "set_vis_mode") { _settings.visibilityMode = static_cast<NotchVisibilityMode>(h.index); ApplyChange(); return 0; }
                    if (a == "set_hotkey") { _settings.globalHotkeyPreset = h.arg; ApplyChange(); return 0; }

                    if (a == "step_col_w") { _settings.collapsedWidth = std::clamp(_settings.collapsedWidth + (h.arg == "inc" ? 10 : -10), 110.0, 240.0); ApplyChange(); return 0; }
                    if (a == "step_col_h") { _settings.collapsedHeight = std::clamp(_settings.collapsedHeight + (h.arg == "inc" ? 2 : -2), 22.0, 44.0); ApplyChange(); return 0; }
                    if (a == "step_exp_w") { _settings.expandedWidth = std::clamp(_settings.expandedWidth + (h.arg == "inc" ? 20 : -20), 340.0, 620.0); ApplyChange(); return 0; }
                    if (a == "step_exp_h") { _settings.expandedHeight = std::clamp(_settings.expandedHeight + (h.arg == "inc" ? 10 : -10), 118.0, 240.0); ApplyChange(); return 0; }
                    if (a == "step_pill_m") { _settings.pillTopMargin = std::clamp(_settings.pillTopMargin + (h.arg == "inc" ? 1 : -1), 0.0, 24.0); ApplyChange(); return 0; }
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
                    if (a == "set_style_devices") { _settings.devicesViewStyle = h.arg; ApplyChange(); return 0; }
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
                    if (a == "tog_osd_device_connect") { _settings.showDeviceConnectOsd = !_settings.showDeviceConnectOsd; ApplyChange(); return 0; }
                    if (a == "tog_osd_low_batt") { _settings.showLowBatteryAlert = !_settings.showLowBatteryAlert; ApplyChange(); return 0; }

                    if (a == "tog_start_pinned") { _settings.startPinned = !_settings.startPinned; ApplyChange(); return 0; }
                    if (a == "tog_autostart") {
                        bool cur = Win32Helper::IsAutoStartEnabled();
                        Win32Helper::SetAutoStartEnabled(!cur);
                        ApplyChange(false);
                        return 0;
                    }
                    if (a == "act_recenter") { if (onRecenterRequested) onRecenterRequested(); return 0; }
                    if (a == "act_open_appdata") {
                        NotchSettings::EnsureSettingsDirectory();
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
