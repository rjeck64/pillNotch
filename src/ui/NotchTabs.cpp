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
    return NotchWindow::ResolveNotifAccentColor(appName, alpha);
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

std::wstring FormatIsoTimeShort(const std::string& iso) {
    if (iso.empty()) return L"";
    size_t tPos = iso.find('T');
    if (tPos != std::string::npos && tPos + 5 < iso.size()) {
        return Utf8ToWide(iso.substr(tPos + 1, 5));
    }
    return iso.size() >= 5 ? Utf8ToWide(iso.substr(0, 5)) : Utf8ToWide(iso);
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
    if (key == "TabDevices") return VectorIconId::TabDevices;
    if (key == "TabSystem") return VectorIconId::TabSystem;
    if (key == "TabTimer") return VectorIconId::TabTimer;
    if (key == "TabShelf") return VectorIconId::TabShelf;
    if (key == "TabNotes") return VectorIconId::TabNotes;
    if (key == "TabTodo") return VectorIconId::TabTodo;
    if (key == "TabNotifications") return VectorIconId::TabNotifications;
    return VectorIconId::TabMusic;
}

std::wstring TabDisplayTitle(const std::string& key) {
    if (key == "TabMusic") return L"Musik";
    if (key == "TabDevices") return L"Perangkat";
    if (key == "TabSystem") return L"Sistem";
    if (key == "TabTimer") return L"Timer";
    if (key == "TabShelf") return L"File Shelf";
    if (key == "TabNotes") return L"Catatan";
    if (key == "TabTodo") return L"To-Do";
    if (key == "TabNotifications") return L"Notifikasi";
    return L"PillNotch";
}

VectorIconId DeviceCategoryIcon(DeviceCategory cat) {
    switch (cat) {
        case DeviceCategory::Laptop: return VectorIconId::DeviceLaptop;
        case DeviceCategory::Mouse: return VectorIconId::DeviceMouse;
        case DeviceCategory::Headset: return VectorIconId::DeviceHeadset;
        case DeviceCategory::Earbuds: return VectorIconId::DeviceEarbuds;
        case DeviceCategory::Keyboard: return VectorIconId::DeviceKeyboard;
        case DeviceCategory::Gamepad: return VectorIconId::DeviceGamepad;
        case DeviceCategory::Speaker: return VectorIconId::SpeakerOn;
        default: return VectorIconId::DeviceBluetooth;
    }
}

std::wstring DeviceTransportShort(DeviceTransport tr) {
    switch (tr) {
        case DeviceTransport::Internal: return L"PC";
        case DeviceTransport::Bluetooth: return L"BT";
        case DeviceTransport::Dongle24G: return L"2.4G";
        case DeviceTransport::Usb: return L"USB";
        case DeviceTransport::XInput: return L"PAD";
        default: return L"DEV";
    }
}

D2D1_COLOR_F BatteryStatusColor(int pct, bool charging, float alpha) {
    if (charging) return D2D1::ColorF(0.20f, 0.85f, 0.56f, alpha);
    if (pct < 0) return D2D1::ColorF(0.38f, 0.65f, 0.98f, alpha);
    if (pct <= 15) return D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha);
    if (pct <= 35) return D2D1::ColorF(0.98f, 0.75f, 0.14f, alpha);
    return D2D1::ColorF(0.20f, 0.83f, 0.60f, alpha);
}

void DrawMiniBatteryRing(ID2D1DCRenderTarget* rt, D2DRenderer& d2d, float cx, float cy, float radius,
                         int pct, bool charging, float alpha) {
    if (!rt) return;
    D2D1_COLOR_F col = BatteryStatusColor(pct, charging, alpha);
    ID2D1SolidColorBrush* trBr = d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f * alpha), 14);
    ID2D1SolidColorBrush* fgBr = d2d.SolidBrush(col, 15);
    if (trBr) rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), trBr, 1.75f);
    float ratio = (pct >= 0) ? std::clamp(pct / 100.0f, 0.04f, 1.0f) : 1.0f;
    winrt::com_ptr<ID2D1PathGeometry> arc;
    if (fgBr && d2d.BuildArcGeometry(cx, cy, radius, -90.0f, std::min(359.7f, ratio * 359.8f), arc) && arc) {
        DrawRoundStrokedGeometry(rt, d2d.Factory(), arc.get(), fgBr, 1.85f);
    }
    if (charging) {
        DrawVectorIcon(rt, d2d.Factory(), VectorIconId::PowerBolt, cx - 3.0f, cy - 3.0f, 6.0f, col, true, 1.0f);
    } else if (fgBr) {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 1.6f, 1.6f), fgBr);
    }
}

void FormatStatusDateTime(std::wstring& outDate, std::wstring& outTime) {
    static const wchar_t* kDays[] = { L"Min", L"Sen", L"Sel", L"Rab", L"Kam", L"Jum", L"Sab" };
    static const wchar_t* kMonths[] = { L"", L"Jan", L"Feb", L"Mar", L"Apr", L"Mei", L"Jun", L"Jul", L"Agu", L"Sep", L"Okt", L"Nov", L"Des" };
    SYSTEMTIME st{};
    GetLocalTime(&st);
    const wchar_t* day = (st.wDayOfWeek < 7) ? kDays[st.wDayOfWeek] : L"";
    const wchar_t* mon = (st.wMonth >= 1 && st.wMonth <= 12) ? kMonths[st.wMonth] : L"";
    wchar_t dBuf[32]{};
    wchar_t tBuf[16]{};
    std::swprintf(dBuf, 32, L"%s %d %s %d", day, st.wDay, mon, st.wYear);
    std::swprintf(tBuf, 16, L"%02d:%02d", st.wHour, st.wMinute);
    outDate = dBuf;
    outTime = tBuf;
}

void PushHit(std::vector<UiHitTarget>& hits, float x, float y, float w, float h,
             const std::string& action, const std::string& arg = "", int index = -1) {
    hits.push_back({ x, y, w, h, action, arg, index });
}

void DrawAreaSparkline(ID2D1DCRenderTarget* rt, D2DRenderer& d2d, const D2D1_COLOR_F& col,
                       float x, float y, float w, float h, const std::vector<double>& values, float alpha) {
    ID2D1Factory* factory = d2d.Factory();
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

        ID2D1SolidColorBrush* fillBrush = d2d.SolidBrush(D2D1::ColorF(col.r, col.g, col.b, 0.16f * alpha), 14);
        ID2D1SolidColorBrush* strokeBrush = d2d.SolidBrush(D2D1::ColorF(col.r, col.g, col.b, alpha), 15);
        if (fillBrush) rt->FillGeometry(areaGeom.get(), fillBrush);
        if (strokeBrush) rt->DrawGeometry(lineGeom.get(), strokeBrush, 1.3f);
    }
}

} // namespace

const std::string& NotchWindow::CurrentTabKey() const {
    static const std::string kFallback = "TabMusic";
    if (_visibleTabs.empty()) return kFallback;
    int idx = std::clamp(_currentTabIdx, 0, static_cast<int>(_visibleTabs.size()) - 1);
    return _visibleTabs[static_cast<size_t>(idx)];
}

void NotchWindow::SwitchToTabIndex(int newIdx, int directionHint) {
    if (_visibleTabs.empty()) return;
    int n = static_cast<int>(_visibleTabs.size());
    newIdx = ((newIdx % n) + n) % n;
    if (newIdx == _currentTabIdx) return;

    int oldIdx = _currentTabIdx;
    std::string oldKey = CurrentTabKey();
    int dir = (directionHint != 0) ? directionHint : ((newIdx > oldIdx) ? 1 : -1);
    _currentTabIdx = newIdx;
    SyncLyricsPanelAnim(false);

    if (_visualState == IslandVisualState::Expanded && !_isAutoHidden && _hwnd) {
        _prevTabKey = oldKey;
        _prevTabIdx = oldIdx;
        _tabTransitionDir = dir;
        _tabAnim = 0.0;
        _tabAnimVel = 0.0;
        EnsureAnimLoopStarted();
        _tabAnimActive = true;
        SyncPopupEditors(true);
        SetAnimLoopActive(true);
        TriggerBubblePulse(85.0, -34.0, 3.0);
    } else {
        _prevTabKey.clear();
        _prevTabIdx = -1;
        _tabAnim = 1.0;
        _tabAnimVel = 0.0;
        _tabAnimActive = false;
    }

    SyncHardwareDemandMode();
    SyncAnimatedTimers();
    if (!_tabAnimActive) SyncPopupEditors(false);
    Render();
}

void NotchWindow::SwitchToTabKey(const std::string& key) {
    for (int i = 0; i < static_cast<int>(_visibleTabs.size()); ++i) {
        if (_visibleTabs[i] == key) {
            SwitchToTabIndex(i, 0);
            return;
        }
    }
}

void NotchWindow::SyncHardwareDemandMode() {
    bool isExpandedVisible = !_isAutoHidden && _visualState == IslandVisualState::Expanded;
    bool needFull = isExpandedVisible &&
                    CurrentTabKey() == "TabSystem" &&
                    _settings.enableMonitorModule;
    _hw.SetDemandMode(needFull ? HardwareDemandMode::FullMetrics : HardwareDemandMode::Paused, needFull);

    bool needDevicesFast = isExpandedVisible &&
                           CurrentTabKey() == "TabDevices" &&
                           _settings.enableDevicesModule;
    _devices.SetExpandedDevicesTab(needDevicesFast);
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

void NotchWindow::EnsureNotesPopup() {
    if (_notesPopup.Handle() || !_hwnd) return;
    _notesPopup.Create(_hwnd, true, _notesData.wordWrap, true);
    _notesPopup.SetFontSizePt(_notesData.fontSize, _screen.scaleX);
    _notesPopup.SetPlaceholder(L"Tulis catatan cepat di sini... (Ctrl+F cari)");
    _notesPopup.SetText(_notesData.content);
    _notesPopup.onScrollChanged = [this]() {
        if (!_springActive) Render();
    };
    _notesPopup.onTextChanged = [this](const std::string& text) {
        if (_notesData.content != text) {
            _notesData.content = text;
            _notesDirty = true;
            _notesStatusMsg = "Menyimpan...";
            SetTimer(_hwnd, kTimerNotesAutoSave, 650, nullptr);
        }
        _notesPopup.GetCaretMetrics(_notesLine, _notesCol, _notesLineCount, _notesCharCount);
        Render();
    };
    _notesPopup.onFocusChanged = [this](bool) {
        Render();
    };
    _notesPopup.GetCaretMetrics(_notesLine, _notesCol, _notesLineCount, _notesCharCount);
}

void NotchWindow::EnsureFindPopup() {
    if (_findPopup.Handle() || !_hwnd) return;
    _findPopup.Create(_hwnd, false, false);
    _findPopup.SetFontSizePt(9.5, _screen.scaleX);
    _findPopup.onSubmitted = [this](const std::string& needle) {
        if (_notesPopup.Handle()) _notesPopup.FindAndSelectNext(needle);
    };
    _findPopup.onCancelled = [this]() {
        _notesShowFind = false;
        _findPopup.Hide();
        Render();
    };
}

void NotchWindow::EnsureInlinePopup() {
    if (_inlinePopup.Handle() || !_hwnd) return;
    _inlinePopup.Create(_hwnd, false, false);
    _inlinePopup.SetFontSizePt(9.3, _screen.scaleX);
    _inlinePopup.onSubmitted = [this](const std::string&) {
        CloseInlinePopup(true);
    };
    _inlinePopup.onCancelled = [this]() {
        CloseInlinePopup(false);
    };
    _inlinePopup.onFocusChanged = [this](bool focused) {
        if (!focused && _inlineKind != InlinePopupKind::None) {
            bool commit = false;
            if (_inlineKind == InlinePopupKind::TodoAdd && _hwnd) {
                POINT pt{};
                if (GetCursorPos(&pt) && ScreenToClient(_hwnd, &pt)) {
                    double dx = pt.x / _screen.scaleX;
                    double dy = pt.y / _screen.scaleY;
                    if (dx >= _inlineRect.x + _inlineRect.w - 4.0 &&
                        dx <= _inlineRect.x + _inlineRect.w + 30.0 &&
                        dy >= _inlineRect.y - 4.0 &&
                        dy <= _inlineRect.y + _inlineRect.h + 4.0) {
                        commit = true;
                    }
                }
            }
            CloseInlinePopup(commit);
        }
    };
}

void NotchWindow::SyncPopupEditors(bool forceHide) {
    if (!_hwnd) return;
    bool showNotes = !forceHide && !_isAutoHidden && !_springActive && !_tabAnimActive &&
                     _visualState == IslandVisualState::Expanded &&
                     CurrentTabKey() == "TabNotes" &&
                     _inlineKind == InlinePopupKind::None;

    if (!showNotes) {
        _notesPopup.Hide();
        _findPopup.Hide();
    } else {
        EnsureNotesPopup();
        double w = _animW;
        double h = _animH;
        double ox = (_winW - w) * 0.5;
        double oy = (_settings.displayMode == NotchDisplayMode::FloatingPill ? _settings.pillTopMargin : 0.0);

        POINT originPx{ 0, 0 };
        ClientToScreen(_hwnd, &originPx);

        double cx = ox + 40.0;
        double cy = oy + 30.0 + 21.0;
        double cw = std::max(80.0, w - 86.0);

        if (_notesShowFind) {
            EnsureFindPopup();
            int fx = originPx.x + static_cast<int>(std::llround(cx * _screen.scaleX));
            int fy = originPx.y + static_cast<int>(std::llround((oy + 30.0 + 20.5) * _screen.scaleY));
            int fw = static_cast<int>(std::llround((cw - 44.0) * _screen.scaleX));
            int fh = static_cast<int>(std::llround(18.0 * _screen.scaleY));
            _findPopup.SetColors(RGB(14, 14, 16), RGB(241, 245, 249));
            _findPopup.ShowAtScreenRect(fx, fy, fw, fh, false, _screen.scaleX);
            cy = oy + 30.0 + 41.0;
        } else {
            _findPopup.Hide();
        }

        // Fit strictly inside Band 2 anchored to base expandedHeight
        double bottomLimit = oy + std::min(_settings.expandedHeight, h) - 22.0;
        double ch = std::max(30.0, bottomLimit - cy);
        int nx = originPx.x + static_cast<int>(std::llround(cx * _screen.scaleX));
        int ny = originPx.y + static_cast<int>(std::llround(cy * _screen.scaleY));
        int nw = static_cast<int>(std::llround(cw * _screen.scaleX));
        int nh = static_cast<int>(std::llround(ch * _screen.scaleY));

        // Pure jet-black seamless canvas for Notes editor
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
    EnsureInlinePopup();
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
    if (!_mediaState.hasSession || !_mediaState.artBgra || _mediaState.artBgra->empty() ||
        _mediaState.artWidth <= 0 || _mediaState.artHeight <= 0) {
        _cachedArtBitmap = nullptr;
        _cachedArtVersion = 0;
        return nullptr;
    }
    if (_cachedArtBitmap && _cachedArtVersion == _mediaState.artVersion) {
        return _cachedArtBitmap;
    }
    _cachedArtBitmap = _d2d.CreateBitmapFromBgra(_mediaState.artWidth, _mediaState.artHeight, _mediaState.artBgra->data());
    _cachedArtVersion = _mediaState.artVersion;
    return _cachedArtBitmap;
}

D2D1_COLOR_F NotchWindow::ResolveNotifAccentColor(const std::string& appName, float alpha) {
    std::string lower = appName;
    for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    auto hexCol = [&](uint8_t r, uint8_t g, uint8_t b) {
        return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, alpha);
    };
    if (lower.find("whatsapp") != std::string::npos) return hexCol(0x25, 0xD3, 0x66);
    if (lower.find("discord") != std::string::npos) return hexCol(0x81, 0x8C, 0xF8);
    if (lower.find("telegram") != std::string::npos) return hexCol(0x38, 0xBD, 0xF8);
    if (lower.find("instagram") != std::string::npos) return hexCol(0xF4, 0x72, 0xB6);
    if (lower.find("messenger") != std::string::npos) return hexCol(0x60, 0xA5, 0xFA);
    if (lower.find("youtube") != std::string::npos) return hexCol(0xF8, 0x71, 0x71);
    if (lower.find("spotify") != std::string::npos) return hexCol(0x22, 0xC5, 0x5E);
    if (lower.find("steam") != std::string::npos || lower.find("code") != std::string::npos ||
        lower.find("antigravity") != std::string::npos) {
        return hexCol(0x38, 0xBD, 0xF8);
    }
    if (lower.find("snip") != std::string::npos || lower.find("screen") != std::string::npos ||
        lower.find("claude") != std::string::npos) {
        return hexCol(0xFB, 0xBF, 0x24);
    }
    if (lower.find("security") != std::string::npos || lower.find("defender") != std::string::npos) return hexCol(0xF8, 0x71, 0x71);
    if (lower.find("chatgpt") != std::string::npos || lower.find("openai") != std::string::npos) return hexCol(0x10, 0xB9, 0x81);
    if (lower.find("timer") != std::string::npos) return hexCol(0x22, 0xD3, 0xEE);
    if (lower.find("firefox") != std::string::npos || lower.find("brave") != std::string::npos) return hexCol(0xFB, 0x92, 0x3C);
    if (lower.find("mail") != std::string::npos || lower.find("outlook") != std::string::npos ||
        lower.find("chrome") != std::string::npos || lower.find("edge") != std::string::npos ||
        lower.find("pillnotch") != std::string::npos) {
        return hexCol(0x60, 0xA5, 0xFA);
    }

    // Deterministic vibrant accent color for any other app so it never blends into dark backgrounds
    static const uint32_t kPalette[] = {
        0x60A5FAu, 0x34D399u, 0xA78BFAu, 0x38BDF8u, 0xF472B6u, 0xFBBF24u, 0x2DD4BFu
    };
    uint32_t h = 2166136261u;
    for (unsigned char c : lower) {
        h ^= c;
        h *= 16777619u;
    }
    uint32_t rgb = kPalette[h % (sizeof(kPalette) / sizeof(kPalette[0]))];
    return hexCol(static_cast<uint8_t>((rgb >> 16) & 0xFF),
                  static_cast<uint8_t>((rgb >> 8) & 0xFF),
                  static_cast<uint8_t>(rgb & 0xFF));
}

winrt::com_ptr<ID2D1Bitmap> NotchWindow::EnsureNotifAvatarBitmap() {
    if (_peekNotif.imagePath.empty()) {
        _cachedNotifAvatarBitmap = nullptr;
        _cachedNotifAvatarPath.clear();
        return nullptr;
    }
    if (_cachedNotifAvatarPath == _peekNotif.imagePath) {
        return _cachedNotifAvatarBitmap;
    }
    _cachedNotifAvatarPath = _peekNotif.imagePath;
    _cachedNotifAvatarBitmap = _d2d.CreateBitmapFromFileSquare(Utf8ToWide(_peekNotif.imagePath), 96);
    return _cachedNotifAvatarBitmap;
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
        ID2D1SolidColorBrush* eyeBr = _d2d.SolidBrush(ec, 0);
        ID2D1SolidColorBrush* glowBr = _d2d.SolidBrush(gc, 1);
        if (glowBr && _eyeScaleY > 0.35f) {
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(ex - 1.3f, eyeY - 1.0f, ex + eyeW + 1.3f, eyeY + eyeH + 1.0f), 2.3f, 2.3f),
                glowBr);
        }
        if (eyeBr) {
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(ex, eyeY, ex + eyeW, eyeY + eyeH), 1.3f, 1.3f),
                eyeBr);
        }
    };
    drawPeekEye(midX - 4.5f, leftEyeCol, leftGlowCol);
    drawPeekEye(midX + 1.9f, rightEyeCol, rightGlowCol);
}

