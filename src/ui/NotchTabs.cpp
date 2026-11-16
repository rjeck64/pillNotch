#include "ui/NotchWindow.hpp"
#include "ui/VectorIcons.hpp"
#include "core/JsonLite.hpp"

#include <commdlg.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace pn {

namespace {

constexpr UINT_PTR kTimerEqualizer = 7;
constexpr UINT_PTR kTimerPlaybackProgress = 8;
constexpr UINT_PTR kTimerCountdown = 9;
constexpr UINT_PTR kTimerNotesAutoSave = 12;

std::wstring BaseNameWide(const std::string& pathUtf8) {
    std::wstring w = Utf8ToWide(pathUtf8);
    while (w.size() > 3 && (w.back() == L'\\' || w.back() == L'/')) w.pop_back();
    size_t pos = w.find_last_of(L"\\/");
    if (pos != std::wstring::npos && pos + 1 < w.size()) {
        return w.substr(pos + 1);
    }
    return w.empty() ? L"File" : w;
}

std::wstring ResolveShelfDisplayName(const std::string& pathUtf8) {
    std::wstring name = BaseNameWide(pathUtf8);
    size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0) {
        std::wstring ext = name.substr(dot);
        for (auto& c : ext) c = static_cast<wchar_t>(towlower(c));
        if (ext == L".lnk" || ext == L".url") {
            return name.substr(0, dot);
        }
    }
    return name;
}

D2D1_COLOR_F ResolveNotifBadgeColor(const std::string& appName, float alpha) {
    std::string lower = appName;
    for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    auto hexCol = [&](uint8_t r, uint8_t g, uint8_t b) {
        return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, alpha);
    };
    if (lower.find("whatsapp") != std::string::npos) return hexCol(0x34, 0xD3, 0x99);
    if (lower.find("discord") != std::string::npos) return hexCol(0x81, 0x8C, 0xF8);
    if (lower.find("steam") != std::string::npos || lower.find("code") != std::string::npos ||
        lower.find("telegram") != std::string::npos || lower.find("antigravity") != std::string::npos) {
        return hexCol(0x38, 0xBD, 0xF8);
    }
    if (lower.find("snip") != std::string::npos || lower.find("screen") != std::string::npos) return hexCol(0xFB, 0xBF, 0x24);
    if (lower.find("security") != std::string::npos || lower.find("defender") != std::string::npos) return hexCol(0xF8, 0x71, 0x71);
    if (lower.find("claude") != std::string::npos) return hexCol(0xF5, 0x9E, 0x0B);
    if (lower.find("chatgpt") != std::string::npos || lower.find("openai") != std::string::npos) return hexCol(0x10, 0xB9, 0x81);
    if (lower.find("mail") != std::string::npos || lower.find("outlook") != std::string::npos ||
        lower.find("pillnotch") != std::string::npos) {
        return hexCol(0x60, 0xA5, 0xFA);
    }
    return hexCol(0xA7, 0x8B, 0xFA);
}

std::wstring FormatSpeedExact(double bps) {
    wchar_t buf[32]{};
    if (bps >= 1048576.0) std::swprintf(buf, 32, L"%.1f MB/s", bps / 1048576.0);
    else if (bps >= 1024.0) std::swprintf(buf, 32, L"%.0f KB/s", bps / 1024.0);
    else std::swprintf(buf, 32, L"%.0f B/s", std::max(0.0, bps));
    return buf;
}

std::wstring ExtractShortGpuVendor(const std::string& raw) {
    if (raw.empty()) return L"--";
    std::string lower = raw;
    for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (lower.find("nvidia") != std::string::npos) return L"NVIDIA";
    if (lower.find("amd") != std::string::npos || lower.find("radeon") != std::string::npos) return L"AMD";
    if (lower.find("intel") != std::string::npos) return L"Intel";
    return L"Aktif";
}

std::wstring FormatSecondsClock(double sec) {
    int total = std::max(0, static_cast<int>(std::floor(sec + 0.001)));
    int h = total / 3600;
    int m = (total % 3600) / 60;
    int s = total % 60;
    wchar_t buf[32]{};
    if (h > 0) std::swprintf(buf, 32, L"%d:%02d:%02d", h, m, s);
    else std::swprintf(buf, 32, L"%d:%02d", m, s);
    return buf;
}

std::wstring FormatClockPadded(double sec) {
    int total = std::max(0, static_cast<int>(std::floor(sec + 0.001)));
    int h = total / 3600;
    int m = (total % 3600) / 60;
    int s = total % 60;
    wchar_t buf[32]{};
    if (h > 0) std::swprintf(buf, 32, L"%02d:%02d:%02d", h, m, s);
    else std::swprintf(buf, 32, L"%02d:%02d", m, s);
    return buf;
}

std::wstring FormatCountdownHms(double sec, bool roundUp) {
    int total = roundUp
        ? std::max(0, static_cast<int>(std::ceil(sec - 0.02)))
        : std::max(0, static_cast<int>(std::floor(sec + 0.001)));
    int h = total / 3600;
    int m = (total % 3600) / 60;
    int s = total % 60;
    wchar_t buf[32]{};
    std::swprintf(buf, 32, L"%02d:%02d:%02d", h, m, s);
    return buf;
}

std::wstring FormatCompletionClock(double remainingSec) {
    SYSTEMTIME stNow{};
    GetLocalTime(&stNow);
    FILETIME ft{};
    if (!SystemTimeToFileTime(&stNow, &ft)) return L"";
    ULARGE_INTEGER ui{};
    ui.LowPart = ft.dwLowDateTime;
    ui.HighPart = ft.dwHighDateTime;
    uint64_t addTicks = static_cast<uint64_t>(std::max(0.0, remainingSec)) * 10000000ULL;
    ui.QuadPart += addTicks;
    ft.dwLowDateTime = ui.LowPart;
    ft.dwHighDateTime = ui.HighPart;
    SYSTEMTIME stEnd{};
    if (!FileTimeToSystemTime(&ft, &stEnd)) return L"";
    wchar_t buf[32]{};
    if (remainingSec < 120.0) {
        std::swprintf(buf, 32, L"Selesai %02d:%02d:%02d", stEnd.wHour, stEnd.wMinute, stEnd.wSecond);
    } else {
        std::swprintf(buf, 32, L"Selesai ~%02d:%02d", stEnd.wHour, stEnd.wMinute);
    }
    return buf;
}

std::wstring FormatStopwatchTenths(double sec) {
    int totalTenths = std::max(0, static_cast<int>(std::floor(sec * 10.0 + 0.05)));
    int tenths = totalTenths % 10;
    int totalSec = totalTenths / 10;
    int h = totalSec / 3600;
    int m = (totalSec % 3600) / 60;
    int s = totalSec % 60;
    wchar_t buf[32]{};
    if (h > 0) std::swprintf(buf, 32, L"%d:%02d:%02d.%d", h, m, s, tenths);
    else std::swprintf(buf, 32, L"%02d:%02d.%d", m, s, tenths);
    return buf;
}

std::wstring FormatBytesRateShort(double bps) {
    wchar_t buf[32]{};
    if (bps >= 1048576.0) std::swprintf(buf, 32, L"%.1fM", bps / 1048576.0);
    else if (bps >= 1024.0) std::swprintf(buf, 32, L"%.0fK", bps / 1024.0);
    else std::swprintf(buf, 32, L"0K");
    return buf;
}

void SplitBytesRateParts(double bps, std::wstring& outVal, std::wstring& outUnit) {
    wchar_t buf[32]{};
    if (bps >= 1048576.0) {
        std::swprintf(buf, 32, L"%.1f", bps / 1048576.0);
        outVal = buf;
        outUnit = L"MB/s";
    } else if (bps >= 1024.0) {
        std::swprintf(buf, 32, L"%.0f", bps / 1024.0);
        outVal = buf;
        outUnit = L"KB/s";
    } else {
        outVal = L"0";
        outUnit = L"KB/s";
    }
}

std::wstring FormatIsoTimeShort(const std::string& iso) {
    if (iso.empty()) return L"";
    size_t tPos = iso.find('T');
    if (tPos != std::string::npos && tPos + 5 < iso.size()) {
        return Utf8ToWide(iso.substr(tPos + 1, 5));
    }
    return iso.size() >= 5 ? Utf8ToWide(iso.substr(0, 5)) : Utf8ToWide(iso);
}

std::wstring CleanGpuDisplayName(const std::string& raw) {
    if (raw.empty()) return L"GPU";
    std::string s = raw;
    auto eraseToken = [&](const std::string& tok) {
        for (;;) {
            size_t p = s.find(tok);
            if (p == std::string::npos) break;
            s.erase(p, tok.size());
        }
    };
    eraseToken("(R)");
    eraseToken("(TM)");
    eraseToken("GeForce ");
    eraseToken("Radeon ");
    if (s.size() > 14) eraseToken(" Graphics");
    while (s.find("  ") != std::string::npos) {
        size_t p = s.find("  ");
        s.erase(p, 1);
    }
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    while (!s.empty() && s.back() == ' ') s.pop_back();
    if (s == "Intel") s = "Intel GPU";
    std::wstring w = Utf8ToWide(s.empty() ? raw : s);
    if (w.size() > 16) w = w.substr(0, 15) + L"\x2026";
    return w;
}

std::vector<double> NormalizeNetSparkHistory(const std::vector<double>& netBytesHistory) {
    std::vector<double> out;
    out.reserve(netBytesHistory.size());
    double peak = 65536.0; // min scale 64 KB/s so tiny background pings don't max out
    for (double v : netBytesHistory) peak = std::max(peak, v);
    for (double v : netBytesHistory) {
        out.push_back(std::clamp((v / peak) * 100.0, 0.0, 100.0));
    }
    return out;
}

VectorIconId TabVectorIcon(const std::string& key) {
    if (key == "TabMusic") return VectorIconId::TabMusic;
    if (key == "TabSystem") return VectorIconId::TabSystem;
    if (key == "TabTimer") return VectorIconId::TabTimer;
    if (key == "TabShelf") return VectorIconId::TabShelf;
    if (key == "TabNotes") return VectorIconId::TabNotes;
    if (key == "TabTodo") return VectorIconId::TabTodo;
    if (key == "TabNotifications") return VectorIconId::TabNotifications;
    return VectorIconId::TabMusic;
}

void PushHit(std::vector<UiHitTarget>& hits, float x, float y, float w, float h,
             const std::string& action, const std::string& arg = "", int index = -1) {
    hits.push_back({ x, y, w, h, action, arg, index });
}

void DrawAreaSparkline(ID2D1DCRenderTarget* rt, ID2D1Factory* factory, const D2D1_COLOR_F& col,
                       float x, float y, float w, float h, const std::vector<double>& values, float alpha) {
    if (!rt || !factory || values.size() < 2 || w <= 4.0f || h <= 4.0f) return;

    float dx = w / static_cast<float>(values.size() - 1);
    winrt::com_ptr<ID2D1PathGeometry> areaGeom, lineGeom;
    winrt::com_ptr<ID2D1GeometrySink> aSink, lSink;

    if (SUCCEEDED(factory->CreatePathGeometry(areaGeom.put())) && SUCCEEDED(areaGeom->Open(aSink.put())) &&
        SUCCEEDED(factory->CreatePathGeometry(lineGeom.put())) && SUCCEEDED(lineGeom->Open(lSink.put()))) {
        auto ptAt = [&](size_t idx) {
            double v = std::clamp(values[idx], 0.0, 100.0) / 100.0;
            return D2D1::Point2F(x + static_cast<float>(idx) * dx, y + h - static_cast<float>(v * (h - 1.5f)));
        };

        D2D1_POINT_2F p0 = ptAt(0);
        aSink->BeginFigure(D2D1::Point2F(x, y + h), D2D1_FIGURE_BEGIN_FILLED);
        aSink->AddLine(p0);
        lSink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
        for (size_t i = 1; i < values.size(); ++i) {
            D2D1_POINT_2F pi = ptAt(i);
            aSink->AddLine(pi);
            lSink->AddLine(pi);
        }
        aSink->AddLine(D2D1::Point2F(x + w, y + h));
        aSink->EndFigure(D2D1_FIGURE_END_CLOSED);
        lSink->EndFigure(D2D1_FIGURE_END_OPEN);
        aSink->Close();
        lSink->Close();

        winrt::com_ptr<ID2D1SolidColorBrush> fillBrush, strokeBrush;
        rt->CreateSolidColorBrush(D2D1::ColorF(col.r, col.g, col.b, 0.16f * alpha), fillBrush.put());
        rt->CreateSolidColorBrush(D2D1::ColorF(col.r, col.g, col.b, alpha), strokeBrush.put());
        if (fillBrush) rt->FillGeometry(areaGeom.get(), fillBrush.get());
        if (strokeBrush) rt->DrawGeometry(lineGeom.get(), strokeBrush.get(), 1.3f);
    }
}

} // namespace

const std::string& NotchWindow::CurrentTabKey() const {
    static const std::string kFallback = "TabMusic";
    if (_visibleTabs.empty()) return kFallback;
    int idx = std::clamp(_currentTabIdx, 0, static_cast<int>(_visibleTabs.size()) - 1);
    return _visibleTabs[static_cast<size_t>(idx)];
}

void NotchWindow::SwitchToTabKey(const std::string& key) {
    for (int i = 0; i < static_cast<int>(_visibleTabs.size()); ++i) {
        if (_visibleTabs[i] == key) {
            _currentTabIdx = i;
            SyncHardwareDemandMode();
            SyncPopupEditors(false);
            Render();
            return;
        }
    }
}

void NotchWindow::SyncHardwareDemandMode() {
    bool needFull = !_isAutoHidden &&
                    _visualState == IslandVisualState::Expanded &&
                    CurrentTabKey() == "TabSystem" &&
                    _settings.enableMonitorModule;
    _hw.SetDemandMode(needFull ? HardwareDemandMode::FullMetrics : HardwareDemandMode::Paused, needFull);
}

void NotchWindow::SyncAnimatedTimers() {
    if (!_hwnd) return;

    bool wantEq = !_isAutoHidden && _visualState == IslandVisualState::Collapsed &&
                  ShouldShowMediaInCollapsedPill() && _mediaState.isPlaying;
    if (wantEq && !_eqTimerActive) {
        SetTimer(_hwnd, kTimerEqualizer, 130, nullptr);
        _eqTimerActive = true;
    } else if (!wantEq && _eqTimerActive) {
        KillTimer(_hwnd, kTimerEqualizer);
        _eqTimerActive = false;
    }

    bool wantProg = !_isAutoHidden && _visualState == IslandVisualState::Expanded &&
                    CurrentTabKey() == "TabMusic" && _mediaState.hasSession && _mediaState.isPlaying;
    if (wantProg && !_playbackTickActive) {
        SetTimer(_hwnd, kTimerPlaybackProgress, 200, nullptr);
        _playbackTickActive = true;
    } else if (!wantProg && _playbackTickActive) {
        KillTimer(_hwnd, kTimerPlaybackProgress);
        _playbackTickActive = false;
    }
}

bool NotchWindow::IsEditingText() const {
    return _inlinePopup.IsVisible() || _notesPopup.HasFocus() || _findPopup.HasFocus();
}

void NotchWindow::SyncPopupEditors(bool forceHide) {
    if (!_hwnd) return;
    bool showNotes = !forceHide && !_isAutoHidden && !_springActive &&
                     _visualState == IslandVisualState::Expanded &&
                     CurrentTabKey() == "TabNotes" &&
                     _inlineKind == InlinePopupKind::None;

    if (!showNotes) {
        _notesPopup.Hide();
        _findPopup.Hide();
    } else {
        double w = _animW;
        double h = _animH;
        double ox = (_winW - w) * 0.5;
        double oy = (_settings.displayMode == NotchDisplayMode::FloatingPill ? _settings.pillTopMargin : 0.0);

        POINT originPx{ 0, 0 };
        ClientToScreen(_hwnd, &originPx);

        double cx = ox + 40.0;
        double cy = oy + 31.0;
        double cw = std::max(80.0, w - 86.0);

        if (_notesShowFind) {
            int fx = originPx.x + static_cast<int>(std::llround(cx * _screen.scaleX));
            int fy = originPx.y + static_cast<int>(std::llround((oy + 29.0) * _screen.scaleY));
            int fw = static_cast<int>(std::llround((cw - 44.0) * _screen.scaleX));
            int fh = static_cast<int>(std::llround(18.0 * _screen.scaleY));
            _findPopup.SetColors(RGB(14, 14, 16), RGB(241, 245, 249));
            _findPopup.ShowAtScreenRect(fx, fy, fw, fh, false, _screen.scaleX);
            cy = oy + 50.0;
        } else {
            _findPopup.Hide();
        }

        // Removed bottom Ln/Col status footer so Notes editor gains full height
        double bottomLimit = oy + h - 25.0;
        double ch = std::max(30.0, bottomLimit - cy);
        int nx = originPx.x + static_cast<int>(std::llround(cx * _screen.scaleX));
        int ny = originPx.y + static_cast<int>(std::llround(cy * _screen.scaleY));
        int nw = static_cast<int>(std::llround(cw * _screen.scaleX));
        int nh = static_cast<int>(std::llround(ch * _screen.scaleY));

        // Pure jet-black seamless canvas matching NotesView.xaml screenshot 12
        _notesPopup.SetColors(RGB(0, 0, 0), RGB(243, 244, 246));
        _notesPopup.SetWordWrap(_notesData.wordWrap);
        _notesPopup.SetFontSizePt(_notesData.fontSize, _screen.scaleX);
        _notesPopup.ShowAtScreenRect(nx, ny, nw, nh, false, _screen.scaleX);
    }

    if (forceHide && _inlineKind != InlinePopupKind::None) {
        CloseInlinePopup(false);
    }
}

void NotchWindow::OpenInlinePopup(InlinePopupKind kind, const std::string& initialText, const std::string& targetId,
                                  float dipX, float dipY, float dipW, float dipH) {
    if (!_hwnd) return;
    _inlineKind = kind;
    _inlineTargetId = targetId;
    _inlineRect = { dipX, dipY, dipW, dipH, "", "" };
    _notesPopup.Hide();
    _findPopup.Hide();

    POINT originPx{ 0, 0 };
    ClientToScreen(_hwnd, &originPx);
    int px = originPx.x + static_cast<int>(std::llround(dipX * _screen.scaleX));
    int py = originPx.y + static_cast<int>(std::llround(dipY * _screen.scaleY));
    int pw = static_cast<int>(std::llround(std::max(60.0f, dipW) * _screen.scaleX));
    int ph = static_cast<int>(std::llround(std::max(14.0f, dipH) * _screen.scaleY));

    if (kind == InlinePopupKind::TodoAdd) {
        _inlinePopup.SetColors(RGB(21, 21, 21), RGB(249, 250, 251));
    } else if (kind == InlinePopupKind::TodoEdit) {
        _inlinePopup.SetColors(RGB(24, 24, 26), RGB(255, 255, 255));
    } else {
        _inlinePopup.SetColors(RGB(18, 20, 24), RGB(243, 244, 246));
    }
    _inlinePopup.SetText(initialText);
    Render();
    _inlinePopup.ShowAtScreenRect(px, py, pw, ph, true, _screen.scaleX);
}

void NotchWindow::CloseInlinePopup(bool commit) {
    if (_inlineKind == InlinePopupKind::None) return;
    InlinePopupKind kind = _inlineKind;
    std::string targetId = _inlineTargetId;
    std::string text = _inlinePopup.GetText();
    _inlineKind = InlinePopupKind::None;
    _inlineTargetId.clear();
    _inlinePopup.Hide();

    auto trim = [](std::string s) {
        size_t a = 0; while (a < s.size() && static_cast<unsigned char>(s[a]) <= ' ') ++a;
        size_t b = s.size(); while (b > a && static_cast<unsigned char>(s[b - 1]) <= ' ') --b;
        return s.substr(a, b - a);
    };
    text = trim(text);

    if (commit && !text.empty()) {
        if (kind == InlinePopupKind::TodoAdd) {
            TodoItemRecord item;
            item.id = TodoService::NewGuidHex();
            item.title = text;
            item.isDone = false;
            item.createdAt = TodoService::NowIso8601();
            _todos.insert(_todos.begin(), std::move(item));
            TodoService::Save(_todos);
        } else if (kind == InlinePopupKind::TodoEdit) {
            for (auto& t : _todos) {
                if (t.id == targetId) {
                    t.title = text;
                    break;
                }
            }
            TodoService::Save(_todos);
        } else if (kind == InlinePopupKind::TimerCustom) {
            int parsedSec = -1;
            size_t c1 = text.find(':');
            size_t c2 = (c1 != std::string::npos) ? text.find(':', c1 + 1) : std::string::npos;
            try {
                if (c2 != std::string::npos) {
                    int h = std::stoi(text.substr(0, c1));
                    int m = std::stoi(text.substr(c1 + 1, c2 - c1 - 1));
                    int s = std::stoi(text.substr(c2 + 1));
                    parsedSec = std::clamp(h * 3600 + m * 60 + s, 5, 35999);
                } else if (c1 != std::string::npos) {
                    int m = std::stoi(text.substr(0, c1));
                    int s = std::stoi(text.substr(c1 + 1));
                    parsedSec = std::clamp(m * 60 + s, 5, 35999);
                } else if (!text.empty()) {
                    char tail = static_cast<char>(std::tolower(static_cast<unsigned char>(text.back())));
                    bool isSec = (tail == 's' || tail == 'd');
                    bool isMin = (tail == 'm');
                    int val = std::stoi((isSec || isMin) ? text.substr(0, text.size() - 1) : text);
                    parsedSec = std::clamp(isSec ? val : (val * 60), 5, 35999);
                }
            } catch (...) {}
            if (parsedSec > 0) {
                _timerModeStopwatch = false;
                ResetTimer(parsedSec);
            }
        }
    }
    Render();
}

