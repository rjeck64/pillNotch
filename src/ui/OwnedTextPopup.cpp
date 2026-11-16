#include "ui/OwnedTextPopup.hpp"
#include "core/JsonLite.hpp"

#include <commctrl.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace pn {

namespace {
constexpr UINT_PTR kEditSubclassId = 101;
} // namespace

OwnedTextPopup::~OwnedTextPopup() {
    Destroy();
}

bool OwnedTextPopup::Create(HWND ownerHwnd, bool multiline, bool wordWrap, bool hideNativeScrollbars) {
    if (_hostHwnd) return true;
    _ownerHwnd = ownerHwnd;
    _multiline = multiline;
    _wordWrap = wordWrap;
    _hideNativeScrollbars = hideNativeScrollbars;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = HostProcStatic;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
    wc.lpszClassName = L"PillNotchOwnedTextPopupHost";
    RegisterClassExW(&wc);

    _bgBrush = CreateSolidBrush(_bgColor);
    _hostHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        wc.lpszClassName,
        L"",
        WS_POPUP,
        0, 0, 100, 28,
        ownerHwnd, nullptr, GetModuleHandleW(nullptr), this);
    if (!_hostHwnd) return false;

    RecreateEditControl("");
    return _editHwnd != nullptr;
}

void OwnedTextPopup::Destroy() {
    if (_editHwnd) {
        RemoveWindowSubclass(_editHwnd, EditSubclassStatic, kEditSubclassId);
        DestroyWindow(_editHwnd);
        _editHwnd = nullptr;
    }
    if (_hostHwnd) {
        DestroyWindow(_hostHwnd);
        _hostHwnd = nullptr;
    }
    if (_font) {
        DeleteObject(_font);
        _font = nullptr;
    }
    if (_bgBrush) {
        DeleteObject(_bgBrush);
        _bgBrush = nullptr;
    }
}

void OwnedTextPopup::RecreateEditControl(const std::string& keepText) {
    if (!_hostHwnd) return;
    RECT rc{};
    GetClientRect(_hostHwnd, &rc);

    if (_editHwnd) {
        RemoveWindowSubclass(_editHwnd, EditSubclassStatic, kEditSubclassId);
        DestroyWindow(_editHwnd);
        _editHwnd = nullptr;
    }

    DWORD style = WS_CHILD | WS_VISIBLE | ES_LEFT;
    if (_multiline) {
        style |= ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN;
        if (!_hideNativeScrollbars) style |= WS_VSCROLL;
        if (!_wordWrap) {
            style |= ES_AUTOHSCROLL;
            if (!_hideNativeScrollbars) style |= WS_HSCROLL;
        }
    } else {
        style |= ES_AUTOHSCROLL;
    }

    _editHwnd = CreateWindowExW(
        0, L"EDIT", L"", style,
        0, 0, std::max<LONG>(10, rc.right), std::max<LONG>(10, rc.bottom),
        _hostHwnd, reinterpret_cast<HMENU>(1), GetModuleHandleW(nullptr), nullptr);

    if (_editHwnd) {
        SetWindowSubclass(_editHwnd, EditSubclassStatic, kEditSubclassId, reinterpret_cast<DWORD_PTR>(this));
        SendMessageW(_editHwnd, EM_SETLIMITTEXT, 262144, 0);
        int pad = _multiline ? 6 : 5;
        SendMessageW(_editHwnd, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(pad, pad));
        UpdateFont(_lastDpiScale);
        if (!keepText.empty()) {
            SetText(keepText);
        }
    }
}