void NotchWindow::RenderCollapsedContent(ID2D1DCRenderTarget* rt, float ox, float oy, float w, float h, float alpha, uint32_t accentArgb) {
    ID2D1SolidColorBrush* whiteBrush = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha), 0);
    ID2D1SolidColorBrush* mutedBrush = _d2d.SolidBrush(D2D1::ColorF(0.69f, 0.72f, 0.78f, alpha), 1);

    int pendingTodos = 0;
    for (const auto& t : _todos) if (!t.isDone) ++pendingTodos;
    int unreadNotif = _settings.enableNotificationsModule ? _notif.UnreadCount() : 0;
    bool showTodo = _settings.enableTodoModule && pendingTodos > 0;
    bool showTimer = _timerRunning || _timerFinished;

    if (ShouldShowMediaInCollapsedPill()) {
        // Collapsed media mini-status bar with optional Timer & Notification badges
        float artSize = std::min(17.0f, std::max(12.0f, h - 10.0f));
        float artX = ox + 10.0f;
        float artY = oy + (h - artSize) * 0.5f;
        auto artBmp = EnsureMediaArtBitmap();
        if (artBmp) {
            DrawRoundedBitmap(rt, artBmp.get(), artX, artY, artSize, artSize, 4.5f, alpha);
        } else {
            if (auto* artBg = _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, 0.13f * alpha), 2)) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(artX, artY, artX + artSize, artY + artSize), 4.5f, 4.5f), artBg);
            }
            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::TabMusic, artX + 3.5f, artY + 3.5f, artSize - 7.0f,
                           D2D1::ColorF(1, 1, 1, 0.8f * alpha), false, 1.2f);
        }
        if (unreadNotif > 0) {
            ID2D1SolidColorBrush* blkBr = _d2d.SolidBrush(D2D1::ColorF(0, 0, 0, alpha), 3);
            ID2D1SolidColorBrush* blueDotBr = _d2d.SolidBrush(D2D1::ColorF(0.38f, 0.65f, 0.98f, alpha), 4);
            float dx = artX + artSize - 1.0f;
            float dy = artY + 1.0f;
            if (blkBr) rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy), 3.3f, 3.3f), blkBr);
            if (blueDotBr) rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy), 2.2f, 2.2f), blueDotBr);
        }

        // Right Timer countdown badge (when active concurrently with music) + 5-bar waveform
        float rightEdge = ox + w - 10.0f;
        if (showTimer) {
            double dispRem = _timerRunning ? std::ceil(std::max(0.0, _timerRemainingSec) - 0.02) : _timerRemainingSec;
            std::wstring rem = _timerModeStopwatch ? FormatSecondsClock(_stopwatchElapsedSec) : FormatSecondsClock(dispRem);
            float timerW = std::max(34.0f, static_cast<float>(rem.size()) * 6.0f + 4.0f);
            ID2D1SolidColorBrush* tFg = _d2d.SolidBrush(
                _timerFinished ? D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha) : ArgbToColorF(accentArgb, alpha), 5);
            if (_smallRightFmt && tFg) {
                rt->DrawTextW(rem.c_str(), static_cast<UINT32>(rem.size()), _smallRightFmt.get(),
                    D2D1::RectF(rightEdge - timerW, oy, rightEdge, oy + h), tFg);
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
            ID2D1SolidColorBrush* eqBr = _mediaState.isPlaying ? whiteBrush : mutedBrush;
            if (eqBr) {
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(bx, eqMidY - barH * 0.5f, bx + 2.0f, eqMidY + barH * 0.5f), 1.0f, 1.0f),
                    eqBr);
            }
        }

        // Active synced lyric or track title centered cleanly between art and right controls
        bool isSyncedLyric = false;
        std::string displayStr = GetCollapsedMediaBannerText(isSyncedLyric);
        std::wstring wTitle = Utf8ToWide(displayStr);
        IDWriteTextFormat* bannerFmt = _collapsedLyricFmt ? _collapsedLyricFmt.get() : _titleFmt.get();
        if (bannerFmt) {
            ID2D1SolidColorBrush* lyricCol = isSyncedLyric
                ? _d2d.SolidBrush(D2D1::ColorF(0.84f, 0.94f, 1.0f, alpha), 6)
                : nullptr;
            ID2D1SolidColorBrush* txtBr = lyricCol ? lyricCol : whiteBrush;
            if (txtBr) {
                rt->DrawTextW(wTitle.c_str(), static_cast<UINT32>(wTitle.size()), bannerFmt,
                    D2D1::RectF(artX + artSize + 6.0f, oy + 1.0f, eqX - 6.0f, oy + h - 1.0f), txtBr);
            }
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

        ID2D1SolidColorBrush* trBr = _d2d.SolidBrush(ringTrackCol, 7);
        ID2D1SolidColorBrush* arcBr = _d2d.SolidBrush(ringArcCol, 8);
        ID2D1SolidColorBrush* lblBr = _d2d.SolidBrush(labelCol, 9);
        ID2D1SolidColorBrush* numBr = _d2d.SolidBrush(_timerFinished ? D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha) : D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha), 10);
        ID2D1SolidColorBrush* badgeBr = _d2d.SolidBrush(D2D1::ColorF(0x22 / 255.0f, 0xD3 / 255.0f, 0xEE / 255.0f, 0.88f * alpha), 11);

        if (trBr) rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rCx, rCy), ringR, ringR), trBr, 1.9f);
        if (pct > 0.01f && arcBr) {
            winrt::com_ptr<ID2D1PathGeometry> arcGeom;
            if (_d2d.BuildArcGeometry(rCx, rCy, ringR, -90.0f, std::min(359.7f, pct * 359.8f), arcGeom) && arcGeom) {
                DrawRoundStrokedGeometry(rt, _d2d.Factory(), arcGeom.get(), arcBr, 1.9f);
            }
        }
        if (arcBr) rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rCx, rCy), 1.9f, 1.9f), arcBr);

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
                (_timerModeStopwatch && !_stopwatchLaps.empty() && badgeBr) ? badgeBr : lblBr);
        }
        IDWriteTextFormat* numFmt = _collapsedTimerNumFmt ? _collapsedTimerNumFmt.get() : _smallRightFmt.get();
        if (numFmt && numBr) {
            rt->DrawTextW(timeText.c_str(), static_cast<UINT32>(timeText.size()), numFmt,
                D2D1::RectF(numLeft, oy, ox + w - 12.0f, oy + h), numBr);
        }

        // Subtle bottom hairline progress track inside the capsule
        float barMargin = 18.0f;
        if (w > barMargin * 2.0f + 24.0f) {
            float bx0 = ox + barMargin;
            float bw = w - barMargin * 2.0f;
            float by = oy + h - 2.6f;
            if (auto* barTrackBr = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f * alpha), 12)) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx0, by, bx0 + bw, by + 1.3f), 0.65f, 0.65f), barTrackBr);
            }
            if (pct > 0.01f && arcBr) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx0, by, bx0 + bw * pct, by + 1.3f), 0.65f, 0.65f), arcBr);
            }
        }
        return;
    }

    // Idle mode: Clock + Battery Ring <-> Expressive Companion Eyes when user is idle
    SYSTEMTIME stCur{};
    GetLocalTime(&stCur);
    if (_cachedStatusMinute != stCur.wMinute || _cachedStatusTime.empty()) {
        _cachedStatusMinute = stCur.wMinute;
        FormatStatusDateTime(_cachedStatusDate, _cachedStatusTime);
        IDWriteTextFormat* hdrTitleFmt = _titleLeftFmt ? _titleLeftFmt.get() : _smallBoldLeftFmt.get();
        _cachedStatusDateW = static_cast<float>(MeasureTextWidthDip(WideToUtf8(_cachedStatusDate), _smallLeftFmt.get(), 140.0));
        _cachedStatusTimeW = static_cast<float>(MeasureTextWidthDip(WideToUtf8(_cachedStatusTime), hdrTitleFmt, 60.0));
    }
    const std::wstring& timeStr = _cachedStatusTime;

    int batPct = _laptopBatt.batteryPercent;
    bool batChg = _laptopBatt.isCharging;
    bool hasNotif = unreadNotif > 0;
    float m = static_cast<float>(std::clamp(_idleMascotAnim, 0.0, 1.0));
    float clockA = alpha * std::clamp(1.0f - m * 1.6f, 0.0f, 1.0f);
    float eyeA = alpha * std::clamp((m - 0.18f) / 0.82f, 0.0f, 1.0f);

    if (clockA > 0.015f) {
        float dy = -4.0f * m;
        float ringX = ox + 17.5f;
        float ringY = oy + h * 0.5f + dy;
        DrawMiniBatteryRing(rt, _d2d, ringX, ringY, 5.8f, batPct, batChg, clockA);

        IDWriteTextFormat* clkFmt = _titleFmt ? _titleFmt.get() : _clockFmt.get();
        if (clkFmt) {
            ID2D1SolidColorBrush* clkBr = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, clockA), 2);
            float textLeft = ringX + 8.0f;
            float textRight = ox + w - ((hasNotif || showTodo) ? 21.0f : 12.0f);
            if (clkBr) {
                rt->DrawTextW(timeStr.c_str(), static_cast<UINT32>(timeStr.size()), clkFmt,
                    D2D1::RectF(textLeft, oy + dy, textRight, oy + h + dy), clkBr);
            }
        }
    }

    if (eyeA > 0.015f) {
        bool lowBat = (batPct >= 1 && batPct <= 20 && !batChg);
        D2D1_COLOR_F eyeCol = D2D1::ColorF(0.94f, 0.97f, 1.0f, eyeA);
        D2D1_COLOR_F glowCol = D2D1::ColorF(0.45f, 0.78f, 1.0f, 0.20f * eyeA);
        if (lowBat) {
            bool crit = (batPct <= 15);
            eyeCol = crit ? D2D1::ColorF(0.97f, 0.44f, 0.44f, eyeA) : D2D1::ColorF(0.98f, 0.72f, 0.18f, eyeA);
            glowCol = D2D1::ColorF(eyeCol.r, eyeCol.g, eyeCol.b, 0.24f * eyeA);
        } else if (batChg) {
            eyeCol = D2D1::ColorF(0.28f, 0.88f, 0.64f, eyeA);
            glowCol = D2D1::ColorF(0.28f, 0.88f, 0.64f, 0.22f * eyeA);
        }

        float eyeCx = ox + w * 0.5f + _eyeShiftX;
        float eyeCy = oy + h * 0.5f + _eyeShiftY + 4.5f * (1.0f - m);

        if (_mascotSleepy) {
            float breath = 0.68f + 0.24f * (0.5f + 0.5f * std::sin(_mascotTick * 1.2f));
            D2D1_COLOR_F sCol = D2D1::ColorF(eyeCol.r, eyeCol.g, eyeCol.b, eyeCol.a * breath);
            if (ID2D1SolidColorBrush* sBr = _d2d.SolidBrush(sCol, 3)) {
                for (float side : { -10.5f, 10.5f }) {
                    winrt::com_ptr<ID2D1PathGeometry> arc;
                    if (_d2d.BuildArcGeometry(eyeCx + side, eyeCy - 1.5f, 4.4f, 20.0f, 140.0f, arc) && arc) {
                        DrawRoundStrokedGeometry(rt, _d2d.Factory(), arc.get(), sBr, 1.9f);
                    }
                }
            }
            if (_microFmt) {
                if (ID2D1SolidColorBrush* zBr = _d2d.SolidBrush(D2D1::ColorF(eyeCol.r, eyeCol.g, eyeCol.b, 0.62f * eyeA * breath), 4)) {
                    float zx = eyeCx + 21.0f;
                    float zy = eyeCy - 6.0f - (breath - 0.68f) * 6.0f;
                    rt->DrawTextW(L"z", 1, _microFmt.get(), D2D1::RectF(zx, zy - 6.0f, zx + 12.0f, zy + 6.0f), zBr);
                }
            }
        } else if (_mascotHappy) {
            if (ID2D1SolidColorBrush* hBr = _d2d.SolidBrush(eyeCol, 3)) {
                for (float side : { -10.5f, 10.5f }) {
                    winrt::com_ptr<ID2D1PathGeometry> arc;
                    if (_d2d.BuildArcGeometry(eyeCx + side, eyeCy + 2.5f, 4.6f, 200.0f, 140.0f, arc) && arc) {
                        DrawRoundStrokedGeometry(rt, _d2d.Factory(), arc.get(), hBr, 2.0f);
                    }
                }
            }
        } else {
            float eyeW = 8.4f;
            float eyeH = std::max(1.8f, 11.4f * _eyeScaleY);
            float eyeR = std::min(eyeW * 0.5f, eyeH * 0.5f);
            ID2D1SolidColorBrush* eBr = _d2d.SolidBrush(eyeCol, 3);
            ID2D1SolidColorBrush* gBr = _d2d.SolidBrush(glowCol, 4);
            ID2D1SolidColorBrush* glintBr = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.55f * eyeA), 5);

            for (float side : { -10.5f, 10.5f }) {
                float ex = eyeCx + side - eyeW * 0.5f;
                float ey = eyeCy - eyeH * 0.5f;
                if (gBr && _eyeScaleY > 0.35f) {
                    rt->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(ex - 2.0f, ey - 1.6f, ex + eyeW + 2.0f, ey + eyeH + 1.6f), eyeR + 1.5f, eyeR + 1.5f),
                        gBr);
                }
                if (eBr) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ex, ey, ex + eyeW, ey + eyeH), eyeR, eyeR), eBr);
                }
                if (glintBr && _eyeScaleY > 0.65f) {
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ex + 2.6f, ey + 2.8f), 1.3f, 1.3f), glintBr);
                }
            }
            if (lowBat && _eyeScaleY > 0.5f && eBr) {
                rt->DrawLine(D2D1::Point2F(eyeCx - 14.5f, eyeCy - 6.8f), D2D1::Point2F(eyeCx - 7.0f, eyeCy - 8.2f), eBr, 1.3f);
                rt->DrawLine(D2D1::Point2F(eyeCx + 7.0f, eyeCy - 8.2f), D2D1::Point2F(eyeCx + 14.5f, eyeCy - 6.8f), eBr, 1.3f);
            }
        }
    }

    // Persistent subtle status dot (unread notification / pending todo) across both clock and mascot modes
    if (hasNotif || showTodo) {
        D2D1_COLOR_F dotCol = hasNotif
            ? D2D1::ColorF(0x60 / 255.0f, 0xA5 / 255.0f, 0xFA / 255.0f, alpha)
            : D2D1::ColorF(0x34 / 255.0f, 0xD3 / 255.0f, 0x99 / 255.0f, alpha);
        if (ID2D1SolidColorBrush* dBr = _d2d.SolidBrush(dotCol, 13)) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ox + w - 15.0f, oy + h * 0.5f), 2.3f, 2.3f), dBr);
        }
    }
}

void NotchWindow::RenderNotificationPeek(ID2D1DCRenderTarget* rt, float ox, float oy, float w, float h, float alpha, uint32_t) {
    D2D1_COLOR_F badgeFg = ResolveNotifAccentColor(_peekNotif.appName, alpha);
    float pulse = static_cast<float>(_notifPeekPulse);

    ID2D1SolidColorBrush* whiteBrush = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha), 0);
    ID2D1SolidColorBrush* bodyBrush = _d2d.SolidBrush(D2D1::ColorF(0.86f, 0.90f, 0.96f, alpha), 1);
    ID2D1SolidColorBrush* mutedBrush = _d2d.SolidBrush(D2D1::ColorF(0.60f, 0.66f, 0.75f, alpha), 2);
    ID2D1SolidColorBrush* accentBrush = _d2d.SolidBrush(badgeFg, 3);

    PushHit(_hits, ox, oy, w, h, "notif_peek_open");

    float avatarSize = 36.0f;
    float bx = ox + 13.0f;
    float by = oy + (h - 4.0f - avatarSize) * 0.5f;

    // Left Avatar (contact photo / toast logo if present, otherwise luminous branded badge)
    auto avatarBmp = EnsureNotifAvatarBitmap();
    float badgeRadius = avatarBmp
        ? (_peekNotif.imageHintCropCircle ? (avatarSize * 0.5f) : 10.0f)
        : 11.0f;

    // Entrance pulse ripple matching the exact corner radius of the avatar/badge
    if (pulse > 0.02f) {
        float expand = 2.0f + (1.0f - pulse) * 10.0f;
        float ripR = badgeRadius + expand;
        if (auto* rippleBr = _d2d.SolidBrush(D2D1::ColorF(badgeFg.r, badgeFg.g, badgeFg.b, 0.50f * pulse * alpha), 6)) {
            rt->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(bx - expand, by - expand, bx + avatarSize + expand, by + avatarSize + expand), ripR, ripR),
                rippleBr, 1.35f);
        }
    }

    if (avatarBmp) {
        float avR = badgeRadius;
        DrawRoundedBitmap(rt, avatarBmp.get(), bx, by, avatarSize, avatarSize, avR, alpha);
        if (auto* ringBr = _d2d.SolidBrush(D2D1::ColorF(badgeFg.r, badgeFg.g, badgeFg.b, (0.65f + 0.30f * pulse) * alpha), 7)) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, by, bx + avatarSize, by + avatarSize), avR, avR), ringBr, 1.25f);
        }
        // Small glowing app-color badge dot at bottom-right of avatar
        float dotX = bx + avatarSize - 3.0f;
        float dotY = by + avatarSize - 3.0f;
        if (auto* blkBr = _d2d.SolidBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, alpha), 8)) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotX, dotY), 5.6f, 5.6f), blkBr);
        }
        if (accentBrush) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotX, dotY), 4.0f, 4.0f), accentBrush);
        }
    } else {
        float rBadge = 11.0f;
        if (auto* bgBr = _d2d.SolidBrush(D2D1::ColorF(badgeFg.r, badgeFg.g, badgeFg.b, (0.22f + 0.12f * pulse) * alpha), 7)) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, by, bx + avatarSize, by + avatarSize), rBadge, rBadge), bgBr);
        }
        if (auto* bdBr = _d2d.SolidBrush(D2D1::ColorF(badgeFg.r, badgeFg.g, badgeFg.b, (0.55f + 0.35f * pulse) * alpha), 8)) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, by, bx + avatarSize, by + avatarSize), rBadge, rBadge), bdBr, 1.15f);
        }

        std::string lowApp = _peekNotif.appName;
        for (char& c : lowApp) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lowApp.find("timer") != std::string::npos) {
            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::TabTimer, bx + 9.0f, by + 9.0f, 18.0f, badgeFg, false, 1.55f);
        } else if (lowApp == "windows" || lowApp == "pillnotch" || lowApp.empty()) {
            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::TabNotifications, bx + 9.0f, by + 9.0f, 18.0f, badgeFg, false, 1.55f);
        } else {
            std::wstring wApp = Utf8ToWide(_peekNotif.appName);
            std::wstring initCh = L"N";
            for (wchar_t chA : wApp) {
                if (chA > L' ') { initCh = std::wstring(1, static_cast<wchar_t>(towupper(chA))); break; }
            }
            IDWriteTextFormat* initFmt = _titleFmt ? _titleFmt.get() : _smallBoldLeftFmt.get();
            if (initFmt && accentBrush) {
                rt->DrawTextW(initCh.c_str(), 1, initFmt, D2D1::RectF(bx, by, bx + avatarSize, by + avatarSize), accentBrush);
            }
            // Tiny glowing accent dot at top-right of initial badge
            float dotX = bx + avatarSize - 2.5f;
            float dotY = by + 2.5f;
            if (auto* blkBr = _d2d.SolidBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, alpha), 9)) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotX, dotY), 4.6f, 4.6f), blkBr);
            }
            if (accentBrush) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotX, dotY), 3.1f, 3.1f), accentBrush);
            }
        }
    }

    // Close button on far right
    float dx = ox + w - 31.0f;
    float dy = oy + (h - 4.0f - 20.0f) * 0.5f;
    bool closeHov = IsPointInRect(_hoverDipX, _hoverDipY, dx - 2.0f, dy - 2.0f, 24.0f, 24.0f);
    if (ID2D1SolidColorBrush* closeBgBrush = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (closeHov ? 0.20f : 0.09f) * alpha), 9)) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(dx, dy, dx + 20.0f, dy + 20.0f), 10.0f, 10.0f), closeBgBrush);
    }
    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::CloseX, dx + 5.5f, dy + 5.5f, 9.0f,
                   D2D1::ColorF(0.90f, 0.93f, 0.98f, alpha), false, 1.4f);
    PushHit(_hits, dx - 2.0f, dy - 2.0f, 24.0f, 24.0f, "notif_peek_dismiss", _peekNotif.id);

    // 3-tier readable text column: [App Pill + Time] / [Bold Sender Title] / [Bright Message Body]
    float tx = bx + avatarSize + 10.0f;
    float textRight = dx - 8.0f;
    float tw = std::max(60.0f, textRight - tx);

    std::string appLabel = _peekNotif.appName.empty() ? "Notifikasi" : _peekNotif.appName;
    std::wstring wAppLabel = Utf8ToWide(appLabel);
    std::wstring wTime = Utf8ToWide(_peekNotif.timeText);
    std::string titleStr = _peekNotif.title.empty() ? appLabel : _peekNotif.title;
    std::wstring wTitle = Utf8ToWide(titleStr);
    bool hasBody = !_peekNotif.body.empty();
    std::wstring wBody = Utf8ToWide(_peekNotif.body);

    float metaY = hasBody ? (oy + 7.0f) : (oy + 12.0f);
    float pillH = 14.0f;
    float tagTextW = _microFmt ? static_cast<float>(MeasureTextWidthDip(appLabel, _microFmt.get(), 110.0)) : 48.0f;
    float pillW = std::min(tw - 34.0f, std::max(30.0f, std::ceil(tagTextW) + 12.0f));
    if (pillW > 20.0f) {
        if (auto* pillBg = _d2d.SolidBrush(D2D1::ColorF(badgeFg.r, badgeFg.g, badgeFg.b, 0.19f * alpha), 10)) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, metaY, tx + pillW, metaY + pillH), 5.0f, 5.0f), pillBg);
        }
        if (auto* pillBd = _d2d.SolidBrush(D2D1::ColorF(badgeFg.r, badgeFg.g, badgeFg.b, 0.42f * alpha), 11)) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, metaY, tx + pillW, metaY + pillH), 5.0f, 5.0f), pillBd, 0.75f);
        }
        IDWriteTextFormat* tagFmt = _centeredSmallFmt ? _centeredSmallFmt.get() : _microFmt.get();
        if (tagFmt && accentBrush) {
            rt->DrawTextW(wAppLabel.c_str(), static_cast<UINT32>(wAppLabel.size()), tagFmt,
                D2D1::RectF(tx + 3.0f, metaY - 0.5f, tx + pillW - 3.0f, metaY + pillH), accentBrush);
        }
    }
    if (!wTime.empty() && _microFmt && mutedBrush && tx + pillW + 24.0f < textRight) {
        std::wstring timeDisp = L"\x00B7  " + wTime;
        rt->DrawTextW(timeDisp.c_str(), static_cast<UINT32>(timeDisp.size()), _microFmt.get(),
            D2D1::RectF(tx + pillW + 6.0f, metaY, textRight, metaY + pillH), mutedBrush);
    }

    float titleY = hasBody ? (oy + 22.0f) : (oy + 30.0f);
    if (_smallBoldLeftFmt && whiteBrush) {
        rt->DrawTextW(wTitle.c_str(), static_cast<UINT32>(wTitle.size()), _smallBoldLeftFmt.get(),
            D2D1::RectF(tx, titleY, textRight, titleY + 17.0f), whiteBrush);
    }
    if (hasBody && _smallLeftFmt && bodyBrush) {
        rt->DrawTextW(wBody.c_str(), static_cast<UINT32>(wBody.size()), _smallLeftFmt.get(),
            D2D1::RectF(tx, oy + 38.5f, textRight, oy + h - 7.5f), bodyBrush);
    }

    // Smooth bottom countdown progress bar in app color (pauses on hover)
    float barInset = 18.0f;
    float barX = ox + barInset;
    float barW = std::max(24.0f, w - barInset * 2.0f);
    float barY = oy + h - 4.2f;
    float barH = 2.4f;
    if (auto* trBr = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.09f * alpha), 12)) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(barX, barY, barX + barW, barY + barH), 1.2f, 1.2f), trBr);
    }
    float remain = std::clamp(static_cast<float>(_notifPeekRemainRatio), 0.0f, 1.0f);
    if (remain > 0.01f) {
        if (auto* fgBr = _d2d.SolidBrush(D2D1::ColorF(badgeFg.r, badgeFg.g, badgeFg.b, 0.85f * alpha), 13)) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(barX, barY, barX + barW * remain, barY + barH), 1.2f, 1.2f), fgBr);
        }
    }
}