void NotchWindow::ResetTimer(int presetSec) {
    _timerRunning = false;
    _timerFinished = false;
    if (_hwnd) KillTimer(_hwnd, kTimerCountdown);
    if (presetSec >= 0) _timerPresetSec = presetSec;
    _timerRemainingSec = static_cast<double>(_timerPresetSec);
    _stopwatchElapsedSec = 0.0;
    _stopwatchLaps.clear();
    _stopwatchLapScroll = 0.0f;
    if (_visualState == IslandVisualState::Collapsed && !_isAutoHidden) {
        double w = 0, h = 0;
        GetTargetDimensions(IslandVisualState::Collapsed, w, h);
        if (std::abs(w - _targetW) > 2.0) StartSpring(w, h, GetTargetCornerRadius(IslandVisualState::Collapsed), false);
    }
    Render();
}

void NotchWindow::TickTimerStopwatch() {
    if (!_timerRunning) {
        if (_hwnd) KillTimer(_hwnd, kTimerCountdown);
        return;
    }
    auto now = std::chrono::steady_clock::now();
    double dt = std::chrono::duration<double>(now - _timerLastTick).count();
    _timerLastTick = now;
    dt = std::clamp(dt, 0.01, 2.0);

    if (_timerModeStopwatch) {
        _stopwatchElapsedSec += dt;
    } else {
        _timerRemainingSec = std::max(0.0, _timerRemainingSec - dt);
        if (_timerRemainingSec <= 0.001) {
            _timerRemainingSec = 0.0;
            _timerRunning = false;
            _timerFinished = true;
            if (_hwnd) KillTimer(_hwnd, kTimerCountdown);
            if (_settings.playSoundOnTimerFinish) {
                PlaySoundW(L"SystemNotification", nullptr, SND_ALIAS | SND_ASYNC | SND_NODEFAULT);
            }
            _notif.PublishInternalNotification(
                "PillNotch Timer",
                "Timer Selesai",
                "Waktu hitung mundur telah berakhir.");
            if (_settings.autoExpandOnTimerFinish && !IsEditingText()) {
                SetAutoHidden(false, false, true);
                SwitchToTabKey("TabTimer");
                TransitionToState(IslandVisualState::Expanded);
            }
        }
    }
    if (_visualState == IslandVisualState::Collapsed ||
        (_visualState == IslandVisualState::Expanded && CurrentTabKey() == "TabTimer")) {
        Render();
    }
}

winrt::com_ptr<ID2D1Bitmap> NotchWindow::EnsureMediaArtBitmap() {
    if (!_mediaState.hasSession || _mediaState.artBgra.empty() ||
        _mediaState.artWidth <= 0 || _mediaState.artHeight <= 0) {
        return nullptr;
    }
    if (_cachedArtBitmap && _cachedArtSig.size() == _mediaState.artBgra.size() &&
        std::memcmp(_cachedArtSig.data(), _mediaState.artBgra.data(), std::min<size_t>(256, _cachedArtSig.size())) == 0) {
        return _cachedArtBitmap;
    }
    _cachedArtBitmap = _d2d.CreateBitmapFromBgra(_mediaState.artWidth, _mediaState.artHeight, _mediaState.artBgra.data());
    _cachedArtSig = _mediaState.artBgra;
    return _cachedArtBitmap;
}

winrt::com_ptr<ID2D1Bitmap> NotchWindow::EnsureFileIconBitmap(const std::string& pathUtf8) {
    auto it = _fileIconCache.find(pathUtf8);
    if (it != _fileIconCache.end()) return it->second;

    if (_fileIconCache.size() >= 32) {
        _fileIconCache.clear();
    }

    std::wstring wPath = Utf8ToWide(pathUtf8);
    SHFILEINFOW sfi{};
    winrt::com_ptr<ID2D1Bitmap> bmp;
    if (GetFileAttributesW(wPath.c_str()) != INVALID_FILE_ATTRIBUTES &&
        SHGetFileInfoW(wPath.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
        bmp = _d2d.CreateBitmapFromHIcon(sfi.hIcon);
        DestroyIcon(sfi.hIcon);
    } else if (SHGetFileInfoW(wPath.c_str(), FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                              SHGFI_ICON | SHGFI_LARGEICON | SHGFI_USEFILEATTRIBUTES) && sfi.hIcon) {
        bmp = _d2d.CreateBitmapFromHIcon(sfi.hIcon);
        DestroyIcon(sfi.hIcon);
    }
    _fileIconCache[pathUtf8] = bmp;
    return bmp;
}

std::string NotchWindow::FormatFileMetadataSummary(const std::string& pathUtf8) {
    auto it = _fileMetaCache.find(pathUtf8);
    if (it != _fileMetaCache.end()) return it->second;
    if (_fileMetaCache.size() >= 64) _fileMetaCache.clear();

    std::wstring wPath = Utf8ToWide(pathUtf8);
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    std::string meta = "File";
    if (GetFileAttributesExW(wPath.c_str(), GetFileExInfoStandard, &fad)) {
        if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            meta = "Folder";
        } else {
            uint64_t bytes = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
            char sizeBuf[32]{};
            if (bytes >= 1073741824ULL) std::snprintf(sizeBuf, 32, "%.1f GB", bytes / 1073741824.0);
            else if (bytes >= 1048576ULL) std::snprintf(sizeBuf, 32, "%.1f MB", bytes / 1048576.0);
            else if (bytes >= 1024ULL) std::snprintf(sizeBuf, 32, "%llu KB", static_cast<unsigned long long>(bytes / 1024ULL));
            else std::snprintf(sizeBuf, 32, "%llu B", static_cast<unsigned long long>(bytes));

            std::string ext;
            size_t slash = pathUtf8.find_last_of("\\/");
            size_t dot = pathUtf8.find_last_of('.');
            if (dot != std::string::npos && (slash == std::string::npos || dot > slash) && dot + 1 < pathUtf8.size()) {
                ext = pathUtf8.substr(dot + 1);
                for (char& ch : ext) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                if (ext.size() > 6) ext.resize(6);
            }
            meta = ext.empty() ? std::string(sizeBuf) : (std::string(sizeBuf) + " \xE2\x80\xA2 " + ext);
        }
    }
    _fileMetaCache[pathUtf8] = meta;
    return meta;
}

void NotchWindow::AddShelfFiles(const std::vector<std::string>& paths, bool allowAutoExpand) {
    bool added = false;
    for (const auto& p : paths) {
        if (p.empty()) continue;
        bool exists = std::any_of(_shelfPaths.begin(), _shelfPaths.end(), [&](const std::string& e) {
            return _stricmp(e.c_str(), p.c_str()) == 0;
        });
        if (!exists) {
            _shelfPaths.insert(_shelfPaths.begin(), p);
            added = true;
        }
    }
    if (added) {
        ShortcutsService::Save(_shelfPaths);
        if (allowAutoExpand && _settings.autoExpandOnFileDrop && _settings.enableShelfModule) {
            SetAutoHidden(false, false, true);
            SwitchToTabKey("TabShelf");
            TransitionToState(IslandVisualState::Expanded);
        } else {
            Render();
        }
    }
}

void NotchWindow::PasteFilesOrTextToShelf() {
    if (!OpenClipboard(_hwnd)) return;
    std::vector<std::string> pasted;
    if (IsClipboardFormatAvailable(CF_HDROP)) {
        HANDLE hDrop = GetClipboardData(CF_HDROP);
        if (hDrop) {
            HDROP drop = static_cast<HDROP>(GlobalLock(hDrop));
            if (drop) {
                UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
                for (UINT i = 0; i < n; ++i) {
                    UINT len = DragQueryFileW(drop, i, nullptr, 0);
                    if (len > 0) {
                        std::wstring buf(len + 1, L'\0');
                        if (DragQueryFileW(drop, i, buf.data(), len + 1) > 0) {
                            buf.resize(len);
                            pasted.push_back(WideToUtf8(buf));
                        }
                    }
                }
                GlobalUnlock(hDrop);
            }
        }
    } else if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        HANDLE hText = GetClipboardData(CF_UNICODETEXT);
        if (hText) {
            const wchar_t* wstr = static_cast<const wchar_t*>(GlobalLock(hText));
            if (wstr) {
                std::wstring line;
                std::wstringstream wss(wstr);
                while (std::getline(wss, line)) {
                    while (!line.empty() && (line.back() == L'\r' || line.back() == L'"' || line.back() == L' ')) line.pop_back();
                    while (!line.empty() && (line.front() == L'"' || line.front() == L' ')) line.erase(line.begin());
                    if (!line.empty() && GetFileAttributesW(line.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        pasted.push_back(WideToUtf8(line));
                    }
                }
                GlobalUnlock(hText);
            }
        }
    }
    CloseClipboard();
    if (!pasted.empty()) AddShelfFiles(pasted, false);
}

void NotchWindow::RenderAutoHideBezelDots(ID2D1DCRenderTarget* rt, float ox, float oy, float w, float alpha, uint32_t) {
    // Two cute blinking peeking eyes inside the top curved bezel lens with per-eye color state
    bool hasMedia = _settings.enableMediaModule && _mediaState.hasSession && _mediaState.isPlaying;
    bool hasTimer = _timerRunning;
    bool hasNotif = _settings.enableNotificationsModule && _notif.UnreadCount() > 0;
    int pendingTodos = 0;
    if (_settings.enableTodoModule) {
        for (const auto& t : _todos) if (!t.isDone) ++pendingTodos;
    }
    bool hasTodo = pendingTodos > 0;

    D2D1_COLOR_F leftEyeCol = D2D1::ColorF(0.95f, 0.97f, 1.0f, 0.92f * alpha);
    D2D1_COLOR_F rightEyeCol = leftEyeCol;
    D2D1_COLOR_F leftGlowCol = D2D1::ColorF(0.38f, 0.65f, 0.98f, 0.28f * alpha);
    D2D1_COLOR_F rightGlowCol = leftGlowCol;

    if (_timerFinished) {
        leftEyeCol = rightEyeCol = D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha);
        leftGlowCol = rightGlowCol = D2D1::ColorF(0.97f, 0.44f, 0.44f, 0.36f * alpha);
    } else if (hasTimer) {
        leftEyeCol = rightEyeCol = D2D1::ColorF(0.98f, 0.75f, 0.14f, alpha);
        leftGlowCol = rightGlowCol = D2D1::ColorF(0.98f, 0.75f, 0.14f, 0.30f * alpha);
    } else if (hasMedia) {
        leftEyeCol = rightEyeCol = D2D1::ColorF(0.20f, 0.83f, 0.60f, alpha);
        leftGlowCol = rightGlowCol = D2D1::ColorF(0.20f, 0.83f, 0.60f, 0.30f * alpha);
    } else if (hasTodo && hasNotif) {
        leftEyeCol = D2D1::ColorF(0x34 / 255.0f, 0xD3 / 255.0f, 0x99 / 255.0f, alpha);
        leftGlowCol = D2D1::ColorF(0x34 / 255.0f, 0xD3 / 255.0f, 0x99 / 255.0f, 0.36f * alpha);
        rightEyeCol = D2D1::ColorF(0x60 / 255.0f, 0xA5 / 255.0f, 0xFA / 255.0f, alpha);
        rightGlowCol = D2D1::ColorF(0x60 / 255.0f, 0xA5 / 255.0f, 0xFA / 255.0f, 0.36f * alpha);
    } else if (hasNotif) {
        leftEyeCol = rightEyeCol = D2D1::ColorF(0x60 / 255.0f, 0xA5 / 255.0f, 0xFA / 255.0f, alpha);
        leftGlowCol = rightGlowCol = D2D1::ColorF(0x60 / 255.0f, 0xA5 / 255.0f, 0xFA / 255.0f, 0.36f * alpha);
    } else if (hasTodo) {
        leftEyeCol = rightEyeCol = D2D1::ColorF(0x34 / 255.0f, 0xD3 / 255.0f, 0x99 / 255.0f, alpha);
        leftGlowCol = rightGlowCol = D2D1::ColorF(0x34 / 255.0f, 0xD3 / 255.0f, 0x99 / 255.0f, 0.36f * alpha);
    }

    float eyeW = 2.6f;
    float eyeH = std::max(0.7f, 4.2f * _eyeScaleY);
    float midX = ox + w * 0.5f + _eyeShiftX * 0.75f;
    float eyeY = oy + 3.8f - eyeH * 0.5f;

    auto drawPeekEye = [&](float ex, const D2D1_COLOR_F& ec, const D2D1_COLOR_F& gc) {
        winrt::com_ptr<ID2D1SolidColorBrush> eyeBr, glowBr;
        rt->CreateSolidColorBrush(ec, eyeBr.put());
        rt->CreateSolidColorBrush(gc, glowBr.put());
        if (glowBr && _eyeScaleY > 0.35f) {
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(ex - 1.3f, eyeY - 1.0f, ex + eyeW + 1.3f, eyeY + eyeH + 1.0f), 2.3f, 2.3f),
                glowBr.get());
        }
        if (eyeBr) {
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(ex, eyeY, ex + eyeW, eyeY + eyeH), 1.3f, 1.3f),
                eyeBr.get());
        }
    };
    drawPeekEye(midX - 4.5f, leftEyeCol, leftGlowCol);
    drawPeekEye(midX + 1.9f, rightEyeCol, rightGlowCol);
}

void NotchWindow::RenderCollapsedContent(ID2D1DCRenderTarget* rt, float ox, float oy, float w, float h, float alpha, uint32_t accentArgb) {
    winrt::com_ptr<ID2D1SolidColorBrush> whiteBrush, mutedBrush, accentBrush, glowSoftBrush, glowMidBrush;
    rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha), whiteBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(0.69f, 0.72f, 0.78f, alpha), mutedBrush.put());
    rt->CreateSolidColorBrush(ArgbToColorF(accentArgb, alpha), accentBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(0.47f, 0.75f, 1.0f, 0.22f * alpha), glowSoftBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(0.47f, 0.75f, 1.0f, 0.45f * alpha), glowMidBrush.put());

    int pendingTodos = 0;
    for (const auto& t : _todos) if (!t.isDone) ++pendingTodos;
    int unreadNotif = _settings.enableNotificationsModule ? _notif.UnreadCount() : 0;
    bool showTodo = _settings.enableTodoModule && pendingTodos > 0;
    bool showTimer = _timerRunning || _timerFinished;

    if (ShouldShowMediaInCollapsedPill()) {
        // 1:1 with MainWindow.xaml MiniStatusPanel + simultaneous Timer & Notification badges
        float artSize = std::min(17.0f, std::max(12.0f, h - 10.0f));
        float artX = ox + 10.0f;
        float artY = oy + (h - artSize) * 0.5f;
        auto artBmp = EnsureMediaArtBitmap();
        if (artBmp) {
            DrawRoundedBitmap(rt, artBmp.get(), artX, artY, artSize, artSize, 4.5f, alpha);
        } else {
            winrt::com_ptr<ID2D1SolidColorBrush> artBg;
            rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.13f * alpha), artBg.put());
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(artX, artY, artX + artSize, artY + artSize), 4.5f, 4.5f), artBg.get());
            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::TabMusic, artX + 3.5f, artY + 3.5f, artSize - 7.0f,
                           D2D1::ColorF(1, 1, 1, 0.8f * alpha), false, 1.2f);
        }
        if (unreadNotif > 0) {
            winrt::com_ptr<ID2D1SolidColorBrush> blkBr, blueDotBr;
            rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, alpha), blkBr.put());
            rt->CreateSolidColorBrush(D2D1::ColorF(0.38f, 0.65f, 0.98f, alpha), blueDotBr.put());
            float dx = artX + artSize - 1.0f;
            float dy = artY + 1.0f;
            if (blkBr) rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy), 3.3f, 3.3f), blkBr.get());
            if (blueDotBr) rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy), 2.2f, 2.2f), blueDotBr.get());
        }

        // Right Timer countdown badge (when active concurrently with music) + 5-bar waveform
        float rightEdge = ox + w - 10.0f;
        if (showTimer) {
            double dispRem = _timerRunning ? std::ceil(std::max(0.0, _timerRemainingSec) - 0.02) : _timerRemainingSec;
            std::wstring rem = _timerModeStopwatch ? FormatSecondsClock(_stopwatchElapsedSec) : FormatSecondsClock(dispRem);
            float timerW = std::max(34.0f, static_cast<float>(rem.size()) * 6.0f + 4.0f);
            winrt::com_ptr<ID2D1SolidColorBrush> tFg;
            rt->CreateSolidColorBrush(_timerFinished ? D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha) : ArgbToColorF(accentArgb, alpha), tFg.put());
            if (_smallRightFmt && tFg) {
                rt->DrawTextW(rem.c_str(), static_cast<UINT32>(rem.size()), _smallRightFmt.get(),
                    D2D1::RectF(rightEdge - timerW, oy, rightEdge, oy + h), tFg.get());
            }
            rightEdge -= (timerW + 5.0f);
        }

        float eqW = 16.0f;
        float eqX = rightEdge - eqW;
        float eqMidY = oy + h * 0.5f;
        static const float kBaseH[5] = { 5.0f, 9.0f, 4.0f, 8.0f, 6.0f };
        for (int i = 0; i < 5; ++i) {
            float barH = _mediaState.isPlaying
                ? (3.5f + 7.5f * (0.5f + 0.5f * std::sin((_eqTick * 0.65f) + i * 1.35f)))
                : kBaseH[i] * 0.55f;
            float bx = eqX + i * 3.4f;
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(bx, eqMidY - barH * 0.5f, bx + 2.0f, eqMidY + barH * 0.5f), 1.0f, 1.0f),
                _mediaState.isPlaying ? whiteBrush.get() : mutedBrush.get());
        }

        // Active synced lyric or track title centered cleanly between art and right controls
        bool isSyncedLyric = false;
        std::string displayStr = GetCollapsedMediaBannerText(isSyncedLyric);
        std::wstring wTitle = Utf8ToWide(displayStr);
        IDWriteTextFormat* bannerFmt = _collapsedLyricFmt ? _collapsedLyricFmt.get() : _titleFmt.get();
        if (bannerFmt) {
            winrt::com_ptr<ID2D1SolidColorBrush> lyricCol;
            if (isSyncedLyric) {
                rt->CreateSolidColorBrush(D2D1::ColorF(0.84f, 0.94f, 1.0f, alpha), lyricCol.put());
            }
            rt->DrawTextW(wTitle.c_str(), static_cast<UINT32>(wTitle.size()), bannerFmt,
                D2D1::RectF(artX + artSize + 6.0f, oy + 1.0f, eqX - 6.0f, oy + h - 1.0f),
                (isSyncedLyric && lyricCol) ? lyricCol.get() : whiteBrush.get());
        }
        return;
    }

    // Timer / Stopwatch Live Activity Collapsed Mode (full capsule dedicated to timer, NO mascot eyes)
    if (showTimer) {
        D2D1_COLOR_F ringTrackCol = _timerFinished
            ? D2D1::ColorF(0.55f, 0.16f, 0.18f, alpha)
            : D2D1::ColorF(0x1E / 255.0f, 0x4B / 255.0f, 0x5F / 255.0f, alpha);
        D2D1_COLOR_F ringArcCol = _timerFinished
            ? D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha)
            : D2D1::ColorF(0x22 / 255.0f, 0xD3 / 255.0f, 0xEE / 255.0f, alpha);
        D2D1_COLOR_F labelCol = _timerFinished
            ? D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha)
            : D2D1::ColorF(0.76f, 0.80f, 0.87f, alpha);

        // Left: Mini Circular Progress Ring (14x14) + centered core dot
        float rCx = ox + 17.5f;
        float rCy = oy + h * 0.5f;
        float ringR = 6.2f;
        float pct = _timerFinished ? 1.0f : (_timerModeStopwatch
            ? static_cast<float>(std::clamp(std::fmod(_stopwatchElapsedSec, 60.0) / 60.0, 0.02, 1.0))
            : (_timerPresetSec > 0 ? static_cast<float>(std::clamp(_timerRemainingSec / _timerPresetSec, 0.0, 1.0)) : 0.0f));

        winrt::com_ptr<ID2D1SolidColorBrush> trBr, arcBr, lblBr, numBr, badgeBr;
        rt->CreateSolidColorBrush(ringTrackCol, trBr.put());
        rt->CreateSolidColorBrush(ringArcCol, arcBr.put());
        rt->CreateSolidColorBrush(labelCol, lblBr.put());
        rt->CreateSolidColorBrush(_timerFinished ? D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha) : D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha), numBr.put());
        rt->CreateSolidColorBrush(D2D1::ColorF(0x22 / 255.0f, 0xD3 / 255.0f, 0xEE / 255.0f, 0.88f * alpha), badgeBr.put());

        if (trBr) rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rCx, rCy), ringR, ringR), trBr.get(), 1.9f);
        if (pct > 0.01f && arcBr) {
            winrt::com_ptr<ID2D1PathGeometry> arcGeom;
            if (_d2d.BuildArcGeometry(rCx, rCy, ringR, -90.0f, std::min(359.7f, pct * 359.8f), arcGeom) && arcGeom) {
                DrawRoundStrokedGeometry(rt, _d2d.Factory(), arcGeom.get(), arcBr.get(), 1.9f);
            }
        }
        if (arcBr) rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rCx, rCy), 1.9f, 1.9f), arcBr.get());

        // Left-Center: Mode / Preset / Lap tag
        std::wstring modeTag;
        if (_timerFinished) {
            modeTag = L"Selesai!";
        } else if (_timerModeStopwatch) {
            if (_stopwatchLaps.empty()) {
                modeTag = L"Stopwatch";
            } else {
                wchar_t buf[32]{};
                std::swprintf(buf, 32, L"Lap #%zu", _stopwatchLaps.size());
                modeTag = buf;
            }
        } else {
            if (_timerPresetSec == 1500) modeTag = L"Fokus";
            else if (_timerPresetSec == 300) modeTag = L"Break";
            else if (_timerPresetSec == 900) modeTag = L"Long";
            else modeTag = L"Timer";
        }

        // Right: Crisp large tabular readout
        double dispRem = _timerRunning ? std::ceil(std::max(0.0, _timerRemainingSec) - 0.02) : _timerRemainingSec;
        std::wstring timeText = _timerModeStopwatch
            ? FormatStopwatchTenths(_stopwatchElapsedSec)
            : FormatClockPadded(dispRem);

        float textLeft = rCx + ringR + 7.0f;
        float numMaxW = _timerModeStopwatch ? (_stopwatchElapsedSec >= 3600.0 ? 86.0f : 72.0f) : ((dispRem >= 3600.0 || _timerPresetSec >= 3600) ? 74.0f : 56.0f);
        float numLeft = ox + w - 12.0f - numMaxW;

        if (_smallLeftFmt && lblBr && numLeft > textLeft + 18.0f) {
            rt->DrawTextW(modeTag.c_str(), static_cast<UINT32>(modeTag.size()), _smallLeftFmt.get(),
                D2D1::RectF(textLeft, oy + 0.5f, numLeft - 4.0f, oy + h - 0.5f),
                (_timerModeStopwatch && !_stopwatchLaps.empty() && badgeBr) ? badgeBr.get() : lblBr.get());
        }
        IDWriteTextFormat* numFmt = _collapsedTimerNumFmt ? _collapsedTimerNumFmt.get() : _smallRightFmt.get();
        if (numFmt && numBr) {
            rt->DrawTextW(timeText.c_str(), static_cast<UINT32>(timeText.size()), numFmt,
                D2D1::RectF(numLeft, oy, ox + w - 12.0f, oy + h), numBr.get());
        }

        // Subtle bottom hairline progress track inside the capsule
        float barMargin = 18.0f;
        if (w > barMargin * 2.0f + 24.0f) {
            float bx0 = ox + barMargin;
            float bw = w - barMargin * 2.0f;
            float by = oy + h - 2.6f;
            winrt::com_ptr<ID2D1SolidColorBrush> barTrackBr;
            rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f * alpha), barTrackBr.put());
            if (barTrackBr) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx0, by, bx0 + bw, by + 1.3f), 0.65f, 0.65f), barTrackBr.get());
            if (pct > 0.01f && arcBr) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx0, by, bx0 + bw * pct, by + 1.3f), 0.65f, 0.65f), arcBr.get());
            }
        }
        return;
    }

    // Idle mode: Centered Plain Mascot Eyes ONLY (no pill boxes!)
    // White idle | Blue = Notification | Green = To-Do | Left Green + Right Blue = Both
    bool hasNotif = unreadNotif > 0;
    D2D1_COLOR_F greenEye = D2D1::ColorF(0x34 / 255.0f, 0xD3 / 255.0f, 0x99 / 255.0f, alpha);
    D2D1_COLOR_F blueEye  = D2D1::ColorF(0x60 / 255.0f, 0xA5 / 255.0f, 0xFA / 255.0f, alpha);
    D2D1_COLOR_F whiteEye = D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha);

    D2D1_COLOR_F leftCol  = showTodo ? greenEye : (hasNotif ? blueEye : whiteEye);
    D2D1_COLOR_F rightCol = hasNotif ? blueEye  : (showTodo ? greenEye : whiteEye);

    auto glowFor = [&](const D2D1_COLOR_F& ec, float ga) {
        bool isColored = showTodo || hasNotif;
        return isColored
            ? D2D1::ColorF(ec.r, ec.g, ec.b, ga * alpha)
            : D2D1::ColorF(0.47f, 0.75f, 1.0f, ga * alpha);
    };

    float eyeW = 4.2f;
    float eyeH = std::max(0.8f, 7.5f * _eyeScaleY);
    float eyeY = oy + (h - eyeH) * 0.5f;
    float midX = ox + w * 0.5f + _eyeShiftX;

    auto drawColoredEye = [&](float ex, const D2D1_COLOR_F& ec) {
        winrt::com_ptr<ID2D1SolidColorBrush> eBr, gSoft, gMid;
        rt->CreateSolidColorBrush(ec, eBr.put());
        rt->CreateSolidColorBrush(glowFor(ec, (showTodo || hasNotif) ? 0.28f : 0.22f), gSoft.put());
        rt->CreateSolidColorBrush(glowFor(ec, (showTodo || hasNotif) ? 0.52f : 0.45f), gMid.put());
        if (gSoft && gMid && _eyeScaleY > 0.35f) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ex - 2.2f, eyeY - 2.2f, ex + eyeW + 2.2f, eyeY + eyeH + 2.2f), 4.0f, 4.0f), gSoft.get());
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ex - 1.0f, eyeY - 1.0f, ex + eyeW + 1.0f, eyeY + eyeH + 1.0f), 3.0f, 3.0f), gMid.get());
        }
        if (eBr) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ex, eyeY, ex + eyeW, eyeY + eyeH), 2.1f, 2.1f), eBr.get());
    };
    drawColoredEye(midX - 6.1f, leftCol);
    drawColoredEye(midX + 1.9f, rightCol);
}