void OwnedTextPopup::UpdateFont(double dpiScale) {
    _lastDpiScale = std::max(1.0, dpiScale);
    if (_font) {
        DeleteObject(_font);
        _font = nullptr;
    }
    int heightPx = -static_cast<int>(std::llround((_fontSizePt * _lastDpiScale * 96.0) / 72.0));
    _font = CreateFontW(
        heightPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    if (_editHwnd && _font) {
        SendMessageW(_editHwnd, WM_SETFONT, reinterpret_cast<WPARAM>(_font), TRUE);
    }
}

void OwnedTextPopup::ShowAtScreenRect(int xPx, int yPx, int wPx, int hPx, bool activateFocus, double dpiScale) {
    if (!_hostHwnd || !_editHwnd) return;
    if (std::abs(dpiScale - _lastDpiScale) > 0.05 || !_font) {
        UpdateFont(dpiScale);
    }
    SetWindowPos(_hostHwnd, HWND_TOPMOST, xPx, yPx, std::max(10, wPx), std::max(10, hPx),
                 SWP_SHOWWINDOW | (activateFocus ? 0 : SWP_NOACTIVATE));
    MoveWindow(_editHwnd, 0, 0, std::max(10, wPx), std::max(10, hPx), TRUE);
    if (activateFocus) {
        SetForegroundWindow(_hostHwnd);
        SetFocus(_editHwnd);
        if (!_multiline) {
            SendMessageW(_editHwnd, EM_SETSEL, 0, -1);
        }
    }
}

void OwnedTextPopup::Hide() {
    _focused = false;
    if (_hostHwnd && IsWindowVisible(_hostHwnd)) {
        ShowWindow(_hostHwnd, SW_HIDE);
    }
}

bool OwnedTextPopup::IsVisible() const {
    return _hostHwnd && IsWindowVisible(_hostHwnd);
}

bool OwnedTextPopup::HasFocus() const {
    if (!_editHwnd) return false;
    return _focused || GetFocus() == _editHwnd || GetFocus() == _hostHwnd;
}

void OwnedTextPopup::SetText(const std::string& utf8) {
    if (!_editHwnd) return;
    std::wstring w = Utf8ToWide(utf8);
    // Normalize bare \n to \r\n for Win32 EDIT control
    if (_multiline) {
        std::wstring norm;
        norm.reserve(w.size() + 16);
        for (size_t i = 0; i < w.size(); ++i) {
            if (w[i] == L'\n' && (i == 0 || w[i - 1] != L'\r')) {
                norm.push_back(L'\r');
            }
            norm.push_back(w[i]);
        }
        w = std::move(norm);
    }
    _suppressChangeNotify = true;
    SetWindowTextW(_editHwnd, w.c_str());
    _suppressChangeNotify = false;
}

std::string OwnedTextPopup::GetText() const {
    if (!_editHwnd) return {};
    int len = GetWindowTextLengthW(_editHwnd);
    if (len <= 0) return {};
    std::wstring w(static_cast<size_t>(len) + 1, L'\0');
    int copied = GetWindowTextW(_editHwnd, w.data(), len + 1);
    w.resize(static_cast<size_t>(std::max(0, copied)));
    // Strip \r so internal data stays clean \n
    std::wstring clean;
    clean.reserve(w.size());
    for (wchar_t ch : w) {
        if (ch != L'\r') clean.push_back(ch);
    }
    return WideToUtf8(clean);
}

void OwnedTextPopup::SetWordWrap(bool wordWrap) {
    if (_wordWrap == wordWrap) return;
    _wordWrap = wordWrap;
    if (_multiline && _editHwnd) {
        std::string txt = GetText();
        bool vis = IsVisible();
        bool foc = HasFocus();
        RecreateEditControl(txt);
        if (vis && foc) SetFocus(_editHwnd);
    }
}

void OwnedTextPopup::SetFontSizePt(double pt, double dpiScale) {
    _fontSizePt = std::clamp(pt, 8.0, 22.0);
    UpdateFont(dpiScale);
}

void OwnedTextPopup::SetColors(COLORREF bgColor, COLORREF textColor) {
    _bgColor = bgColor;
    _textColor = textColor;
    if (_bgBrush) DeleteObject(_bgBrush);
    _bgBrush = CreateSolidBrush(_bgColor);
    if (_hostHwnd) InvalidateRect(_hostHwnd, nullptr, TRUE);
    if (_editHwnd) InvalidateRect(_editHwnd, nullptr, TRUE);
}

void OwnedTextPopup::FindAndSelectNext(const std::string& needleUtf8) {
    if (!_editHwnd || needleUtf8.empty()) return;
    int len = GetWindowTextLengthW(_editHwnd);
    if (len <= 0) return;
    std::wstring text(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(_editHwnd, text.data(), len + 1);
    text.resize(static_cast<size_t>(len));

    std::wstring needle = Utf8ToWide(needleUtf8);
    auto lowerStr = [](std::wstring s) {
        CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
        return s;
    };
    std::wstring lowText = lowerStr(text);
    std::wstring lowNeedle = lowerStr(needle);

    if (_findStartPos > len) _findStartPos = 0;
    size_t idx = lowText.find(lowNeedle, static_cast<size_t>(_findStartPos));
    if (idx == std::wstring::npos && _findStartPos > 0) {
        idx = lowText.find(lowNeedle, 0);
    }
    if (idx != std::wstring::npos) {
        _findStartPos = static_cast<int>(idx + needle.size());
        SendMessageW(_editHwnd, EM_SETSEL, static_cast<WPARAM>(idx), static_cast<LPARAM>(idx + needle.size()));
        SendMessageW(_editHwnd, EM_SCROLLCARET, 0, 0);
    }
}

void OwnedTextPopup::Undo() {
    if (_editHwnd) SendMessageW(_editHwnd, EM_UNDO, 0, 0);
}

void OwnedTextPopup::Redo() {
    if (_editHwnd) SendMessageW(_editHwnd, EM_UNDO, 0, 0);
}

void OwnedTextPopup::GetCaretMetrics(int& outLine, int& outCol, int& outLineCount, int& outCharCount) const {
    outLine = 1;
    outCol = 1;
    outLineCount = 1;
    outCharCount = 0;
    if (!_editHwnd) return;

    DWORD selStart = 0, selEnd = 0;
    SendMessageW(_editHwnd, EM_GETSEL, reinterpret_cast<WPARAM>(&selStart), reinterpret_cast<LPARAM>(&selEnd));
    LRESULT lineIdx = SendMessageW(_editHwnd, EM_LINEFROMCHAR, selStart, 0);
    LRESULT lineStart = SendMessageW(_editHwnd, EM_LINEINDEX, lineIdx, 0);
    outLine = static_cast<int>(lineIdx) + 1;
    outCol = static_cast<int>(selStart >= static_cast<DWORD>(lineStart) ? (selStart - lineStart + 1) : 1);
    outLineCount = std::max(1, static_cast<int>(SendMessageW(_editHwnd, EM_GETLINECOUNT, 0, 0)));
    outCharCount = static_cast<int>(GetText().size());
}

void OwnedTextPopup::GetVerticalScrollMetrics(int& outFirstLine, int& outVisibleLines, int& outTotalLines) const {
    outFirstLine = 0;
    outVisibleLines = 1;
    outTotalLines = 1;
    if (!_editHwnd || !_multiline) return;
    outFirstLine = std::max(0, static_cast<int>(SendMessageW(_editHwnd, EM_GETFIRSTVISIBLELINE, 0, 0)));
    outTotalLines = std::max(1, static_cast<int>(SendMessageW(_editHwnd, EM_GETLINECOUNT, 0, 0)));

    RECT rc{};
    SendMessageW(_editHwnd, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&rc));
    double linePx = (_fontSizePt * _lastDpiScale * 96.0 / 72.0) * 1.28;
    outVisibleLines = std::max(1, static_cast<int>(std::floor((rc.bottom - rc.top) / std::max(8.0, linePx))));
}

LRESULT CALLBACK OwnedTextPopup::HostProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    OwnedTextPopup* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<OwnedTextPopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<OwnedTextPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HostProc(hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT OwnedTextPopup::HostProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetBkColor(hdc, _bgColor);
            SetTextColor(hdc, _textColor);
            return reinterpret_cast<LRESULT>(_bgBrush);
        }
        case WM_COMMAND:
            if (HIWORD(wParam) == EN_CHANGE && !_suppressChangeNotify && onTextChanged) {
                onTextChanged(GetText());
            } else if (HIWORD(wParam) == EN_VSCROLL && onScrollChanged) {
                onScrollChanged();
            } else if (HIWORD(wParam) == EN_SETFOCUS) {
                _focused = true;
                if (onFocusChanged) onFocusChanged(true);
            } else if (HIWORD(wParam) == EN_KILLFOCUS) {
                _focused = false;
                if (onFocusChanged) onFocusChanged(false);
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

LRESULT CALLBACK OwnedTextPopup::EditSubclassStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR data) {
    auto* self = reinterpret_cast<OwnedTextPopup*>(data);
    if (self) {
        if (msg == WM_MOUSEWHEEL && self->_multiline) {
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            int lines = (delta > 0) ? -2 : 2;
            SendMessageW(hwnd, EM_LINESCROLL, 0, lines);
            if (self->onScrollChanged) self->onScrollChanged();
            return 0;
        }
        if (msg == WM_KEYDOWN) {
            if (wParam == VK_ESCAPE) {
                if (self->onCancelled) self->onCancelled();
                return 0;
            }
            if (wParam == VK_RETURN && !self->_multiline) {
                if (self->onSubmitted) self->onSubmitted(self->GetText());
                return 0;
            }
            if (wParam == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
                SendMessageW(hwnd, EM_SETSEL, 0, -1);
                return 0;
            }
        } else if (msg == WM_KEYUP || msg == WM_LBUTTONUP) {
            if (self->_multiline && self->onTextChanged) {
                self->onTextChanged(self->GetText());
            }
        } else if (msg == WM_PAINT && !self->_placeholder.empty() && GetWindowTextLengthW(hwnd) == 0) {
            LRESULT res = DefSubclassProc(hwnd, msg, wParam, lParam);
            HDC hdc = GetDC(hwnd);
            if (hdc) {
                HFONT oldFont = self->_font ? static_cast<HFONT>(SelectObject(hdc, self->_font)) : nullptr;
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, RGB(102, 112, 128));
                RECT rc{};
                SendMessageW(hwnd, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&rc));
                DrawTextW(hdc, self->_placeholder.c_str(), static_cast<int>(self->_placeholder.size()),
                          &rc, DT_LEFT | DT_TOP | DT_WORDBREAK);
                if (oldFont) SelectObject(hdc, oldFont);
                ReleaseDC(hwnd, hdc);
            }
            return res;
        }
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

} // namespace pn
