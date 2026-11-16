#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <functional>
#include <string>

namespace pn {

class OwnedTextPopup {
public:
    std::function<void(const std::string& text)> onTextChanged;
    std::function<void(const std::string& text)> onSubmitted;
    std::function<void()> onCancelled;
    std::function<void(bool focused)> onFocusChanged;
    std::function<void()> onScrollChanged;

    OwnedTextPopup() = default;
    ~OwnedTextPopup();

    OwnedTextPopup(const OwnedTextPopup&) = delete;
    OwnedTextPopup& operator=(const OwnedTextPopup&) = delete;

    bool Create(HWND ownerHwnd, bool multiline, bool wordWrap, bool hideNativeScrollbars = false);
    void Destroy();

    void ShowAtScreenRect(int xPx, int yPx, int wPx, int hPx, bool activateFocus, double dpiScale);
    void Hide();
    bool IsVisible() const;
    bool HasFocus() const;

    void SetText(const std::string& utf8);
    void SetPlaceholder(const std::wstring& placeholder) { _placeholder = placeholder; }
    std::string GetText() const;
    void SetWordWrap(bool wordWrap);
    void SetFontSizePt(double pt, double dpiScale);
    void SetColors(COLORREF bgColor, COLORREF textColor);
    void FindAndSelectNext(const std::string& needleUtf8);
    void Undo();
    void Redo();
    void GetCaretMetrics(int& outLine, int& outCol, int& outLineCount, int& outCharCount) const;
    void GetVerticalScrollMetrics(int& outFirstLine, int& outVisibleLines, int& outTotalLines) const;

    HWND Handle() const { return _hostHwnd; }
    HWND EditHandle() const { return _editHwnd; }

private:
    static LRESULT CALLBACK HostProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK EditSubclassStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR uid, DWORD_PTR data);
    LRESULT HostProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void RecreateEditControl(const std::string& keepText);
    void UpdateFont(double dpiScale);

    HWND _ownerHwnd = nullptr;
    HWND _hostHwnd = nullptr;
    HWND _editHwnd = nullptr;
    HBRUSH _bgBrush = nullptr;
    HFONT _font = nullptr;
    COLORREF _bgColor = RGB(16, 20, 30);
    COLORREF _textColor = RGB(240, 244, 250);
    bool _multiline = false;
    bool _wordWrap = true;
    bool _hideNativeScrollbars = false;
    double _fontSizePt = 10.5;
    double _lastDpiScale = 1.0;
    bool _suppressChangeNotify = false;
    bool _focused = false;
    int _findStartPos = 0;
    std::wstring _placeholder;
};

} // namespace pn
