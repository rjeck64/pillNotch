#include "ui/D2DRenderer.hpp"
#include "ui/VectorIcons.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace pn {

D2DRenderer::~D2DRenderer() {
    Shutdown();
}

bool D2DRenderer::Initialize() {
    if (_d2dFactory) return true;

    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, _d2dFactory.put());
    if (FAILED(hr)) return false;

    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(_dwriteFactory.put()));
    if (FAILED(hr)) return false;

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f,
        D2D1_RENDER_TARGET_USAGE_NONE,
        D2D1_FEATURE_LEVEL_DEFAULT);

    hr = _d2dFactory->CreateDCRenderTarget(&props, _dcTarget.put());
    if (FAILED(hr)) return false;

    _dcTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return true;
}

void D2DRenderer::Shutdown() {
    if (_memDc && _oldBitmap) {
        SelectObject(_memDc, _oldBitmap);
        _oldBitmap = nullptr;
    }
    if (_dibBitmap) {
        DeleteObject(_dibBitmap);
        _dibBitmap = nullptr;
    }
    if (_memDc) {
        DeleteDC(_memDc);
        _memDc = nullptr;
    }
    _dibBits = nullptr;
    _pixelWidth = 0;
    _pixelHeight = 0;
    _dcBound = false;
    _lastBoundDpi = 0.0;
    ReleaseVectorIconCache(_dcTarget.get(), _d2dFactory.get());
    for (auto& b : _brushSlots) {
        b = nullptr;
    }
    _dcTarget = nullptr;
    _wicFactory = nullptr;
    _dwriteFactory = nullptr;
    _d2dFactory = nullptr;
}

IWICImagingFactory* D2DRenderer::EnsureWic() {
    if (!_wicFactory) {
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(_wicFactory.put()));
    }
    return _wicFactory.get();
}

ID2D1SolidColorBrush* D2DRenderer::SolidBrush(const D2D1_COLOR_F& color, size_t slot) {
    if (!_dcTarget) return nullptr;
    slot %= _brushSlots.size();
    auto& b = _brushSlots[slot];
    if (!b) {
        if (FAILED(_dcTarget->CreateSolidColorBrush(color, b.put()))) return nullptr;
    } else {
        b->SetColor(color);
    }
    return b.get();
}

bool D2DRenderer::ResizeSurface(int pixelWidth, int pixelHeight, double dpiScale) {
    pixelWidth = std::max(1, pixelWidth);
    pixelHeight = std::max(1, pixelHeight);
    if (!_dcTarget) return false;

    if (pixelWidth == _pixelWidth && pixelHeight == _pixelHeight && _memDc && _dibBitmap) {
        return true;
    }

    if (!_memDc) {
        HDC screenDc = GetDC(nullptr);
        _memDc = CreateCompatibleDC(screenDc);
        ReleaseDC(nullptr, screenDc);
        if (!_memDc) return false;
    }

    if (_oldBitmap) {
        SelectObject(_memDc, _oldBitmap);
        _oldBitmap = nullptr;
    }
    if (_dibBitmap) {
        DeleteObject(_dibBitmap);
        _dibBitmap = nullptr;
        _dibBits = nullptr;
    }
    _dcBound = false;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = pixelWidth;
    bmi.bmiHeader.biHeight = -pixelHeight; // top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    _dibBitmap = CreateDIBSection(_memDc, &bmi, DIB_RGB_COLORS, &_dibBits, nullptr, 0);
    if (!_dibBitmap || !_dibBits) return false;

    _oldBitmap = static_cast<HBITMAP>(SelectObject(_memDc, _dibBitmap));
    _pixelWidth = pixelWidth;
    _pixelHeight = pixelHeight;

    RECT rc{0, 0, pixelWidth, pixelHeight};
    float dpi = static_cast<float>(96.0 * dpiScale);
    _dcTarget->SetDpi(dpi, dpi);
    _dcBound = SUCCEEDED(_dcTarget->BindDC(_memDc, &rc));
    _lastBoundDpi = dpiScale;
    return _dcBound;
}

ID2D1DCRenderTarget* D2DRenderer::BeginDraw(double dpiScale) {
    if (!_dcTarget || !_memDc || !_dibBits) return nullptr;
    if (!_dcBound || std::abs(dpiScale - _lastBoundDpi) > 0.001) {
        RECT rc{0, 0, _pixelWidth, _pixelHeight};
        float dpi = static_cast<float>(96.0 * dpiScale);
        _dcTarget->SetDpi(dpi, dpi);
        if (FAILED(_dcTarget->BindDC(_memDc, &rc))) return nullptr;
        _dcBound = true;
        _lastBoundDpi = dpiScale;
    }
    _dcTarget->BeginDraw();
    _dcTarget->SetTransform(D2D1::Matrix3x2F::Identity());
    _dcTarget->Clear(D2D1::ColorF(0, 0, 0, 0));
    return _dcTarget.get();
}