void NotchWindow::RenderNotificationPeek(ID2D1DCRenderTarget* rt, float ox, float oy, float w, float h, float alpha, uint32_t) {
    D2D1_COLOR_F badgeFg = ResolveNotifBadgeColor(_peekNotif.appName, alpha);
    D2D1_COLOR_F badgeBg = D2D1::ColorF(badgeFg.r, badgeFg.g, badgeFg.b, 0.16f * alpha);

    winrt::com_ptr<ID2D1SolidColorBrush> whiteBrush, mutedBrush, iconBgBrush, closeBgBrush;
    rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha), whiteBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(0.58f, 0.64f, 0.72f, alpha), mutedBrush.put());
    rt->CreateSolidColorBrush(badgeBg, iconBgBrush.put());

    PushHit(_hits, ox, oy, w, h, "notif_peek_open");

    float bx = ox + 14.0f;
    float by = oy + (h - 26.0f) * 0.5f;
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, by, bx + 26.0f, by + 26.0f), 7.0f, 7.0f), iconBgBrush.get());
    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::TabNotifications, bx + 6.5f, by + 6.5f, 13.0f, badgeFg, false, 1.35f);

    float tx = bx + 36.0f;
    float tw = w - 82.0f;
    std::wstring headline = Utf8ToWide(_peekNotif.appName + "  \xE2\x80\xA2  " + _peekNotif.title);
    std::wstring body = Utf8ToWide(_peekNotif.body.empty() ? _peekNotif.timeText : _peekNotif.body);
    if (_smallBoldLeftFmt && _smallLeftFmt) {
        rt->DrawTextW(headline.c_str(), static_cast<UINT32>(headline.size()), _smallBoldLeftFmt.get(),
            D2D1::RectF(tx, oy + 9.0f, tx + tw, oy + 26.0f), whiteBrush.get());
        rt->DrawTextW(body.c_str(), static_cast<UINT32>(body.size()), _smallLeftFmt.get(),
            D2D1::RectF(tx, oy + 26.0f, tx + tw, oy + h - 8.0f), mutedBrush.get());
    }

    float dx = ox + w - 29.0f;
    float dy = oy + (h - 19.0f) * 0.5f;
    bool closeHov = IsPointInRect(_hoverDipX, _hoverDipY, dx - 2, dy - 2, 23, 23);
    rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (closeHov ? 0.16f : 0.08f) * alpha), closeBgBrush.put());
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(dx, dy, dx + 19.0f, dy + 19.0f), 9.5f, 9.5f), closeBgBrush.get());
    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::CloseX, dx + 5.0f, dy + 5.0f, 9.0f,
                   D2D1::ColorF(0.85f, 0.88f, 0.94f, alpha), false, 1.35f);
    PushHit(_hits, dx - 2.0f, dy - 2.0f, 23.0f, 23.0f, "notif_peek_dismiss", _peekNotif.id);
}

void NotchWindow::RenderSystemOsdPeek(ID2D1DCRenderTarget* rt, float ox, float oy, float w, float h, float alpha, uint32_t accentArgb) {
    winrt::com_ptr<ID2D1SolidColorBrush> whiteBrush, valBrush, iconBgBrush, trackBrush, activeBrush;
    D2D1_COLOR_F acCol = ArgbToColorF(accentArgb, alpha);
    rt->CreateSolidColorBrush(D2D1::ColorF(0.95f, 0.96f, 0.98f, alpha), whiteBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(0.58f, 0.77f, 0.99f, alpha), valBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(acCol.r, acCol.g, acCol.b, 0.16f * alpha), iconBgBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.15f * alpha), trackBrush.put());
    rt->CreateSolidColorBrush(_activeOsd.isMuted ? D2D1::ColorF(0.94f, 0.27f, 0.27f, alpha) : acCol, activeBrush.put());

    VectorIconId iconId = VectorIconId::SpeakerOn;
    if (_activeOsd.kind == SystemOsdKind::Volume) iconId = _activeOsd.isMuted ? VectorIconId::SpeakerOff : VectorIconId::SpeakerOn;
    else if (_activeOsd.kind == SystemOsdKind::Brightness) iconId = VectorIconId::BrightnessSun;
    else if (_activeOsd.kind == SystemOsdKind::KeyLock) iconId = VectorIconId::KeyLock;
    else if (_activeOsd.kind == SystemOsdKind::Power) iconId = VectorIconId::PowerBolt;

    float ix = ox + 13.0f;
    float iy = oy + (h - 26.0f) * 0.5f;
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ix, iy, ix + 26.0f, iy + 26.0f), 7.0f, 7.0f), iconBgBrush.get());
    DrawVectorIcon(rt, _d2d.Factory(), iconId, ix + 6.5f, iy + 6.5f, 13.0f,
                   _activeOsd.isMuted ? D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha) : D2D1::ColorF(0.58f, 0.77f, 0.99f, alpha),
                   _activeOsd.kind == SystemOsdKind::Power, 1.35f);
    if (_activeOsd.kind == SystemOsdKind::Volume) {
        PushHit(_hits, ix - 2.0f, iy - 2.0f, 30.0f, 30.0f, "osd_toggle_mute");
    }

    float rx = ix + 36.0f;
    float rw = w - 62.0f;
    std::wstring lbl = Utf8ToWide(_activeOsd.label);
    std::wstring val = Utf8ToWide(_activeOsd.valueText);

    if (_activeOsd.isInteractiveSlider) {
        if (_smallBoldLeftFmt && _smallRightFmt) {
            rt->DrawTextW(lbl.c_str(), static_cast<UINT32>(lbl.size()), _smallBoldLeftFmt.get(),
                D2D1::RectF(rx, oy + 7.0f, rx + rw - 48.0f, oy + 23.0f), whiteBrush.get());
            rt->DrawTextW(val.c_str(), static_cast<UINT32>(val.size()), _smallRightFmt.get(),
                D2D1::RectF(rx + rw - 54.0f, oy + 7.0f, rx + rw, oy + 23.0f), valBrush.get());
        }
        float sy = oy + 29.0f;
        float barH = 5.0f;
        float ratio = std::clamp(_activeOsd.percent / 100.0f, 0.0f, 1.0f);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(rx, sy, rx + rw, sy + barH), 2.5f, 2.5f), trackBrush.get());
        if (ratio > 0.005f) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(rx, sy, rx + rw * ratio, sy + barH), 2.5f, 2.5f), activeBrush.get());
        }
        PushHit(_hits, rx - 4.0f, sy - 8.0f, rw + 8.0f, 20.0f, "osd_slider");
    } else {
        if (_smallBoldLeftFmt && _smallRightFmt) {
            rt->DrawTextW(lbl.c_str(), static_cast<UINT32>(lbl.size()), _smallBoldLeftFmt.get(),
                D2D1::RectF(rx, oy, rx + rw - 70.0f, oy + h), whiteBrush.get());
            rt->DrawTextW(val.c_str(), static_cast<UINT32>(val.size()), _smallRightFmt.get(),
                D2D1::RectF(rx + rw - 74.0f, oy, rx + rw, oy + h), valBrush.get());
        }
    }
}

