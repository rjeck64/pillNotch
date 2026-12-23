#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <winrt/base.h>

#include <array>
#include <cstdint>
#include <string>

namespace pn {

inline D2D1_COLOR_F ArgbToColorF(uint32_t argb, float alphaMul = 1.0f) {
    return D2D1::ColorF(
        ((argb >> 16) & 0xFF) / 255.0f,
        ((argb >> 8) & 0xFF) / 255.0f,
        (argb & 0xFF) / 255.0f,
        (((argb >> 24) & 0xFF) / 255.0f) * alphaMul
    );
}

class D2DRenderer {
public:
    D2DRenderer() = default;
    ~D2DRenderer();

    D2DRenderer(const D2DRenderer&) = delete;
    D2DRenderer& operator=(const D2DRenderer&) = delete;

    bool Initialize();
    void Shutdown();

    bool ResizeSurface(int pixelWidth, int pixelHeight, double dpiScale);
    ID2D1DCRenderTarget* BeginDraw(double dpiScale);
    bool EndDrawAndPresent(HWND hwnd, int winLeftPx, int winTopPx);
    bool EndDrawToDc(HDC dstDc);

    ID2D1Factory* Factory() const { return _d2dFactory.get(); }
    IDWriteFactory* DWrite() const { return _dwriteFactory.get(); }
    IWICImagingFactory* EnsureWic();
    IWICImagingFactory* Wic() { return EnsureWic(); }

    winrt::com_ptr<IDWriteTextFormat> CreateTextFormat(
        const wchar_t* family,
        float fontSize,
        DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
        DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
        bool trimming = true);

    bool BuildNotchContour(
        float xOffset,
        float yOffset,
        float w,
        float h,
        float rTop,
        float rBot,
        float lensRatio,
        winrt::com_ptr<ID2D1PathGeometry>& outFill,
        winrt::com_ptr<ID2D1PathGeometry>& outRim,
        float earWidth = 0.0f);

    winrt::com_ptr<ID2D1Bitmap> CreateBitmapFromBgra(int width, int height, const uint8_t* bgra);
    winrt::com_ptr<ID2D1Bitmap> CreateBitmapFromHIcon(HICON hIcon);
    winrt::com_ptr<ID2D1Bitmap> CreateBitmapFromFileSquare(const std::wstring& path, int targetDim = 96);
    bool BuildArcGeometry(float cx, float cy, float radius, float startDeg, float sweepDeg,
                          winrt::com_ptr<ID2D1PathGeometry>& outGeom);
    ID2D1SolidColorBrush* SolidBrush(const D2D1_COLOR_F& color, size_t slot = 0);

    int SurfaceWidthPx() const { return _pixelWidth; }
    int SurfaceHeightPx() const { return _pixelHeight; }

private:
    winrt::com_ptr<ID2D1Factory> _d2dFactory;
    winrt::com_ptr<IDWriteFactory> _dwriteFactory;
    winrt::com_ptr<IWICImagingFactory> _wicFactory;
    winrt::com_ptr<ID2D1DCRenderTarget> _dcTarget;

    HDC _memDc = nullptr;
    HBITMAP _dibBitmap = nullptr;
    HBITMAP _oldBitmap = nullptr;
    void* _dibBits = nullptr;
    int _pixelWidth = 0;
    int _pixelHeight = 0;
    bool _dcBound = false;
    double _lastBoundDpi = 0.0;
    std::array<winrt::com_ptr<ID2D1SolidColorBrush>, 24> _brushSlots;
};

} // namespace pn