bool D2DRenderer::EndDrawAndPresent(HWND hwnd, int winLeftPx, int winTopPx) {
    if (!_dcTarget || !_memDc || !hwnd) return false;
    HRESULT hr = _dcTarget->EndDraw();
    if (FAILED(hr)) return false;

    POINT ptDst{winLeftPx, winTopPx};
    SIZE sz{_pixelWidth, _pixelHeight};
    POINT ptSrc{0, 0};
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    return UpdateLayeredWindow(hwnd, nullptr, &ptDst, &sz, _memDc, &ptSrc, 0, &bf, ULW_ALPHA) != FALSE;
}

bool D2DRenderer::EndDrawToDc(HDC dstDc) {
    if (!_dcTarget || !_memDc || !dstDc) return false;
    HRESULT hr = _dcTarget->EndDraw();
    if (FAILED(hr)) return false;
    return BitBlt(dstDc, 0, 0, _pixelWidth, _pixelHeight, _memDc, 0, 0, SRCCOPY) != FALSE;
}

winrt::com_ptr<IDWriteTextFormat> D2DRenderer::CreateTextFormat(
    const wchar_t* family,
    float fontSize,
    DWRITE_FONT_WEIGHT weight,
    DWRITE_TEXT_ALIGNMENT align,
    DWRITE_PARAGRAPH_ALIGNMENT valign,
    bool trimming) {
    winrt::com_ptr<IDWriteTextFormat> fmt;
    if (!_dwriteFactory) return fmt;

    HRESULT hr = _dwriteFactory->CreateTextFormat(
        family,
        nullptr,
        weight,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        fontSize,
        L"en-us",
        fmt.put());
    if (FAILED(hr) || !fmt) return nullptr;

    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(valign);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    if (trimming) {
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        winrt::com_ptr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(_dwriteFactory->CreateEllipsisTrimmingSign(fmt.get(), ellipsis.put()))) {
            fmt->SetTrimming(&trim, ellipsis.get());
        }
    }
    return fmt;
}