void NotchWindow::RenderExpandedTabContent(ID2D1DCRenderTarget* rt, float ox, float oy, float w, float h, float alpha, uint32_t accentArgb) {
    winrt::com_ptr<ID2D1SolidColorBrush> whiteBrush, mutedBrush, dimBrush, accentBrush, greenBrush, redBrush, amberBrush, trackBrush, hoverBrush;
    D2D1_COLOR_F acCol = ArgbToColorF(accentArgb, alpha);
    rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha), whiteBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(0.62f, 0.66f, 0.74f, alpha), mutedBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f * alpha), dimBrush.put());
    rt->CreateSolidColorBrush(acCol, accentBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(0.20f, 0.83f, 0.60f, alpha), greenBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha), redBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(0.96f, 0.62f, 0.04f, alpha), amberBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.13f * alpha), trackBrush.put());
    rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f * alpha), hoverBrush.put());

    // Circular < and > buttons (1:1 MainWindow.xaml NusaNavArrowButtonStyle + Screenshots 4-12)
    float midY = oy + (h - 22.0f) * 0.5f;
    float prevX = ox + 10.0f;
    bool prevHov = IsPointInRect(_hoverDipX, _hoverDipY, prevX, midY, 22.0f, 22.0f);
    {
        winrt::com_ptr<ID2D1SolidColorBrush> cBg;
        rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (prevHov ? 0.22f : 0.11f) * alpha), cBg.put());
        if (cBg) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(prevX, midY, prevX + 22, midY + 22), 11.0f, 11.0f), cBg.get());
    }
    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::ChevronLeft, prevX + 5.0f, midY + 5.0f, 12.0f,
                   D2D1::ColorF(1, 1, 1, (prevHov ? 1.0f : 0.88f) * alpha), false, 1.8f);
    PushHit(_hits, prevX, midY, 22.0f, 22.0f, "prev_tab");

    float nextX = ox + w - 32.0f;
    bool nextHov = IsPointInRect(_hoverDipX, _hoverDipY, nextX, midY, 22.0f, 22.0f);
    {
        winrt::com_ptr<ID2D1SolidColorBrush> cBg;
        rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (nextHov ? 0.22f : 0.11f) * alpha), cBg.put());
        if (cBg) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(nextX, midY, nextX + 22, midY + 22), 11.0f, 11.0f), cBg.get());
    }
    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::ChevronRight, nextX + 5.0f, midY + 5.0f, 12.0f,
                   D2D1::ColorF(1, 1, 1, (nextHov ? 1.0f : 0.88f) * alpha), false, 1.8f);
    PushHit(_hits, nextX, midY, 22.0f, 22.0f, "next_tab");

    // Top-Right Circular Discreet Pin Button
    float pinX = ox + w - 31.0f;
    float pinY = oy + 6.0f;
    bool pinHov = IsPointInRect(_hoverDipX, _hoverDipY, pinX, pinY, 20.0f, 18.0f);
    {
        winrt::com_ptr<ID2D1SolidColorBrush> pBg;
        rt->CreateSolidColorBrush(_isPinned ? D2D1::ColorF(acCol.r, acCol.g, acCol.b, 0.24f * alpha)
                                            : D2D1::ColorF(1.0f, 1.0f, 1.0f, (pinHov ? 0.16f : 0.08f) * alpha), pBg.put());
        if (pBg) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pinX, pinY, pinX + 20, pinY + 18), 9.0f, 9.0f), pBg.get());
    }
    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::Pin, pinX + 5.0f, pinY + 4.0f, 10.0f,
                   _isPinned ? acCol : D2D1::ColorF(0.80f, 0.84f, 0.89f, alpha), _isPinned, 1.25f);
    PushHit(_hits, pinX - 2, pinY - 2, 24, 22, "toggle_pin");

    // Spacious Centered ModuleHost matching MainWindow.xaml Margin="38, 8, 38, 24"
    float cx = ox + 38.0f;
    float cy = oy + 8.0f;
    float cw = std::max(100.0f, w - 76.0f);
    float ch = std::max(40.0f, h - 34.0f);
    const std::string& activeKey = CurrentTabKey();

    rt->PushAxisAlignedClip(D2D1::RectF(cx - 2.0f, cy - 2.0f, cx + cw + 2.0f, cy + ch + 2.0f), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    // =========================================================================
    // 1. TAB MUSIC & LYRICS (OverviewView.xaml 1:1 — Frameless Lyrics Drawer)
    // =========================================================================
    if (activeKey == "TabMusic") {
        const std::string& style = _settings.musicViewStyle;
        bool showLyricsCol = ShouldShowMusicLyricsPanel();
        bool isSplitLyrics = showLyricsCol && (style != "CompactStrip");
        float leftW = isSplitLyrics ? (cw * 0.465f) : cw;

        if (!_mediaState.hasSession) {
            float vy = cy + (ch - 50.0f) * 0.5f;
            float ax = cx + 10.0f;
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ax, vy, ax + 46, vy + 46), 9, 9), trackBrush.get());
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(ax + 23, vy + 23), 16, 16), trackBrush.get(), 1.0f);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ax + 23, vy + 23), 6, 6), accentBrush.get());
            if (_smallBoldLeftFmt && _smallLeftFmt) {
                rt->DrawTextW(L"Tidak ada media", 15, _smallBoldLeftFmt.get(), D2D1::RectF(ax + 56, vy + 7, cx + cw - 4, vy + 25), whiteBrush.get());
                rt->DrawTextW(L"Putar musik dari Spotify, YouTube, atau Browser", 46, _smallLeftFmt.get(), D2D1::RectF(ax + 56, vy + 24, cx + cw - 4, vy + 44), mutedBrush.get());
            }
        } else {
            double posSec = _mediaState.GetEstimatedPositionSec();
            double durSec = std::max(0.0, _mediaState.durationSec);
            float artSize = (style == "CompactStrip") ? 36.0f : (style == "PlayerFocus" ? 50.0f : 44.0f);
            float blockY = cy + std::max(0.0f, (ch - (artSize + 44.0f)) * 0.5f);

            // Album Art with concentric Vinyl fallback
            auto artBmp = EnsureMediaArtBitmap();
            if (artBmp) {
                DrawRoundedBitmap(rt, artBmp.get(), cx, blockY, artSize, artSize, 9.0f, alpha);
            } else {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, blockY, cx + artSize, blockY + artSize), 9, 9), trackBrush.get());
                float vcx = cx + artSize * 0.5f;
                float vcy = blockY + artSize * 0.5f;
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(vcx, vcy), artSize * 0.36f, artSize * 0.36f), trackBrush.get(), 1.0f);
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(vcx, vcy), artSize * 0.22f, artSize * 0.22f), trackBrush.get(), 1.0f);
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(vcx, vcy), 6.0f, 6.0f), accentBrush.get());
                DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::TabMusic, vcx - 4.0f, vcy - 4.0f, 8.0f, D2D1::ColorF(1, 1, 1, alpha), false, 1.2f);
            }

            // Title & Artist
            float tx = cx + artSize + 9.0f;
            float tw = std::max(40.0f, leftW - artSize - 11.0f);
            std::wstring title = Utf8ToWide(_mediaState.title);
            std::wstring artist = Utf8ToWide(_mediaState.artist.empty() ? _mediaState.sourceAppId : _mediaState.artist);
            if (_smallBoldLeftFmt) {
                rt->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), _smallBoldLeftFmt.get(),
                    D2D1::RectF(tx, blockY + 4.0f, tx + tw, blockY + 23.0f), whiteBrush.get());
            }
            if (_smallLeftFmt && !artist.empty()) {
                rt->DrawTextW(artist.c_str(), static_cast<UINT32>(artist.size()), _smallLeftFmt.get(),
                    D2D1::RectF(tx, blockY + 23.0f, tx + tw, blockY + 39.0f), mutedBrush.get());
            }

            // Scrubber Bar row
            float scrY = blockY + artSize + 7.0f;
            float barX = cx + 28.0f;
            float barW = std::max(30.0f, leftW - 58.0f);
            if (_microFmt) {
                std::wstring tPos = FormatSecondsClock(posSec);
                std::wstring tDur = FormatSecondsClock(durSec);
                rt->DrawTextW(tPos.c_str(), static_cast<UINT32>(tPos.size()), _microFmt.get(), D2D1::RectF(cx, scrY - 4, barX - 4, scrY + 8), mutedBrush.get());
                rt->DrawTextW(tDur.c_str(), static_cast<UINT32>(tDur.size()), _microFmt.get(), D2D1::RectF(barX + barW + 4, scrY - 4, leftW + cx, scrY + 8), mutedBrush.get());
            }
            float pct = (durSec > 0.5) ? std::clamp(static_cast<float>(posSec / durSec), 0.0f, 1.0f) : 0.0f;
            bool barHov = IsPointInRect(_hoverDipX, _hoverDipY, barX - 2, scrY - 6, barW + 4, 15);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(barX, scrY, barX + barW, scrY + 3.0f), 1.5f, 1.5f), trackBrush.get());
            if (pct > 0.005f) {
                float fillEnd = barX + barW * pct;
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(barX, scrY, fillEnd, scrY + 3.0f), 1.5f, 1.5f), whiteBrush.get());
                if (barHov || _draggingSliderAction == "music_seek") {
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fillEnd, scrY + 1.5f), 4.0f, 4.0f), whiteBrush.get());
                }
            }
            PushHit(_hits, barX - 2, scrY - 6, barW + 4, 15, "music_seek");

            // Transport controls row + left circular Lyrics Toggle Bubble
            float ctrlY = scrY + 8.0f;
            {
                bool lyrHov = IsPointInRect(_hoverDipX, _hoverDipY, cx, ctrlY + 1, 22, 22);
                if (showLyricsCol || lyrHov) {
                    winrt::com_ptr<ID2D1SolidColorBrush> lbg;
                    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, (lyrHov ? 0.16f : 0.09f) * alpha), lbg.put());
                    if (lbg) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, ctrlY + 1, cx + 22, ctrlY + 23), 11, 11), lbg.get());
                }
                DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::LyricsBubble, cx + 3.5f, ctrlY + 5.0f, 15.0f,
                               D2D1::ColorF(1, 1, 1, (showLyricsCol ? 0.96f : 0.55f) * alpha), showLyricsCol, 1.25f);
                if (!_lyricsResult.lines.empty()) {
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 18.5f, ctrlY + 4.5f), 2.3f, 2.3f), accentBrush.get());
                }
                PushHit(_hits, cx, ctrlY, 22, 24, "music_toggle_lyrics");
            }

            float ctrlCx = cx + leftW * 0.5f;
            bool pHov = IsPointInRect(_hoverDipX, _hoverDipY, ctrlCx - 42, ctrlY, 22, 22);
            bool plHov = IsPointInRect(_hoverDipX, _hoverDipY, ctrlCx - 13, ctrlY - 2, 26, 26);
            bool nHov = IsPointInRect(_hoverDipX, _hoverDipY, ctrlCx + 20, ctrlY, 22, 22);

            if (pHov) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ctrlCx - 42, ctrlY, ctrlCx - 20, ctrlY + 22), 11, 11), hoverBrush.get());
            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::MediaPrev, ctrlCx - 37.5f, ctrlY + 4.5f, 13.0f, D2D1::ColorF(1, 1, 1, alpha), true);
            PushHit(_hits, ctrlCx - 42, ctrlY, 22, 22, "music_prev");

            // Crisp pure white circular Play/Pause with jet-black glyph
            winrt::com_ptr<ID2D1SolidColorBrush> circleBg;
            rt->CreateSolidColorBrush(D2D1::ColorF(plHov ? 0.92f : 1.0f, plHov ? 0.92f : 1.0f, plHov ? 0.92f : 1.0f, alpha), circleBg.put());
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ctrlCx, ctrlY + 11.0f), 13.0f, 13.0f), circleBg.get());
            DrawVectorIcon(rt, _d2d.Factory(), _mediaState.isPlaying ? VectorIconId::MediaPause : VectorIconId::MediaPlay,
                           ctrlCx - 5.5f, ctrlY + 5.5f, 11.0f, D2D1::ColorF(0, 0, 0, alpha), true);
            PushHit(_hits, ctrlCx - 13, ctrlY - 2, 26, 26, "music_playpause");

            if (nHov) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ctrlCx + 20, ctrlY, ctrlCx + 42, ctrlY + 22), 11, 11), hoverBrush.get());
            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::MediaNext, ctrlCx + 24.5f, ctrlY + 4.5f, 13.0f, D2D1::ColorF(1, 1, 1, alpha), true);
            PushHit(_hits, ctrlCx + 20, ctrlY, 22, 22, "music_next");

            // Mini Equalizer only when right Split Lyrics column is closed
            if (!isSplitLyrics && style != "CompactStrip" && _mediaState.isPlaying) {
                float meqX = cx + leftW - 18.0f;
                float meqMidY = ctrlY + 11.0f;
                if (meqX > ctrlCx + 44.0f) {
                    for (int b = 0; b < 4; ++b) {
                        float bh = 3.5f + 7.5f * (0.5f + 0.5f * std::sin((_eqTick * 0.7f) + b * 1.4f));
                        float bx = meqX + b * 3.6f;
                        rt->FillRoundedRectangle(
                            D2D1::RoundedRect(D2D1::RectF(bx, meqMidY - bh * 0.5f, bx + 1.8f, meqMidY + bh * 0.5f), 0.9f, 0.9f),
                            whiteBrush.get());
                    }
                }
            }

            // Crisp 1px vertical divider matching OverviewView.xaml L230 (#1FFFFFFF, height 84)
            if (isSplitLyrics) {
                float divTop = cy + std::max(4.0f, (ch - 84.0f) * 0.5f);
                rt->FillRectangle(D2D1::RectF(cx + leftW + 5.0f, divTop, cx + leftW + 6.0f, divTop + std::min(84.0f, ch - 8.0f)), trackBrush.get());
            }

            // FRAMELESS Lyrics Drawer (only when lyrics exist OR user pressed Show Lyrics; no source badge or status clutter)
            if (showLyricsCol) {
                float lx = isSplitLyrics ? (cx + leftW + 12.0f) : cx;
                float ly = isSplitLyrics ? (cy + 1.0f) : (ctrlY + 26.0f);
                float lw = isSplitLyrics ? (cw - leftW - 12.0f) : cw;
                float lh = std::max(16.0f, (cy + ch) - ly);
                if (lw > 32.0f && lh >= 16.0f) {
                    if (!isSplitLyrics) {
                        FillGlassCard(rt, lx, ly, lw, lh, 8.0f, false, alpha);
                        if (_lyricsResult.isLoading && _subFmt) {
                            rt->DrawTextW(L"Mencari lirik...", 16, _subFmt.get(), D2D1::RectF(lx + 8, ly, lx + lw - 8, ly + lh), mutedBrush.get());
                        } else if (_lyricsResult.lines.empty() && _subFmt) {
                            rt->DrawTextW(_lyricsResult.notFound ? L"Lirik tidak tersedia" : L"Menunggu lirik...", 19, _subFmt.get(),
                                D2D1::RectF(lx + 8, ly, lx + lw - 8, ly + lh), mutedBrush.get());
                        } else {
                            int actIdx = _lyricsResult.isSynced ? LyricsService::FindActiveLineIndex(_lyricsResult.lines, posSec) : 0;
                            int showIdx = std::clamp(actIdx, 0, static_cast<int>(_lyricsResult.lines.size()) - 1);
                            std::wstring txt = Utf8ToWide(_lyricsResult.lines[showIdx].text);
                            if (_smallBoldLeftFmt) {
                                rt->DrawTextW(txt.c_str(), static_cast<UINT32>(txt.size()), _smallBoldLeftFmt.get(),
                                    D2D1::RectF(lx + 8, ly, lx + lw - 8, ly + lh), whiteBrush.get());
                            }
                        }
                    } else {
                        PushHit(_hits, lx, cy, lw, ch, "lyrics_panel_hover");
                        bool panelHovered = IsPointInRect(_hoverDipX, _hoverDipY, lx, cy, lw, ch);
                        float bodyY = ly + 2.0f;
                        float bodyH = std::max(16.0f, lh - 2.0f);

                        if (_lyricsResult.isLoading && _subFmt) {
                            rt->DrawTextW(L"Mencari lirik lagu...", 21, _subFmt.get(), D2D1::RectF(lx, bodyY, lx + lw, bodyY + bodyH), mutedBrush.get());
                        } else if (_lyricsResult.lines.empty() && _subFmt) {
                            rt->DrawTextW(_lyricsResult.notFound ? L"Lirik tidak ditemukan." : L"Putar lagu untuk melihat lirik.",
                                          _lyricsResult.notFound ? 22 : 30, _subFmt.get(),
                                          D2D1::RectF(lx, bodyY, lx + lw, bodyY + bodyH), mutedBrush.get());
                            float retX = lx + lw - 20.0f;
                            float retY = ly;
                            bool retHov = IsPointInRect(_hoverDipX, _hoverDipY, retX, retY, 18, 17);
                            FillSoftPill(rt, retX, retY, 18, 17, 8.5f, retHov, alpha);
                            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::RefreshSpin, retX + 4.0f, retY + 3.5f, 10.0f,
                                           D2D1::ColorF(0.84f, 0.88f, 0.94f, (retHov ? 0.98f : 0.72f) * alpha), false, 1.25f);
                            PushHit(_hits, retX - 2, retY - 1, 22, 19, "music_retry_lyrics");
                        } else {
                            int actIdx = _lyricsResult.isSynced ? LyricsService::FindActiveLineIndex(_lyricsResult.lines, posSec) : 0;
                            float lineH = 19.5f;
                            float totalH = static_cast<float>(_lyricsResult.lines.size()) * lineH;
                            float maxScroll = std::max(0.0f, totalH - bodyH);
                            float targetScr = std::clamp((actIdx * lineH) - bodyH * 0.36f, 0.0f, maxScroll);
                            _lyricsScrollOffset = std::clamp(_lyricsScrollOffset, 0.0f, maxScroll);
                            float scr = _lyricsManualScroll ? _lyricsScrollOffset : targetScr;
                            int first = std::max(0, static_cast<int>(scr / lineH));
                            float y0 = bodyY - (scr - first * lineH);

                            rt->PushAxisAlignedClip(D2D1::RectF(lx - 1.0f, bodyY, lx + lw, bodyY + bodyH), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                            for (int i = first; i < static_cast<int>(_lyricsResult.lines.size()); ++i) {
                                float ry = y0 + (i - first) * lineH;
                                if (ry >= bodyY + bodyH) break;
                                bool isAct = !_lyricsResult.isSynced || (i == actIdx);
                                bool isHov = _lyricsResult.isSynced &&
                                             IsPointInRect(_hoverDipX, _hoverDipY, lx, std::max(bodyY, ry), lw - 4.0f, std::min(lineH, (bodyY + bodyH) - ry));

                                if (isHov) {
                                    FillGlassCard(rt, lx, ry + 0.5f, lw - 6.0f, lineH - 1.5f, 4.0f, true, alpha, true);
                                }

                                std::wstring ltxt = Utf8ToWide(_lyricsResult.lines[i].text);
                                if (ltxt.empty()) ltxt = L"\x266A";
                                IDWriteTextFormat* fmt = isAct
                                    ? (_lyricActiveFmt ? _lyricActiveFmt.get() : _smallBoldLeftFmt.get())
                                    : _smallLeftFmt.get();
                                winrt::com_ptr<ID2D1SolidColorBrush> lFg;
                                if (!isAct) {
                                    rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (isHov ? 0.85f : 0.44f) * alpha), lFg.put());
                                }
                                if (fmt) {
                                    float textRight = lx + lw - (isHov ? 42.0f : 6.0f);
                                    rt->DrawTextW(ltxt.c_str(), static_cast<UINT32>(ltxt.size()), fmt,
                                        D2D1::RectF(lx + 1.0f, ry, textRight, ry + lineH),
                                        isAct ? whiteBrush.get() : (lFg ? lFg.get() : dimBrush.get()));
                                }
                                if (isHov && _microFmt) {
                                    std::wstring ts = L"\x25B6 " + FormatSecondsClock(_lyricsResult.lines[i].timestampSec);
                                    rt->DrawTextW(ts.c_str(), static_cast<UINT32>(ts.size()), _microFmt.get(),
                                        D2D1::RectF(lx + lw - 41.0f, ry + 4.0f, lx + lw - 4.0f, ry + lineH), accentBrush.get());
                                }
                                if (_lyricsResult.isSynced) {
                                    float clipTop = std::max(bodyY, ry);
                                    float clipBot = std::min(bodyY + bodyH, ry + lineH);
                                    if (clipBot > clipTop + 2.0f) {
                                        PushHit(_hits, lx, clipTop, lw - 4.0f, clipBot - clipTop, "lyrics_seek_line", "", i);
                                    }
                                }
                            }
                            rt->PopAxisAlignedClip();
                            if (panelHovered) {
                                DrawSlimScrollbar(rt, lx + lw - 3.5f, bodyY + 2.0f, bodyH - 4.0f, scr, maxScroll, bodyH, alpha);
                                float retX = lx + lw - 21.0f;
                                float retY = ly;
                                bool retHov = IsPointInRect(_hoverDipX, _hoverDipY, retX, retY, 17, 16);
                                FillSoftPill(rt, retX, retY, 17, 16, 8.0f, retHov, alpha);
                                DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::RefreshSpin, retX + 3.5f, retY + 3.0f, 10.0f,
                                               D2D1::ColorF(0.85f, 0.90f, 0.96f, (retHov ? 0.98f : 0.72f) * alpha), false, 1.25f);
                                PushHit(_hits, retX - 2, retY - 1, 21, 18, "music_retry_lyrics");
                            }
                        }
                    }
                }
            }
        }
    }
    // =========================================================================
    // 2. TAB SYSTEM MONITOR (SystemStatsView.xaml 1:1 — Pure 4 Cards w/ Severity & Dots)
    // =========================================================================
    else if (activeKey == "TabSystem") {
        const std::string& sStyle = _settings.systemStatsViewStyle;
        if (sStyle == "CompactBars") {
            float bh = (ch - 14.0f) * 0.5f;
            float bw = cw;
            for (int r = 0; r < 2; ++r) {
                float ry = cy + 4.0f + r * (bh + 6.0f);
                bool isCpu = (r == 0);
                bool hov = IsPointInRect(_hoverDipX, _hoverDipY, cx, ry, bw, bh);
                FillGlassCard(rt, cx, ry, bw, bh, 11.0f, hov, alpha);
                wchar_t head[64]{};
                if (isCpu) swprintf_s(head, L"CPU  %.0f%%  (%.1f GHz)", _hwSnap.cpuPercent, _hwSnap.hasCpuClock ? _hwSnap.cpuClockGhz : 0.0);
                else swprintf_s(head, L"RAM  %.0f%%  (%.1f / %.1f G)", _hwSnap.ramPercent, _hwSnap.ramUsedGb, _hwSnap.ramTotalGb);
                if (_smallBoldLeftFmt) rt->DrawTextW(head, static_cast<UINT32>(wcslen(head)), _smallBoldLeftFmt.get(), D2D1::RectF(cx + 12, ry + 5, cx + bw - 12, ry + 22), whiteBrush.get());
                float pct = static_cast<float>(std::clamp(isCpu ? _hwSnap.cpuPercent : _hwSnap.ramPercent, 0.0, 100.0) / 100.0);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 12, ry + bh - 11, cx + bw - 12, ry + bh - 7), 2, 2), trackBrush.get());
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 12, ry + bh - 11, cx + 12 + (bw - 24) * pct, ry + bh - 7), 2, 2), isCpu ? accentBrush.get() : greenBrush.get());
            }
            PushHit(_hits, cx, cy, cw, ch, "sys_open_taskmgr");
        } else {
            // 4 Side-by-Side Columns: * | 6 | * | 6 | * | 6 | 1.15* (Screenshot 11)
            bool flat = (sStyle == "MinimalFlat");
            float gap = 6.0f;
            float unitW = (cw - gap * 3.0f) / 4.15f;
            float colWidths[4] = { unitW, unitW, unitW, unitW * 1.15f };
            float cardY = cy + 2.0f;
            float cardH = ch - 4.0f;

            auto resolveSeverity = [&](double pct, D2D1_COLOR_F normalCol, D2D1_COLOR_F& outTextCol) -> D2D1_COLOR_F {
                if (pct >= 90.0) {
                    outTextCol = D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha);
                    return D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha);
                }
                if (pct >= 75.0) {
                    outTextCol = D2D1::ColorF(0.98f, 0.75f, 0.14f, alpha);
                    return D2D1::ColorF(0.98f, 0.75f, 0.14f, alpha);
                }
                outTextCol = D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha);
                return normalCol;
            };

            std::vector<double> netSparkNorm = NormalizeNetSparkHistory(_netHistory);

            float curX = cx;
            for (int c = 0; c < 4; ++c) {
                float cwCol = colWidths[c];
                bool hov = IsPointInRect(_hoverDipX, _hoverDipY, curX, cardY, cwCol, cardH);
                FillGlassCard(rt, curX, cardY, cwCol, cardH, flat ? 8.0f : 11.0f, hov, alpha, flat);
                if (flat && c > 0) {
                    rt->FillRectangle(D2D1::RectF(curX - gap * 0.5f, cardY + 10, curX - gap * 0.5f + 1, cardY + cardH - 10), trackBrush.get());
                }

                if (c < 3) {
                    double pctVal = (c == 0) ? _hwSnap.cpuPercent : ((c == 1) ? _hwSnap.ramPercent : (_hwSnap.hasGpuPercent ? _hwSnap.gpuPercent : 0.0));
                    D2D1_COLOR_F baseCol = (c == 0) ? D2D1::ColorF(0.38f, 0.65f, 0.98f, alpha)
                                         : ((c == 1) ? D2D1::ColorF(0.20f, 0.83f, 0.60f, alpha)
                                                     : D2D1::ColorF(0.65f, 0.55f, 0.98f, alpha));
                    D2D1_COLOR_F numCol{};
                    D2D1_COLOR_F sevCol = resolveSeverity(pctVal, baseCol, numCol);

                    winrt::com_ptr<ID2D1SolidColorBrush> sevBrush, numBrush, hdrBrush;
                    rt->CreateSolidColorBrush(sevCol, sevBrush.put());
                    rt->CreateSolidColorBrush(numCol, numBrush.put());
                    rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.47f * alpha), hdrBrush.put());

                    const wchar_t* tag = (c == 0) ? L"CPU" : ((c == 1) ? L"RAM" : L"GPU");
                    if (_microFmt && hdrBrush) {
                        rt->DrawTextW(tag, static_cast<UINT32>(wcslen(tag)), _microFmt.get(),
                            D2D1::RectF(curX + 9, cardY + 6, curX + cwCol - 18, cardY + 17), hdrBrush.get());
                    }
                    // Colored 5px status dot top-right
                    if (sevBrush) {
                        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(curX + cwCol - 11.5f, cardY + 11.5f), 2.5f, 2.5f), sevBrush.get());
                    }

                    wchar_t bigStr[16]{};
                    if (c == 2 && !_hwSnap.hasGpuPercent) wcscpy_s(bigStr, L"--");
                    else swprintf_s(bigStr, L"%.0f%%", pctVal);
                    if (_statNumFmt && numBrush) {
                        rt->DrawTextW(bigStr, static_cast<UINT32>(wcslen(bigStr)), _statNumFmt.get(),
                            D2D1::RectF(curX + 9, cardY + 18, curX + cwCol - 6, cardY + 40), numBrush.get());
                    }

                    const std::vector<double>& sparkVec = (c == 0) ? _cpuHistory : ((c == 1) ? _ramHistory : _gpuHistory);
                    float spH = std::max(12.0f, cardH - 64.0f);
                    DrawAreaSparkline(rt, _d2d.Factory(), sevCol, curX + 9, cardY + 42, cwCol - 18, spH, sparkVec, alpha);

                    float barY = cardY + cardH - 21.0f;
                    float ratio = static_cast<float>(std::clamp(pctVal, 0.0, 100.0) / 100.0);
                    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(curX + 9, barY, curX + cwCol - 9, barY + 2.5f), 1.25f, 1.25f), trackBrush.get());
                    if (ratio > 0.01f && sevBrush) {
                        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(curX + 9, barY, curX + 9 + (cwCol - 18) * ratio, barY + 2.5f), 1.25f, 1.25f), sevBrush.get());
                    }

                    std::wstring sub;
                    if (c == 0) {
                        wchar_t buf[32]{};
                        if (_hwSnap.hasCpuClock) swprintf_s(buf, L"%.1f GHz", _hwSnap.cpuClockGhz);
                        else swprintf_s(buf, L"%d proses", _hwSnap.processCount);
                        sub = buf;
                    } else if (c == 1) {
                        wchar_t buf[32]{};
                        swprintf_s(buf, L"%.1f/%.1fG", _hwSnap.ramUsedGb, _hwSnap.ramTotalGb);
                        sub = buf;
                    } else {
                        sub = ExtractShortGpuVendor(_hwSnap.gpuName);
                    }
                    if (_microFmt) {
                        rt->DrawTextW(sub.c_str(), static_cast<UINT32>(sub.size()), _microFmt.get(),
                            D2D1::RectF(curX + 9, cardY + cardH - 16, curX + cwCol - 6, cardY + cardH - 3), mutedBrush.get());
                    }
                    PushHit(_hits, curX, cardY, cwCol, cardH, "sys_open_taskmgr");
                } else {
                    // Card 4: NET (SystemStatsView.xaml L340-412 + Screenshot 11)
                    bool online = _stricmp(_hwSnap.networkAdapterLabel.c_str(), "Offline") != 0;
                    D2D1_COLOR_F netCol = D2D1::ColorF(0.20f, 0.83f, 0.60f, alpha);
                    winrt::com_ptr<ID2D1SolidColorBrush> hdrBrush, dotBrush, downBrush;
                    rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.47f * alpha), hdrBrush.put());
                    rt->CreateSolidColorBrush(online ? netCol : D2D1::ColorF(0.39f, 0.45f, 0.55f, alpha), dotBrush.put());
                    rt->CreateSolidColorBrush(netCol, downBrush.put());

                    if (_microFmt && hdrBrush) {
                        rt->DrawTextW(L"NET", 3, _microFmt.get(), D2D1::RectF(curX + 9, cardY + 6, curX + 34, cardY + 17), hdrBrush.get());
                    }
                    std::wstring adp = Utf8ToWide(_hwSnap.networkAdapterLabel.empty() ? "Offline" : _hwSnap.networkAdapterLabel);
                    if (adp.size() > 8) adp.resize(8);
                    if (_smallRightFmt && dotBrush) {
                        float dotX = curX + cwCol - 12.0f - static_cast<float>(adp.size()) * 5.2f;
                        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(std::max(curX + 34.0f, dotX), cardY + 11.5f), 2.25f, 2.25f), dotBrush.get());
                        rt->DrawTextW(adp.c_str(), static_cast<UINT32>(adp.size()), _smallRightFmt.get(),
                            D2D1::RectF(curX + 32, cardY + 4.5f, curX + cwCol - 8, cardY + 17), mutedBrush.get());
                    }

                    std::wstring downTxt = L"\x2193 " + FormatSpeedExact(_hwSnap.downloadBytesPerSec);
                    std::wstring upTxt = L"\x2191 " + FormatSpeedExact(_hwSnap.uploadBytesPerSec);
                    if (_netDownFmt && downBrush) {
                        rt->DrawTextW(downTxt.c_str(), static_cast<UINT32>(downTxt.size()), _netDownFmt.get(),
                            D2D1::RectF(curX + 9, cardY + 20, curX + cwCol - 6, cardY + 35), downBrush.get());
                    }
                    if (_smallLeftFmt) {
                        rt->DrawTextW(upTxt.c_str(), static_cast<UINT32>(upTxt.size()), _smallLeftFmt.get(),
                            D2D1::RectF(curX + 9, cardY + 34, curX + cwCol - 6, cardY + 48), mutedBrush.get());
                    }

                    float spTop = cardY + 50.0f;
                    float spH = std::max(10.0f, (cardY + cardH - 19.0f) - spTop);
                    DrawAreaSparkline(rt, _d2d.Factory(), netCol, curX + 9, spTop, cwCol - 18, spH, netSparkNorm, alpha);

                    std::wstring maxTxt = L"Max " + FormatBytesRateShort(_hwSnap.peakDownloadBytesPerSec);
                    if (_microFmt) {
                        rt->DrawTextW(maxTxt.c_str(), static_cast<UINT32>(maxTxt.size()), _microFmt.get(),
                            D2D1::RectF(curX + 9, cardY + cardH - 16, curX + cwCol - 6, cardY + cardH - 3), mutedBrush.get());
                    }
                    PushHit(_hits, curX, cardY, cwCol, cardH, "sys_open_resmon");
                }
                curX += cwCol + gap;
            }
        }
    }
    // =========================================================================
    // 3. TAB TIMER & STOPWATCH (Left Switch | Right Presets + Multi-Row Laps)
    // =========================================================================
    else if (activeKey == "TabTimer") {
        // Row 0: Left [ Timer | Stopwatch ] | Right [Focus 25m] [Break 5m] [Long 15m]
        float topY = cy;
        float segX = cx + 2.0f;
        float segW = 112.0f;

        {
            winrt::com_ptr<ID2D1SolidColorBrush> segBg, segBr, activePillBg;
            rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.055f * alpha), segBg.put());
            rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.086f * alpha), segBr.put());
            rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f * alpha), activePillBg.put());
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(segX, topY, segX + segW, topY + 20.0f), 9.0f, 9.0f);
            if (segBg) rt->FillRoundedRectangle(rr, segBg.get());
            if (segBr) rt->DrawRoundedRectangle(rr, segBr.get(), 1.0f);
            if (activePillBg) {
                D2D1_ROUNDED_RECT ar = !_timerModeStopwatch
                    ? D2D1::RoundedRect(D2D1::RectF(segX + 2.5f, topY + 2.5f, segX + 50.5f, topY + 17.5f), 7.0f, 7.0f)
                    : D2D1::RoundedRect(D2D1::RectF(segX + 52.0f, topY + 2.5f, segX + segW - 2.5f, topY + 17.5f), 7.0f, 7.0f);
                rt->FillRoundedRectangle(ar, activePillBg.get());
            }
        }
        IDWriteTextFormat* cFmt = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
        if (cFmt) {
            rt->DrawTextW(L"Timer", 5, cFmt, D2D1::RectF(segX + 2.5f, topY + 1.0f, segX + 50.5f, topY + 19.0f),
                !_timerModeStopwatch ? whiteBrush.get() : mutedBrush.get());
            rt->DrawTextW(L"Stopwatch", 9, cFmt, D2D1::RectF(segX + 52.0f, topY + 1.0f, segX + segW - 2.5f, topY + 19.0f),
                _timerModeStopwatch ? whiteBrush.get() : mutedBrush.get());
        }
        PushHit(_hits, segX + 2, topY, 49, 20, "timer_mode_cd");
        PushHit(_hits, segX + 51, topY, 60, 20, "timer_mode_sw");

        if (!_timerModeStopwatch) {
            static const int kQP[3] = { 1500, 300, 900 };
            static const wchar_t* kQL[3] = { L"Focus 25m", L"Break 5m", L"Long 15m" };
            float gapP = 4.0f;
            float maxAvail = std::max(120.0f, (cx + cw - 2.0f) - (segX + segW + 10.0f));
            float qw = std::min(60.0f, (maxAvail - gapP * 2.0f) / 3.0f);
            float totalPillsW = qw * 3.0f + gapP * 2.0f;
            float qx = (cx + cw - 2.0f) - totalPillsW;
            for (int q = 0; q < 3; ++q) {
                float px = qx + q * (qw + gapP);
                bool isSel = (_timerPresetSec == kQP[q]) && (_timerRemainingSec > 0.1 || _timerRunning);
                bool qh = IsPointInRect(_hoverDipX, _hoverDipY, px, topY + 1, qw, 18);
                winrt::com_ptr<ID2D1SolidColorBrush> pBg, pBr, pFg;
                if (isSel) {
                    rt->CreateSolidColorBrush(D2D1::ColorF(0x12 / 255.0f, 0x3A / 255.0f, 0x4D / 255.0f, alpha), pBg.put());
                    rt->CreateSolidColorBrush(D2D1::ColorF(0x22 / 255.0f, 0xD3 / 255.0f, 0xEE / 255.0f, 0.33f * alpha), pBr.put());
                    rt->CreateSolidColorBrush(D2D1::ColorF(0x22 / 255.0f, 0xD3 / 255.0f, 0xEE / 255.0f, alpha), pFg.put());
                } else {
                    rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (qh ? 0.12f : 0.085f) * alpha), pBg.put());
                    rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (qh ? 0.18f : 0.11f) * alpha), pBr.put());
                    rt->CreateSolidColorBrush(D2D1::ColorF(0xCB / 255.0f, 0xD5 / 255.0f, 0xE1 / 255.0f, alpha), pFg.put());
                }
                D2D1_ROUNDED_RECT pr = D2D1::RoundedRect(D2D1::RectF(px, topY + 1.0f, px + qw, topY + 19.0f), 8.0f, 8.0f);
                if (pBg) rt->FillRoundedRectangle(pr, pBg.get());
                if (pBr) rt->DrawRoundedRectangle(pr, pBr.get(), 1.0f);
                if (cFmt) {
                    rt->DrawTextW(kQL[q], static_cast<UINT32>(wcslen(kQL[q])), cFmt,
                        D2D1::RectF(px, topY + 0.5f, px + qw, topY + 19.5f),
                        qh ? whiteBrush.get() : (pFg ? pFg.get() : mutedBrush.get()));
                }
                PushHit(_hits, px, topY, qw, 20, "timer_preset", "", kQP[q]);
            }
        } else if (!_stopwatchLaps.empty() && _smallRightFmt) {
            wchar_t lapCntStr[24]{};
            swprintf_s(lapCntStr, L"%zu Putaran", _stopwatchLaps.size());
            rt->DrawTextW(lapCntStr, static_cast<UINT32>(wcslen(lapCntStr)), _smallRightFmt.get(),
                D2D1::RectF(segX + segW + 8.0f, topY + 1.0f, cx + cw - 2.0f, topY + 19.0f), mutedBrush.get());
        }

        // Main Body: Symmetrical 3-Zone Layout (Left Readout | Middle Details/Controls Card | Right Action Ring)
        float bodyY = cy + 25.0f;
        float bodyH = std::max(54.0f, ch - 25.0f);
        float bodyW = cw - 4.0f;
        float bodyX = cx + 2.0f;
        float sqSize = 60.0f;
        float sqX = bodyX + bodyW - sqSize;
        float sqY = bodyY + std::max(0.0f, (bodyH - sqSize) * 0.5f);
        float leftZoneW = sqX - bodyX - 10.0f;
        float leftColW = _timerModeStopwatch
            ? std::min(132.0f, leftZoneW * 0.48f)
            : std::min(118.0f, leftZoneW * 0.44f);
        float midX = bodyX + leftColW + 6.0f;
        float midW = leftZoneW - leftColW - 6.0f;

        if (!_timerModeStopwatch) {
            const wchar_t* cdHdr = _timerFinished ? L"Selesai!" :
                (_timerPresetSec == 1500 ? L"Fokus 25m" :
                (_timerPresetSec == 300 ? L"Break 5m" :
                (_timerPresetSec == 900 ? L"Long 15m" : L"Timer")));
            if (_smallLeftFmt) {
                rt->DrawTextW(cdHdr, static_cast<UINT32>(wcslen(cdHdr)), _smallLeftFmt.get(),
                    D2D1::RectF(bodyX + 2, bodyY, bodyX + leftColW, bodyY + 15),
                    _timerFinished ? redBrush.get() : mutedBrush.get());
            }

            if (midW > 78.0f) {
                FillGlassCard(rt, midX, bodyY, midW, bodyH, 8.5f, false, alpha);

                // Row 1 inside card: Live Completion ETA ("Selesai ~19:07") + Remaining %
                bool hasDur = (_timerRemainingSec > 0.1 || _timerPresetSec > 0);
                D2D1_COLOR_F dotCol = _timerFinished
                    ? D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha)
                    : (_timerRunning ? D2D1::ColorF(0x22 / 255.0f, 0xD3 / 255.0f, 0xEE / 255.0f, alpha)
                                     : (hasDur ? D2D1::ColorF(0.96f, 0.62f, 0.04f, alpha)
                                               : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.30f * alpha)));
                winrt::com_ptr<ID2D1SolidColorBrush> stDotBr;
                rt->CreateSolidColorBrush(dotCol, stDotBr.put());
                if (stDotBr) {
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(midX + 11.0f, bodyY + 12.5f), 2.6f, 2.6f), stDotBr.get());
                }

                std::wstring etaText = _timerFinished
                    ? L"Waktu berakhir"
                    : (_timerRemainingSec > 0.5 ? FormatCompletionClock(_timerRemainingSec) : L"Atur menit & detik");
                if (_microFmt) {
                    rt->DrawTextW(etaText.c_str(), static_cast<UINT32>(etaText.size()), _microFmt.get(),
                        D2D1::RectF(midX + 17.5f, bodyY + 5.5f, midX + midW - 34.0f, bodyY + 20.0f),
                        (_timerRunning || _timerFinished) ? whiteBrush.get() : mutedBrush.get());
                }
                if (_timerPresetSec > 0 && _timerRemainingSec > 0.1 && _smallRightFmt) {
                    int pctRem = std::clamp(static_cast<int>(std::llround((_timerRemainingSec / _timerPresetSec) * 100.0)), 1, 100);
                    wchar_t pctBuf[12]{};
                    swprintf_s(pctBuf, L"%d%%", pctRem);
                    winrt::com_ptr<ID2D1SolidColorBrush> cyanPct;
                    rt->CreateSolidColorBrush(D2D1::ColorF(0x22 / 255.0f, 0xD3 / 255.0f, 0xEE / 255.0f, alpha), cyanPct.put());
                    rt->DrawTextW(pctBuf, static_cast<UINT32>(wcslen(pctBuf)), _smallRightFmt.get(),
                        D2D1::RectF(midX + midW - 36.0f, bodyY + 4.5f, midX + midW - 8.0f, bodyY + 20.0f),
                        cyanPct ? cyanPct.get() : accentBrush.get());
                }

                rt->FillRectangle(D2D1::RectF(midX + 8.0f, bodyY + 22.5f, midX + midW - 8.0f, bodyY + 23.3f), trackBrush.get());

                // Row 2 (Minutes) & Row 3 (Seconds): 2x4 symmetric fine-adjust pills
                static const int kRowVal[2][4] = {
                    { -300, -60, 60, 300 },
                    { -30,  -10, 10,  30 }
                };
                static const wchar_t* kRowBtnLbl[2][4] = {
                    { L"-5",  L"-1",  L"+1",  L"+5"  },
                    { L"-30", L"-10", L"+10", L"+30" }
                };
                static const wchar_t* kRowHdr[2] = { L"Mnt", L"Dtk" };

                float btnAreaX = midX + 34.0f;
                float btnAreaW = std::max(56.0f, midW - 42.0f);
                float btnGap = 3.0f;
                float btnW = (btnAreaW - btnGap * 3.0f) / 4.0f;
                float btnH = 17.5f;

                for (int r = 0; r < 2; ++r) {
                    float ry = bodyY + (r == 0 ? 28.0f : 50.0f);
                    if (_microFmt) {
                        rt->DrawTextW(kRowHdr[r], static_cast<UINT32>(wcslen(kRowHdr[r])), _microFmt.get(),
                            D2D1::RectF(midX + 8.0f, ry + 2.5f, midX + 33.0f, ry + btnH), dimBrush.get());
                    }
                    for (int s = 0; s < 4; ++s) {
                        float bx = btnAreaX + s * (btnW + btnGap);
                        bool isMinus = (s < 2);
                        bool enabled = !isMinus || hasDur;
                        bool sh = enabled && IsPointInRect(_hoverDipX, _hoverDipY, bx, ry, btnW, btnH);
                        winrt::com_ptr<ID2D1SolidColorBrush> sbBg, sbBr, sbFg;
                        float opMul = enabled ? 1.0f : 0.34f;
                        rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, (sh ? 0.16f : 0.075f) * opMul * alpha), sbBg.put());
                        rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, (sh ? 0.24f : 0.095f) * opMul * alpha), sbBr.put());
                        rt->CreateSolidColorBrush(D2D1::ColorF(0xCB / 255.0f, 0xD5 / 255.0f, 0xE1 / 255.0f, opMul * alpha), sbFg.put());
                        D2D1_ROUNDED_RECT sr = D2D1::RoundedRect(D2D1::RectF(bx, ry, bx + btnW, ry + btnH), 5.0f, 5.0f);
                        if (sbBg) rt->FillRoundedRectangle(sr, sbBg.get());
                        if (sbBr) rt->DrawRoundedRectangle(sr, sbBr.get(), 0.9f);
                        if (cFmt) {
                            rt->DrawTextW(kRowBtnLbl[r][s], static_cast<UINT32>(wcslen(kRowBtnLbl[r][s])), cFmt,
                                D2D1::RectF(bx, ry + 0.5f, bx + btnW, ry + btnH - 0.5f),
                                sh ? whiteBrush.get() : (sbFg ? sbFg.get() : mutedBrush.get()));
                        }
                        if (enabled) PushHit(_hits, bx, ry - 1.0f, btnW, btnH + 2.0f, "timer_step", "", kRowVal[r][s]);
                    }
                }
            }
        } else {
            // Stopwatch Left Readout + Multi-Row Scrollable Lap Box
            if (_smallLeftFmt) {
                rt->DrawTextW(L"Stopwatch", 9, _smallLeftFmt.get(), D2D1::RectF(bodyX + 2, bodyY, bodyX + leftColW, bodyY + 15), mutedBrush.get());
            }
            if (midW > 64.0f) {
                FillGlassCard(rt, midX, bodyY, midW, bodyH, 8.5f, false, alpha);
                if (_stopwatchLaps.empty()) {
                    if (cFmt) {
                        rt->DrawTextW(L"Klik + Lap", 10, cFmt,
                            D2D1::RectF(midX + 6, bodyY + 2, midX + midW - 6, bodyY + bodyH - 2), dimBrush.get());
                    }
                } else {
                    float lRowH = 16.5f;
                    float listPadY = bodyY + 3.0f;
                    float listViewH = std::max(16.0f, bodyH - 6.0f);
                    float maxScr = std::max(0.0f, static_cast<float>(_stopwatchLaps.size()) * lRowH - listViewH);
                    _stopwatchLapScroll = std::clamp(_stopwatchLapScroll, 0.0f, maxScr);
                    rt->PushAxisAlignedClip(D2D1::RectF(midX + 4, listPadY, midX + midW - 4, listPadY + listViewH), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                    for (size_t i = 0; i < _stopwatchLaps.size(); ++i) {
                        float ry = listPadY + i * lRowH - _stopwatchLapScroll;
                        if (ry + lRowH < listPadY) continue;
                        if (ry > listPadY + listViewH) break;
                        int lapNum = static_cast<int>(_stopwatchLaps.size() - i);
                        wchar_t numBuf[12]{}; swprintf_s(numBuf, L"#%d", lapNum);
                        std::wstring valBuf = FormatStopwatchTenths(_stopwatchLaps[i]);
                        if (_microFmt && _smallRightFmt) {
                            rt->DrawTextW(numBuf, static_cast<UINT32>(wcslen(numBuf)), _microFmt.get(),
                                D2D1::RectF(midX + 8, ry, midX + 36, ry + lRowH), accentBrush.get());
                            rt->DrawTextW(valBuf.c_str(), static_cast<UINT32>(valBuf.size()), _smallRightFmt.get(),
                                D2D1::RectF(midX + 34, ry - 0.5f, midX + midW - 9, ry + lRowH), whiteBrush.get());
                        }
                        if (i + 1 < _stopwatchLaps.size()) {
                            rt->FillRectangle(D2D1::RectF(midX + 7, ry + lRowH - 1.0f, midX + midW - 9, ry + lRowH), trackBrush.get());
                        }
                    }
                    rt->PopAxisAlignedClip();
                    DrawSlimScrollbar(rt, midX + midW - 4.0f, listPadY, listViewH, _stopwatchLapScroll, maxScr, listViewH, alpha);
                }
            }
        }

        double displaySec = _timerModeStopwatch ? _stopwatchElapsedSec : _timerRemainingSec;
        bool isActiveTime = (_timerRunning || displaySec > 0.05);
        std::wstring clockStr = _timerModeStopwatch
            ? FormatStopwatchTenths(displaySec)
            : FormatCountdownHms(displaySec, _timerRunning);
        winrt::com_ptr<ID2D1SolidColorBrush> clockFg;
        if (_timerFinished) rt->CreateSolidColorBrush(D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha), clockFg.put());
        else if (isActiveTime) rt->CreateSolidColorBrush(D2D1::ColorF(0.98f, 0.98f, 0.99f, alpha), clockFg.put());
        else rt->CreateSolidColorBrush(D2D1::ColorF(0x9C / 255.0f, 0xA3 / 255.0f, 0xAF / 255.0f, alpha), clockFg.put());
        IDWriteTextFormat* clockFmt = _timerModeStopwatch
            ? _bigDigitalFmt.get()
            : (_timerDigitalFmt ? _timerDigitalFmt.get() : _bigDigitalFmt.get());
        if (clockFmt && clockFg) {
            rt->DrawTextW(clockStr.c_str(), static_cast<UINT32>(clockStr.size()), clockFmt,
                D2D1::RectF(bodyX + 2, bodyY + 15, bodyX + leftColW, bodyY + 46), clockFg.get());
        }
        if (!_timerModeStopwatch && !_timerRunning) {
            PushHit(_hits, bodyX + 2, bodyY + 14, leftColW - 4.0f, 32, "timer_custom");
        }

        if (_settings.timerViewStyle == "DigitalBar" && !_timerModeStopwatch) {
            float pctBar = _timerPresetSec > 0 ? static_cast<float>(_timerRemainingSec / _timerPresetSec) : 0.0f;
            float barW = std::max(40.0f, leftColW - 8.0f);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bodyX + 2, bodyY + 47, bodyX + 2 + barW, bodyY + 50.5f), 1.75f, 1.75f), trackBrush.get());
            winrt::com_ptr<ID2D1SolidColorBrush> cyanFill;
            rt->CreateSolidColorBrush(D2D1::ColorF(0x22 / 255.0f, 0xD3 / 255.0f, 0xEE / 255.0f, alpha), cyanFill.put());
            if (cyanFill && pctBar > 0.01f) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bodyX + 2, bodyY + 47, bodyX + 2 + barW * pctBar, bodyY + 50.5f), 1.75f, 1.75f), cyanFill.get());
            }
        }

        // Bottom Action Pills: Countdown [Reset], Stopwatch [+ Lap] [Reset]
        float resY = bodyY + bodyH - 20.0f;
        float resX = bodyX + 2;
        if (_timerModeStopwatch) {
            float lapBtnW = 56.0f;
            bool lapHov = IsPointInRect(_hoverDipX, _hoverDipY, resX, resY, lapBtnW, 20);
            FillSoftPill(rt, resX, resY, lapBtnW, 19.5f, 9.0f, lapHov, alpha, _timerRunning ? &acCol : nullptr);
            if (_subFmt) rt->DrawTextW(L"+ Lap", 5, _subFmt.get(), D2D1::RectF(resX, resY - 0.5f, resX + lapBtnW, resY + 19.5f),
                                       _timerRunning ? accentBrush.get() : whiteBrush.get());
            PushHit(_hits, resX, resY - 1, lapBtnW, 21, "timer_lap");
            resX += lapBtnW + 5.0f;
        }
        bool canReset = _timerRunning || _timerFinished || (displaySec > 0.05) || (_timerPresetSec > 0) || !_stopwatchLaps.empty();
        float resW = _timerModeStopwatch ? 54.0f : 68.0f;
        bool resetHov = canReset && IsPointInRect(_hoverDipX, _hoverDipY, resX, resY, resW, 20);
        {
            float rAlpha = (canReset ? 1.0f : 0.35f) * alpha;
            winrt::com_ptr<ID2D1SolidColorBrush> rbBg, rbBr, rbFg;
            rt->CreateSolidColorBrush(D2D1::ColorF(resetHov ? 0x2E / 255.0f : 0x22 / 255.0f, resetHov ? 0x34 / 255.0f : 0x26 / 255.0f, resetHov ? 0x40 / 255.0f : 0x2F / 255.0f, rAlpha), rbBg.put());
            rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.12f * rAlpha), rbBr.put());
            rt->CreateSolidColorBrush(D2D1::ColorF(0.95f, 0.96f, 0.98f, rAlpha), rbFg.put());
            D2D1_ROUNDED_RECT rrr = D2D1::RoundedRect(D2D1::RectF(resX, resY, resX + resW, resY + 19.5f), 9.0f, 9.0f);
            if (rbBg) rt->FillRoundedRectangle(rrr, rbBg.get());
            if (rbBr) rt->DrawRoundedRectangle(rrr, rbBr.get(), 1.0f);
            if (_subFmt && rbFg) rt->DrawTextW(L"Reset", 5, _subFmt.get(), D2D1::RectF(resX, resY - 0.5f, resX + resW, resY + 19.5f), rbFg.get());
        }
        if (canReset) PushHit(_hits, resX, resY - 1, resW, 21, "timer_reset");

        // Right Zone: Teal Squircle (60x60, r=15) + Concentric Double Ring + Dark #07090C Inner Circle (Screenshot 8)
        bool activeRing = _timerRunning || displaySec > 0.05;
        winrt::com_ptr<ID2D1SolidColorBrush> tealBg, tealBr, trackTeal, cyanRing, innerCircleBg;
        if (_timerFinished) {
            rt->CreateSolidColorBrush(D2D1::ColorF(0x36 / 255.0f, 0x18 / 255.0f, 0x1E / 255.0f, alpha), tealBg.put());
            rt->CreateSolidColorBrush(D2D1::ColorF(0xF8 / 255.0f, 0x71 / 255.0f, 0x71 / 255.0f, 0.27f * alpha), tealBr.put());
        } else {
            rt->CreateSolidColorBrush(D2D1::ColorF(activeRing ? 0x13 / 255.0f : 0x10 / 255.0f, activeRing ? 0x3B / 255.0f : 0x2C / 255.0f, activeRing ? 0x4E / 255.0f : 0x39 / 255.0f, alpha), tealBg.put());
            rt->CreateSolidColorBrush(D2D1::ColorF(0x22 / 255.0f, 0xD3 / 255.0f, 0xEE / 255.0f, (activeRing ? 0.165f : 0.08f) * alpha), tealBr.put());
        }
        rt->CreateSolidColorBrush(D2D1::ColorF(0x1E / 255.0f, 0x4B / 255.0f, 0x5F / 255.0f, alpha), trackTeal.put());
        rt->CreateSolidColorBrush(D2D1::ColorF(0x22 / 255.0f, 0xD3 / 255.0f, 0xEE / 255.0f, alpha), cyanRing.put());
        rt->CreateSolidColorBrush(D2D1::ColorF(0x07 / 255.0f, 0x09 / 255.0f, 0x0C / 255.0f, alpha), innerCircleBg.put());

        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sqX, sqY, sqX + sqSize, sqY + sqSize), 15.0f, 15.0f), tealBg.get());
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sqX, sqY, sqX + sqSize, sqY + sqSize), 15.0f, 15.0f), tealBr.get(), 1.0f);

        float rCx = sqX + sqSize * 0.5f;
        float rCy = sqY + sqSize * 0.5f;
        float pct = _timerModeStopwatch
            ? (activeRing ? static_cast<float>(std::clamp(std::fmod(_stopwatchElapsedSec, 60.0) / 60.0, 0.015, 1.0)) : 0.0f)
            : (_timerPresetSec > 0 ? static_cast<float>(std::clamp(_timerRemainingSec / _timerPresetSec, 0.0, 1.0)) : 0.0f);

        if (trackTeal) rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rCx, rCy), 20.5f, 20.5f), trackTeal.get(), 3.2f);
        if (pct > 0.01f) {
            winrt::com_ptr<ID2D1PathGeometry> arc;
            if (_d2d.BuildArcGeometry(rCx, rCy, 20.5f, -90.0f, std::min(359.8f, pct * 359.9f), arc) && arc) {
                ID2D1Brush* rBrush = _timerFinished ? redBrush.get() : cyanRing.get();
                DrawRoundStrokedGeometry(rt, _d2d.Factory(), arc.get(), rBrush, 3.2f);
            }
        }
        // Dark inner 28x28 watch-face button inside the ring
        bool playHov = IsPointInRect(_hoverDipX, _hoverDipY, sqX, sqY, sqSize, sqSize);
        bool canPlay = _timerModeStopwatch || activeRing;
        if (innerCircleBg) rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rCx, rCy), 14.0f, 14.0f), innerCircleBg.get());
        DrawVectorIcon(rt, _d2d.Factory(), _timerRunning ? VectorIconId::MediaPause : VectorIconId::MediaPlay,
                       rCx - 5.5f, rCy - 5.5f, 11.0f,
                       D2D1::ColorF(1, 1, 1, (canPlay ? (playHov ? 1.0f : 0.90f) : 0.45f) * alpha), true);
        if (canPlay) PushHit(_hits, sqX, sqY, sqSize, sqSize, "timer_toggle");
    }
    // =========================================================================
    // 4. TAB TODO (TodoView.xaml 1:1 — Input Pill w/ Right +, Progress Beam, Flat Rows)
    // =========================================================================
    else if (activeKey == "TabTodo") {
        int doneCnt = 0;
        for (const auto& t : _todos) if (t.isDone) ++doneCnt;
        int totalCnt = static_cast<int>(_todos.size());

        float rightSummaryW = 0.0f;
        if (totalCnt > 0) {
            rightSummaryW = (doneCnt > 0) ? 120.0f : 62.0f;
        }
        float addW = cw - (rightSummaryW > 0.0f ? (rightSummaryW + 6.0f) : 0.0f);
        bool isAddingTodo = (_inlineKind == InlinePopupKind::TodoAdd);
        bool addHov = IsPointInRect(_hoverDipX, _hoverDipY, cx, cy, addW, 21);
        {
            winrt::com_ptr<ID2D1SolidColorBrush> inBg, inBr, pBg, phCol;
            rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, isAddingTodo ? (0.082f * alpha) : ((addHov ? 0.068f : 0.047f) * alpha)), inBg.put());
            rt->CreateSolidColorBrush(
                isAddingTodo ? D2D1::ColorF(0x60 / 255.0f, 0xA5 / 255.0f, 0xFA / 255.0f, 0.42f * alpha)
                             : D2D1::ColorF(1.0f, 1.0f, 1.0f, (addHov ? 0.135f : 0.072f) * alpha),
                inBr.put());
            rt->CreateSolidColorBrush(
                isAddingTodo ? D2D1::ColorF(0x60 / 255.0f, 0xA5 / 255.0f, 0xFA / 255.0f, 0.22f * alpha)
                             : D2D1::ColorF(1.0f, 1.0f, 1.0f, (addHov ? 0.16f : 0.07f) * alpha),
                pBg.put());
            rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.35f * alpha), phCol.put());
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(cx, cy, cx + addW, cy + 21.0f), 6.5f, 6.5f);
            if (inBg) rt->FillRoundedRectangle(rr, inBg.get());
            if (inBr) rt->DrawRoundedRectangle(rr, inBr.get(), 1.0f);
            if (!isAddingTodo && _smallLeftFmt && phCol) {
                rt->DrawTextW(L"Tambah tugas baru...", 20, _smallLeftFmt.get(),
                    D2D1::RectF(cx + 8, cy, cx + addW - 24, cy + 21), phCol.get());
            }
            // Square '+' button inside RIGHT edge stays intact even while typing (User Request #1)
            float plusX = cx + addW - 19.0f;
            float plusY = cy + 3.0f;
            if (pBg) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(plusX, plusY, plusX + 16.0f, plusY + 15.0f), 4.5f, 4.5f), pBg.get());
            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::Plus, plusX + 4.25f, plusY + 3.75f, 7.5f,
                           isAddingTodo ? acCol : D2D1::ColorF(1, 1, 1, (addHov ? 0.95f : 0.56f) * alpha), false, 1.45f);
        }
        PushHit(_hits, cx, cy, addW, 21, "todo_add");

        if (totalCnt > 0) {
            float sx = cx + addW + 6.0f;
            wchar_t statStr[24]{}; swprintf_s(statStr, L"%d/%d selesai", doneCnt, totalCnt);
            float txtEnd = cx + cw - ((doneCnt > 0) ? 62.0f : 2.0f);
            if (_microFmt) {
                rt->DrawTextW(statStr, static_cast<UINT32>(wcslen(statStr)), _microFmt.get(),
                    D2D1::RectF(sx, cy, txtEnd, cy + 21), mutedBrush.get());
            }
            if (doneCnt > 0) {
                float clX = cx + cw - 58.0f;
                bool clHov = IsPointInRect(_hoverDipX, _hoverDipY, clX, cy + 2, 58, 17);
                D2D1_COLOR_F rCol = D2D1::ColorF(0.94f, 0.27f, 0.27f, 1.0f);
                if (clHov) FillSoftPill(rt, clX, cy + 2, 58, 17, 5.0f, true, alpha, &rCol);
                if (_subFmt) {
                    rt->DrawTextW(L"Bersihkan", 9, _subFmt.get(), D2D1::RectF(clX, cy, clX + 58, cy + 21),
                        clHov ? redBrush.get() : mutedBrush.get());
                }
                PushHit(_hits, clX, cy, 58, 21, "todo_clear_done");
            }
        }

        // Row 1: Hairline Divider & Blue Progress Beam (1.5px height)
        float beamY = cy + 24.0f;
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 2, beamY, cx + cw - 2, beamY + 1.5f), 0.75f, 0.75f), trackBrush.get());
        if (totalCnt > 0 && doneCnt > 0) {
            float pctDone = static_cast<float>(doneCnt) / static_cast<float>(totalCnt);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 2, beamY, cx + 2 + (cw - 4) * pctDone, beamY + 1.5f), 0.75f, 0.75f), accentBrush.get());
        }

        float listTop = beamY + 4.0f;
        float listH = std::max(14.0f, cy + ch - listTop);

        if (_todos.empty()) {
            // Centered Empty State: Blue check beside bold "Belum ada tugas" + muted hint below (Screenshot 7)
            float midYEmpty = listTop + listH * 0.5f - 10.0f;
            float blockX = cx + cw * 0.5f - 54.0f;
            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::CheckMark, blockX, midYEmpty + 2.5f, 11.0f, acCol, false, 1.55f);
            IDWriteTextFormat* tFmt = _titleLeftFmt ? _titleLeftFmt.get() : _smallBoldLeftFmt.get();
            if (tFmt) {
                rt->DrawTextW(L"Belum ada tugas", 15, tFmt, D2D1::RectF(blockX + 16.0f, midYEmpty, cx + cw, midYEmpty + 16.0f), whiteBrush.get());
            }
            if (_subFmt) {
                const wchar_t* th = L"Ketik di atas lalu tekan Enter";
                rt->DrawTextW(th, static_cast<UINT32>(wcslen(th)), _subFmt.get(),
                    D2D1::RectF(cx, midYEmpty + 17.0f, cx + cw, midYEmpty + 31.0f), dimBrush.get());
            }
        } else {
            bool compact = (_settings.todoViewStyle == "CompactFocus");
            float rowH = compact ? 20.0f : 24.0f;
            float maxScroll = std::max(0.0f, static_cast<float>(_todos.size()) * rowH - listH);
            _todoScrollOffset = std::clamp(_todoScrollOffset, 0.0f, maxScroll);
            float rowW = (maxScroll > 1.0f) ? (cw - 6.0f) : cw;

            rt->PushAxisAlignedClip(D2D1::RectF(cx, listTop, cx + rowW + 1.0f, listTop + listH), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            for (size_t i = 0; i < _todos.size(); ++i) {
                float ry = listTop + i * rowH - _todoScrollOffset;
                if (ry + rowH < listTop) continue;
                if (ry > listTop + listH) break;
                const auto& item = _todos[i];
                bool rowHov = IsPointInRect(_hoverDipX, _hoverDipY, cx, ry, rowW, rowH - 1.5f);
                // Frameless flat row (#12FFFFFF only on hover)
                FillGlassCard(rt, cx, ry, rowW, rowH - 2.0f, 6.5f, rowHov, alpha, true);

                float cRad = compact ? 4.0f : 6.75f;
                float cby = ry + (rowH - 15.5f) * 0.5f;
                if (item.isDone) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 5, cby, cx + 18.5f, cby + 13.5f), cRad, cRad), greenBrush.get());
                    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::CheckMark, cx + 7.2f, cby + 2.2f, 9.0f, D2D1::ColorF(1, 1, 1, alpha), false, 1.55f);
                } else {
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 5, cby, cx + 18.5f, cby + 13.5f), cRad, cRad),
                                             rowHov ? accentBrush.get() : mutedBrush.get(), 1.25f);
                }
                PushHit(_hits, cx + 2, ry, 20, rowH - 1.5f, "todo_toggle", item.id);

                float titleLeft = cx + 26.0f;
                float titleRight = rowHov ? (cx + rowW - 38.0f) : (cx + rowW - 8.0f);
                std::wstring title = Utf8ToWide(item.title);
                if (_smallLeftFmt) {
                    rt->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), _smallLeftFmt.get(),
                        D2D1::RectF(titleLeft, ry, titleRight, ry + rowH - 2.0f), item.isDone ? dimBrush.get() : whiteBrush.get());
                    if (item.isDone) {
                        double maxStrikeW = std::max(0.0, static_cast<double>(titleRight - titleLeft - 2.0f));
                        float tw = static_cast<float>(std::min(maxStrikeW, MeasureTextWidthDip(item.title, _smallLeftFmt.get(), maxStrikeW)));
                        if (tw > 2.0f) {
                            float sy = ry + (rowH - 2.0f) * 0.5f;
                            rt->DrawLine(D2D1::Point2F(titleLeft, sy), D2D1::Point2F(titleLeft + tw, sy), dimBrush.get(), 1.0f);
                        }
                    }
                }
                PushHit(_hits, titleLeft, ry, std::max(24.0f, titleRight - titleLeft), rowH - 2.0f, "todo_edit", item.id);

                if (rowHov) {
                    float editX = cx + rowW - 35.0f;
                    float delX = cx + rowW - 18.0f;
                    bool editHov = IsPointInRect(_hoverDipX, _hoverDipY, editX, ry + 2, 15, rowH - 5);
                    bool delHov = IsPointInRect(_hoverDipX, _hoverDipY, delX, ry + 2, 15, rowH - 5);
                    if (editHov) FillSoftPill(rt, editX, ry + 3.0f, 15.0f, rowH - 8.0f, 4.0f, true, alpha);
                    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::EditPencil, editX + 3.0f, ry + (rowH - 11.0f) * 0.5f, 9.0f,
                                   D2D1::ColorF(1, 1, 1, (editHov ? 1.0f : 0.72f) * alpha), false, 1.2f);
                    PushHit(_hits, editX, ry, 16.0f, rowH - 2.0f, "todo_edit_btn", item.id);

                    D2D1_COLOR_F rCol = D2D1::ColorF(0.94f, 0.27f, 0.27f, 1.0f);
                    if (delHov) FillSoftPill(rt, delX, ry + 3.0f, 15.0f, rowH - 8.0f, 4.0f, true, alpha, &rCol);
                    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::CloseX, delX + 4.0f, ry + (rowH - 10.0f) * 0.5f, 7.5f,
                                   delHov ? D2D1::ColorF(0.99f, 0.65f, 0.65f, alpha) : D2D1::ColorF(0.8f, 0.84f, 0.9f, 0.8f * alpha), false, 1.3f);
                    PushHit(_hits, delX, ry, 17.0f, rowH - 2.0f, "todo_delete", item.id);
                } else if (!compact && i + 1 < _todos.size()) {
                    rt->FillRectangle(D2D1::RectF(cx + 27, ry + rowH - 1.5f, cx + rowW - 6, ry + rowH - 0.5f), trackBrush.get());
                }
            }
            rt->PopAxisAlignedClip();
            DrawSlimScrollbar(rt, cx + cw - 3.5f, listTop + 2.0f, listH - 4.0f, _todoScrollOffset, maxScroll, listH, alpha);
        }
    }
    // =========================================================================
    // 5. TAB NOTIFICATIONS (NotificationsView.xaml 1:1 — Emerald Dot + Square Avatar Rows)
    // =========================================================================
    else if (activeKey == "TabNotifications") {
        // Row 0: Left "• Notifikasi [badge]" + Right "Dibaca / Bersihkan" (Screenshots 5 & 6)
        bool supported = _notif.IsSupported();
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 4.5f, cy + 9.0f), 2.75f, 2.75f), supported ? greenBrush.get() : amberBrush.get());
        IDWriteTextFormat* hdrFmt = _titleLeftFmt ? _titleLeftFmt.get() : _smallBoldLeftFmt.get();
        if (hdrFmt) {
            rt->DrawTextW(L"Notifikasi", 10, hdrFmt, D2D1::RectF(cx + 12.0f, cy, cx + 80.0f, cy + 18.0f), whiteBrush.get());
        }

        int totalNotifs = static_cast<int>(_notifications.size());
        int unread = _notif.UnreadCount();
        if (totalNotifs > 0) {
            wchar_t cntStr[24]{};
            if (unread > 0) swprintf_s(cntStr, L"%d", unread);
            else swprintf_s(cntStr, L"%d", totalNotifs);
            float bW = (unread >= 10 || totalNotifs >= 10) ? 22.0f : 17.0f;
            float bX = cx + 70.0f;
            winrt::com_ptr<ID2D1SolidColorBrush> cBg, cFg;
            if (unread > 0) {
                rt->CreateSolidColorBrush(D2D1::ColorF(0x60 / 255.0f, 0xA5 / 255.0f, 0xFA / 255.0f, 0.14f * alpha), cBg.put());
                rt->CreateSolidColorBrush(D2D1::ColorF(0x93 / 255.0f, 0xC5 / 255.0f, 0xFD / 255.0f, alpha), cFg.put());
            } else {
                rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.08f * alpha), cBg.put());
                rt->CreateSolidColorBrush(D2D1::ColorF(0x94 / 255.0f, 0xA3 / 255.0f, 0xB8 / 255.0f, alpha), cFg.put());
            }
            if (cBg) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bX, cy + 2.0f, bX + bW, cy + 16.0f), 6.0f, 6.0f), cBg.get());
            IDWriteTextFormat* cf = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
            if (cf && cFg) rt->DrawTextW(cntStr, static_cast<UINT32>(wcslen(cntStr)), cf, D2D1::RectF(bX, cy + 1.5f, bX + bW, cy + 16.0f), cFg.get());
        }

        auto drawGhostAct = [&](float bx, float bw, const wchar_t* lbl, const std::string& act, bool danger) {
            bool h = IsPointInRect(_hoverDipX, _hoverDipY, bx, cy, bw, 17);
            if (h) {
                D2D1_COLOR_F rCol = D2D1::ColorF(0.94f, 0.27f, 0.27f, 1.0f);
                FillSoftPill(rt, bx, cy + 0.5f, bw, 16.5f, 5.0f, true, alpha, danger ? &rCol : nullptr);
            }
            IDWriteTextFormat* tf = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
            if (tf) {
                rt->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), tf, D2D1::RectF(bx, cy, bx + bw, cy + 17.5f),
                    h ? (danger ? redBrush.get() : whiteBrush.get()) : mutedBrush.get());
            }
            PushHit(_hits, bx, cy, bw, 18, act);
        };
        if (totalNotifs > 0) {
            if (unread > 0) drawGhostAct(cx + cw - 110.0f, 48.0f, L"Dibaca", "notif_mark_read", false);
            drawGhostAct(cx + cw - 58.0f, 58.0f, L"Bersihkan", "notif_clear_all", true);
        }

        // Row 1: Subtle Header Separator
        rt->FillRectangle(D2D1::RectF(cx + 2, cy + 19.5f, cx + cw - 2, cy + 20.5f), trackBrush.get());

        float listY = cy + 22.0f;
        float listH = std::max(12.0f, ch - 22.0f);
        if (_notifications.empty()) {
            // Centered Empty State matching Screenshot 6
            float midYEmpty = listY + listH * 0.5f - 10.0f;
            float blockX = cx + cw * 0.5f - 62.0f;
            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::TabNotifications, blockX, midYEmpty + 2.0f, 11.5f, acCol, false, 1.35f);
            if (hdrFmt) {
                rt->DrawTextW(L"Belum ada notifikasi", 20, hdrFmt, D2D1::RectF(blockX + 16.0f, midYEmpty, cx + cw, midYEmpty + 16.0f), whiteBrush.get());
            }
            if (_subFmt) {
                const wchar_t* emptyHint = L"WhatsApp, Discord, sistem & Timer muncul di sini";
                rt->DrawTextW(emptyHint, static_cast<UINT32>(wcslen(emptyHint)), _subFmt.get(),
                    D2D1::RectF(cx, midYEmpty + 17.0f, cx + cw, midYEmpty + 31.0f), dimBrush.get());
            }
        } else {
            bool compact = (_settings.notificationViewStyle == "Compact");
            bool cards = (_settings.notificationViewStyle == "Cards");
            float rowH = compact ? 25.0f : 33.0f;
            float maxScroll = std::max(0.0f, static_cast<float>(_notifications.size()) * rowH - listH);
            _notifScrollOffset = std::clamp(_notifScrollOffset, 0.0f, maxScroll);
            float rowW = (maxScroll > 1.0f) ? (cw - 6.0f) : cw;

            rt->PushAxisAlignedClip(D2D1::RectF(cx, listY, cx + rowW + 1.0f, listY + listH), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            for (size_t i = 0; i < _notifications.size(); ++i) {
                float ry = listY + i * rowH - _notifScrollOffset;
                if (ry + rowH < listY) continue;
                if (ry > listY + listH) break;
                const auto& n = _notifications[i];
                bool rhov = IsPointInRect(_hoverDipX, _hoverDipY, cx, ry, rowW, rowH - 2.0f);

                if (cards || rhov || !n.isRead) {
                    winrt::com_ptr<ID2D1SolidColorBrush> rowBg;
                    if (rhov) rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.06f * alpha), rowBg.put());
                    else if (!n.isRead && !cards) rt->CreateSolidColorBrush(D2D1::ColorF(0x60 / 255.0f, 0xA5 / 255.0f, 0xFA / 255.0f, 0.025f * alpha), rowBg.put());
                    if (cards) FillGlassCard(rt, cx, ry, rowW, rowH - 3.0f, 7.0f, rhov, alpha, false);
                    else if (rowBg) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, ry, cx + rowW, ry + rowH - 2.0f), 7.0f, 7.0f), rowBg.get());
                }

                // Left Initial Square Badge (20x20, r=6) + Unread Dot (Screenshot 5)
                float bSize = compact ? 16.0f : 20.0f;
                float bx = cx + 6.0f;
                float by = ry + (rowH - bSize - 2.0f) * 0.5f;
                D2D1_COLOR_F bCol = ResolveNotifBadgeColor(n.appName, alpha);
                winrt::com_ptr<ID2D1SolidColorBrush> bBgBr, bFgBr;
                rt->CreateSolidColorBrush(D2D1::ColorF(bCol.r, bCol.g, bCol.b, 0.16f * alpha), bBgBr.put());
                rt->CreateSolidColorBrush(bCol, bFgBr.put());
                if (bBgBr) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, by, bx + bSize, by + bSize), compact ? 4.5f : 6.0f, compact ? 4.5f : 6.0f), bBgBr.get());
                std::wstring appInitial = L"N";
                if (!n.appName.empty()) {
                    std::wstring wApp = Utf8ToWide(n.appName);
                    for (wchar_t chA : wApp) {
                        if (chA > L' ') { appInitial = std::wstring(1, static_cast<wchar_t>(towupper(chA))); break; }
                    }
                }
                IDWriteTextFormat* initFmt = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
                if (initFmt && bFgBr) rt->DrawTextW(appInitial.c_str(), 1, initFmt, D2D1::RectF(bx, by, bx + bSize, by + bSize), bFgBr.get());
                if (!n.isRead) {
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx + bSize - 1.0f, by + 1.0f), 2.4f, 2.4f), accentBrush.get());
                }

                // Content Columns: Title left, "AppName · Time" or Hover × right
                float tx = bx + bSize + 8.0f;
                std::wstring wTitle = Utf8ToWide(n.title.empty() ? n.appName : n.title);
                std::wstring wBody = Utf8ToWide(n.body);
                std::wstring wRight = Utf8ToWide(n.appName + " \xC2\xB7 " + n.timeText);

                if (_smallBoldLeftFmt && _smallRightFmt) {
                    float metaRight = rhov ? (cx + rowW - 22.0f) : (cx + rowW - 6.0f);
                    float metaLeft = std::max(tx + 60.0f, metaRight - 115.0f);
                    rt->DrawTextW(wTitle.c_str(), static_cast<UINT32>(wTitle.size()), _smallBoldLeftFmt.get(),
                        D2D1::RectF(tx, ry + (compact ? 2.5f : 1.5f), metaLeft - 4.0f, ry + 16.5f),
                        !n.isRead ? whiteBrush.get() : mutedBrush.get());
                    rt->DrawTextW(wRight.c_str(), static_cast<UINT32>(wRight.size()), _smallRightFmt.get(),
                        D2D1::RectF(metaLeft, ry + (compact ? 2.5f : 1.5f), metaRight, ry + 16.5f), dimBrush.get());
                }
                if (!compact && !wBody.empty() && _smallLeftFmt) {
                    rt->DrawTextW(wBody.c_str(), static_cast<UINT32>(wBody.size()), _smallLeftFmt.get(),
                        D2D1::RectF(tx, ry + 15.0f, cx + rowW - 20.0f, ry + 29.0f), dimBrush.get());
                }

                if (rhov) {
                    float dx = cx + rowW - 18.0f;
                    float dy = ry + (rowH - 18.0f) * 0.5f;
                    bool dHov = IsPointInRect(_hoverDipX, _hoverDipY, dx, dy, 16, 16);
                    D2D1_COLOR_F rCol = D2D1::ColorF(0.94f, 0.27f, 0.27f, 1.0f);
                    if (dHov) FillSoftPill(rt, dx, dy, 16, 16, 8.0f, true, alpha, &rCol);
                    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::CloseX, dx + 4.5f, dy + 4.5f, 7.0f,
                                   dHov ? D2D1::ColorF(1.0f, 0.65f, 0.65f, alpha)
                                        : D2D1::ColorF(0.8f, 0.85f, 0.9f, alpha), false, 1.35f);
                }
                PushHit(_hits, cx + rowW - 21, ry, 21, rowH - 1.5f, "notif_dismiss", n.id);
                PushHit(_hits, cx, ry, rowW - 21, rowH - 1.5f, "notif_mark_read");

                if (!cards && i + 1 < _notifications.size()) {
                    rt->FillRectangle(D2D1::RectF(tx, ry + rowH - 1.5f, cx + rowW - 6, ry + rowH - 0.5f), trackBrush.get());
                }
            }
            rt->PopAxisAlignedClip();
            DrawSlimScrollbar(rt, cx + cw - 3.5f, listY + 2.0f, listH - 4.0f, _notifScrollOffset, maxScroll, listH, alpha);
        }
    }
    // =========================================================================
    // 6. TAB FILE SHELF (FileShelfView.xaml 1:1 — DropZone + 62x52 Horizontal Tiles)
    // =========================================================================
    else if (activeKey == "TabShelf") {
        float zoneH = std::max(44.0f, ch - 24.0f);
        {
            winrt::com_ptr<ID2D1SolidColorBrush> dzBg, dzBr;
            rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.047f * alpha), dzBg.put());
            rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.133f * alpha), dzBr.put());
            D2D1_ROUNDED_RECT drr = D2D1::RoundedRect(D2D1::RectF(cx, cy, cx + cw, cy + zoneH), 10.0f, 10.0f);
            if (dzBg) rt->FillRoundedRectangle(drr, dzBg.get());
            if (dzBr) rt->DrawRoundedRectangle(drr, dzBr.get(), 1.0f);
        }

        if (_shelfPaths.empty()) {
            // Centered Empty State matching Screenshot 9
            float midEmptyY = cy + zoneH * 0.5f - 10.0f;
            float headlineLeft = cx + cw * 0.5f - 82.0f;
            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::UploadTray, headlineLeft, midEmptyY + 2.0f, 12.0f, acCol, false, 1.35f);
            IDWriteTextFormat* tFmt = _titleLeftFmt ? _titleLeftFmt.get() : _smallBoldLeftFmt.get();
            if (tFmt) {
                const wchar_t* hTxt = L"Taruh folder, aplikasi, atau file";
                rt->DrawTextW(hTxt, static_cast<UINT32>(wcslen(hTxt)), tFmt,
                    D2D1::RectF(headlineLeft + 17.0f, midEmptyY, cx + cw - 8.0f, midEmptyY + 16.0f), whiteBrush.get());
            }
            if (_subFmt) {
                const wchar_t* subTxt = L"Klik shortcut untuk buka \x2022 + File / + Folder / Ctrl+V";
                rt->DrawTextW(subTxt, static_cast<UINT32>(wcslen(subTxt)), _subFmt.get(),
                    D2D1::RectF(cx + 8, midEmptyY + 18.0f, cx + cw - 8, midEmptyY + 32.0f), dimBrush.get());
            }
            PushHit(_hits, cx, cy, cw, zoneH, "shelf_add_file");
        } else if (_settings.shelfViewStyle == "CompactList") {
            float rowH = 22.0f;
            float maxScroll = std::max(0.0f, static_cast<float>(_shelfPaths.size()) * rowH - (zoneH - 8));
            _shelfScrollOffset = std::clamp(_shelfScrollOffset, 0.0f, maxScroll);
            float cardW = cw - (maxScroll > 1.0f ? 15.0f : 10.0f);
            rt->PushAxisAlignedClip(D2D1::RectF(cx + 4, cy + 4, cx + cw - 4, cy + zoneH - 4), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            for (size_t i = 0; i < _shelfPaths.size(); ++i) {
                float ry = cy + 5 + i * rowH - _shelfScrollOffset;
                if (ry + rowH < cy) continue;
                if (ry > cy + zoneH) break;
                bool hov = IsPointInRect(_hoverDipX, _hoverDipY, cx + 5, ry, cardW, rowH - 2.0f);
                FillGlassCard(rt, cx + 5, ry, cardW, rowH - 2.0f, 6.0f, hov, alpha);
                auto icon = EnsureFileIconBitmap(_shelfPaths[i]);
                if (icon) rt->DrawBitmap(icon.get(), D2D1::RectF(cx + 10, ry + 2, cx + 26, ry + 18), alpha);
                std::wstring nm = ResolveShelfDisplayName(_shelfPaths[i]);
                if (_smallLeftFmt) {
                    rt->DrawTextW(nm.c_str(), static_cast<UINT32>(nm.size()), _smallLeftFmt.get(),
                        D2D1::RectF(cx + 30, ry + 1, cx + cardW - 26, ry + rowH - 2), whiteBrush.get());
                }
                PushHit(_hits, cx + 5, ry, cardW - 24, rowH - 2.0f, "shelf_launch", _shelfPaths[i]);
                DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::CloseX, cx + cardW - 15, ry + 6, 8,
                               D2D1::ColorF(0.75f, 0.8f, 0.88f, alpha), false, 1.4f);
                PushHit(_hits, cx + cardW - 20, ry, 20, rowH - 2.0f, "shelf_remove", _shelfPaths[i]);
            }
            rt->PopAxisAlignedClip();
            DrawSlimScrollbar(rt, cx + cw - 4.5f, cy + 6.0f, zoneH - 12.0f, _shelfScrollOffset, maxScroll, zoneH - 8.0f, alpha);
        } else {
            // Horizontal Strip of 62x52 Icon+Name Tiles matching Screenshot 10 & FileShelfView.xaml
            float tileW = 62.0f;
            float tileH = 52.0f;
            float gapT = 6.0f;
            float totalW = static_cast<float>(_shelfPaths.size()) * (tileW + gapT) + gapT;
            float maxScroll = std::max(0.0f, totalW - (cw - 8.0f));
            _shelfScrollOffset = std::clamp(_shelfScrollOffset, 0.0f, maxScroll);
            float ty = cy + std::max(4.0f, (zoneH - tileH) * 0.5f);

            rt->PushAxisAlignedClip(D2D1::RectF(cx + 4, cy + 3, cx + cw - 4, cy + zoneH - 3), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            for (int i = 0; i < static_cast<int>(_shelfPaths.size()); ++i) {
                float tx = cx + 6.0f + i * (tileW + gapT) - _shelfScrollOffset;
                if (tx + tileW < cx) continue;
                if (tx > cx + cw) break;
                bool hov = IsPointInRect(_hoverDipX, _hoverDipY, tx, ty, tileW, tileH);
                {
                    winrt::com_ptr<ID2D1SolidColorBrush> tBg, tBr;
                    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, (hov ? 0.11f : 0.065f) * alpha), tBg.put());
                    rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, (hov ? 0.18f : 0.095f) * alpha), tBr.put());
                    D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(D2D1::RectF(tx, ty, tx + tileW, ty + tileH), 8.0f, 8.0f);
                    if (tBg) rt->FillRoundedRectangle(trr, tBg.get());
                    if (tBr) rt->DrawRoundedRectangle(trr, tBr.get(), 1.0f);
                }

                auto icon = EnsureFileIconBitmap(_shelfPaths[i]);
                if (icon) {
                    rt->DrawBitmap(icon.get(), D2D1::RectF(tx + tileW * 0.5f - 11.0f, ty + 7.0f, tx + tileW * 0.5f + 11.0f, ty + 29.0f), alpha);
                } else {
                    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::TabShelf, tx + tileW * 0.5f - 9.0f, ty + 9.0f, 18.0f,
                                   D2D1::ColorF(0.65f, 0.78f, 0.96f, alpha), false, 1.3f);
                }

                std::wstring nm = ResolveShelfDisplayName(_shelfPaths[i]);
                IDWriteTextFormat* nFmt = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
                if (nFmt) {
                    rt->DrawTextW(nm.c_str(), static_cast<UINT32>(nm.size()), nFmt,
                        D2D1::RectF(tx + 3.0f, ty + 32.0f, tx + tileW - 3.0f, ty + 49.0f), whiteBrush.get());
                }
                PushHit(_hits, tx, ty, tileW, tileH, "shelf_launch", _shelfPaths[i]);

                // Corner circular X button matching Screenshot 10
                float xCx = tx + tileW - 8.5f;
                float xCy = ty + 8.5f;
                bool xHov = IsPointInRect(_hoverDipX, _hoverDipY, tx + tileW - 15, ty + 2, 13, 13);
                winrt::com_ptr<ID2D1SolidColorBrush> xb;
                rt->CreateSolidColorBrush(xHov ? D2D1::ColorF(0.86f, 0.15f, 0.15f, alpha)
                                               : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.13f * alpha), xb.put());
                if (xb) rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(xCx, xCy), 6.2f, 6.2f), xb.get());
                DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::CloseX, tx + tileW - 11.5f, ty + 5.5f, 6.0f,
                               D2D1::ColorF(1, 1, 1, (xHov ? 1.0f : 0.85f) * alpha), false, 1.3f);
                PushHit(_hits, tx + tileW - 16, ty + 1, 15, 15, "shelf_remove", _shelfPaths[i]);
            }
            rt->PopAxisAlignedClip();
        }

        // Footer: Left "X shortcut" + Right [+ File] [+ Folder] [Bersihkan] (Screenshots 9 & 10)
        float bY = cy + ch - 19.0f;
        wchar_t cntBuf[32]{}; swprintf_s(cntBuf, L"%zu shortcut", _shelfPaths.size());
        if (_smallLeftFmt) {
            rt->DrawTextW(cntBuf, static_cast<UINT32>(wcslen(cntBuf)), _smallLeftFmt.get(),
                D2D1::RectF(cx + 2, bY, cx + 120, bY + 18), dimBrush.get());
        }
        auto drawSBtn = [&](float bx, float bw, const wchar_t* lbl, const std::string& act, bool enabled = true) {
            bool h = enabled && IsPointInRect(_hoverDipX, _hoverDipY, bx, bY, bw, 18);
            float op = enabled ? 1.0f : 0.45f;
            winrt::com_ptr<ID2D1SolidColorBrush> sBg, sBr;
            rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, (h ? 0.13f : 0.08f) * op * alpha), sBg.put());
            rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, (h ? 0.16f : 0.09f) * op * alpha), sBr.put());
            D2D1_ROUNDED_RECT srr = D2D1::RoundedRect(D2D1::RectF(bx, bY, bx + bw, bY + 17.5f), 8.0f, 8.0f);
            if (sBg) rt->FillRoundedRectangle(srr, sBg.get());
            if (sBr) rt->DrawRoundedRectangle(srr, sBr.get(), 0.9f);
            IDWriteTextFormat* bf = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
            if (bf) {
                winrt::com_ptr<ID2D1SolidColorBrush> fg;
                rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, (enabled ? (h ? 1.0f : 0.88f) : 0.55f) * alpha), fg.put());
                rt->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), bf, D2D1::RectF(bx, bY - 0.5f, bx + bw, bY + 17.5f), fg ? fg.get() : mutedBrush.get());
            }
            if (enabled) PushHit(_hits, bx, bY, bw, 19, act);
        };
        float cleanW = 58.0f;
        float fdrW = 58.0f;
        float filW = 46.0f;
        drawSBtn(cx + cw - filW - fdrW - cleanW - 10.0f, filW, L"+ File", "shelf_add_file", true);
        drawSBtn(cx + cw - fdrW - cleanW - 5.0f, fdrW, L"+ Folder", "shelf_add_folder", true);
        drawSBtn(cx + cw - cleanW, cleanW, L"Bersihkan", "shelf_clear", !_shelfPaths.empty());
    }
    // =========================================================================
    // 7. TAB NOTES (NotesView.xaml 1:1 + Saved Dot w/ Hover Tooltip + Taller Editor)
    // =========================================================================
    else if (activeKey == "TabNotes") {
        // Row 0: Left "Catatan" + Green/Amber Status Dot (hoverable tooltip) | Right Compact Ghost Actions
        IDWriteTextFormat* nHdrFmt = _titleLeftFmt ? _titleLeftFmt.get() : _smallBoldLeftFmt.get();
        if (nHdrFmt) {
            rt->DrawTextW(L"Catatan", 7, nHdrFmt, D2D1::RectF(cx + 2, cy, cx + 52, cy + 17), whiteBrush.get());
        }
        float dotCx = cx + 54.5f;
        float dotCy = cy + 8.5f;
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), 2.75f, 2.75f), _notesDirty ? amberBrush.get() : greenBrush.get());
        bool statusHov = IsPointInRect(_hoverDipX, _hoverDipY, cx, cy, 66.0f, 17.0f);
        PushHit(_hits, cx, cy, 66.0f, 17.0f, "notes_status_tip");

        auto drawNBtn = [&](float bx, float bw, const wchar_t* lbl, const std::string& act, bool isOn = false) {
            bool h = IsPointInRect(_hoverDipX, _hoverDipY, bx, cy, bw, 16.5f);
            winrt::com_ptr<ID2D1SolidColorBrush> nb;
            if (isOn) rt->CreateSolidColorBrush(D2D1::ColorF(acCol.r, acCol.g, acCol.b, (h ? 0.24f : 0.16f) * alpha), nb.put());
            else if (h) rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 0.10f * alpha), nb.put());
            if (nb) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, cy, bx + bw, cy + 16.5f), 5.0f, 5.0f), nb.get());
            IDWriteTextFormat* bf = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
            if (bf) {
                rt->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), bf, D2D1::RectF(bx, cy - 0.5f, bx + bw, cy + 16.5f),
                              isOn ? accentBrush.get() : (h ? whiteBrush.get() : mutedBrush.get()));
            }
            PushHit(_hits, bx, cy, bw, 17.5f, act);
        };

        auto drawNIcon = [&](float bx, VectorIconId iconId, const std::string& act, bool isOn = false, float iconOp = 0.85f) {
            bool h = IsPointInRect(_hoverDipX, _hoverDipY, bx, cy, 16.0f, 16.5f);
            if (isOn || h) {
                winrt::com_ptr<ID2D1SolidColorBrush> ib;
                rt->CreateSolidColorBrush(isOn ? D2D1::ColorF(acCol.r, acCol.g, acCol.b, 0.18f * alpha)
                                               : D2D1::ColorF(1, 1, 1, 0.10f * alpha), ib.put());
                if (ib) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, cy, bx + 16.0f, cy + 16.5f), 4.5f, 4.5f), ib.get());
            }
            DrawVectorIcon(rt, _d2d.Factory(), iconId, bx + 3.25f, cy + 3.5f, 9.5f,
                           isOn ? acCol : D2D1::ColorF(1, 1, 1, (h ? 0.98f : iconOp) * alpha), false, 1.25f);
            PushHit(_hits, bx, cy, 16.0f, 17.5f, act);
        };

        // Right-aligned toolbar cluster exact Screenshot 12 layout
        float copyX = cx + cw - 17.0f;
        float wrapX = copyX - 36.0f;
        float findX = wrapX - 18.0f;
        float undoX = findX - 18.0f;
        float sepX = undoX - 6.0f;
        float saveX = sepX - 42.0f;
        float openX = saveX - 33.0f;
        float newX = openX - 31.0f;

        drawNBtn(newX, 29.0f, L"Baru", "notes_new");
        drawNBtn(openX, 31.0f, L"Buka", "notes_open");
        drawNBtn(saveX, 40.0f, L"Simpan", "notes_save");
        rt->FillRectangle(D2D1::RectF(sepX, cy + 3.5f, sepX + 1.0f, cy + 12.5f), trackBrush.get());

        bool canUndo = _notesPopup.EditHandle() && (SendMessageW(_notesPopup.EditHandle(), EM_CANUNDO, 0, 0) != 0);
        drawNIcon(undoX, VectorIconId::UndoArrow, "notes_undo", false, canUndo ? 0.85f : 0.30f);
        drawNIcon(findX, VectorIconId::SearchGlass, "notes_toggle_find", _notesShowFind, 0.80f);
        drawNBtn(wrapX, 34.0f, L"Wrap", "notes_toggle_wrap", _notesData.wordWrap);
        drawNIcon(copyX, VectorIconId::CopyDocs, "notes_copy", false, 0.80f);

        // Focus-aware hairline separator (#5060A5FA blue while typing)
        {
            winrt::com_ptr<ID2D1SolidColorBrush> divBr;
            rt->CreateSolidColorBrush(_notesPopup.HasFocus()
                ? D2D1::ColorF(0x60 / 255.0f, 0xA5 / 255.0f, 0xFA / 255.0f, 0.32f * alpha)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.085f * alpha), divBr.put());
            if (divBr) rt->FillRectangle(D2D1::RectF(cx + 2, cy + 18.5f, cx + cw - 2, cy + 19.5f), divBr.get());
        }

        if (_notesShowFind) {
            FillGlassCard(rt, cx, cy + 20.5f, cw - 44.0f, 18.5f, 5.5f, false, alpha);
            drawNBtn(cx + cw - 40, 40, L"Lanjut", "notes_find_next");
        }

        // Seamless pure-black editor surface (Boxed only if explicitly chosen in Settings)
        float edY = cy + (_notesShowFind ? 41.0f : 21.5f);
        float edH = std::max(30.0f, (cy + ch) - edY);
        if (_settings.notesViewStyle == "Boxed") {
            FillGlassCard(rt, cx, edY, cw, edH, 8.0f, _notesPopup.HasFocus(), alpha);
        }

        // Custom dark floating 3px Direct2D scrollbar
        int firstLine = 0, visLines = 1, totLines = 1;
        _notesPopup.GetVerticalScrollMetrics(firstLine, visLines, totLines);
        float maxScrollLines = static_cast<float>(std::max(0, totLines - visLines));
        DrawSlimScrollbar(rt, cx + cw - 4.0f, edY + 3.0f, edH - 6.0f,
                          static_cast<float>(firstLine), maxScrollLines, static_cast<float>(visLines), alpha);

        // Hover Tooltip for Green/Amber Saved Dot (User Request #2)
        if (statusHov) {
            std::wstring tipTxt = _notesDirty ? L"Menyimpan..." : Utf8ToWide(_notesStatusMsg);
            if (tipTxt.empty()) tipTxt = L"Tersimpan otomatis";
            float tipW = std::min(150.0f, std::max(72.0f, static_cast<float>(tipTxt.size()) * 5.2f + 16.0f));
            float tipX = cx + 2.0f;
            float tipY = cy + 19.0f;
            winrt::com_ptr<ID2D1SolidColorBrush> tBg, tBr;
            rt->CreateSolidColorBrush(D2D1::ColorF(0.08f, 0.10f, 0.14f, 0.96f * alpha), tBg.put());
            rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f * alpha), tBr.put());
            D2D1_ROUNDED_RECT tr = D2D1::RoundedRect(D2D1::RectF(tipX, tipY, tipX + tipW, tipY + 17.0f), 5.5f, 5.5f);
            if (tBg) rt->FillRoundedRectangle(tr, tBg.get());
            if (tBr) rt->DrawRoundedRectangle(tr, tBr.get(), 0.9f);
            IDWriteTextFormat* tf = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
            if (tf) rt->DrawTextW(tipTxt.c_str(), static_cast<UINT32>(tipTxt.size()), tf,
                                  D2D1::RectF(tipX + 4, tipY, tipX + tipW - 4, tipY + 17.0f),
                                  _notesDirty ? amberBrush.get() : greenBrush.get());
        }
    }

    rt->PopAxisAlignedClip();

    // =========================================================================
    // BOTTOM VECTOR DOCK (MainWindow.xaml TabIconsPanel 1:1)
    // =========================================================================
    int nTabs = static_cast<int>(_visibleTabs.size());
    float tabW = 24.0f;
    float gap = 4.0f;
    float dockW = nTabs * tabW + std::max(0, nTabs - 1) * gap;
    float dockX = ox + (w - dockW) * 0.5f;
    float dockY = oy + h - 22.0f;

    for (int i = 0; i < nTabs; ++i) {
        float tx = dockX + i * (tabW + gap);
        bool active = (i == _currentTabIdx);
        bool hovered = IsPointInRect(_hoverDipX, _hoverDipY, tx, dockY, tabW, 18.0f);

        if (active || hovered) {
            winrt::com_ptr<ID2D1SolidColorBrush> tBg;
            rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, active ? (0.14f * alpha) : (0.10f * alpha)), tBg.put());
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, dockY, tx + tabW, dockY + 18.0f), 6.0f, 6.0f), tBg.get());
        }

        DrawVectorIcon(rt, _d2d.Factory(), TabVectorIcon(_visibleTabs[i]),
                       tx + 6.0f, dockY + 3.5f, 11.5f,
                       active ? D2D1::ColorF(1, 1, 1, alpha) : D2D1::ColorF(1, 1, 1, (hovered ? 0.85f : 0.40f) * alpha),
                       false, 1.3f);

        if (_visibleTabs[i] == "TabNotifications" && _settings.enableNotificationsModule && _notif.UnreadCount() > 0) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tx + tabW - 5.0f, dockY + 4.0f), 2.1f, 2.1f), accentBrush.get());
        } else if (_visibleTabs[i] == "TabTimer" && _timerRunning) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tx + tabW - 5.0f, dockY + 4.0f), 2.1f, 2.1f), amberBrush.get());
        }
        PushHit(_hits, tx, dockY - 2.0f, tabW, 21.0f, "select_tab", "", i);
    }
}