void NotchWindow::RenderSystemOsdPeek(ID2D1DCRenderTarget* rt, float ox, float oy, float w, float h, float alpha, uint32_t accentArgb) {
    D2D1_COLOR_F acCol = ArgbToColorF(accentArgb, alpha);
    ID2D1SolidColorBrush* whiteBrush = _d2d.SolidBrush(D2D1::ColorF(0.95f, 0.96f, 0.98f, alpha), 0);
    ID2D1SolidColorBrush* valBrush = _d2d.SolidBrush(D2D1::ColorF(0.58f, 0.77f, 0.99f, alpha), 1);
    ID2D1SolidColorBrush* iconBgBrush = _d2d.SolidBrush(D2D1::ColorF(acCol.r, acCol.g, acCol.b, 0.16f * alpha), 2);
    ID2D1SolidColorBrush* trackBrush = _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, 0.15f * alpha), 3);
    ID2D1SolidColorBrush* activeBrush = _d2d.SolidBrush(_activeOsd.isMuted ? D2D1::ColorF(0.94f, 0.27f, 0.27f, alpha) : acCol, 4);

    if (_activeOsd.kind == SystemOsdKind::DeviceBattery) {
        DeviceCategory devCat = static_cast<DeviceCategory>(_activeOsd.deviceCategory);
        D2D1_COLOR_F bCol = BatteryStatusColor(_activeOsd.percent, _activeOsd.isCharging, alpha);
        ID2D1SolidColorBrush* dBg = _d2d.SolidBrush(D2D1::ColorF(bCol.r, bCol.g, bCol.b, 0.16f * alpha), 5);
        ID2D1SolidColorBrush* dFg = _d2d.SolidBrush(bCol, 6);
        ID2D1SolidColorBrush* subBr = _d2d.SolidBrush(D2D1::ColorF(0.62f, 0.66f, 0.74f, alpha), 7);
        ID2D1SolidColorBrush* trBr = trackBrush;

        PushHit(_hits, ox, oy, w, h, "osd_open_devices");

        float ix = ox + 14.0f;
        float iy = oy + (h - 28.0f) * 0.5f;
        if (dBg) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ix, iy, ix + 28.0f, iy + 28.0f), 8.0f, 8.0f), dBg);
        DrawVectorIcon(rt, _d2d.Factory(), DeviceCategoryIcon(devCat), ix + 6.5f, iy + 6.5f, 15.0f, bCol, false, 1.35f);

        float rx = ix + 37.0f;
        float rightReserve = (_activeOsd.percent >= 0) ? 58.0f : 62.0f;
        float rw = std::max(60.0f, (ox + w - rightReserve) - rx);
        std::wstring lbl = Utf8ToWide(_activeOsd.label);
        std::wstring sub = Utf8ToWide(_activeOsd.valueText);
        if (_smallBoldLeftFmt && _smallLeftFmt) {
            if (whiteBrush) {
                rt->DrawTextW(lbl.c_str(), static_cast<UINT32>(lbl.size()), _smallBoldLeftFmt.get(),
                    D2D1::RectF(rx, oy + 9.0f, rx + rw, oy + 26.0f), whiteBrush);
            }
            rt->DrawTextW(sub.c_str(), static_cast<UINT32>(sub.size()), _smallLeftFmt.get(),
                D2D1::RectF(rx, oy + 26.0f, rx + rw, oy + h - 8.0f),
                _activeOsd.isActive ? (subBr ? subBr : whiteBrush) : (dFg ? dFg : whiteBrush));
        }

        if (_activeOsd.percent >= 0) {
            float rCx = ox + w - 28.0f;
            float rCy = oy + h * 0.5f;
            float rRad = 13.0f;
            if (trBr) rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rCx, rCy), rRad, rRad), trBr, 2.5f);
            float ratio = std::clamp(_activeOsd.percent / 100.0f, 0.03f, 1.0f);
            winrt::com_ptr<ID2D1PathGeometry> arc;
            if (dFg && _d2d.BuildArcGeometry(rCx, rCy, rRad, -90.0f, std::min(359.7f, ratio * 359.8f), arc) && arc) {
                DrawRoundStrokedGeometry(rt, _d2d.Factory(), arc.get(), dFg, 2.5f);
            }
            wchar_t pBuf[12]{};
            std::swprintf(pBuf, 12, L"%d%%", _activeOsd.percent);
            IDWriteTextFormat* pf = _centeredSmallFmt ? _centeredSmallFmt.get() : _microFmt.get();
            if (pf && whiteBrush) {
                rt->DrawTextW(pBuf, static_cast<UINT32>(wcslen(pBuf)), pf,
                    D2D1::RectF(rCx - 16.0f, rCy - 9.0f, rCx + 16.0f, rCy + 9.0f), whiteBrush);
            }
        } else {
            float px = ox + w - 54.0f;
            float py = oy + (h - 19.0f) * 0.5f;
            if (dBg) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px, py, px + 40.0f, py + 19.0f), 9.5f, 9.5f), dBg);
            IDWriteTextFormat* pf = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
            if (pf && dFg) {
                rt->DrawTextW(L"Aktif", 5, pf, D2D1::RectF(px, py, px + 40.0f, py + 19.0f), dFg);
            }
        }
        return;
    }

    VectorIconId iconId = VectorIconId::SpeakerOn;
    if (_activeOsd.kind == SystemOsdKind::Volume) iconId = _activeOsd.isMuted ? VectorIconId::SpeakerOff : VectorIconId::SpeakerOn;
    else if (_activeOsd.kind == SystemOsdKind::Brightness) iconId = VectorIconId::BrightnessSun;
    else if (_activeOsd.kind == SystemOsdKind::KeyLock) iconId = VectorIconId::KeyLock;
    else if (_activeOsd.kind == SystemOsdKind::Power) iconId = VectorIconId::PowerBolt;

    float ix = ox + 13.0f;
    float iy = oy + (h - 26.0f) * 0.5f;
    if (iconBgBrush) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ix, iy, ix + 26.0f, iy + 26.0f), 7.0f, 7.0f), iconBgBrush);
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
            if (whiteBrush) rt->DrawTextW(lbl.c_str(), static_cast<UINT32>(lbl.size()), _smallBoldLeftFmt.get(),
                D2D1::RectF(rx, oy + 7.0f, rx + rw - 48.0f, oy + 23.0f), whiteBrush);
            if (valBrush) rt->DrawTextW(val.c_str(), static_cast<UINT32>(val.size()), _smallRightFmt.get(),
                D2D1::RectF(rx + rw - 54.0f, oy + 7.0f, rx + rw, oy + 23.0f), valBrush);
        }
        float sy = oy + 29.0f;
        float barH = 5.0f;
        float ratio = std::clamp(_activeOsd.percent / 100.0f, 0.0f, 1.0f);
        if (trackBrush) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(rx, sy, rx + rw, sy + barH), 2.5f, 2.5f), trackBrush);
        if (ratio > 0.005f && activeBrush) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(rx, sy, rx + rw * ratio, sy + barH), 2.5f, 2.5f), activeBrush);
        }
        PushHit(_hits, rx - 4.0f, sy - 8.0f, rw + 8.0f, 20.0f, "osd_slider");
    } else {
        if (_smallBoldLeftFmt && _smallRightFmt) {
            if (whiteBrush) rt->DrawTextW(lbl.c_str(), static_cast<UINT32>(lbl.size()), _smallBoldLeftFmt.get(),
                D2D1::RectF(rx, oy, rx + rw - 70.0f, oy + h), whiteBrush);
            if (valBrush) rt->DrawTextW(val.c_str(), static_cast<UINT32>(val.size()), _smallRightFmt.get(),
                D2D1::RectF(rx + rw - 74.0f, oy, rx + rw, oy + h), valBrush);
        }
    }
}