bool D2DRenderer::BuildNotchContour(
    float ox,
    float oy,
    float w,
    float h,
    float rTop,
    float rBot,
    float lensRatio,
    winrt::com_ptr<ID2D1PathGeometry>& outFill,
    winrt::com_ptr<ID2D1PathGeometry>& outRim,
    float earWidth) {
    if (!_d2dFactory) return false;

    constexpr float k = 0.5522847498f;
    auto lerp = [](float a, float b, float t) { return a + (b - a) * t; };
    auto pt = [ox, oy](float x, float y) -> D2D1_POINT_2F { return D2D1::Point2F(ox + x, oy + y); };

    float rT = std::clamp(rTop, 0.0f, std::min(w * 0.5f - 0.5f, h * 0.5f - 0.5f)) * (1.0f - lensRatio);
    float rB = std::clamp(rBot, 0.0f, std::min(w * 0.5f - 0.5f, std::max(0.5f, h - rT - 0.25f)));

    float ySideRight = lerp(h - rB, rT, lensRatio);
    float xBotRight = lerp(w - rB, w * 0.5f, lensRatio);
    float xBotLeft = w - xBotRight;

    bool useEars = (earWidth > 0.5f && rTop < 0.5f && lensRatio < 0.99f && ySideRight > 0.5f);
    float ew = useEars ? earWidth * (1.0f - lensRatio) : 0.0f;
    float eh = useEars ? std::min(ew * 0.92f, std::max(0.25f, ySideRight - 0.25f)) : 0.0f;
    if (ew <= 0.2f || eh <= 0.2f) {
        useEars = false;
    }

    D2D1_POINT_2F brCp1 = pt(
        lerp(w, w - (w * 0.16f), lensRatio),
        lerp(h - rB + (rB * k), std::max(0.2f, h * 0.03f), lensRatio));
    D2D1_POINT_2F brCp2 = pt(
        lerp(w - rB + (rB * k), (w * 0.5f) + (w * 0.27f), lensRatio),
        h);
    D2D1_POINT_2F blCp1 = pt(w - (brCp2.x - ox), h);
    D2D1_POINT_2F blCp2 = pt(w - (brCp1.x - ox), brCp1.y - oy);

    if (FAILED(_d2dFactory->CreatePathGeometry(outFill.put()))) return false;
    winrt::com_ptr<ID2D1GeometrySink> sink;
    if (FAILED(outFill->Open(sink.put()))) return false;

    if (useEars) {
        sink->BeginFigure(pt(-ew, 0.0f), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(pt(w + ew, 0.0f));
        sink->AddBezier(D2D1::BezierSegment(pt(w + ew * 0.36f, 0.0f), pt(w, eh * 0.36f), pt(w, eh)));
        if (ySideRight > eh + 0.05f) {
            sink->AddLine(pt(w, ySideRight));
        }
        sink->AddBezier(D2D1::BezierSegment(brCp1, brCp2, pt(xBotRight, h)));
        if (xBotRight > xBotLeft + 0.1f) {
            sink->AddLine(pt(xBotLeft, h));
        }
        sink->AddBezier(D2D1::BezierSegment(blCp1, blCp2, pt(0.0f, ySideRight)));
        if (ySideRight > eh + 0.05f) {
            sink->AddLine(pt(0.0f, eh));
        }
        sink->AddBezier(D2D1::BezierSegment(pt(0.0f, eh * 0.36f), pt(-ew * 0.36f, 0.0f), pt(-ew, 0.0f)));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    } else {
        sink->BeginFigure(pt(rT, 0.0f), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(pt(w - rT, 0.0f));
        if (rT > 0.1f) {
            sink->AddBezier(D2D1::BezierSegment(pt(w - rT + rT * k, 0.0f), pt(w, rT - rT * k), pt(w, rT)));
        }
        if (ySideRight > rT + 0.05f) {
            sink->AddLine(pt(w, ySideRight));
        }
        sink->AddBezier(D2D1::BezierSegment(brCp1, brCp2, pt(xBotRight, h)));
        if (xBotRight > xBotLeft + 0.1f) {
            sink->AddLine(pt(xBotLeft, h));
        }
        sink->AddBezier(D2D1::BezierSegment(blCp1, blCp2, pt(0.0f, ySideRight)));
        if (ySideRight > rT + 0.05f) {
            sink->AddLine(pt(0.0f, rT));
        }
        if (rT > 0.1f) {
            sink->AddBezier(D2D1::BezierSegment(pt(0.0f, rT - rT * k), pt(rT - rT * k, 0.0f), pt(rT, 0.0f)));
        }
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    }
    sink->Close();

    outRim = nullptr;
    if (lensRatio > 0.001f) {
        if (SUCCEEDED(_d2dFactory->CreatePathGeometry(outRim.put()))) {
            winrt::com_ptr<ID2D1GeometrySink> rimSink;
            if (SUCCEEDED(outRim->Open(rimSink.put()))) {
                float hRim = std::max(1.0f, h - 0.45f);
                float ySideRim = std::max(0.35f, ySideRight);
                rimSink->BeginFigure(pt(w - 0.45f, ySideRim), D2D1_FIGURE_BEGIN_HOLLOW);
                rimSink->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(std::min(ox + w - 0.45f, brCp1.x), std::max(oy + 0.35f, brCp1.y - 0.25f)),
                    D2D1::Point2F(brCp2.x, oy + hRim),
                    pt(xBotRight, hRim)));
                if (xBotRight > xBotLeft + 0.1f) {
                    rimSink->AddLine(pt(xBotLeft, hRim));
                }
                rimSink->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(blCp1.x, oy + hRim),
                    D2D1::Point2F(std::max(ox + 0.45f, blCp2.x), std::max(oy + 0.35f, blCp2.y - 0.25f)),
                    pt(0.45f, ySideRim)));
                rimSink->EndFigure(D2D1_FIGURE_END_OPEN);
                rimSink->Close();
            }
        }
    }
    return true;
}

winrt::com_ptr<ID2D1Bitmap> D2DRenderer::CreateBitmapFromBgra(int width, int height, const uint8_t* bgra) {
    if (!_dcTarget || !bgra || width <= 0 || height <= 0) return nullptr;
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    winrt::com_ptr<ID2D1Bitmap> bmp;
    if (FAILED(_dcTarget->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(width), static_cast<UINT32>(height)),
                                       bgra, static_cast<UINT32>(width * 4), &props, bmp.put()))) {
        return nullptr;
    }
    return bmp;
}