void NotchWindow::ApplySliderDragAt(double dipX) {
    if (_draggingSliderRect.w <= 1.0f) return;
    double ratio = std::clamp((dipX - _draggingSliderRect.x) / _draggingSliderRect.w, 0.0, 1.0);
    if (_draggingSliderAction == "music_seek" && _mediaState.hasSession && _mediaState.durationSec > 0.5) {
        _media.SeekSeconds(ratio * _mediaState.durationSec);
    } else if (_draggingSliderAction == "osd_slider") {
        int pct = static_cast<int>(std::llround(ratio * 100.0));
        if (_activeOsd.kind == SystemOsdKind::Volume) _osd.SetVolumePercent(pct);
        else if (_activeOsd.kind == SystemOsdKind::Brightness) _osd.SetBrightnessPercent(pct);
        SetTimer(_hwnd, 11, 1800, nullptr);
    }
}

bool NotchWindow::DispatchHitAction(const UiHitTarget& hit, double, double, bool isDoubleClick, bool isRightClick) {
    if (hit.action == "toggle_pin" && !isRightClick) { TogglePin(); return true; }
    if (hit.action == "prev_tab" && !isRightClick && !_visibleTabs.empty()) {
        int n = static_cast<int>(_visibleTabs.size());
        _currentTabIdx = (_currentTabIdx - 1 + n) % n;
        SyncHardwareDemandMode();
        SyncAnimatedTimers();
        SyncPopupEditors(false);
        Render();
        return true;
    }
    if (hit.action == "next_tab" && !isRightClick && !_visibleTabs.empty()) {
        int n = static_cast<int>(_visibleTabs.size());
        _currentTabIdx = (_currentTabIdx + 1) % n;
        SyncHardwareDemandMode();
        SyncAnimatedTimers();
        SyncPopupEditors(false);
        Render();
        return true;
    }
    if (hit.action == "select_tab" && !isRightClick && hit.index >= 0 && hit.index < static_cast<int>(_visibleTabs.size())) {
        _currentTabIdx = hit.index;
        SyncHardwareDemandMode();
        SyncAnimatedTimers();
        SyncPopupEditors(false);
        Render();
        return true;
    }
    if (hit.action == "notif_peek_open") {
        _hasQueuedPeekNotif = false;
        _peekTimeoutPaused = false;
        _notif.MarkAllRead();
        SwitchToTabKey("TabNotifications");
        TransitionToState(IslandVisualState::Expanded);
        return true;
    }
    if (hit.action == "notif_peek_dismiss") {
        _hasQueuedPeekNotif = false;
        _peekTimeoutPaused = false;
        if (!hit.arg.empty()) _notif.Dismiss(hit.arg);
        TransitionToState(IslandVisualState::Collapsed);
        EvaluateAutoVisibility();
        return true;
    }
    if (hit.action == "osd_toggle_mute") { _osd.ToggleMute(); return true; }
    if (hit.action == "music_playpause") { _media.TogglePlayPause(); return true; }
    if (hit.action == "music_prev") { _media.Previous(); return true; }
    if (hit.action == "music_next") { _media.Next(); return true; }
    if (hit.action == "music_toggle_lyrics") {
        bool cur = ShouldShowMusicLyricsPanel();
        if (cur) {
            _musicUserPinnedLyrics = false;
            _musicUserHidLyrics = true;
        } else {
            _musicUserPinnedLyrics = true;
            _musicUserHidLyrics = false;
        }
        Render();
        return true;
    }
    if (hit.action == "music_retry_lyrics" && _mediaState.hasSession) {
        _lyricsResult = {};
        _lyricsResult.isLoading = true;
        _lyricsScrollOffset = 0.0f;
        _lyricsManualScroll = false;
        _lyrics.RequestLyrics(_mediaState.title, _mediaState.artist, _mediaState.albumTitle,
                              _mediaState.durationSec, _settings.enableAsianLyricsSources, true);
        Render();
        return true;
    }
    if (hit.action == "lyrics_seek_line" && _lyricsResult.isSynced &&
        hit.index >= 0 && hit.index < static_cast<int>(_lyricsResult.lines.size())) {
        double sec = _lyricsResult.lines[static_cast<size_t>(hit.index)].timestampSec;
        _media.SeekSeconds(sec);
        _lyricsManualScroll = false;
        Render();
        return true;
    }
    if (hit.action == "open_url" && !hit.arg.empty()) {
        ShellExecuteW(_hwnd, L"open", Utf8ToWide(hit.arg).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return true;
    }
    if (hit.action == "notif_test") { _notif.TriggerTestNotification(); return true; }
    if (hit.action == "notif_mark_read") { _notif.MarkAllRead(); Render(); return true; }
    if (hit.action == "notif_clear_all") { _notif.ClearAll(); _notifScrollOffset = 0; Render(); return true; }
    if (hit.action == "notif_dismiss" && !hit.arg.empty()) { _notif.Dismiss(hit.arg); return true; }
    if (hit.action == "notif_enable_sync") {
        wchar_t exePath[MAX_PATH]{};
        if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) > 0) {
            std::wstring dir(exePath);
            size_t sl = dir.find_last_of(L"\\/");
            if (sl != std::wstring::npos) dir.resize(sl);
            std::wstring cand1 = dir + L"\\packaging\\sparse\\Register-SparseIdentity.ps1";
            std::wstring cand2 = dir + L"\\..\\..\\packaging\\sparse\\Register-SparseIdentity.ps1";
            std::wstring script = (GetFileAttributesW(cand1.c_str()) != INVALID_FILE_ATTRIBUTES) ? cand1 : cand2;
            if (GetFileAttributesW(script.c_str()) != INVALID_FILE_ATTRIBUTES) {
                std::wstring args = L"-NoProfile -ExecutionPolicy Bypass -File \"" + script + L"\"";
                ShellExecuteW(_hwnd, L"open", L"powershell.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
            } else {
                MessageBoxW(_hwnd,
                    L"Script packaging\\sparse\\Register-SparseIdentity.ps1 tidak ditemukan di folder instalasi.\n"
                    L"Notifikasi yang dihapus tetap tersimpan secara lokal di aplikasi.",
                    L"Sinkronisasi Windows Action Center", MB_OK | MB_ICONINFORMATION);
            }
        }
        return true;
    }

    if (hit.action == "todo_add") {
        // Inset editor strictly inside rounded border and left of the '+' button
        OpenInlinePopup(InlinePopupKind::TodoAdd, "", "", hit.x + 8.0f, hit.y + 3.0f, std::max(50.0f, hit.w - 30.0f), 15.0f);
        return true;
    }
    if (hit.action == "todo_toggle") {
        for (auto& t : _todos) {
            if (t.id == hit.arg) {
                t.isDone = !t.isDone;
                t.completedAt = t.isDone ? TodoService::NowIso8601() : "";
                break;
            }
        }
        TodoService::Save(_todos);
        Render();
        return true;
    }
    if ((hit.action == "todo_edit" && isDoubleClick) || hit.action == "todo_edit_btn") {
        UiHitTarget targetRect = hit;
        if (hit.action == "todo_edit_btn") {
            for (const auto& h : _hits) {
                if (h.action == "todo_edit" && h.arg == hit.arg) {
                    targetRect = h;
                    break;
                }
            }
        }
        for (const auto& t : _todos) {
            if (t.id == hit.arg) {
                OpenInlinePopup(InlinePopupKind::TodoEdit, t.title, t.id,
                                targetRect.x, targetRect.y, std::max(100.0f, targetRect.w), targetRect.h);
                break;
            }
        }
        return true;
    }
    if (hit.action == "todo_delete") {
        _todos.erase(std::remove_if(_todos.begin(), _todos.end(), [&](const auto& t) { return t.id == hit.arg; }), _todos.end());
        TodoService::Save(_todos);
        Render();
        return true;
    }
    if (hit.action == "todo_clear_done") {
        _todos.erase(std::remove_if(_todos.begin(), _todos.end(), [](const auto& t) { return t.isDone; }), _todos.end());
        TodoService::Save(_todos);
        Render();
        return true;
    }

    if (hit.action == "timer_mode_cd") { _timerModeStopwatch = false; ResetTimer(_timerPresetSec); return true; }
    if (hit.action == "timer_mode_sw") { _timerModeStopwatch = true; ResetTimer(_timerPresetSec); return true; }
    if (hit.action == "timer_preset" && hit.index > 0) { _timerModeStopwatch = false; ResetTimer(hit.index); return true; }
    if (hit.action == "timer_step") {
        if (!_timerRunning) {
            int cur = _timerPresetSec > 0 ? _timerPresetSec : static_cast<int>(std::llround(_timerRemainingSec));
            int rawNext = cur + hit.index;
            if (rawNext <= 0) {
                ResetTimer(0);
            } else {
                ResetTimer(std::clamp(rawNext, 5, 35999));
            }
        } else {
            int rawRem = static_cast<int>(std::llround(_timerRemainingSec)) + hit.index;
            _timerRemainingSec = std::clamp(static_cast<double>(rawRem), 1.0, 35999.0);
            int curRemInt = static_cast<int>(std::llround(_timerRemainingSec));
            if (curRemInt > _timerPresetSec) {
                _timerPresetSec = curRemInt;
            }
            Render();
        }
        return true;
    }
    if (hit.action == "timer_reset") {
        if (!_timerRunning && !_timerModeStopwatch &&
            std::abs(_timerRemainingSec - static_cast<double>(_timerPresetSec)) < 0.05) {
            _timerPresetSec = 0;
        }
        ResetTimer(_timerPresetSec);
        return true;
    }
    if (hit.action == "timer_lap" && _timerModeStopwatch) {
        _stopwatchLaps.insert(_stopwatchLaps.begin(), _stopwatchElapsedSec);
        if (_stopwatchLaps.size() > 50) _stopwatchLaps.pop_back();
        _stopwatchLapScroll = 0.0f;
        Render();
        return true;
    }
    if (hit.action == "timer_toggle") {
        if (_timerFinished && !_timerModeStopwatch) _timerRemainingSec = _timerPresetSec;
        _timerFinished = false;
        _timerRunning = !_timerRunning;
        _timerLastTick = std::chrono::steady_clock::now();
        if (_timerRunning) SetTimer(_hwnd, kTimerCountdown, 100, nullptr);
        else KillTimer(_hwnd, kTimerCountdown);
        Render();
        return true;
    }
    if (hit.action == "timer_custom" && !_timerRunning && !_timerModeStopwatch) {
        OpenInlinePopup(InlinePopupKind::TimerCustom, "5:00", "", hit.x, hit.y + 4, std::max(80.0f, hit.w), 24.0f);
        return true;
    }

    if (hit.action == "shelf_add_file") {
        wchar_t buf[2048]{};
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = _hwnd;
        ofn.lpstrFilter = L"Semua File & Shortcut (*.*)\0*.*\0Aplikasi & Shortcut (*.exe;*.lnk;*.url)\0*.exe;*.lnk;*.url\0";
        ofn.lpstrFile = buf;
        ofn.nMaxFile = 2048;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_NODEREFERENCELINKS;
        if (GetOpenFileNameW(&ofn)) AddShelfFiles({ WideToUtf8(buf) }, false);
        return true;
    }
    if (hit.action == "shelf_add_folder") {
        BROWSEINFOW bi{};
        bi.hwndOwner = _hwnd;
        bi.lpszTitle = L"Pilih Folder untuk Shelf";
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
        if (pidl) {
            wchar_t path[MAX_PATH]{};
            if (SHGetPathFromIDListW(pidl, path)) AddShelfFiles({ WideToUtf8(path) }, false);
            CoTaskMemFree(pidl);
        }
        return true;
    }
    if (hit.action == "shelf_paste") { PasteFilesOrTextToShelf(); return true; }
    if (hit.action == "shelf_clear") { _shelfPaths.clear(); _fileMetaCache.clear(); ShortcutsService::Save(_shelfPaths); Render(); return true; }
    if (hit.action == "shelf_reveal" && !hit.arg.empty()) {
        std::wstring param = L"/select,\"" + Utf8ToWide(hit.arg) + L"\"";
        ShellExecuteW(_hwnd, L"open", L"explorer.exe", param.c_str(), nullptr, SW_SHOWNORMAL);
        return true;
    }
    if (hit.action == "shelf_remove") {
        _shelfPaths.erase(std::remove(_shelfPaths.begin(), _shelfPaths.end(), hit.arg), _shelfPaths.end());
        _fileMetaCache.erase(hit.arg);
        ShortcutsService::Save(_shelfPaths);
        Render();
        return true;
    }
    if (hit.action == "shelf_launch" && !hit.arg.empty()) {
        if (isRightClick) {
            _shelfPaths.erase(std::remove(_shelfPaths.begin(), _shelfPaths.end(), hit.arg), _shelfPaths.end());
            ShortcutsService::Save(_shelfPaths);
            Render();
            return true;
        }
        ShellExecuteW(_hwnd, L"open", Utf8ToWide(hit.arg).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return true;
    }

    if (hit.action == "notes_new") {
        _notesData.content.clear();
        _notesData.activeFilePath.clear();
        _notesPopup.SetText("");
        _notesDirty = false;
        _notesStatusMsg = "Catatan baru";
        NotesService::Save(_notesData);
        Render();
        return true;
    }
    if (hit.action == "notes_open") {
        wchar_t buf[1024]{};
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = _hwnd;
        ofn.lpstrFilter = L"Text & Markdown (*.txt;*.md)\0*.txt;*.md\0All Files (*.*)\0*.*\0";
        ofn.lpstrFile = buf;
        ofn.nMaxFile = 1024;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
        if (GetOpenFileNameW(&ofn)) {
            std::string txt;
            if (ReadFileUtf8(buf, txt)) {
                _notesData.content = txt;
                _notesData.activeFilePath = WideToUtf8(buf);
                _notesPopup.SetText(txt);
                _notesPopup.GetCaretMetrics(_notesLine, _notesCol, _notesLineCount, _notesCharCount);
                NotesService::Save(_notesData);
                _notesStatusMsg = "Dibuka";
                Render();
            }
        }
        return true;
    }
    if (hit.action == "notes_save") {
        wchar_t buf[1024]{};
        if (!_notesData.activeFilePath.empty()) {
            std::wstring cur = Utf8ToWide(_notesData.activeFilePath);
            wcsncpy_s(buf, cur.c_str(), 1023);
        }
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = _hwnd;
        ofn.lpstrFilter = L"Text (*.txt)\0*.txt\0Markdown (*.md)\0*.md\0";
        ofn.lpstrFile = buf;
        ofn.nMaxFile = 1024;
        ofn.lpstrDefExt = L"txt";
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
        if (GetSaveFileNameW(&ofn) && WriteFileUtf8(buf, _notesData.content)) {
            _notesData.activeFilePath = WideToUtf8(buf);
            _notesDirty = false;
            NotesService::Save(_notesData);
            _notesStatusMsg = "Tersimpan ke file";
            Render();
        }
        return true;
    }
    if (hit.action == "notes_toggle_wrap") {
        _notesData.wordWrap = !_notesData.wordWrap;
        _notesPopup.SetWordWrap(_notesData.wordWrap);
        NotesService::Save(_notesData);
        Render();
        return true;
    }
    if (hit.action == "notes_toggle_find") {
        _notesShowFind = !_notesShowFind;
        Render();
        if (_notesShowFind && _findPopup.Handle()) {
            SetForegroundWindow(_findPopup.Handle());
            SetFocus(_findPopup.EditHandle());
        }
        return true;
    }
    if (hit.action == "notes_find_next") { _notesPopup.FindAndSelectNext(_findPopup.GetText()); return true; }
    if (hit.action == "notes_copy") {
        std::wstring w = Utf8ToWide(_notesData.content);
        if (OpenClipboard(_hwnd)) {
            EmptyClipboard();
            size_t bytes = (w.size() + 1) * sizeof(wchar_t);
            HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
            if (hg) {
                void* p = GlobalLock(hg);
                if (p) { std::memcpy(p, w.c_str(), bytes); GlobalUnlock(hg); SetClipboardData(CF_UNICODETEXT, hg); }
            }
            CloseClipboard();
            _notesStatusMsg = "Disalin ke clipboard";
            Render();
        }
        return true;
    }
    if (hit.action == "notes_undo") {
        if (_notesPopup.EditHandle()) {
            SendMessageW(_notesPopup.EditHandle(), EM_UNDO, 0, 0);
        }
        return true;
    }
    if (hit.action == "notes_status_tip") {
        if (_notesDirty) {
            _notesData.updatedAt = TodoService::NowIso8601();
            NotesService::Save(_notesData);
            _notesDirty = false;
            _notesStatusMsg = "Tersimpan otomatis";
            Render();
        }
        return true;
    }
    if (hit.action == "sys_toggle_view") {
        _sysShowProcesses = !_sysShowProcesses;
        _sysScrollOffset = 0.0f;
        Render();
        return true;
    }
    if (hit.action == "sys_open_taskmgr") {
        ShellExecuteW(_hwnd, L"open", L"taskmgr.exe", nullptr, nullptr, SW_SHOWNORMAL);
        return true;
    }
    if (hit.action == "sys_open_resmon") {
        ShellExecuteW(_hwnd, L"open", L"perfmon.exe", L"/res", nullptr, SW_SHOWNORMAL);
        return true;
    }

    return false;
}

} // namespace pn