void NotchWindow::RenderExpandedTabContent(ID2D1DCRenderTarget* rt, float ox, float oy, float w, float h, float alpha, uint32_t accentArgb) {
    D2D1_COLOR_F acCol = ArgbToColorF(accentArgb, alpha);
    ID2D1SolidColorBrush* whiteBrush = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha), 0);
    ID2D1SolidColorBrush* mutedBrush = _d2d.SolidBrush(D2D1::ColorF(0.62f, 0.66f, 0.74f, alpha), 1);

    // =========================================================================
    // BAND 1: TOP STATUS STRIP (Tab Title | Mini Battery + Date/Time | Pin)
    // =========================================================================
    const std::string& activeKey = CurrentTabKey();
    float barY = oy + 6.0f;
    float barH = 22.0f;

    std::wstring tabTitle = TabDisplayTitle(activeKey);
    IDWriteTextFormat* hdrTitleFmt = _titleLeftFmt ? _titleLeftFmt.get() : _smallBoldLeftFmt.get();
    if (hdrTitleFmt) {
        if (_tabAnimActive && !_prevTabKey.empty() && _prevTabKey != activeKey) {
            float pAlpha = static_cast<float>(std::clamp(_tabAnim, 0.0, 1.0));
            float pMotion = static_cast<float>(std::clamp(_tabAnim, 0.0, 1.10));
            float outA = alpha * std::clamp(1.0f - pAlpha * 1.5f, 0.0f, 1.0f);
            float inA = alpha * std::clamp((pAlpha - 0.10f) / 0.90f, 0.0f, 1.0f);
            float dirF = static_cast<float>(_tabTransitionDir);
            std::wstring prevTitle = TabDisplayTitle(_prevTabKey);

            rt->PushAxisAlignedClip(D2D1::RectF(ox + 18.0f, barY, ox + 126.0f, barY + barH), D2D1_ANTIALIAS_MODE_ALIASED);
            if (outA > 0.02f) {
                float dxOut = -dirF * 12.0f * pAlpha;
                if (ID2D1SolidColorBrush* ob = _d2d.SolidBrush(D2D1::ColorF(0.62f, 0.66f, 0.74f, outA), 9)) {
                    rt->DrawTextW(prevTitle.c_str(), static_cast<UINT32>(prevTitle.size()), hdrTitleFmt,
                        D2D1::RectF(ox + 20.0f + dxOut, barY, ox + 120.0f + dxOut, barY + barH), ob);
                }
            }
            if (inA > 0.02f) {
                float dxIn = dirF * 12.0f * (1.0f - pMotion);
                if (ID2D1SolidColorBrush* ib = _d2d.SolidBrush(D2D1::ColorF(0.62f, 0.66f, 0.74f, inA), 10)) {
                    rt->DrawTextW(tabTitle.c_str(), static_cast<UINT32>(tabTitle.size()), hdrTitleFmt,
                        D2D1::RectF(ox + 20.0f + dxIn, barY, ox + 120.0f + dxIn, barY + barH), ib);
                }
            }
            rt->PopAxisAlignedClip();
        } else if (mutedBrush) {
            rt->DrawTextW(tabTitle.c_str(), static_cast<UINT32>(tabTitle.size()), hdrTitleFmt,
                D2D1::RectF(ox + 20.0f, barY, ox + 120.0f, barY + barH), mutedBrush);
        }
    }

    // Center live status pill: Mini Laptop Battery Ring + Date + Bold Time (cached per minute)
    SYSTEMTIME stCur{};
    GetLocalTime(&stCur);
    if (_cachedStatusMinute != stCur.wMinute || _cachedStatusDate.empty()) {
        _cachedStatusMinute = stCur.wMinute;
        FormatStatusDateTime(_cachedStatusDate, _cachedStatusTime);
        _cachedStatusDateW = static_cast<float>(MeasureTextWidthDip(WideToUtf8(_cachedStatusDate), _smallLeftFmt.get(), 140.0));
        _cachedStatusTimeW = static_cast<float>(MeasureTextWidthDip(WideToUtf8(_cachedStatusTime), hdrTitleFmt, 60.0));
    }
    const std::wstring& statusDate = _cachedStatusDate;
    const std::wstring& statusTime = _cachedStatusTime;
    float dateW = _cachedStatusDateW;
    float timeW = _cachedStatusTimeW;
    float totalStatusW = 16.0f + dateW + 6.0f + timeW;
    float statusX = ox + (w - totalStatusW) * 0.5f;
    float statusCy = barY + barH * 0.5f;

    DrawMiniBatteryRing(rt, _d2d, statusX + 6.5f, statusCy, 5.5f, _laptopBatt.batteryPercent, _laptopBatt.isCharging, alpha);
    if (_smallLeftFmt && mutedBrush) {
        rt->DrawTextW(statusDate.c_str(), static_cast<UINT32>(statusDate.size()), _smallLeftFmt.get(),
            D2D1::RectF(statusX + 16.0f, barY, statusX + 16.0f + dateW + 4.0f, barY + barH), mutedBrush);
    }
    if (hdrTitleFmt && whiteBrush) {
        rt->DrawTextW(statusTime.c_str(), static_cast<UINT32>(statusTime.size()), hdrTitleFmt,
            D2D1::RectF(statusX + 16.0f + dateW + 5.0f, barY, statusX + totalStatusW + 6.0f, barY + barH), whiteBrush);
    }
    PushHit(_hits, statusX - 4.0f, barY, totalStatusW + 10.0f, barH, "select_devices_tab");

    // Top-Right Circular Discreet Pin Button
    float pinX = ox + w - 34.0f;
    float pinY = barY + 2.0f;
    bool pinHov = IsPointInRect(_hoverDipX, _hoverDipY, pinX, pinY, 20.0f, 18.0f);
    if (ID2D1SolidColorBrush* pBg = _d2d.SolidBrush(
            _isPinned ? D2D1::ColorF(acCol.r, acCol.g, acCol.b, 0.24f * alpha)
                      : D2D1::ColorF(1.0f, 1.0f, 1.0f, (pinHov ? 0.16f : 0.08f) * alpha), 9)) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pinX, pinY, pinX + 20, pinY + 18), 9.0f, 9.0f), pBg);
    }
    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::Pin, pinX + 5.0f, pinY + 4.0f, 10.0f,
                   _isPinned ? acCol : D2D1::ColorF(0.80f, 0.84f, 0.89f, alpha), _isPinned, 1.25f);
    PushHit(_hits, pinX - 2, pinY - 2, 24, 22, "toggle_pin");

    // =========================================================================
    // BAND 2: SPACIOUS CONTENT AREA & SIDE ARROWS (Anchored to base height)
    // =========================================================================
    float cx = ox + 38.0f;
    float cy = oy + 30.0f;
    float cw = std::max(100.0f, w - 76.0f);
    float baseContentH = std::max(48.0f, static_cast<float>(_settings.expandedHeight) - 52.0f);
    float ch = std::min(baseContentH, std::max(48.0f, h - 50.0f));

    float midY = cy + (ch - 22.0f) * 0.5f;
    float prevX = ox + 10.0f;
    bool prevHov = IsPointInRect(_hoverDipX, _hoverDipY, prevX, midY, 22.0f, 22.0f);
    if (ID2D1SolidColorBrush* cBg = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (prevHov ? 0.22f : 0.11f) * alpha), 9)) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(prevX, midY, prevX + 22, midY + 22), 11.0f, 11.0f), cBg);
    }
    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::ChevronLeft, prevX + 5.0f, midY + 5.0f, 12.0f,
                   D2D1::ColorF(1, 1, 1, (prevHov ? 1.0f : 0.88f) * alpha), false, 1.8f);
    PushHit(_hits, prevX, midY, 22.0f, 22.0f, "prev_tab");

    float nextX = ox + w - 32.0f;
    bool nextHov = IsPointInRect(_hoverDipX, _hoverDipY, nextX, midY, 22.0f, 22.0f);
    if (ID2D1SolidColorBrush* cBg = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (nextHov ? 0.22f : 0.11f) * alpha), 9)) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(nextX, midY, nextX + 22, midY + 22), 11.0f, 11.0f), cBg);
    }
    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::ChevronRight, nextX + 5.0f, midY + 5.0f, 12.0f,
                   D2D1::ColorF(1, 1, 1, (nextHov ? 1.0f : 0.88f) * alpha), false, 1.8f);
    PushHit(_hits, nextX, midY, 22.0f, 22.0f, "next_tab");

    rt->PushAxisAlignedClip(D2D1::RectF(cx - 2.0f, cy - 2.0f, cx + cw + 2.0f, cy + ch + 2.0f), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    auto renderTabBody = [&](const std::string& activeKey, float alpha, float slideDx, bool recordHits) {
        D2D1_COLOR_F acCol = ArgbToColorF(accentArgb, alpha);
        ID2D1SolidColorBrush* whiteBrush = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha), 0);
        ID2D1SolidColorBrush* mutedBrush = _d2d.SolidBrush(D2D1::ColorF(0.62f, 0.66f, 0.74f, alpha), 1);
        ID2D1SolidColorBrush* dimBrush = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f * alpha), 2);
        ID2D1SolidColorBrush* accentBrush = _d2d.SolidBrush(acCol, 3);
        ID2D1SolidColorBrush* greenBrush = _d2d.SolidBrush(D2D1::ColorF(0.20f, 0.83f, 0.60f, alpha), 4);
        ID2D1SolidColorBrush* redBrush = _d2d.SolidBrush(D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha), 5);
        ID2D1SolidColorBrush* amberBrush = _d2d.SolidBrush(D2D1::ColorF(0.96f, 0.62f, 0.04f, alpha), 6);
        ID2D1SolidColorBrush* trackBrush = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.13f * alpha), 7);
        ID2D1SolidColorBrush* hoverBrush = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f * alpha), 8);

        size_t hitStart = _hits.size();
        bool hasTransform = std::abs(slideDx) > 0.05f;
        if (hasTransform) rt->SetTransform(D2D1::Matrix3x2F::Translation(slideDx, 0.0f));

    // =========================================================================
    // 1. TAB MUSIC & LYRICS (Frameless Lyrics Drawer with Smooth Spring Reveal)
    // =========================================================================
    if (activeKey == "TabMusic") {
        const std::string& style = _settings.musicViewStyle;
        bool showLyricsCol = ShouldShowMusicLyricsPanel();
        bool isCompactStrip = (style == "CompactStrip");
        float lp = std::clamp(static_cast<float>(_lyricsPanelAnim), 0.0f, 1.0f);
        float lpSpring = std::clamp(static_cast<float>(_lyricsPanelAnim), 0.0f, 1.035f);
        bool isSplitMode = !isCompactStrip;
        float splitLeftW = cw * 0.465f;
        float leftW = isSplitMode ? std::clamp(cw + (splitLeftW - cw) * lpSpring, cw * 0.44f, cw) : cw;

        if (!_mediaState.hasSession) {
            float vy = cy + (ch - 50.0f) * 0.5f;
            float ax = cx + 10.0f;
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ax, vy, ax + 46, vy + 46), 9, 9), trackBrush);
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(ax + 23, vy + 23), 16, 16), trackBrush, 1.0f);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ax + 23, vy + 23), 6, 6), accentBrush);
            if (_smallBoldLeftFmt && _smallLeftFmt) {
                rt->DrawTextW(L"Tidak ada media", 15, _smallBoldLeftFmt.get(), D2D1::RectF(ax + 56, vy + 7, cx + cw - 4, vy + 25), whiteBrush);
                rt->DrawTextW(L"Putar musik dari Spotify, YouTube, atau Browser", 46, _smallLeftFmt.get(), D2D1::RectF(ax + 56, vy + 24, cx + cw - 4, vy + 44), mutedBrush);
            }
        } else {
            double posSec = _mediaState.GetEstimatedPositionSec();
            double durSec = std::max(0.0, _mediaState.durationSec);
            float artSize = isCompactStrip ? 36.0f : (style == "PlayerFocus" ? 50.0f : 44.0f);
            float blockY = cy + std::max(0.0f, (ch - (artSize + 44.0f)) * 0.5f);

            // Album Art with concentric Vinyl fallback
            auto artBmp = EnsureMediaArtBitmap();
            if (artBmp) {
                DrawRoundedBitmap(rt, artBmp.get(), cx, blockY, artSize, artSize, 9.0f, alpha);
            } else {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, blockY, cx + artSize, blockY + artSize), 9, 9), trackBrush);
                float vcx = cx + artSize * 0.5f;
                float vcy = blockY + artSize * 0.5f;
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(vcx, vcy), artSize * 0.36f, artSize * 0.36f), trackBrush, 1.0f);
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(vcx, vcy), artSize * 0.22f, artSize * 0.22f), trackBrush, 1.0f);
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(vcx, vcy), 6.0f, 6.0f), accentBrush);
                DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::TabMusic, vcx - 4.0f, vcy - 4.0f, 8.0f, D2D1::ColorF(1, 1, 1, alpha), false, 1.2f);
            }

            // Title & Artist
            float tx = cx + artSize + 9.0f;
            float tw = std::max(40.0f, leftW - artSize - 11.0f);
            std::wstring title = Utf8ToWide(_mediaState.title);
            std::wstring artist = Utf8ToWide(_mediaState.artist.empty() ? _mediaState.sourceAppId : _mediaState.artist);
            if (_smallBoldLeftFmt) {
                rt->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), _smallBoldLeftFmt.get(),
                    D2D1::RectF(tx, blockY + 4.0f, tx + tw, blockY + 23.0f), whiteBrush);
            }
            if (_smallLeftFmt && !artist.empty()) {
                rt->DrawTextW(artist.c_str(), static_cast<UINT32>(artist.size()), _smallLeftFmt.get(),
                    D2D1::RectF(tx, blockY + 23.0f, tx + tw, blockY + 39.0f), mutedBrush);
            }

            // Scrubber Bar row
            float scrY = blockY + artSize + 7.0f;
            float barX = cx + 28.0f;
            float barW = std::max(30.0f, leftW - 58.0f);
            if (_microFmt) {
                std::wstring tPos = FormatSecondsClock(posSec);
                std::wstring tDur = FormatSecondsClock(durSec);
                rt->DrawTextW(tPos.c_str(), static_cast<UINT32>(tPos.size()), _microFmt.get(), D2D1::RectF(cx, scrY - 4, barX - 4, scrY + 8), mutedBrush);
                rt->DrawTextW(tDur.c_str(), static_cast<UINT32>(tDur.size()), _microFmt.get(), D2D1::RectF(barX + barW + 4, scrY - 4, leftW + cx, scrY + 8), mutedBrush);
            }
            float pct = (durSec > 0.5) ? std::clamp(static_cast<float>(posSec / durSec), 0.0f, 1.0f) : 0.0f;
            bool barHov = IsPointInRect(_hoverDipX, _hoverDipY, barX - 2, scrY - 6, barW + 4, 15);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(barX, scrY, barX + barW, scrY + 3.0f), 1.5f, 1.5f), trackBrush);
            if (pct > 0.005f) {
                float fillEnd = barX + barW * pct;
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(barX, scrY, fillEnd, scrY + 3.0f), 1.5f, 1.5f), whiteBrush);
                if (barHov || _draggingSliderAction == "music_seek") {
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fillEnd, scrY + 1.5f), 4.0f, 4.0f), whiteBrush);
                }
            }
            PushHit(_hits, barX - 2, scrY - 6, barW + 4, 15, "music_seek");

            // Transport controls row + left circular Lyrics Toggle Bubble
            float ctrlY = scrY + 8.0f;
            {
                bool lyrHov = IsPointInRect(_hoverDipX, _hoverDipY, cx, ctrlY + 1, 22, 22);
                float btnBgA = lyrHov ? 0.16f : (0.09f * lp);
                if (btnBgA > 0.004f) {
                    if (auto* lbg = _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, btnBgA * alpha), 9)) {
                        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, ctrlY + 1, cx + 22, ctrlY + 23), 11, 11), lbg);
                    }
                }
                DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::LyricsBubble, cx + 3.5f, ctrlY + 5.0f, 15.0f,
                               D2D1::ColorF(1, 1, 1, (0.55f + 0.41f * lp) * alpha), showLyricsCol, 1.25f);
                if (!_lyricsResult.lines.empty()) {
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 18.5f, ctrlY + 4.5f), 2.3f, 2.3f), accentBrush);
                }
                PushHit(_hits, cx, ctrlY, 22, 24, "music_toggle_lyrics");
            }

            float ctrlCx = cx + leftW * 0.5f;
            bool pHov = IsPointInRect(_hoverDipX, _hoverDipY, ctrlCx - 42, ctrlY, 22, 22);
            bool plHov = IsPointInRect(_hoverDipX, _hoverDipY, ctrlCx - 13, ctrlY - 2, 26, 26);
            bool nHov = IsPointInRect(_hoverDipX, _hoverDipY, ctrlCx + 20, ctrlY, 22, 22);

            if (pHov) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ctrlCx - 42, ctrlY, ctrlCx - 20, ctrlY + 22), 11, 11), hoverBrush);
            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::MediaPrev, ctrlCx - 37.5f, ctrlY + 4.5f, 13.0f, D2D1::ColorF(1, 1, 1, alpha), true);
            PushHit(_hits, ctrlCx - 42, ctrlY, 22, 22, "music_prev");

            // Crisp pure white circular Play/Pause with jet-black glyph
            if (auto* circleBg = _d2d.SolidBrush(D2D1::ColorF(plHov ? 0.92f : 1.0f, plHov ? 0.92f : 1.0f, plHov ? 0.92f : 1.0f, alpha), 9)) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ctrlCx, ctrlY + 11.0f), 13.0f, 13.0f), circleBg);
            }
            DrawVectorIcon(rt, _d2d.Factory(), _mediaState.isPlaying ? VectorIconId::MediaPause : VectorIconId::MediaPlay,
                           ctrlCx - 5.5f, ctrlY + 5.5f, 11.0f, D2D1::ColorF(0, 0, 0, alpha), true);
            PushHit(_hits, ctrlCx - 13, ctrlY - 2, 26, 26, "music_playpause");

            if (nHov) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ctrlCx + 20, ctrlY, ctrlCx + 42, ctrlY + 22), 11, 11), hoverBrush);
            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::MediaNext, ctrlCx + 24.5f, ctrlY + 4.5f, 13.0f, D2D1::ColorF(1, 1, 1, alpha), true);
            PushHit(_hits, ctrlCx + 20, ctrlY, 22, 22, "music_next");

            // Mini Equalizer fades smoothly as Split Lyrics column opens/closes
            float eqFade = isSplitMode ? std::clamp(1.0f - lp * 2.2f, 0.0f, 1.0f) : 0.0f;
            if (eqFade > 0.02f && _mediaState.isPlaying) {
                float meqX = cx + leftW - 18.0f;
                float meqMidY = ctrlY + 11.0f;
                if (meqX > ctrlCx + 44.0f) {
                    if (auto* eqBr = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, eqFade * alpha), 10)) {
                        for (int b = 0; b < 4; ++b) {
                            float bh = 3.5f + 7.5f * (0.5f + 0.5f * std::sin((_eqTick * 0.7f) + b * 1.4f));
                            float bx = meqX + b * 3.6f;
                            rt->FillRoundedRectangle(
                                D2D1::RoundedRect(D2D1::RectF(bx, meqMidY - bh * 0.5f, bx + 1.8f, meqMidY + bh * 0.5f), 0.9f, 0.9f),
                                eqBr);
                        }
                    }
                }
            }

            // Crisp 1px vertical divider (#1FFFFFFF, grows smoothly from center as lyrics drawer opens)
            if (isSplitMode && lp > 0.02f) {
                float fullDivH = std::min(84.0f, ch - 8.0f);
                float divH = fullDivH * (0.35f + 0.65f * lp);
                float divTop = cy + (ch - divH) * 0.5f;
                if (auto* divBr = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.13f * lp * alpha), 10)) {
                    rt->FillRectangle(D2D1::RectF(cx + leftW + 5.0f, divTop, cx + leftW + 6.0f, divTop + divH), divBr);
                }
            }

            // FRAMELESS Lyrics Drawer (animated slide + clip + fade)
            if (lp > 0.01f) {
                float lyricsAlpha = alpha * std::clamp((lp - 0.10f) / 0.90f, 0.0f, 1.0f);
                bool allowLyricsHits = showLyricsCol && lp > 0.55f;
                ID2D1SolidColorBrush* lWhiteBr = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, lyricsAlpha), 10);
                ID2D1SolidColorBrush* lMutedBr = _d2d.SolidBrush(D2D1::ColorF(0.62f, 0.66f, 0.74f, lyricsAlpha), 11);
                ID2D1SolidColorBrush* lDimBr = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f * lyricsAlpha), 12);
                ID2D1SolidColorBrush* lAccentBr = _d2d.SolidBrush(ArgbToColorF(accentArgb, lyricsAlpha), 13);

                if (isCompactStrip) {
                    float lx = cx;
                    float lyBase = ctrlY + 26.0f;
                    float fullLh = std::max(16.0f, (cy + ch) - lyBase);
                    float visH = fullLh * lp;
                    float slideY = (1.0f - lp) * 8.0f;
                    if (visH > 2.0f && lyricsAlpha > 0.01f) {
                        rt->PushAxisAlignedClip(D2D1::RectF(lx, lyBase, lx + cw, lyBase + visH), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                        float ly = lyBase + slideY;
                        FillGlassCard(rt, lx, ly, cw, fullLh, 8.0f, false, lyricsAlpha);
                        if (_lyricsResult.isLoading && _subFmt && lMutedBr) {
                            rt->DrawTextW(L"Mencari lirik...", 16, _subFmt.get(), D2D1::RectF(lx + 8, ly, lx + cw - 8, ly + fullLh), lMutedBr);
                        } else if (_lyricsResult.lines.empty() && _subFmt && lMutedBr) {
                            rt->DrawTextW(_lyricsResult.notFound ? L"Lirik tidak tersedia" : L"Menunggu lirik...", 19, _subFmt.get(),
                                D2D1::RectF(lx + 8, ly, lx + cw - 8, ly + fullLh), lMutedBr);
                        } else {
                            int actIdx = _lyricsResult.isSynced ? LyricsService::FindActiveLineIndex(_lyricsResult.lines, posSec) : 0;
                            int showIdx = std::clamp(actIdx, 0, static_cast<int>(_lyricsResult.lines.size()) - 1);
                            std::wstring txt = Utf8ToWide(_lyricsResult.lines[showIdx].text);
                            if (_smallBoldLeftFmt && lWhiteBr) {
                                rt->DrawTextW(txt.c_str(), static_cast<UINT32>(txt.size()), _smallBoldLeftFmt.get(),
                                    D2D1::RectF(lx + 8, ly, lx + cw - 8, ly + fullLh), lWhiteBr);
                            }
                        }
                        rt->PopAxisAlignedClip();
                    }
                } else {
                    float slotX = cx + leftW + 12.0f;
                    float slotRight = cx + cw;
                    float slotW = slotRight - slotX;
                    float fullLw = std::max(32.0f, cw - splitLeftW - 12.0f);
                    float lx = slotX + (1.0f - lp) * 14.0f;
                    float ly = cy + 1.0f;
                    float lh = std::max(16.0f, (cy + ch) - ly);
                    if (slotW > 4.0f && lh >= 16.0f && lyricsAlpha > 0.01f) {
                        rt->PushAxisAlignedClip(D2D1::RectF(slotX - 1.0f, cy, slotRight, cy + ch), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                        if (allowLyricsHits) {
                            PushHit(_hits, slotX, cy, slotW, ch, "lyrics_panel_hover");
                        }
                        bool panelHovered = allowLyricsHits && IsPointInRect(_hoverDipX, _hoverDipY, slotX, cy, slotW, ch);
                        float bodyY = ly + 2.0f;
                        float bodyH = std::max(16.0f, lh - 2.0f);

                        if (_lyricsResult.isLoading && _subFmt && lMutedBr) {
                            rt->DrawTextW(L"Mencari lirik lagu...", 21, _subFmt.get(), D2D1::RectF(lx, bodyY, lx + fullLw, bodyY + bodyH), lMutedBr);
                        } else if (_lyricsResult.lines.empty() && _subFmt && lMutedBr) {
                            rt->DrawTextW(_lyricsResult.notFound ? L"Lirik tidak ditemukan." : L"Putar lagu untuk melihat lirik.",
                                          _lyricsResult.notFound ? 22 : 30, _subFmt.get(),
                                          D2D1::RectF(lx, bodyY, lx + fullLw, bodyY + bodyH), lMutedBr);
                            float retX = lx + fullLw - 20.0f;
                            float retY = ly;
                            bool retHov = allowLyricsHits && IsPointInRect(_hoverDipX, _hoverDipY, retX, retY, 18, 17);
                            FillSoftPill(rt, retX, retY, 18, 17, 8.5f, retHov, lyricsAlpha);
                            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::RefreshSpin, retX + 4.0f, retY + 3.5f, 10.0f,
                                           D2D1::ColorF(0.84f, 0.88f, 0.94f, (retHov ? 0.98f : 0.72f) * lyricsAlpha), false, 1.25f);
                            if (allowLyricsHits) {
                                PushHit(_hits, retX - 2, retY - 1, 22, 19, "music_retry_lyrics");
                            }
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

                            rt->PushAxisAlignedClip(D2D1::RectF(slotX - 1.0f, bodyY, slotRight, bodyY + bodyH), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                            for (int i = first; i < static_cast<int>(_lyricsResult.lines.size()); ++i) {
                                float ry = y0 + (i - first) * lineH;
                                if (ry >= bodyY + bodyH) break;
                                bool isAct = !_lyricsResult.isSynced || (i == actIdx);
                                bool isHov = allowLyricsHits && _lyricsResult.isSynced &&
                                             IsPointInRect(_hoverDipX, _hoverDipY, lx, std::max(bodyY, ry), fullLw - 4.0f, std::min(lineH, (bodyY + bodyH) - ry));

                                if (isHov) {
                                    FillGlassCard(rt, lx, ry + 0.5f, fullLw - 6.0f, lineH - 1.5f, 4.0f, true, lyricsAlpha, true);
                                }

                                std::wstring ltxt = Utf8ToWide(_lyricsResult.lines[i].text);
                                if (ltxt.empty()) ltxt = L"\x266A";
                                IDWriteTextFormat* fmt = isAct
                                    ? (_lyricActiveFmt ? _lyricActiveFmt.get() : _smallBoldLeftFmt.get())
                                    : _smallLeftFmt.get();
                                ID2D1SolidColorBrush* lFg = !isAct
                                    ? _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (isHov ? 0.85f : 0.44f) * lyricsAlpha), 9)
                                    : nullptr;
                                if (fmt) {
                                    float textRight = lx + fullLw - (isHov ? 42.0f : 6.0f);
                                    ID2D1SolidColorBrush* drawBr = isAct ? lWhiteBr : (lFg ? lFg : lDimBr);
                                    if (drawBr) {
                                        rt->DrawTextW(ltxt.c_str(), static_cast<UINT32>(ltxt.size()), fmt,
                                            D2D1::RectF(lx + 1.0f, ry, textRight, ry + lineH), drawBr);
                                    }
                                }
                                if (isHov && _microFmt && lAccentBr) {
                                    std::wstring ts = L"\x25B6 " + FormatSecondsClock(_lyricsResult.lines[i].timestampSec);
                                    rt->DrawTextW(ts.c_str(), static_cast<UINT32>(ts.size()), _microFmt.get(),
                                        D2D1::RectF(lx + fullLw - 41.0f, ry + 4.0f, lx + fullLw - 4.0f, ry + lineH), lAccentBr);
                                }
                                if (allowLyricsHits && _lyricsResult.isSynced) {
                                    float clipTop = std::max(bodyY, ry);
                                    float clipBot = std::min(bodyY + bodyH, ry + lineH);
                                    if (clipBot > clipTop + 2.0f) {
                                        PushHit(_hits, lx, clipTop, fullLw - 4.0f, clipBot - clipTop, "lyrics_seek_line", "", i);
                                    }
                                }
                            }
                            rt->PopAxisAlignedClip();
                            if (panelHovered) {
                                DrawSlimScrollbar(rt, lx + fullLw - 3.5f, bodyY + 2.0f, bodyH - 4.0f, scr, maxScroll, bodyH, lyricsAlpha);
                                float retX = lx + fullLw - 21.0f;
                                float retY = ly;
                                bool retHov = IsPointInRect(_hoverDipX, _hoverDipY, retX, retY, 17, 16);
                                FillSoftPill(rt, retX, retY, 17, 16, 8.0f, retHov, lyricsAlpha);
                                DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::RefreshSpin, retX + 3.5f, retY + 3.0f, 10.0f,
                                               D2D1::ColorF(0.85f, 0.90f, 0.96f, (retHov ? 0.98f : 0.72f) * lyricsAlpha), false, 1.25f);
                                PushHit(_hits, retX - 2, retY - 1, 21, 18, "music_retry_lyrics");
                            }
                        }
                        rt->PopAxisAlignedClip();
                    }
                }
            }
        }
    }
    // =========================================================================
    // 1B. TAB DEVICES & BATTERY (Universal Multi-Transport Battery Monitor)
    // =========================================================================
    else if (activeKey == "TabDevices") {
        std::vector<DeviceBatteryInfo> devs = _deviceList;
        if (devs.empty()) devs.push_back(_laptopBatt.id.empty() ? DeviceBatteryService::ReadLaptopBatterySync() : _laptopBatt);

        // Header Row: Title + Count | [Refresh] [Bluetooth]
        IDWriteTextFormat* hdrFmt = _titleLeftFmt ? _titleLeftFmt.get() : _smallBoldLeftFmt.get();
        if (hdrFmt) {
            rt->DrawTextW(L"Perangkat Terhubung", 19, hdrFmt, D2D1::RectF(cx + 2, cy, cx + 165.0f, cy + 18.0f), whiteBrush);
        }
        {
            wchar_t cntBuf[16]{};
            swprintf_s(cntBuf, L"%zu", devs.size());
            float bx = cx + 132.0f;
            auto* bBg = _d2d.SolidBrush(D2D1::ColorF(acCol.r, acCol.g, acCol.b, 0.16f * alpha), 9);
            auto* bFg = _d2d.SolidBrush(acCol, 10);
            if (bBg) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, cy + 2.0f, bx + 20.0f, cy + 16.0f), 6.0f, 6.0f), bBg);
            IDWriteTextFormat* cf = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
            if (cf && bFg) rt->DrawTextW(cntBuf, static_cast<UINT32>(wcslen(cntBuf)), cf, D2D1::RectF(bx, cy + 1.5f, bx + 20.0f, cy + 16.0f), bFg);
        }

        auto drawTopPill = [&](float bx, float bw, const wchar_t* lbl, const std::string& act) {
            bool h = IsPointInRect(_hoverDipX, _hoverDipY, bx, cy, bw, 17.5f);
            FillSoftPill(rt, bx, cy + 0.5f, bw, 16.5f, 6.0f, h, alpha);
            IDWriteTextFormat* cf = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
            if (cf) rt->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), cf, D2D1::RectF(bx, cy, bx + bw, cy + 17.5f), h ? whiteBrush : mutedBrush);
            PushHit(_hits, bx, cy, bw, 18.0f, act);
        };
        drawTopPill(cx + cw - 118.0f, 54.0f, L"Segarkan", "devices_refresh");
        drawTopPill(cx + cw - 60.0f, 60.0f, L"Bluetooth", "devices_open_bt");

        float listY = cy + 22.0f;
        float listH = std::max(44.0f, ch - 22.0f);

        if (_settings.devicesViewStyle == "CompactList") {
            float rowH = 26.0f;
            float maxScroll = std::max(0.0f, static_cast<float>(devs.size()) * rowH - listH);
            _devicesScrollOffset = std::clamp(_devicesScrollOffset, 0.0f, maxScroll);
            float rowW = (maxScroll > 1.0f) ? (cw - 6.0f) : cw;

            rt->PushAxisAlignedClip(D2D1::RectF(cx, listY, cx + rowW + 1.0f, listY + listH), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            for (size_t i = 0; i < devs.size(); ++i) {
                float ry = listY + i * rowH - _devicesScrollOffset;
                if (ry + rowH < listY) continue;
                if (ry > listY + listH) break;
                const auto& d = devs[i];
                bool hov = IsPointInRect(_hoverDipX, _hoverDipY, cx, ry, rowW, rowH - 2.5f);
                FillGlassCard(rt, cx, ry, rowW, rowH - 2.5f, 7.0f, hov, alpha);

                D2D1_COLOR_F bCol = BatteryStatusColor(d.batteryPercent, d.isCharging, alpha);
                auto* colBr = _d2d.SolidBrush(bCol, 9);
                auto* barBg = _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, 0.12f * alpha), 10);

                DrawVectorIcon(rt, _d2d.Factory(), DeviceCategoryIcon(d.category), cx + 8.0f, ry + 5.5f, 12.5f, bCol, false, 1.3f);
                std::wstring nm = Utf8ToWide(d.name);
                std::wstring tr = DeviceTransportShort(d.transport);
                if (_smallBoldLeftFmt) {
                    rt->DrawTextW(nm.c_str(), static_cast<UINT32>(nm.size()), _smallBoldLeftFmt.get(),
                        D2D1::RectF(cx + 26.0f, ry + 1.0f, cx + rowW - 118.0f, ry + rowH - 3.0f), whiteBrush);
                }
                if (_microFmt) {
                    rt->DrawTextW(tr.c_str(), static_cast<UINT32>(tr.size()), _microFmt.get(),
                        D2D1::RectF(cx + rowW - 114.0f, ry + 2.0f, cx + rowW - 76.0f, ry + rowH - 3.0f), mutedBrush);
                }
                if (d.batteryPercent >= 0) {
                    float barX = cx + rowW - 76.0f;
                    float barY = ry + (rowH - 6.5f) * 0.5f;
                    float barW = 36.0f;
                    float ratio = std::clamp(d.batteryPercent / 100.0f, 0.04f, 1.0f);
                    if (barBg) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(barX, barY, barX + barW, barY + 4.0f), 2.0f, 2.0f), barBg);
                    if (colBr) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(barX, barY, barX + barW * ratio, barY + 4.0f), 2.0f, 2.0f), colBr);
                    wchar_t pBuf[12]{};
                    swprintf_s(pBuf, L"%d%%", d.batteryPercent);
                    if (_smallRightFmt && colBr) {
                        rt->DrawTextW(pBuf, static_cast<UINT32>(wcslen(pBuf)), _smallRightFmt.get(),
                            D2D1::RectF(cx + rowW - 38.0f, ry + 1.0f, cx + rowW - 8.0f, ry + rowH - 3.0f), colBr);
                    }
                } else {
                    if (_smallRightFmt && colBr) {
                        rt->DrawTextW(L"Aktif", 5, _smallRightFmt.get(),
                            D2D1::RectF(cx + rowW - 60.0f, ry + 1.0f, cx + rowW - 8.0f, ry + rowH - 3.0f), colBr);
                    }
                }
            }
            rt->PopAxisAlignedClip();
            DrawSlimScrollbar(rt, cx + cw - 3.5f, listY + 2.0f, listH - 4.0f, _devicesScrollOffset, maxScroll, listH, alpha);
        } else if (_settings.devicesViewStyle == "AutoGrid" && devs.size() > 3) {
            // Adaptive No-Scroll Grid: 4 -> 2x2, 5..6 -> 3x2, 7..8 -> 4x2 (vertical scroll if > 8)
            int cols = std::clamp(static_cast<int>((devs.size() + 1) / 2), 2, 4);
            float colGap = (cols >= 4) ? 5.0f : 6.0f;
            float rowGap = 5.0f;
            int totalRows = static_cast<int>((devs.size() + static_cast<size_t>(cols) - 1) / static_cast<size_t>(cols));
            float cellH = std::max(36.0f, (listH - rowGap) * 0.5f);
            float totalH = static_cast<float>(totalRows) * cellH + static_cast<float>(std::max(0, totalRows - 1)) * rowGap;
            float maxScroll = std::max(0.0f, totalH - listH);
            _devicesScrollOffset = std::clamp(_devicesScrollOffset, 0.0f, maxScroll);
            float gridW = (maxScroll > 1.0f) ? (cw - 6.0f) : cw;
            float cellW = (gridW - colGap * static_cast<float>(cols - 1)) / static_cast<float>(cols);

            rt->PushAxisAlignedClip(D2D1::RectF(cx - 1.0f, listY, cx + gridW + 1.0f, listY + listH), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            for (size_t i = 0; i < devs.size(); ++i) {
                int col = static_cast<int>(i % static_cast<size_t>(cols));
                int row = static_cast<int>(i / static_cast<size_t>(cols));
                float dx = cx + static_cast<float>(col) * (cellW + colGap);
                float dy = listY + static_cast<float>(row) * (cellH + rowGap) - _devicesScrollOffset;
                if (dy + cellH < listY) continue;
                if (dy > listY + listH) break;

                const auto& d = devs[i];
                bool hov = IsPointInRect(_hoverDipX, _hoverDipY, dx, dy, cellW, cellH);
                FillGlassCard(rt, dx, dy, cellW, cellH, 9.0f, hov, alpha);

                D2D1_COLOR_F bCol = BatteryStatusColor(d.batteryPercent, d.isCharging, alpha);
                auto* colBr = _d2d.SolidBrush(bCol, 9);
                auto* trBr = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f * alpha), 10);
                auto* pillBg = _d2d.SolidBrush(D2D1::ColorF(bCol.r, bCol.g, bCol.b, 0.14f * alpha), 11);
                auto* ringSoft = _d2d.SolidBrush(D2D1::ColorF(bCol.r, bCol.g, bCol.b, 0.38f * alpha), 12);

                // Left Compact Battery Ring or Category Circle
                float rRad = (cols >= 4) ? 11.5f : ((cols == 3) ? 13.0f : 13.5f);
                float rCx = dx + 6.0f + rRad;
                float rCy = dy + cellH * 0.5f;
                if (d.batteryPercent >= 0) {
                    if (trBr) rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rCx, rCy), rRad, rRad), trBr, 2.2f);
                    float ratio = std::clamp(d.batteryPercent / 100.0f, 0.03f, 1.0f);
                    winrt::com_ptr<ID2D1PathGeometry> arc;
                    if (colBr && _d2d.BuildArcGeometry(rCx, rCy, rRad, -90.0f, std::min(359.7f, ratio * 359.8f), arc) && arc) {
                        DrawRoundStrokedGeometry(rt, _d2d.Factory(), arc.get(), colBr, 2.2f);
                    }
                    wchar_t pctBuf[12]{};
                    swprintf_s(pctBuf, L"%d%%", d.batteryPercent);
                    IDWriteTextFormat* pf = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
                    if (pf) {
                        rt->DrawTextW(pctBuf, static_cast<UINT32>(wcslen(pctBuf)), pf,
                            D2D1::RectF(rCx - 16.0f, rCy - 8.0f, rCx + 16.0f, rCy + 8.0f), whiteBrush);
                    }
                } else {
                    if (pillBg) rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rCx, rCy), rRad, rRad), pillBg);
                    if (ringSoft) rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rCx, rCy), rRad, rRad), ringSoft, 1.4f);
                    float iconSz = rRad * 0.95f;
                    DrawVectorIcon(rt, _d2d.Factory(), DeviceCategoryIcon(d.category),
                        rCx - iconSz * 0.5f, rCy - iconSz * 0.5f, iconSz, bCol, false, 1.3f);
                }

                // Right Info Column
                float tx = rCx + rRad + 6.0f;
                float rightEdge = dx + cellW - 5.0f;
                std::wstring nm = Utf8ToWide(d.name);
                std::wstring tr = DeviceTransportShort(d.transport);
                float topY = dy + std::max(4.0f, cellH * 0.5f - 15.0f);
                float botY = dy + cellH * 0.5f + 0.5f;

                if (cols == 2) {
                    float nameX = tx;
                    if (d.batteryPercent >= 0) {
                        DrawVectorIcon(rt, _d2d.Factory(), DeviceCategoryIcon(d.category), tx, topY + 2.5f, 10.0f, bCol, false, 1.25f);
                        nameX += 13.5f;
                    }
                    if (_smallBoldLeftFmt && rightEdge - 32.0f > nameX + 10.0f) {
                        rt->DrawTextW(nm.c_str(), static_cast<UINT32>(nm.size()), _smallBoldLeftFmt.get(),
                            D2D1::RectF(nameX, topY, rightEdge - 32.0f, topY + 15.5f), whiteBrush);
                    }
                    if (_smallRightFmt) {
                        rt->DrawTextW(tr.c_str(), static_cast<UINT32>(tr.size()), _smallRightFmt.get(),
                            D2D1::RectF(rightEdge - 34.0f, topY + 0.5f, rightEdge, topY + 15.0f), mutedBrush);
                    }
                    std::wstring det = (d.batteryPercent < 0) ? (L"Aktif \x2022 " + tr) : Utf8ToWide(d.statusDetail);
                    if (_smallLeftFmt && rightEdge > tx + 8.0f) {
                        rt->DrawTextW(det.c_str(), static_cast<UINT32>(det.size()), _smallLeftFmt.get(),
                            D2D1::RectF(tx, botY, rightEdge, botY + 15.0f),
                            d.isCharging ? (colBr ? colBr : greenBrush) : ((d.batteryPercent < 0 && colBr) ? colBr : dimBrush));
                    }
                } else {
                    if (_smallLeftFmt && rightEdge > tx + 8.0f) {
                        rt->DrawTextW(nm.c_str(), static_cast<UINT32>(nm.size()), _smallLeftFmt.get(),
                            D2D1::RectF(tx, topY, rightEdge, topY + 15.0f), whiteBrush);
                    }
                    float tagX = tx;
                    if (d.batteryPercent >= 0) {
                        float iSz = (cols >= 4) ? 9.0f : 9.5f;
                        DrawVectorIcon(rt, _d2d.Factory(), DeviceCategoryIcon(d.category), tx, botY + 2.5f, iSz, bCol, false, 1.2f);
                        tagX += iSz + 3.0f;
                    }
                    std::wstring tag;
                    if (cols >= 4) {
                        tag = (d.batteryPercent < 0) ? L"Aktif" : tr;
                    } else {
                        tag = (d.batteryPercent < 0) ? (L"Aktif \x2022 " + tr) : (d.isCharging ? L"Mengisi" : tr);
                    }
                    if (_microFmt && rightEdge > tagX + 4.0f) {
                        rt->DrawTextW(tag.c_str(), static_cast<UINT32>(tag.size()), _microFmt.get(),
                            D2D1::RectF(tagX, botY + 1.0f, rightEdge, botY + 14.0f),
                            d.isCharging ? (colBr ? colBr : greenBrush) : ((d.batteryPercent < 0 && colBr) ? colBr : mutedBrush));
                    }
                }
            }
            rt->PopAxisAlignedClip();
            if (maxScroll > 1.0f) {
                DrawSlimScrollbar(rt, cx + cw - 3.5f, listY + 2.0f, listH - 4.0f, _devicesScrollOffset, maxScroll, listH, alpha);
            }
        } else {
            // Horizontal Cards with Circular Battery Ring
            float cardGap = 7.0f;
            int visibleTarget = std::clamp(static_cast<int>(devs.size()), 1, 3);
            float cardW = (devs.size() <= 3)
                ? ((cw - cardGap * (visibleTarget - 1)) / static_cast<float>(visibleTarget))
                : ((cw - cardGap * 2.0f) / 3.0f);
            float cardH = std::min(92.0f, listH - 2.0f);
            float totalW = static_cast<float>(devs.size()) * (cardW + cardGap) - cardGap;
            float maxScroll = std::max(0.0f, totalW - cw);
            _devicesScrollOffset = std::clamp(_devicesScrollOffset, 0.0f, maxScroll);
            float cardY = listY + std::max(0.0f, (listH - cardH) * 0.5f);

            rt->PushAxisAlignedClip(D2D1::RectF(cx - 1.0f, listY, cx + cw + 1.0f, listY + listH), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            for (size_t i = 0; i < devs.size(); ++i) {
                float dx = cx + static_cast<float>(i) * (cardW + cardGap) - _devicesScrollOffset;
                if (dx + cardW < cx) continue;
                if (dx > cx + cw) break;
                const auto& d = devs[i];
                bool hov = IsPointInRect(_hoverDipX, _hoverDipY, dx, cardY, cardW, cardH);
                FillGlassCard(rt, dx, cardY, cardW, cardH, 11.0f, hov, alpha);

                D2D1_COLOR_F bCol = BatteryStatusColor(d.batteryPercent, d.isCharging, alpha);
                auto* colBr = _d2d.SolidBrush(bCol, 9);
                auto* trBr = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f * alpha), 10);
                auto* pillBg = _d2d.SolidBrush(D2D1::ColorF(bCol.r, bCol.g, bCol.b, 0.14f * alpha), 11);

                // Top Row: Device Icon + Transport Tag
                DrawVectorIcon(rt, _d2d.Factory(), DeviceCategoryIcon(d.category), dx + 9.0f, cardY + 7.5f, 11.5f, bCol, false, 1.3f);
                std::wstring tr = DeviceTransportShort(d.transport);
                if (_microFmt) {
                    rt->DrawTextW(tr.c_str(), static_cast<UINT32>(tr.size()), _microFmt.get(),
                        D2D1::RectF(dx + cardW - 36.0f, cardY + 7.5f, dx + cardW - 8.0f, cardY + 19.0f), mutedBrush);
                }

                // Center: Circular Battery Ring + Value (or Active Badge)
                float rCx = dx + cardW * 0.5f;
                float rCy = cardY + std::min(43.0f, cardH * 0.48f);
                float rRad = std::min(16.5f, cardH * 0.19f);
                if (d.batteryPercent >= 0) {
                    if (trBr) rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rCx, rCy), rRad, rRad), trBr, 2.8f);
                    float ratio = std::clamp(d.batteryPercent / 100.0f, 0.03f, 1.0f);
                    winrt::com_ptr<ID2D1PathGeometry> arc;
                    if (colBr && _d2d.BuildArcGeometry(rCx, rCy, rRad, -90.0f, std::min(359.7f, ratio * 359.8f), arc) && arc) {
                        DrawRoundStrokedGeometry(rt, _d2d.Factory(), arc.get(), colBr, 2.8f);
                    }
                    wchar_t pctBuf[12]{};
                    swprintf_s(pctBuf, L"%d%%", d.batteryPercent);
                    IDWriteTextFormat* pf = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
                    if (pf) {
                        rt->DrawTextW(pctBuf, static_cast<UINT32>(wcslen(pctBuf)), pf,
                            D2D1::RectF(rCx - 20.0f, rCy - 9.0f, rCx + 20.0f, rCy + 9.0f), whiteBrush);
                    }
                } else {
                    if (pillBg) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(rCx - 25.0f, rCy - 9.5f, rCx + 25.0f, rCy + 9.5f), 9.5f, 9.5f), pillBg);
                    IDWriteTextFormat* pf = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
                    if (pf && colBr) {
                        rt->DrawTextW(L"Aktif", 5, pf, D2D1::RectF(rCx - 24.0f, rCy - 9.5f, rCx + 24.0f, rCy + 9.5f), colBr);
                    }
                }

                // Bottom: Device Name + Detail
                std::wstring nm = Utf8ToWide(d.name);
                IDWriteTextFormat* nf = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
                if (nf) {
                    rt->DrawTextW(nm.c_str(), static_cast<UINT32>(nm.size()), nf,
                        D2D1::RectF(dx + 6.0f, cardY + cardH - 27.0f, dx + cardW - 6.0f, cardY + cardH - 12.0f), whiteBrush);
                }
                std::wstring det = Utf8ToWide(d.statusDetail);
                if (_subFmt) {
                    rt->DrawTextW(det.c_str(), static_cast<UINT32>(det.size()), _subFmt.get(),
                        D2D1::RectF(dx + 5.0f, cardY + cardH - 14.5f, dx + cardW - 5.0f, cardY + cardH - 2.0f),
                        d.isCharging ? (colBr ? colBr : greenBrush) : dimBrush);
                }
            }
            rt->PopAxisAlignedClip();
        }
    }
    // =========================================================================
    // 2. TAB SYSTEM MONITOR (4 Metric Cards w/ Severity & Dots)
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
                if (_smallBoldLeftFmt) rt->DrawTextW(head, static_cast<UINT32>(wcslen(head)), _smallBoldLeftFmt.get(), D2D1::RectF(cx + 12, ry + 5, cx + bw - 12, ry + 22), whiteBrush);
                float pct = static_cast<float>(std::clamp(isCpu ? _hwSnap.cpuPercent : _hwSnap.ramPercent, 0.0, 100.0) / 100.0);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 12, ry + bh - 11, cx + bw - 12, ry + bh - 7), 2, 2), trackBrush);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 12, ry + bh - 11, cx + 12 + (bw - 24) * pct, ry + bh - 7), 2, 2), isCpu ? accentBrush : greenBrush);
            }
            PushHit(_hits, cx, cy, cw, ch, "sys_open_taskmgr");
        } else {
            // 4 Side-by-Side Columns: * | 6 | * | 6 | * | 6 | 1.15*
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
                    rt->FillRectangle(D2D1::RectF(curX - gap * 0.5f, cardY + 10, curX - gap * 0.5f + 1, cardY + cardH - 10), trackBrush);
                }

                if (c < 3) {
                    double pctVal = (c == 0) ? _hwSnap.cpuPercent : ((c == 1) ? _hwSnap.ramPercent : (_hwSnap.hasGpuPercent ? _hwSnap.gpuPercent : 0.0));
                    D2D1_COLOR_F baseCol = (c == 0) ? D2D1::ColorF(0.38f, 0.65f, 0.98f, alpha)
                                         : ((c == 1) ? D2D1::ColorF(0.20f, 0.83f, 0.60f, alpha)
                                                     : D2D1::ColorF(0.65f, 0.55f, 0.98f, alpha));
                    D2D1_COLOR_F numCol{};
                    D2D1_COLOR_F sevCol = resolveSeverity(pctVal, baseCol, numCol);

                    auto* sevBrush = _d2d.SolidBrush(sevCol, 9);
                    auto* numBrush = _d2d.SolidBrush(numCol, 10);
                    auto* hdrBrush = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.47f * alpha), 11);

                    const wchar_t* tag = (c == 0) ? L"CPU" : ((c == 1) ? L"RAM" : L"GPU");
                    if (_microFmt && hdrBrush) {
                        rt->DrawTextW(tag, static_cast<UINT32>(wcslen(tag)), _microFmt.get(),
                            D2D1::RectF(curX + 9, cardY + 6, curX + cwCol - 18, cardY + 17), hdrBrush);
                    }
                    // Colored 5px status dot top-right
                    if (sevBrush) {
                        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(curX + cwCol - 11.5f, cardY + 11.5f), 2.5f, 2.5f), sevBrush);
                    }

                    wchar_t bigStr[16]{};
                    if (c == 2 && !_hwSnap.hasGpuPercent) wcscpy_s(bigStr, L"--");
                    else swprintf_s(bigStr, L"%.0f%%", pctVal);
                    if (_statNumFmt && numBrush) {
                        rt->DrawTextW(bigStr, static_cast<UINT32>(wcslen(bigStr)), _statNumFmt.get(),
                            D2D1::RectF(curX + 9, cardY + 18, curX + cwCol - 6, cardY + 40), numBrush);
                    }

                    const std::vector<double>& sparkVec = (c == 0) ? _cpuHistory : ((c == 1) ? _ramHistory : _gpuHistory);
                    float spH = std::max(12.0f, cardH - 64.0f);
                    DrawAreaSparkline(rt, _d2d, sevCol, curX + 9, cardY + 42, cwCol - 18, spH, sparkVec, alpha);

                    float barY = cardY + cardH - 21.0f;
                    float ratio = static_cast<float>(std::clamp(pctVal, 0.0, 100.0) / 100.0);
                    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(curX + 9, barY, curX + cwCol - 9, barY + 2.5f), 1.25f, 1.25f), trackBrush);
                    if (ratio > 0.01f && sevBrush) {
                        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(curX + 9, barY, curX + 9 + (cwCol - 18) * ratio, barY + 2.5f), 1.25f, 1.25f), sevBrush);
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
                            D2D1::RectF(curX + 9, cardY + cardH - 16, curX + cwCol - 6, cardY + cardH - 3), mutedBrush);
                    }
                    PushHit(_hits, curX, cardY, cwCol, cardH, "sys_open_taskmgr");
                } else {
                    // Card 4: NET
                    bool online = _stricmp(_hwSnap.networkAdapterLabel.c_str(), "Offline") != 0;
                    D2D1_COLOR_F netCol = D2D1::ColorF(0.20f, 0.83f, 0.60f, alpha);
                    auto* hdrBrush = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.47f * alpha), 9);
                    auto* dotBrush = _d2d.SolidBrush(online ? netCol : D2D1::ColorF(0.39f, 0.45f, 0.55f, alpha), 10);
                    auto* downBrush = _d2d.SolidBrush(netCol, 11);

                    if (_microFmt && hdrBrush) {
                        rt->DrawTextW(L"NET", 3, _microFmt.get(), D2D1::RectF(curX + 9, cardY + 6, curX + 34, cardY + 17), hdrBrush);
                    }
                    std::wstring adp = Utf8ToWide(_hwSnap.networkAdapterLabel.empty() ? "Offline" : _hwSnap.networkAdapterLabel);
                    if (adp.size() > 8) adp.resize(8);
                    if (_smallRightFmt && dotBrush) {
                        float dotX = curX + cwCol - 12.0f - static_cast<float>(adp.size()) * 5.2f;
                        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(std::max(curX + 34.0f, dotX), cardY + 11.5f), 2.25f, 2.25f), dotBrush);
                        rt->DrawTextW(adp.c_str(), static_cast<UINT32>(adp.size()), _smallRightFmt.get(),
                            D2D1::RectF(curX + 32, cardY + 4.5f, curX + cwCol - 8, cardY + 17), mutedBrush);
                    }

                    std::wstring downTxt = L"\x2193 " + FormatSpeedExact(_hwSnap.downloadBytesPerSec);
                    std::wstring upTxt = L"\x2191 " + FormatSpeedExact(_hwSnap.uploadBytesPerSec);
                    if (_netDownFmt && downBrush) {
                        rt->DrawTextW(downTxt.c_str(), static_cast<UINT32>(downTxt.size()), _netDownFmt.get(),
                            D2D1::RectF(curX + 9, cardY + 20, curX + cwCol - 6, cardY + 35), downBrush);
                    }
                    if (_smallLeftFmt) {
                        rt->DrawTextW(upTxt.c_str(), static_cast<UINT32>(upTxt.size()), _smallLeftFmt.get(),
                            D2D1::RectF(curX + 9, cardY + 34, curX + cwCol - 6, cardY + 48), mutedBrush);
                    }

                    float spTop = cardY + 50.0f;
                    float spH = std::max(10.0f, (cardY + cardH - 19.0f) - spTop);
                    DrawAreaSparkline(rt, _d2d, netCol, curX + 9, spTop, cwCol - 18, spH, netSparkNorm, alpha);

                    std::wstring maxTxt = L"Max " + FormatBytesRateShort(_hwSnap.peakDownloadBytesPerSec);
                    if (_microFmt) {
                        rt->DrawTextW(maxTxt.c_str(), static_cast<UINT32>(maxTxt.size()), _microFmt.get(),
                            D2D1::RectF(curX + 9, cardY + cardH - 16, curX + cwCol - 6, cardY + cardH - 3), mutedBrush);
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
            auto* segBg = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.055f * alpha), 9);
            auto* segBr = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.086f * alpha), 10);
            auto* activePillBg = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f * alpha), 11);
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(segX, topY, segX + segW, topY + 20.0f), 9.0f, 9.0f);
            if (segBg) rt->FillRoundedRectangle(rr, segBg);
            if (segBr) rt->DrawRoundedRectangle(rr, segBr, 1.0f);
            if (activePillBg) {
                D2D1_ROUNDED_RECT ar = !_timerModeStopwatch
                    ? D2D1::RoundedRect(D2D1::RectF(segX + 2.5f, topY + 2.5f, segX + 50.5f, topY + 17.5f), 7.0f, 7.0f)
                    : D2D1::RoundedRect(D2D1::RectF(segX + 52.0f, topY + 2.5f, segX + segW - 2.5f, topY + 17.5f), 7.0f, 7.0f);
                rt->FillRoundedRectangle(ar, activePillBg);
            }
        }
        IDWriteTextFormat* cFmt = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
        if (cFmt) {
            rt->DrawTextW(L"Timer", 5, cFmt, D2D1::RectF(segX + 2.5f, topY + 1.0f, segX + 50.5f, topY + 19.0f),
                !_timerModeStopwatch ? whiteBrush : mutedBrush);
            rt->DrawTextW(L"Stopwatch", 9, cFmt, D2D1::RectF(segX + 52.0f, topY + 1.0f, segX + segW - 2.5f, topY + 19.0f),
                _timerModeStopwatch ? whiteBrush : mutedBrush);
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
                ID2D1SolidColorBrush* pBg = nullptr;
                ID2D1SolidColorBrush* pBr = nullptr;
                ID2D1SolidColorBrush* pFg = nullptr;
                if (isSel) {
                    pBg = _d2d.SolidBrush(D2D1::ColorF(0x12 / 255.0f, 0x3A / 255.0f, 0x4D / 255.0f, alpha), 9);
                    pBr = _d2d.SolidBrush(D2D1::ColorF(0x22 / 255.0f, 0xD3 / 255.0f, 0xEE / 255.0f, 0.33f * alpha), 10);
                    pFg = _d2d.SolidBrush(D2D1::ColorF(0x22 / 255.0f, 0xD3 / 255.0f, 0xEE / 255.0f, alpha), 11);
                } else {
                    pBg = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (qh ? 0.12f : 0.085f) * alpha), 9);
                    pBr = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, (qh ? 0.18f : 0.11f) * alpha), 10);
                    pFg = _d2d.SolidBrush(D2D1::ColorF(0xCB / 255.0f, 0xD5 / 255.0f, 0xE1 / 255.0f, alpha), 11);
                }
                D2D1_ROUNDED_RECT pr = D2D1::RoundedRect(D2D1::RectF(px, topY + 1.0f, px + qw, topY + 19.0f), 8.0f, 8.0f);
                if (pBg) rt->FillRoundedRectangle(pr, pBg);
                if (pBr) rt->DrawRoundedRectangle(pr, pBr, 1.0f);
                if (cFmt) {
                    rt->DrawTextW(kQL[q], static_cast<UINT32>(wcslen(kQL[q])), cFmt,
                        D2D1::RectF(px, topY + 0.5f, px + qw, topY + 19.5f),
                        qh ? whiteBrush : (pFg ? pFg : mutedBrush));
                }
                PushHit(_hits, px, topY, qw, 20, "timer_preset", "", kQP[q]);
            }
        } else if (!_stopwatchLaps.empty() && _smallRightFmt) {
            wchar_t lapCntStr[24]{};
            swprintf_s(lapCntStr, L"%zu Putaran", _stopwatchLaps.size());
            rt->DrawTextW(lapCntStr, static_cast<UINT32>(wcslen(lapCntStr)), _smallRightFmt.get(),
                D2D1::RectF(segX + segW + 8.0f, topY + 1.0f, cx + cw - 2.0f, topY + 19.0f), mutedBrush);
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
                    _timerFinished ? redBrush : mutedBrush);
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
                if (auto* stDotBr = _d2d.SolidBrush(dotCol, 9)) {
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(midX + 11.0f, bodyY + 12.5f), 2.6f, 2.6f), stDotBr);
                }

                std::wstring etaText = _timerFinished
                    ? L"Waktu berakhir"
                    : (_timerRemainingSec > 0.5 ? FormatCompletionClock(_timerRemainingSec) : L"Atur menit & detik");
                if (_microFmt) {
                    rt->DrawTextW(etaText.c_str(), static_cast<UINT32>(etaText.size()), _microFmt.get(),
                        D2D1::RectF(midX + 17.5f, bodyY + 5.5f, midX + midW - 34.0f, bodyY + 20.0f),
                        (_timerRunning || _timerFinished) ? whiteBrush : mutedBrush);
                }
                if (_timerPresetSec > 0 && _timerRemainingSec > 0.1 && _smallRightFmt) {
                    int pctRem = std::clamp(static_cast<int>(std::llround((_timerRemainingSec / _timerPresetSec) * 100.0)), 1, 100);
                    wchar_t pctBuf[12]{};
                    swprintf_s(pctBuf, L"%d%%", pctRem);
                    auto* cyanPct = _d2d.SolidBrush(D2D1::ColorF(0x22 / 255.0f, 0xD3 / 255.0f, 0xEE / 255.0f, alpha), 10);
                    rt->DrawTextW(pctBuf, static_cast<UINT32>(wcslen(pctBuf)), _smallRightFmt.get(),
                        D2D1::RectF(midX + midW - 36.0f, bodyY + 4.5f, midX + midW - 8.0f, bodyY + 20.0f),
                        cyanPct ? cyanPct : accentBrush);
                }

                rt->FillRectangle(D2D1::RectF(midX + 8.0f, bodyY + 22.5f, midX + midW - 8.0f, bodyY + 23.3f), trackBrush);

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
                            D2D1::RectF(midX + 8.0f, ry + 2.5f, midX + 33.0f, ry + btnH), dimBrush);
                    }
                    for (int s = 0; s < 4; ++s) {
                        float bx = btnAreaX + s * (btnW + btnGap);
                        bool isMinus = (s < 2);
                        bool enabled = !isMinus || hasDur;
                        bool sh = enabled && IsPointInRect(_hoverDipX, _hoverDipY, bx, ry, btnW, btnH);
                        float opMul = enabled ? 1.0f : 0.34f;
                        auto* sbBg = _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, (sh ? 0.16f : 0.075f) * opMul * alpha), 9);
                        auto* sbBr = _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, (sh ? 0.24f : 0.095f) * opMul * alpha), 10);
                        auto* sbFg = _d2d.SolidBrush(D2D1::ColorF(0xCB / 255.0f, 0xD5 / 255.0f, 0xE1 / 255.0f, opMul * alpha), 11);
                        D2D1_ROUNDED_RECT sr = D2D1::RoundedRect(D2D1::RectF(bx, ry, bx + btnW, ry + btnH), 5.0f, 5.0f);
                        if (sbBg) rt->FillRoundedRectangle(sr, sbBg);
                        if (sbBr) rt->DrawRoundedRectangle(sr, sbBr, 0.9f);
                        if (cFmt) {
                            rt->DrawTextW(kRowBtnLbl[r][s], static_cast<UINT32>(wcslen(kRowBtnLbl[r][s])), cFmt,
                                D2D1::RectF(bx, ry + 0.5f, bx + btnW, ry + btnH - 0.5f),
                                sh ? whiteBrush : (sbFg ? sbFg : mutedBrush));
                        }
                        if (enabled) PushHit(_hits, bx, ry - 1.0f, btnW, btnH + 2.0f, "timer_step", "", kRowVal[r][s]);
                    }
                }
            }
        } else {
            // Stopwatch Left Readout + Multi-Row Scrollable Lap Box
            if (_smallLeftFmt) {
                rt->DrawTextW(L"Stopwatch", 9, _smallLeftFmt.get(), D2D1::RectF(bodyX + 2, bodyY, bodyX + leftColW, bodyY + 15), mutedBrush);
            }
            if (midW > 64.0f) {
                FillGlassCard(rt, midX, bodyY, midW, bodyH, 8.5f, false, alpha);
                if (_stopwatchLaps.empty()) {
                    if (cFmt) {
                        rt->DrawTextW(L"Klik + Lap", 10, cFmt,
                            D2D1::RectF(midX + 6, bodyY + 2, midX + midW - 6, bodyY + bodyH - 2), dimBrush);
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
                                D2D1::RectF(midX + 8, ry, midX + 36, ry + lRowH), accentBrush);
                            rt->DrawTextW(valBuf.c_str(), static_cast<UINT32>(valBuf.size()), _smallRightFmt.get(),
                                D2D1::RectF(midX + 34, ry - 0.5f, midX + midW - 9, ry + lRowH), whiteBrush);
                        }
                        if (i + 1 < _stopwatchLaps.size()) {
                            rt->FillRectangle(D2D1::RectF(midX + 7, ry + lRowH - 1.0f, midX + midW - 9, ry + lRowH), trackBrush);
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
        ID2D1SolidColorBrush* clockFg = _d2d.SolidBrush(
            _timerFinished ? D2D1::ColorF(0.97f, 0.44f, 0.44f, alpha)
            : (isActiveTime ? D2D1::ColorF(0.98f, 0.98f, 0.99f, alpha)
                            : D2D1::ColorF(0x9C / 255.0f, 0xA3 / 255.0f, 0xAF / 255.0f, alpha)),
            9);
        IDWriteTextFormat* clockFmt = _timerModeStopwatch
            ? _bigDigitalFmt.get()
            : (_timerDigitalFmt ? _timerDigitalFmt.get() : _bigDigitalFmt.get());
        if (clockFmt && clockFg) {
            rt->DrawTextW(clockStr.c_str(), static_cast<UINT32>(clockStr.size()), clockFmt,
                D2D1::RectF(bodyX + 2, bodyY + 15, bodyX + leftColW, bodyY + 46), clockFg);
        }
        if (!_timerModeStopwatch && !_timerRunning) {
            PushHit(_hits, bodyX + 2, bodyY + 14, leftColW - 4.0f, 32, "timer_custom");
        }

        if (_settings.timerViewStyle == "DigitalBar" && !_timerModeStopwatch) {
            float pctBar = _timerPresetSec > 0 ? static_cast<float>(_timerRemainingSec / _timerPresetSec) : 0.0f;
            float barW = std::max(40.0f, leftColW - 8.0f);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bodyX + 2, bodyY + 47, bodyX + 2 + barW, bodyY + 50.5f), 1.75f, 1.75f), trackBrush);
            auto* cyanFill = _d2d.SolidBrush(D2D1::ColorF(0x22 / 255.0f, 0xD3 / 255.0f, 0xEE / 255.0f, alpha), 10);
            if (cyanFill && pctBar > 0.01f) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bodyX + 2, bodyY + 47, bodyX + 2 + barW * pctBar, bodyY + 50.5f), 1.75f, 1.75f), cyanFill);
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
                                       _timerRunning ? accentBrush : whiteBrush);
            PushHit(_hits, resX, resY - 1, lapBtnW, 21, "timer_lap");
            resX += lapBtnW + 5.0f;
        }
        bool canReset = _timerRunning || _timerFinished || (displaySec > 0.05) || (_timerPresetSec > 0) || !_stopwatchLaps.empty();
        float resW = _timerModeStopwatch ? 54.0f : 68.0f;
        bool resetHov = canReset && IsPointInRect(_hoverDipX, _hoverDipY, resX, resY, resW, 20);
        {
            float rAlpha = (canReset ? 1.0f : 0.35f) * alpha;
            auto* rbBg = _d2d.SolidBrush(D2D1::ColorF(resetHov ? 0x2E / 255.0f : 0x22 / 255.0f, resetHov ? 0x34 / 255.0f : 0x26 / 255.0f, resetHov ? 0x40 / 255.0f : 0x2F / 255.0f, rAlpha), 9);
            auto* rbBr = _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, 0.12f * rAlpha), 10);
            auto* rbFg = _d2d.SolidBrush(D2D1::ColorF(0.95f, 0.96f, 0.98f, rAlpha), 11);
            D2D1_ROUNDED_RECT rrr = D2D1::RoundedRect(D2D1::RectF(resX, resY, resX + resW, resY + 19.5f), 9.0f, 9.0f);
            if (rbBg) rt->FillRoundedRectangle(rrr, rbBg);
            if (rbBr) rt->DrawRoundedRectangle(rrr, rbBr, 1.0f);
            if (_subFmt && rbFg) rt->DrawTextW(L"Reset", 5, _subFmt.get(), D2D1::RectF(resX, resY - 0.5f, resX + resW, resY + 19.5f), rbFg);
        }
        if (canReset) PushHit(_hits, resX, resY - 1, resW, 21, "timer_reset");

        // Right Zone: Teal Squircle (60x60, r=15) + Concentric Double Ring + Dark #07090C Inner Circle
        bool activeRing = _timerRunning || displaySec > 0.05;
        ID2D1SolidColorBrush* tealBg = nullptr;
        ID2D1SolidColorBrush* tealBr = nullptr;
        if (_timerFinished) {
            tealBg = _d2d.SolidBrush(D2D1::ColorF(0x36 / 255.0f, 0x18 / 255.0f, 0x1E / 255.0f, alpha), 9);
            tealBr = _d2d.SolidBrush(D2D1::ColorF(0xF8 / 255.0f, 0x71 / 255.0f, 0x71 / 255.0f, 0.27f * alpha), 10);
        } else {
            tealBg = _d2d.SolidBrush(D2D1::ColorF(activeRing ? 0x13 / 255.0f : 0x10 / 255.0f, activeRing ? 0x3B / 255.0f : 0x2C / 255.0f, activeRing ? 0x4E / 255.0f : 0x39 / 255.0f, alpha), 9);
            tealBr = _d2d.SolidBrush(D2D1::ColorF(0x22 / 255.0f, 0xD3 / 255.0f, 0xEE / 255.0f, (activeRing ? 0.165f : 0.08f) * alpha), 10);
        }
        auto* trackTeal = _d2d.SolidBrush(D2D1::ColorF(0x1E / 255.0f, 0x4B / 255.0f, 0x5F / 255.0f, alpha), 11);
        auto* cyanRing = _d2d.SolidBrush(D2D1::ColorF(0x22 / 255.0f, 0xD3 / 255.0f, 0xEE / 255.0f, alpha), 12);
        auto* innerCircleBg = _d2d.SolidBrush(D2D1::ColorF(0x07 / 255.0f, 0x09 / 255.0f, 0x0C / 255.0f, alpha), 13);

        if (tealBg) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sqX, sqY, sqX + sqSize, sqY + sqSize), 15.0f, 15.0f), tealBg);
        if (tealBr) rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sqX, sqY, sqX + sqSize, sqY + sqSize), 15.0f, 15.0f), tealBr, 1.0f);

        float rCx = sqX + sqSize * 0.5f;
        float rCy = sqY + sqSize * 0.5f;
        float pct = _timerModeStopwatch
            ? (activeRing ? static_cast<float>(std::clamp(std::fmod(_stopwatchElapsedSec, 60.0) / 60.0, 0.015, 1.0)) : 0.0f)
            : (_timerPresetSec > 0 ? static_cast<float>(std::clamp(_timerRemainingSec / _timerPresetSec, 0.0, 1.0)) : 0.0f);

        if (trackTeal) rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rCx, rCy), 20.5f, 20.5f), trackTeal, 3.2f);
        if (pct > 0.01f) {
            winrt::com_ptr<ID2D1PathGeometry> arc;
            if (_d2d.BuildArcGeometry(rCx, rCy, 20.5f, -90.0f, std::min(359.8f, pct * 359.9f), arc) && arc) {
                ID2D1Brush* rBrush = _timerFinished ? redBrush : cyanRing;
                DrawRoundStrokedGeometry(rt, _d2d.Factory(), arc.get(), rBrush, 3.2f);
            }
        }
        // Dark inner 28x28 watch-face button inside the ring
        bool playHov = IsPointInRect(_hoverDipX, _hoverDipY, sqX, sqY, sqSize, sqSize);
        bool canPlay = _timerModeStopwatch || activeRing;
        if (innerCircleBg) rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rCx, rCy), 14.0f, 14.0f), innerCircleBg);
        DrawVectorIcon(rt, _d2d.Factory(), _timerRunning ? VectorIconId::MediaPause : VectorIconId::MediaPlay,
                       rCx - 5.5f, rCy - 5.5f, 11.0f,
                       D2D1::ColorF(1, 1, 1, (canPlay ? (playHov ? 1.0f : 0.90f) : 0.45f) * alpha), true);
        if (canPlay) PushHit(_hits, sqX, sqY, sqSize, sqSize, "timer_toggle");
    }
    // =========================================================================
    // 4. TAB TODO (Input Pill w/ Right +, Progress Beam, Flat Rows)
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
            auto* inBg = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, isAddingTodo ? (0.082f * alpha) : ((addHov ? 0.068f : 0.047f) * alpha)), 9);
            auto* inBr = _d2d.SolidBrush(
                isAddingTodo ? D2D1::ColorF(0x60 / 255.0f, 0xA5 / 255.0f, 0xFA / 255.0f, 0.42f * alpha)
                             : D2D1::ColorF(1.0f, 1.0f, 1.0f, (addHov ? 0.135f : 0.072f) * alpha), 10);
            auto* pBg = _d2d.SolidBrush(
                isAddingTodo ? D2D1::ColorF(0x60 / 255.0f, 0xA5 / 255.0f, 0xFA / 255.0f, 0.22f * alpha)
                             : D2D1::ColorF(1.0f, 1.0f, 1.0f, (addHov ? 0.16f : 0.07f) * alpha), 11);
            auto* phCol = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.35f * alpha), 12);
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(cx, cy, cx + addW, cy + 21.0f), 6.5f, 6.5f);
            if (inBg) rt->FillRoundedRectangle(rr, inBg);
            if (inBr) rt->DrawRoundedRectangle(rr, inBr, 1.0f);
            if (!isAddingTodo && _smallLeftFmt && phCol) {
                rt->DrawTextW(L"Tambah tugas baru...", 20, _smallLeftFmt.get(),
                    D2D1::RectF(cx + 8, cy, cx + addW - 24, cy + 21), phCol);
            }
            // Square '+' button inside right edge stays intact even while typing
            float plusX = cx + addW - 19.0f;
            float plusY = cy + 3.0f;
            if (pBg) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(plusX, plusY, plusX + 16.0f, plusY + 15.0f), 4.5f, 4.5f), pBg);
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
                    D2D1::RectF(sx, cy, txtEnd, cy + 21), mutedBrush);
            }
            if (doneCnt > 0) {
                float clX = cx + cw - 58.0f;
                bool clHov = IsPointInRect(_hoverDipX, _hoverDipY, clX, cy + 2, 58, 17);
                D2D1_COLOR_F rCol = D2D1::ColorF(0.94f, 0.27f, 0.27f, 1.0f);
                if (clHov) FillSoftPill(rt, clX, cy + 2, 58, 17, 5.0f, true, alpha, &rCol);
                if (_subFmt) {
                    rt->DrawTextW(L"Bersihkan", 9, _subFmt.get(), D2D1::RectF(clX, cy, clX + 58, cy + 21),
                        clHov ? redBrush : mutedBrush);
                }
                PushHit(_hits, clX, cy, 58, 21, "todo_clear_done");
            }
        }

        // Row 1: Hairline Divider & Blue Progress Beam (1.5px height)
        float beamY = cy + 24.0f;
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 2, beamY, cx + cw - 2, beamY + 1.5f), 0.75f, 0.75f), trackBrush);
        if (totalCnt > 0 && doneCnt > 0) {
            float pctDone = static_cast<float>(doneCnt) / static_cast<float>(totalCnt);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 2, beamY, cx + 2 + (cw - 4) * pctDone, beamY + 1.5f), 0.75f, 0.75f), accentBrush);
        }

        float listTop = beamY + 4.0f;
        float listH = std::max(14.0f, cy + ch - listTop);

        if (_todos.empty()) {
            // Centered Empty State: Blue check beside bold "Belum ada tugas" + muted hint below
            float midYEmpty = listTop + listH * 0.5f - 10.0f;
            float blockX = cx + cw * 0.5f - 54.0f;
            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::CheckMark, blockX, midYEmpty + 2.5f, 11.0f, acCol, false, 1.55f);
            IDWriteTextFormat* tFmt = _titleLeftFmt ? _titleLeftFmt.get() : _smallBoldLeftFmt.get();
            if (tFmt) {
                rt->DrawTextW(L"Belum ada tugas", 15, tFmt, D2D1::RectF(blockX + 16.0f, midYEmpty, cx + cw, midYEmpty + 16.0f), whiteBrush);
            }
            if (_subFmt) {
                const wchar_t* th = L"Ketik di atas lalu tekan Enter";
                rt->DrawTextW(th, static_cast<UINT32>(wcslen(th)), _subFmt.get(),
                    D2D1::RectF(cx, midYEmpty + 17.0f, cx + cw, midYEmpty + 31.0f), dimBrush);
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
                    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 5, cby, cx + 18.5f, cby + 13.5f), cRad, cRad), greenBrush);
                    DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::CheckMark, cx + 7.2f, cby + 2.2f, 9.0f, D2D1::ColorF(1, 1, 1, alpha), false, 1.55f);
                } else {
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + 5, cby, cx + 18.5f, cby + 13.5f), cRad, cRad),
                                             rowHov ? accentBrush : mutedBrush, 1.25f);
                }
                PushHit(_hits, cx + 2, ry, 20, rowH - 1.5f, "todo_toggle", item.id);

                float titleLeft = cx + 26.0f;
                float titleRight = rowHov ? (cx + rowW - 38.0f) : (cx + rowW - 8.0f);
                std::wstring title = Utf8ToWide(item.title);
                if (_smallLeftFmt) {
                    rt->DrawTextW(title.c_str(), static_cast<UINT32>(title.size()), _smallLeftFmt.get(),
                        D2D1::RectF(titleLeft, ry, titleRight, ry + rowH - 2.0f), item.isDone ? dimBrush : whiteBrush);
                    if (item.isDone) {
                        double maxStrikeW = std::max(0.0, static_cast<double>(titleRight - titleLeft - 2.0f));
                        float tw = static_cast<float>(std::min(maxStrikeW, MeasureTextWidthDip(item.title, _smallLeftFmt.get(), maxStrikeW)));
                        if (tw > 2.0f) {
                            float sy = ry + (rowH - 2.0f) * 0.5f;
                            rt->DrawLine(D2D1::Point2F(titleLeft, sy), D2D1::Point2F(titleLeft + tw, sy), dimBrush, 1.0f);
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
                    rt->FillRectangle(D2D1::RectF(cx + 27, ry + rowH - 1.5f, cx + rowW - 6, ry + rowH - 0.5f), trackBrush);
                }
            }
            rt->PopAxisAlignedClip();
            DrawSlimScrollbar(rt, cx + cw - 3.5f, listTop + 2.0f, listH - 4.0f, _todoScrollOffset, maxScroll, listH, alpha);
        }
    }
    // =========================================================================
    // 5. TAB NOTIFICATIONS (Emerald Dot + Square Avatar Rows)
    // =========================================================================
    else if (activeKey == "TabNotifications") {
        // Row 0: Left "• Notifikasi [badge]" + Right "Dibaca / Bersihkan"
        bool supported = _notif.IsSupported();
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 4.5f, cy + 9.0f), 2.75f, 2.75f), supported ? greenBrush : amberBrush);
        IDWriteTextFormat* hdrFmt = _titleLeftFmt ? _titleLeftFmt.get() : _smallBoldLeftFmt.get();
        if (hdrFmt) {
            rt->DrawTextW(L"Notifikasi", 10, hdrFmt, D2D1::RectF(cx + 12.0f, cy, cx + 80.0f, cy + 18.0f), whiteBrush);
        }

        int totalNotifs = static_cast<int>(_notifications.size());
        int unread = _notif.UnreadCount();
        if (totalNotifs > 0) {
            wchar_t cntStr[24]{};
            if (unread > 0) swprintf_s(cntStr, L"%d", unread);
            else swprintf_s(cntStr, L"%d", totalNotifs);
            float bW = (unread >= 10 || totalNotifs >= 10) ? 22.0f : 17.0f;
            float bX = cx + 70.0f;
            ID2D1SolidColorBrush* cBg = nullptr;
            ID2D1SolidColorBrush* cFg = nullptr;
            if (unread > 0) {
                cBg = _d2d.SolidBrush(D2D1::ColorF(0x60 / 255.0f, 0xA5 / 255.0f, 0xFA / 255.0f, 0.14f * alpha), 9);
                cFg = _d2d.SolidBrush(D2D1::ColorF(0x93 / 255.0f, 0xC5 / 255.0f, 0xFD / 255.0f, alpha), 10);
            } else {
                cBg = _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, 0.08f * alpha), 9);
                cFg = _d2d.SolidBrush(D2D1::ColorF(0x94 / 255.0f, 0xA3 / 255.0f, 0xB8 / 255.0f, alpha), 10);
            }
            if (cBg) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bX, cy + 2.0f, bX + bW, cy + 16.0f), 6.0f, 6.0f), cBg);
            IDWriteTextFormat* cf = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
            if (cf && cFg) rt->DrawTextW(cntStr, static_cast<UINT32>(wcslen(cntStr)), cf, D2D1::RectF(bX, cy + 1.5f, bX + bW, cy + 16.0f), cFg);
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
                    h ? (danger ? redBrush : whiteBrush) : mutedBrush);
            }
            PushHit(_hits, bx, cy, bw, 18, act);
        };
        if (totalNotifs > 0) {
            if (unread > 0) drawGhostAct(cx + cw - 110.0f, 48.0f, L"Dibaca", "notif_mark_read", false);
            drawGhostAct(cx + cw - 58.0f, 58.0f, L"Bersihkan", "notif_clear_all", true);
        }

        // Row 1: Subtle Header Separator
        rt->FillRectangle(D2D1::RectF(cx + 2, cy + 19.5f, cx + cw - 2, cy + 20.5f), trackBrush);

        float listY = cy + 22.0f;
        float listH = std::max(12.0f, ch - 22.0f);
        if (_notifications.empty()) {
            // Centered Empty State (Notifications)
            float midYEmpty = listY + listH * 0.5f - 10.0f;
            float blockX = cx + cw * 0.5f - 62.0f;
            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::TabNotifications, blockX, midYEmpty + 2.0f, 11.5f, acCol, false, 1.35f);
            if (hdrFmt) {
                rt->DrawTextW(L"Belum ada notifikasi", 20, hdrFmt, D2D1::RectF(blockX + 16.0f, midYEmpty, cx + cw, midYEmpty + 16.0f), whiteBrush);
            }
            if (_subFmt) {
                const wchar_t* emptyHint = L"WhatsApp, Discord, sistem & Timer muncul di sini";
                rt->DrawTextW(emptyHint, static_cast<UINT32>(wcslen(emptyHint)), _subFmt.get(),
                    D2D1::RectF(cx, midYEmpty + 17.0f, cx + cw, midYEmpty + 31.0f), dimBrush);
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
                    if (cards) FillGlassCard(rt, cx, ry, rowW, rowH - 3.0f, 7.0f, rhov, alpha, false);
                    else {
                        ID2D1SolidColorBrush* rowBg = rhov
                            ? _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, 0.06f * alpha), 9)
                            : (!n.isRead ? _d2d.SolidBrush(D2D1::ColorF(0x60 / 255.0f, 0xA5 / 255.0f, 0xFA / 255.0f, 0.025f * alpha), 9) : nullptr);
                        if (rowBg) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, ry, cx + rowW, ry + rowH - 2.0f), 7.0f, 7.0f), rowBg);
                    }
                }

                // Left Initial Square Badge (20x20, r=6) + Unread Dot
                float bSize = compact ? 16.0f : 20.0f;
                float bx = cx + 6.0f;
                float by = ry + (rowH - bSize - 2.0f) * 0.5f;
                D2D1_COLOR_F bCol = ResolveNotifBadgeColor(n.appName, alpha);
                auto* bBgBr = _d2d.SolidBrush(D2D1::ColorF(bCol.r, bCol.g, bCol.b, 0.16f * alpha), 9);
                auto* bFgBr = _d2d.SolidBrush(bCol, 10);
                if (bBgBr) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, by, bx + bSize, by + bSize), compact ? 4.5f : 6.0f, compact ? 4.5f : 6.0f), bBgBr);
                std::wstring appInitial = L"N";
                if (!n.appName.empty()) {
                    std::wstring wApp = Utf8ToWide(n.appName);
                    for (wchar_t chA : wApp) {
                        if (chA > L' ') { appInitial = std::wstring(1, static_cast<wchar_t>(towupper(chA))); break; }
                    }
                }
                IDWriteTextFormat* initFmt = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
                if (initFmt && bFgBr) rt->DrawTextW(appInitial.c_str(), 1, initFmt, D2D1::RectF(bx, by, bx + bSize, by + bSize), bFgBr);
                if (!n.isRead) {
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx + bSize - 1.0f, by + 1.0f), 2.4f, 2.4f), accentBrush);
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
                        !n.isRead ? whiteBrush : mutedBrush);
                    rt->DrawTextW(wRight.c_str(), static_cast<UINT32>(wRight.size()), _smallRightFmt.get(),
                        D2D1::RectF(metaLeft, ry + (compact ? 2.5f : 1.5f), metaRight, ry + 16.5f), dimBrush);
                }
                if (!compact && !wBody.empty() && _smallLeftFmt) {
                    rt->DrawTextW(wBody.c_str(), static_cast<UINT32>(wBody.size()), _smallLeftFmt.get(),
                        D2D1::RectF(tx, ry + 15.0f, cx + rowW - 20.0f, ry + 29.0f), dimBrush);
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
                float hitTop = std::max(listY, ry);
                float hitBot = std::min(listY + listH, ry + rowH - 1.5f);
                if (hitBot > hitTop + 2.0f) {
                    PushHit(_hits, cx + rowW - 21.0f, hitTop, 21.0f, hitBot - hitTop, "notif_dismiss", n.id);
                    PushHit(_hits, cx, hitTop, rowW - 21.0f, hitBot - hitTop, "notif_mark_item_read", n.id);
                }

                if (!cards && i + 1 < _notifications.size()) {
                    rt->FillRectangle(D2D1::RectF(tx, ry + rowH - 1.5f, cx + rowW - 6, ry + rowH - 0.5f), trackBrush);
                }
            }
            rt->PopAxisAlignedClip();
            DrawSlimScrollbar(rt, cx + cw - 3.5f, listY + 2.0f, listH - 4.0f, _notifScrollOffset, maxScroll, listH, alpha);
        }
    }
    // =========================================================================
    // 6. TAB FILE SHELF (DropZone + 62x52 Horizontal Tiles)
    // =========================================================================
    else if (activeKey == "TabShelf") {
        float zoneH = std::max(44.0f, ch - 24.0f);
        {
            auto* dzBg = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.047f * alpha), 9);
            auto* dzBr = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.133f * alpha), 10);
            D2D1_ROUNDED_RECT drr = D2D1::RoundedRect(D2D1::RectF(cx, cy, cx + cw, cy + zoneH), 10.0f, 10.0f);
            if (dzBg) rt->FillRoundedRectangle(drr, dzBg);
            if (dzBr) rt->DrawRoundedRectangle(drr, dzBr, 1.0f);
        }

        if (_shelfPaths.empty()) {
            // Centered Empty State (File Shelf)
            float midEmptyY = cy + zoneH * 0.5f - 10.0f;
            float headlineLeft = cx + cw * 0.5f - 82.0f;
            DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::UploadTray, headlineLeft, midEmptyY + 2.0f, 12.0f, acCol, false, 1.35f);
            IDWriteTextFormat* tFmt = _titleLeftFmt ? _titleLeftFmt.get() : _smallBoldLeftFmt.get();
            if (tFmt) {
                const wchar_t* hTxt = L"Taruh folder, aplikasi, atau file";
                rt->DrawTextW(hTxt, static_cast<UINT32>(wcslen(hTxt)), tFmt,
                    D2D1::RectF(headlineLeft + 17.0f, midEmptyY, cx + cw - 8.0f, midEmptyY + 16.0f), whiteBrush);
            }
            if (_subFmt) {
                const wchar_t* subTxt = L"Klik shortcut untuk buka \x2022 + File / + Folder / Ctrl+V";
                rt->DrawTextW(subTxt, static_cast<UINT32>(wcslen(subTxt)), _subFmt.get(),
                    D2D1::RectF(cx + 8, midEmptyY + 18.0f, cx + cw - 8, midEmptyY + 32.0f), dimBrush);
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
                        D2D1::RectF(cx + 30, ry + 1, cx + cardW - 26, ry + rowH - 2), whiteBrush);
                }
                PushHit(_hits, cx + 5, ry, cardW - 24, rowH - 2.0f, "shelf_launch", _shelfPaths[i]);
                DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::CloseX, cx + cardW - 15, ry + 6, 8,
                               D2D1::ColorF(0.75f, 0.8f, 0.88f, alpha), false, 1.4f);
                PushHit(_hits, cx + cardW - 20, ry, 20, rowH - 2.0f, "shelf_remove", _shelfPaths[i]);
            }
            rt->PopAxisAlignedClip();
            DrawSlimScrollbar(rt, cx + cw - 4.5f, cy + 6.0f, zoneH - 12.0f, _shelfScrollOffset, maxScroll, zoneH - 8.0f, alpha);
        } else {
            // Horizontal Strip of 62x52 Icon+Name Tiles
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
                    auto* tBg = _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, (hov ? 0.11f : 0.065f) * alpha), 9);
                    auto* tBr = _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, (hov ? 0.18f : 0.095f) * alpha), 10);
                    D2D1_ROUNDED_RECT trr = D2D1::RoundedRect(D2D1::RectF(tx, ty, tx + tileW, ty + tileH), 8.0f, 8.0f);
                    if (tBg) rt->FillRoundedRectangle(trr, tBg);
                    if (tBr) rt->DrawRoundedRectangle(trr, tBr, 1.0f);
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
                        D2D1::RectF(tx + 3.0f, ty + 32.0f, tx + tileW - 3.0f, ty + 49.0f), whiteBrush);
                }
                PushHit(_hits, tx, ty, tileW, tileH, "shelf_launch", _shelfPaths[i]);

                // Corner circular X button
                float xCx = tx + tileW - 8.5f;
                float xCy = ty + 8.5f;
                bool xHov = IsPointInRect(_hoverDipX, _hoverDipY, tx + tileW - 15, ty + 2, 13, 13);
                if (auto* xb = _d2d.SolidBrush(xHov ? D2D1::ColorF(0.86f, 0.15f, 0.15f, alpha)
                                                    : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.13f * alpha), 9)) {
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(xCx, xCy), 6.2f, 6.2f), xb);
                }
                DrawVectorIcon(rt, _d2d.Factory(), VectorIconId::CloseX, tx + tileW - 11.5f, ty + 5.5f, 6.0f,
                               D2D1::ColorF(1, 1, 1, (xHov ? 1.0f : 0.85f) * alpha), false, 1.3f);
                PushHit(_hits, tx + tileW - 16, ty + 1, 15, 15, "shelf_remove", _shelfPaths[i]);
            }
            rt->PopAxisAlignedClip();
        }

        // Footer: Left "X shortcut" + Right [+ File] [+ Folder] [Bersihkan]
        float bY = cy + ch - 19.0f;
        wchar_t cntBuf[32]{}; swprintf_s(cntBuf, L"%zu shortcut", _shelfPaths.size());
        if (_smallLeftFmt) {
            rt->DrawTextW(cntBuf, static_cast<UINT32>(wcslen(cntBuf)), _smallLeftFmt.get(),
                D2D1::RectF(cx + 2, bY, cx + 120, bY + 18), dimBrush);
        }
        auto drawSBtn = [&](float bx, float bw, const wchar_t* lbl, const std::string& act, bool enabled = true) {
            bool h = enabled && IsPointInRect(_hoverDipX, _hoverDipY, bx, bY, bw, 18);
            float op = enabled ? 1.0f : 0.45f;
            auto* sBg = _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, (h ? 0.13f : 0.08f) * op * alpha), 9);
            auto* sBr = _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, (h ? 0.16f : 0.09f) * op * alpha), 10);
            D2D1_ROUNDED_RECT srr = D2D1::RoundedRect(D2D1::RectF(bx, bY, bx + bw, bY + 17.5f), 8.0f, 8.0f);
            if (sBg) rt->FillRoundedRectangle(srr, sBg);
            if (sBr) rt->DrawRoundedRectangle(srr, sBr, 0.9f);
            IDWriteTextFormat* bf = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
            if (bf) {
                auto* fg = _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, (enabled ? (h ? 1.0f : 0.88f) : 0.55f) * alpha), 11);
                rt->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), bf, D2D1::RectF(bx, bY - 0.5f, bx + bw, bY + 17.5f), fg ? fg : mutedBrush);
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
    // 7. TAB NOTES (Saved Dot w/ Hover Tooltip + Editor)
    // =========================================================================
    else if (activeKey == "TabNotes") {
        // Row 0: Left "Catatan" + Green/Amber Status Dot (hoverable tooltip) | Right Compact Ghost Actions
        IDWriteTextFormat* nHdrFmt = _titleLeftFmt ? _titleLeftFmt.get() : _smallBoldLeftFmt.get();
        if (nHdrFmt) {
            rt->DrawTextW(L"Catatan", 7, nHdrFmt, D2D1::RectF(cx + 2, cy, cx + 52, cy + 17), whiteBrush);
        }
        float dotCx = cx + 54.5f;
        float dotCy = cy + 8.5f;
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), 2.75f, 2.75f), _notesDirty ? amberBrush : greenBrush);
        bool statusHov = IsPointInRect(_hoverDipX, _hoverDipY, cx, cy, 66.0f, 17.0f);
        PushHit(_hits, cx, cy, 66.0f, 17.0f, "notes_status_tip");

        auto drawNBtn = [&](float bx, float bw, const wchar_t* lbl, const std::string& act, bool isOn = false) {
            bool h = IsPointInRect(_hoverDipX, _hoverDipY, bx, cy, bw, 16.5f);
            ID2D1SolidColorBrush* nb = isOn
                ? _d2d.SolidBrush(D2D1::ColorF(acCol.r, acCol.g, acCol.b, (h ? 0.24f : 0.16f) * alpha), 9)
                : (h ? _d2d.SolidBrush(D2D1::ColorF(1, 1, 1, 0.10f * alpha), 9) : nullptr);
            if (nb) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, cy, bx + bw, cy + 16.5f), 5.0f, 5.0f), nb);
            IDWriteTextFormat* bf = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
            if (bf) {
                rt->DrawTextW(lbl, static_cast<UINT32>(wcslen(lbl)), bf, D2D1::RectF(bx, cy - 0.5f, bx + bw, cy + 16.5f),
                              isOn ? accentBrush : (h ? whiteBrush : mutedBrush));
            }
            PushHit(_hits, bx, cy, bw, 17.5f, act);
        };

        auto drawNIcon = [&](float bx, VectorIconId iconId, const std::string& act, bool isOn = false, float iconOp = 0.85f) {
            bool h = IsPointInRect(_hoverDipX, _hoverDipY, bx, cy, 16.0f, 16.5f);
            if (isOn || h) {
                if (auto* ib = _d2d.SolidBrush(isOn ? D2D1::ColorF(acCol.r, acCol.g, acCol.b, 0.18f * alpha)
                                                    : D2D1::ColorF(1, 1, 1, 0.10f * alpha), 9)) {
                    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, cy, bx + 16.0f, cy + 16.5f), 4.5f, 4.5f), ib);
                }
            }
            DrawVectorIcon(rt, _d2d.Factory(), iconId, bx + 3.25f, cy + 3.5f, 9.5f,
                           isOn ? acCol : D2D1::ColorF(1, 1, 1, (h ? 0.98f : iconOp) * alpha), false, 1.25f);
            PushHit(_hits, bx, cy, 16.0f, 17.5f, act);
        };

        // Right-aligned toolbar cluster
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
        rt->FillRectangle(D2D1::RectF(sepX, cy + 3.5f, sepX + 1.0f, cy + 12.5f), trackBrush);

        bool canUndo = _notesPopup.EditHandle() && (SendMessageW(_notesPopup.EditHandle(), EM_CANUNDO, 0, 0) != 0);
        drawNIcon(undoX, VectorIconId::UndoArrow, "notes_undo", false, canUndo ? 0.85f : 0.30f);
        drawNIcon(findX, VectorIconId::SearchGlass, "notes_toggle_find", _notesShowFind, 0.80f);
        drawNBtn(wrapX, 34.0f, L"Wrap", "notes_toggle_wrap", _notesData.wordWrap);
        drawNIcon(copyX, VectorIconId::CopyDocs, "notes_copy", false, 0.80f);

        // Focus-aware hairline separator (#5060A5FA blue while typing)
        if (auto* divBr = _d2d.SolidBrush(_notesPopup.HasFocus()
                ? D2D1::ColorF(0x60 / 255.0f, 0xA5 / 255.0f, 0xFA / 255.0f, 0.32f * alpha)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.085f * alpha), 9)) {
            rt->FillRectangle(D2D1::RectF(cx + 2, cy + 18.5f, cx + cw - 2, cy + 19.5f), divBr);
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

        // Hover Tooltip for Green/Amber Saved Dot
        if (statusHov) {
            std::wstring tipTxt = _notesDirty ? L"Menyimpan..." : Utf8ToWide(_notesStatusMsg);
            if (tipTxt.empty()) tipTxt = L"Tersimpan otomatis";
            float tipW = std::min(150.0f, std::max(72.0f, static_cast<float>(tipTxt.size()) * 5.2f + 16.0f));
            float tipX = cx + 2.0f;
            float tipY = cy + 19.0f;
            auto* tBg = _d2d.SolidBrush(D2D1::ColorF(0.08f, 0.10f, 0.14f, 0.96f * alpha), 9);
            auto* tBr = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f * alpha), 10);
            D2D1_ROUNDED_RECT tr = D2D1::RoundedRect(D2D1::RectF(tipX, tipY, tipX + tipW, tipY + 17.0f), 5.5f, 5.5f);
            if (tBg) rt->FillRoundedRectangle(tr, tBg);
            if (tBr) rt->DrawRoundedRectangle(tr, tBr, 0.9f);
            IDWriteTextFormat* tf = _centeredSmallFmt ? _centeredSmallFmt.get() : _subFmt.get();
            if (tf) rt->DrawTextW(tipTxt.c_str(), static_cast<UINT32>(tipTxt.size()), tf,
                                  D2D1::RectF(tipX + 4, tipY, tipX + tipW - 4, tipY + 17.0f),
                                  _notesDirty ? amberBrush : greenBrush);
        }
    }

        if (hasTransform) rt->SetTransform(D2D1::Matrix3x2F::Identity());
        if (!recordHits) _hits.resize(hitStart);
    };

    if (_tabAnimActive && !_prevTabKey.empty() && _prevTabKey != activeKey) {
        float pAlpha = static_cast<float>(std::clamp(_tabAnim, 0.0, 1.0));
        float pMotion = static_cast<float>(std::clamp(_tabAnim, 0.0, 1.10));
        float travel = std::min(56.0f, cw * 0.16f);
        float dirF = static_cast<float>(_tabTransitionDir);
        float outAlpha = alpha * std::clamp(1.0f - pAlpha * 1.45f, 0.0f, 1.0f);
        float inAlpha = alpha * std::clamp((pAlpha - 0.08f) / 0.92f, 0.0f, 1.0f);
        if (outAlpha > 0.015f) {
            renderTabBody(_prevTabKey, outAlpha, -dirF * travel * 0.72f * pAlpha, false);
        }
        if (inAlpha > 0.015f) {
            renderTabBody(activeKey, inAlpha, dirF * travel * (1.0f - pMotion), true);
        }
    } else {
        renderTabBody(activeKey, alpha, 0.0f, true);
    }

    rt->PopAxisAlignedClip();

    // =========================================================================
    // BAND 3: ANIMATED INTERACTIVE BOTTOM DOCK (Dots Idle <-> Morph Pill on Dot Hover)
    // =========================================================================
    int nTabs = static_cast<int>(_visibleTabs.size());
    float t = static_cast<float>(std::clamp(_dockAnim, 0.0, 1.0));
    float tBounce = static_cast<float>(std::clamp(_dockAnim, -0.03, 1.12));
    bool tabTrans = (_tabAnimActive && _prevTabIdx >= 0 && _prevTabIdx < nTabs && _prevTabIdx != _currentTabIdx);
    float tp = tabTrans ? static_cast<float>(std::clamp(_tabAnim, 0.0, 1.0)) : 1.0f;

    bool hasLowDeviceBatt = false;
    for (const auto& d : _deviceList) {
        if (d.id != "laptop:internal" && d.batteryPercent >= 1 && d.batteryPercent <= 15 && !d.isCharging) {
            hasLowDeviceBatt = true;
            break;
        }
    }

    float activeDotW = 14.0f;
    float dotD = 4.5f;
    float dotGap = 6.0f;
    float dotsTotalW = std::max(0, nTabs - 1) * dotD + activeDotW + std::max(0, nTabs - 1) * dotGap;

    // 1. Pagination dots (compact at bottom of normal notch, fade out as notch expands)
    float dotAlpha = (1.0f - std::clamp(t / 0.55f, 0.0f, 1.0f)) * alpha;
    if (dotAlpha > 0.02f) {
        float dotX = ox + (w - dotsTotalW) * 0.5f;
        float dotY = (oy + h - 13.5f) - t * 4.0f;

        for (int i = 0; i < nTabs; ++i) {
            float actWeight = (i == _currentTabIdx) ? tp : ((tabTrans && i == _prevTabIdx) ? (1.0f - tp) : 0.0f);
            float dw = dotD + (activeDotW - dotD) * actWeight;
            float dA = (0.28f + 0.72f * actWeight) * dotAlpha;
            if (ID2D1SolidColorBrush* dotBr = _d2d.SolidBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, dA), 9)) {
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(dotX, dotY, dotX + dw, dotY + dotD), dotD * 0.5f, dotD * 0.5f),
                    dotBr);
            }
            if (t <= 0.45f) {
                PushHit(_hits, dotX - 2.0f, dotY - 6.0f, dw + 4.0f, 16.0f, "select_tab", "", i);
            }
            dotX += dw + dotGap;
        }
    }

    // 2. Seamless tab icons blended directly into the notch background inside newly opened downward space
    if (t > 0.01f && nTabs > 0) {
        float tabW = 26.0f;
        float gap = 3.0f;
        float pillH = 24.0f;
        float iconCenterY = (oy + h - 12.0f) + ((oy + h - 18.0f) - (oy + h - 12.0f)) * tBounce;
        float pillY = iconCenterY - 12.0f;
        float iconAlpha = std::clamp((t - 0.15f) / 0.85f, 0.0f, 1.0f) * alpha;

        if (iconAlpha > 0.02f) {
            float step = (tabW + gap) * (0.78f + 0.22f * tBounce);
            float rowW = (nTabs - 1) * step + tabW;
            float dockX = ox + (w - rowW) * 0.5f;
            for (int i = 0; i < nTabs; ++i) {
                float tx = dockX + i * step;
                float actWeight = (i == _currentTabIdx) ? tp : ((tabTrans && i == _prevTabIdx) ? (1.0f - tp) : 0.0f);
                bool hovered = (t > 0.45f) && IsPointInRect(_hoverDipX, _hoverDipY, tx, pillY, tabW, pillH);

                if (actWeight > 0.02f || hovered) {
                    D2D1_COLOR_F bgCol = (actWeight > 0.02f)
                        ? D2D1::ColorF(acCol.r, acCol.g, acCol.b, (0.22f * actWeight + (hovered && actWeight < 0.5f ? 0.07f : 0.0f)) * iconAlpha)
                        : D2D1::ColorF(1, 1, 1, 0.11f * iconAlpha);
                    if (ID2D1SolidColorBrush* tBg = _d2d.SolidBrush(bgCol, 10)) {
                        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, iconCenterY - 9.0f, tx + tabW, iconCenterY + 9.0f), 9.0f, 9.0f), tBg);
                    }
                }

                float baseR = 1.0f;
                float baseA = hovered ? 0.92f : 0.52f;
                D2D1_COLOR_F iconCol = D2D1::ColorF(
                    baseR + (acCol.r - baseR) * actWeight,
                    baseR + (acCol.g - baseR) * actWeight,
                    baseR + (acCol.b - baseR) * actWeight,
                    (baseA + (1.0f - baseA) * actWeight) * iconAlpha);

                DrawVectorIcon(rt, _d2d.Factory(), TabVectorIcon(_visibleTabs[i]),
                               tx + 7.25f, iconCenterY - 5.75f, 11.5f, iconCol, false, 1.3f);

                if (_visibleTabs[i] == "TabNotifications" && _settings.enableNotificationsModule && _notif.UnreadCount() > 0) {
                    if (ID2D1SolidColorBrush* db = _d2d.SolidBrush(D2D1::ColorF(acCol.r, acCol.g, acCol.b, iconAlpha), 11)) {
                        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tx + tabW - 5.5f, iconCenterY - 6.0f), 2.1f, 2.1f), db);
                    }
                } else if (_visibleTabs[i] == "TabTimer" && _timerRunning) {
                    if (ID2D1SolidColorBrush* db = _d2d.SolidBrush(D2D1::ColorF(0.96f, 0.62f, 0.04f, iconAlpha), 11)) {
                        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tx + tabW - 5.5f, iconCenterY - 6.0f), 2.1f, 2.1f), db);
                    }
                } else if (_visibleTabs[i] == "TabDevices" && hasLowDeviceBatt) {
                    if (ID2D1SolidColorBrush* db = _d2d.SolidBrush(D2D1::ColorF(0.97f, 0.44f, 0.44f, iconAlpha), 11)) {
                        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tx + tabW - 5.5f, iconCenterY - 6.0f), 2.1f, 2.1f), db);
                    }
                }
                if (t > 0.45f) {
                    PushHit(_hits, tx, pillY - 2.0f, tabW, pillH + 4.0f, "select_tab", "", i);
                }
            }
        }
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
    if (hit.action == "toggle_pin" && !isRightClick) { TogglePin(); TriggerBubblePulse(40.0, -16.0, 2.0); return true; }
    if (hit.action == "prev_tab" && !isRightClick && !_visibleTabs.empty()) {
        SwitchToTabIndex(_currentTabIdx - 1, -1);
        return true;
    }
    if (hit.action == "next_tab" && !isRightClick && !_visibleTabs.empty()) {
        SwitchToTabIndex(_currentTabIdx + 1, 1);
        return true;
    }
    if (hit.action == "select_tab" && !isRightClick && hit.index >= 0 && hit.index < static_cast<int>(_visibleTabs.size())) {
        SwitchToTabIndex(hit.index, 0);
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
    if (hit.action == "osd_open_devices") {
        SwitchToTabKey("TabDevices");
        TransitionToState(IslandVisualState::Expanded);
        return true;
    }
    if (hit.action == "select_devices_tab") {
        SwitchToTabKey("TabDevices");
        return true;
    }
    if (hit.action == "devices_refresh") {
        _devices.TriggerImmediateScan(false);
        TriggerBubblePulse(40.0, -16.0, 2.0);
        return true;
    }
    if (hit.action == "devices_open_bt") {
        ShellExecuteW(_hwnd, L"open", L"ms-settings:bluetooth", nullptr, nullptr, SW_SHOWNORMAL);
        return true;
    }
    if (hit.action == "music_playpause") { _media.TogglePlayPause(); TriggerBubblePulse(40.0, -16.0, 2.0); return true; }
    if (hit.action == "music_prev") { _media.Previous(); TriggerBubblePulse(40.0, -16.0, 2.0); return true; }
    if (hit.action == "music_next") { _media.Next(); TriggerBubblePulse(40.0, -16.0, 2.0); return true; }
    if (hit.action == "music_toggle_lyrics") {
        bool cur = ShouldShowMusicLyricsPanel();
        if (cur) {
            _musicUserPinnedLyrics = false;
            _musicUserHidLyrics = true;
        } else {
            _musicUserPinnedLyrics = true;
            _musicUserHidLyrics = false;
        }
        SyncLyricsPanelAnim(true);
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
    if (hit.action == "notif_mark_item_read" && !hit.arg.empty()) { _notif.MarkRead(hit.arg); Render(); return true; }
    if (hit.action == "notif_mark_read") { _notif.MarkAllRead(); Render(); return true; }
    if (hit.action == "notif_clear_all") { _notif.ClearAll(); _notifScrollOffset = 0; Render(); return true; }
    if (hit.action == "notif_dismiss" && !hit.arg.empty()) { _notif.Dismiss(hit.arg); return true; }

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
        TriggerBubblePulse(40.0, -16.0, 2.0);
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
        TriggerBubblePulse(40.0, -16.0, 2.0);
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
    if (hit.action == "shelf_clear") { _shelfPaths.clear(); _fileIconCache.clear(); ShortcutsService::Save(_shelfPaths); Render(); return true; }
    if (hit.action == "shelf_reveal" && !hit.arg.empty()) {
        std::wstring param = L"/select,\"" + Utf8ToWide(hit.arg) + L"\"";
        ShellExecuteW(_hwnd, L"open", L"explorer.exe", param.c_str(), nullptr, SW_SHOWNORMAL);
        return true;
    }
    if (hit.action == "shelf_remove") {
        _shelfPaths.erase(std::remove(_shelfPaths.begin(), _shelfPaths.end(), hit.arg), _shelfPaths.end());
        _fileIconCache.erase(hit.arg);
        ShortcutsService::Save(_shelfPaths);
        Render();
        return true;
    }
    if (hit.action == "shelf_launch" && !hit.arg.empty()) {
        if (isRightClick) {
            _shelfPaths.erase(std::remove(_shelfPaths.begin(), _shelfPaths.end(), hit.arg), _shelfPaths.end());
            _fileIconCache.erase(hit.arg);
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
            NotesService::Save(_notesData);
            _notesDirty = false;
            _notesStatusMsg = "Tersimpan otomatis";
            Render();
        }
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