winrt::com_ptr<ID2D1Bitmap> D2DRenderer::CreateBitmapFromHIcon(HICON hIcon) {
    if (!_dcTarget || !hIcon) return nullptr;
    auto* wic = EnsureWic();
    if (!wic) return nullptr;
    winrt::com_ptr<IWICBitmap> wicBmp;
    if (FAILED(wic->CreateBitmapFromHICON(hIcon, wicBmp.put())) || !wicBmp) return nullptr;

    winrt::com_ptr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(conv.put())) || !conv) return nullptr;
    if (FAILED(conv->Initialize(wicBmp.get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }

    UINT w = 0, h = 0;
    if (FAILED(conv->GetSize(&w, &h)) || w == 0 || h == 0) return nullptr;
    std::vector<uint8_t> pixels(static_cast<size_t>(w) * h * 4);
    if (FAILED(conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(pixels.size()), pixels.data()))) {
        return nullptr;
    }
    return CreateBitmapFromBgra(static_cast<int>(w), static_cast<int>(h), pixels.data());
}

winrt::com_ptr<ID2D1Bitmap> D2DRenderer::CreateBitmapFromFileSquare(const std::wstring& path, int targetDim) {
    if (!_dcTarget || path.empty() || targetDim <= 0) return nullptr;
    auto* wic = EnsureWic();
    if (!wic) return nullptr;

    winrt::com_ptr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnDemand, decoder.put())) || !decoder) {
        return nullptr;
    }
    winrt::com_ptr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.put())) || !frame) return nullptr;

    UINT origW = 0, origH = 0;
    if (FAILED(frame->GetSize(&origW, &origH)) || origW == 0 || origH == 0) return nullptr;

    IWICBitmapSource* source = frame.get();
    winrt::com_ptr<IWICBitmapClipper> clipper;
    if (origW != origH) {
        UINT side = std::min(origW, origH);
        WICRect crop{};
        crop.X = static_cast<INT>((origW - side) / 2);
        crop.Y = static_cast<INT>((origH - side) / 2);
        crop.Width = static_cast<INT>(side);
        crop.Height = static_cast<INT>(side);
        if (SUCCEEDED(wic->CreateBitmapClipper(clipper.put())) && clipper &&
            SUCCEEDED(clipper->Initialize(frame.get(), &crop))) {
            source = clipper.get();
        }
    }

    UINT dst = static_cast<UINT>(std::clamp(targetDim, 16, 160));
    winrt::com_ptr<IWICBitmapScaler> scaler;
    if (SUCCEEDED(wic->CreateBitmapScaler(scaler.put())) && scaler &&
        SUCCEEDED(scaler->Initialize(source, dst, dst, WICBitmapInterpolationModeFant))) {
        source = scaler.get();
    }

    winrt::com_ptr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(conv.put())) || !conv) return nullptr;
    if (FAILED(conv->Initialize(source, GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }

    UINT w = 0, h = 0;
    if (FAILED(conv->GetSize(&w, &h)) || w == 0 || h == 0) return nullptr;
    std::vector<uint8_t> pixels(static_cast<size_t>(w) * h * 4);
    if (FAILED(conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(pixels.size()), pixels.data()))) {
        return nullptr;
    }
    return CreateBitmapFromBgra(static_cast<int>(w), static_cast<int>(h), pixels.data());
}

bool D2DRenderer::BuildArcGeometry(float cx, float cy, float radius, float startDeg, float sweepDeg,
                                   winrt::com_ptr<ID2D1PathGeometry>& outGeom) {
    outGeom = nullptr;
    if (!_d2dFactory || radius <= 0.5f || sweepDeg <= 0.1f) return false;
    float clampedSweep = std::min(359.9f, sweepDeg);
    constexpr float kDeg2Rad = 3.1415926535f / 180.0f;
    float a0 = startDeg * kDeg2Rad;
    float a1 = (startDeg + clampedSweep) * kDeg2Rad;

    D2D1_POINT_2F p0 = D2D1::Point2F(cx + radius * std::cos(a0), cy + radius * std::sin(a0));
    D2D1_POINT_2F p1 = D2D1::Point2F(cx + radius * std::cos(a1), cy + radius * std::sin(a1));

    if (FAILED(_d2dFactory->CreatePathGeometry(outGeom.put())) || !outGeom) return false;
    winrt::com_ptr<ID2D1GeometrySink> sink;
    if (FAILED(outGeom->Open(sink.put())) || !sink) return false;

    sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddArc(D2D1::ArcSegment(
        p1,
        D2D1::SizeF(radius, radius),
        0.0f,
        D2D1_SWEEP_DIRECTION_CLOCKWISE,
        clampedSweep >= 180.0f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();
    return true;
}

} // namespace pn
