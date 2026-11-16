#include "ui/VectorIcons.hpp"

#include <algorithm>
#include <cmath>

namespace pn {

namespace {

void ApplyIconTransform(ID2D1DCRenderTarget* rt, float left, float top, float targetSize, float viewBox = 12.0f) {
    float s = targetSize / viewBox;
    D2D1_MATRIX_3X2_F xf = D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(left, top);
    rt->SetTransform(xf);
}

D2D1_STROKE_STYLE_PROPERTIES RoundStrokeProps() {
    return D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND,
        D2D1_CAP_STYLE_ROUND,
        D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND);
}

} // namespace

void DrawVectorIcon(
    ID2D1DCRenderTarget* rt,
    ID2D1Factory* factory,
    VectorIconId id,
    float left,
    float top,
    float size,
    const D2D1_COLOR_F& color,
    bool filled,
    float strokeWidth) {
    if (!rt || !factory || size <= 0.5f) return;

    winrt::com_ptr<ID2D1SolidColorBrush> brush;
    if (FAILED(rt->CreateSolidColorBrush(color, brush.put())) || !brush) return;

    winrt::com_ptr<ID2D1StrokeStyle> roundStyle;
    factory->CreateStrokeStyle(RoundStrokeProps(), nullptr, 0, roundStyle.put());

    D2D1_MATRIX_3X2_F prevXf;
    rt->GetTransform(&prevXf);

    auto drawGeom = [&](ID2D1Geometry* g, bool doFill, bool doStroke, float sw) {
        if (!g) return;
        if (doFill) rt->FillGeometry(g, brush.get());
        if (doStroke) rt->DrawGeometry(g, brush.get(), sw, roundStyle.get());
    };

    auto makePath = [&](auto&& buildFn, float viewBox = 12.0f) {
        ApplyIconTransform(rt, left, top, size, viewBox);
        winrt::com_ptr<ID2D1PathGeometry> geom;
        if (SUCCEEDED(factory->CreatePathGeometry(geom.put())) && geom) {
            winrt::com_ptr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(geom->Open(sink.put())) && sink) {
                buildFn(sink.get());
                sink->Close();
                return geom;
            }
        }
        return winrt::com_ptr<ID2D1PathGeometry>{};
    };

    float vb = 12.0f;
    float scaledSw = strokeWidth * (vb / std::max(1.0f, size));

    switch (id) {
        case VectorIconId::ChevronLeft: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(7.8f, 2.0f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(3.6f, 6.0f));
                s->AddLine(D2D1::Point2F(7.8f, 10.0f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
            });
            drawGeom(g.get(), false, true, 1.8f);
            break;
        }
        case VectorIconId::ChevronRight: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(4.2f, 2.0f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(8.4f, 6.0f));
                s->AddLine(D2D1::Point2F(4.2f, 10.0f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
            });
            drawGeom(g.get(), false, true, 1.8f);
            break;
        }
        case VectorIconId::Pin: {
            auto head = makePath([&](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(3.4f, 1.6f), filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(8.6f, 1.6f));
                s->AddLine(D2D1::Point2F(7.8f, 5.4f));
                s->AddLine(D2D1::Point2F(9.4f, 7.0f));
                s->AddLine(D2D1::Point2F(9.4f, 7.8f));
                s->AddLine(D2D1::Point2F(2.6f, 7.8f));
                s->AddLine(D2D1::Point2F(2.6f, 7.0f));
                s->AddLine(D2D1::Point2F(4.2f, 5.4f));
                s->EndFigure(D2D1_FIGURE_END_CLOSED);
            });
            drawGeom(head.get(), filled, true, 1.2f);
            rt->DrawLine(D2D1::Point2F(6.0f, 7.8f), D2D1::Point2F(6.0f, 10.8f), brush.get(), 1.3f, roundStyle.get());
            break;
        }
        case VectorIconId::TabMusic: {
            auto beam = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(4.2f, 8.6f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(4.2f, 2.3f));
                s->AddLine(D2D1::Point2F(10.0f, 1.3f));
                s->AddLine(D2D1::Point2F(10.0f, 7.3f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
            });
            drawGeom(beam.get(), false, true, 1.35f);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(3.0f, 8.7f), 1.65f, 1.35f), brush.get());
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(8.8f, 7.5f), 1.65f, 1.35f), brush.get());
            break;
        }
        case VectorIconId::TabSystem: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(1.0f, 6.0f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(3.1f, 6.0f));
                s->AddLine(D2D1::Point2F(4.7f, 2.2f));
                s->AddLine(D2D1::Point2F(6.9f, 9.6f));
                s->AddLine(D2D1::Point2F(8.5f, 6.0f));
                s->AddLine(D2D1::Point2F(11.0f, 6.0f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
            });
            drawGeom(g.get(), false, true, 1.35f);
            break;
        }
        case VectorIconId::TabTimer: {
            ApplyIconTransform(rt, left, top, size, 12.0f);
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(6.0f, 6.8f), 4.0f, 4.0f), brush.get(), 1.3f, roundStyle.get());
            rt->DrawLine(D2D1::Point2F(4.5f, 1.2f), D2D1::Point2F(7.5f, 1.2f), brush.get(), 1.25f, roundStyle.get());
            rt->DrawLine(D2D1::Point2F(6.0f, 1.2f), D2D1::Point2F(6.0f, 2.7f), brush.get(), 1.25f, roundStyle.get());
            rt->DrawLine(D2D1::Point2F(6.0f, 4.6f), D2D1::Point2F(6.0f, 6.9f), brush.get(), 1.25f, roundStyle.get());
            rt->DrawLine(D2D1::Point2F(6.0f, 6.9f), D2D1::Point2F(7.8f, 7.8f), brush.get(), 1.25f, roundStyle.get());
            break;
        }
        case VectorIconId::TabShelf: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(1.4f, 3.0f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(1.4f, 2.3f), D2D1::Point2F(1.8f, 2.0f), D2D1::Point2F(2.5f, 2.0f)));
                s->AddLine(D2D1::Point2F(4.8f, 2.0f));
                s->AddLine(D2D1::Point2F(5.9f, 3.3f));
                s->AddLine(D2D1::Point2F(9.6f, 3.3f));
                s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(10.3f, 3.3f), D2D1::Point2F(10.6f, 3.7f), D2D1::Point2F(10.6f, 4.3f)));
                s->AddLine(D2D1::Point2F(10.6f, 8.7f));
                s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(10.6f, 9.4f), D2D1::Point2F(10.2f, 9.7f), D2D1::Point2F(9.5f, 9.7f)));
                s->AddLine(D2D1::Point2F(2.5f, 9.7f));
                s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(1.8f, 9.7f), D2D1::Point2F(1.4f, 9.3f), D2D1::Point2F(1.4f, 8.7f)));
                s->EndFigure(D2D1_FIGURE_END_CLOSED);
            });
            drawGeom(g.get(), false, true, 1.25f);
            break;
        }
        case VectorIconId::TabNotes: {
            ApplyIconTransform(rt, left, top, size, 12.0f);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(1.7f, 1.4f, 10.3f, 10.0f), 1.2f, 1.2f), brush.get(), 1.2f);
            rt->DrawLine(D2D1::Point2F(3.7f, 4.1f), D2D1::Point2F(8.3f, 4.1f), brush.get(), 1.2f, roundStyle.get());
            rt->DrawLine(D2D1::Point2F(3.7f, 5.9f), D2D1::Point2F(8.3f, 5.9f), brush.get(), 1.2f, roundStyle.get());
            rt->DrawLine(D2D1::Point2F(3.7f, 7.7f), D2D1::Point2F(6.6f, 7.7f), brush.get(), 1.2f, roundStyle.get());
            break;
        }
        case VectorIconId::TabTodo: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(1.4f, 3.6f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(2.7f, 4.9f));
                s->AddLine(D2D1::Point2F(4.8f, 2.3f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);

                s->BeginFigure(D2D1::Point2F(1.4f, 8.1f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(2.7f, 9.4f));
                s->AddLine(D2D1::Point2F(4.8f, 6.8f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
            });
            drawGeom(g.get(), false, true, 1.3f);
            rt->DrawLine(D2D1::Point2F(6.3f, 3.6f), D2D1::Point2F(10.6f, 3.6f), brush.get(), 1.3f, roundStyle.get());
            rt->DrawLine(D2D1::Point2F(6.3f, 8.1f), D2D1::Point2F(10.6f, 8.1f), brush.get(), 1.3f, roundStyle.get());
            break;
        }
        case VectorIconId::TabNotifications: {
            auto bell = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(6.0f, 1.3f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(4.0f, 1.3f), D2D1::Point2F(2.9f, 2.7f), D2D1::Point2F(2.9f, 4.7f)));
                s->AddLine(D2D1::Point2F(2.9f, 7.2f));
                s->AddLine(D2D1::Point2F(1.7f, 8.5f));
                s->AddLine(D2D1::Point2F(10.3f, 8.5f));
                s->AddLine(D2D1::Point2F(9.1f, 7.2f));
                s->AddLine(D2D1::Point2F(9.1f, 4.7f));
                s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(9.1f, 2.7f), D2D1::Point2F(8.0f, 1.3f), D2D1::Point2F(6.0f, 1.3f)));
                s->EndFigure(D2D1_FIGURE_END_OPEN);

                s->BeginFigure(D2D1::Point2F(4.8f, 9.5f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddArc(D2D1::ArcSegment(D2D1::Point2F(7.2f, 9.5f), D2D1::SizeF(1.3f, 1.3f), 0.0f,
                                           D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
            });
            drawGeom(bell.get(), false, true, 1.25f);
            break;
        }
        case VectorIconId::MediaPrev: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(6.0f, 2.2f), D2D1_FIGURE_BEGIN_FILLED);
                s->AddLine(D2D1::Point2F(1.2f, 6.0f));
                s->AddLine(D2D1::Point2F(6.0f, 9.8f));
                s->EndFigure(D2D1_FIGURE_END_CLOSED);

                s->BeginFigure(D2D1::Point2F(11.4f, 2.2f), D2D1_FIGURE_BEGIN_FILLED);
                s->AddLine(D2D1::Point2F(6.6f, 6.0f));
                s->AddLine(D2D1::Point2F(11.4f, 9.8f));
                s->EndFigure(D2D1_FIGURE_END_CLOSED);
            });
            drawGeom(g.get(), true, false, 0.0f);
            break;
        }
        case VectorIconId::MediaNext: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(0.6f, 2.2f), D2D1_FIGURE_BEGIN_FILLED);
                s->AddLine(D2D1::Point2F(5.4f, 6.0f));
                s->AddLine(D2D1::Point2F(0.6f, 9.8f));
                s->EndFigure(D2D1_FIGURE_END_CLOSED);

                s->BeginFigure(D2D1::Point2F(6.0f, 2.2f), D2D1_FIGURE_BEGIN_FILLED);
                s->AddLine(D2D1::Point2F(10.8f, 6.0f));
                s->AddLine(D2D1::Point2F(6.0f, 9.8f));
                s->EndFigure(D2D1_FIGURE_END_CLOSED);
            });
            drawGeom(g.get(), true, false, 0.0f);
            break;
        }
        case VectorIconId::MediaPlay: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(3.0f, 1.5f), D2D1_FIGURE_BEGIN_FILLED);
                s->AddLine(D2D1::Point2F(10.0f, 6.0f));
                s->AddLine(D2D1::Point2F(3.0f, 10.5f));
                s->EndFigure(D2D1_FIGURE_END_CLOSED);
            });
            drawGeom(g.get(), true, false, 0.0f);
            break;
        }
        case VectorIconId::MediaPause: {
            ApplyIconTransform(rt, left, top, size, 12.0f);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(2.2f, 2.0f, 4.7f, 10.0f), 0.7f, 0.7f), brush.get());
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(7.3f, 2.0f, 9.8f, 10.0f), 0.7f, 0.7f), brush.get());
            break;
        }
        case VectorIconId::LyricsBubble: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(2.8f, 1.4f), D2D1_FIGURE_BEGIN_FILLED);
                s->AddLine(D2D1::Point2F(12.2f, 1.4f));
                s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(13.3f, 1.4f), D2D1::Point2F(14.0f, 2.1f), D2D1::Point2F(14.0f, 3.2f)));
                s->AddLine(D2D1::Point2F(14.0f, 7.6f));
                s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(14.0f, 8.7f), D2D1::Point2F(13.3f, 9.4f), D2D1::Point2F(12.2f, 9.4f)));
                s->AddLine(D2D1::Point2F(7.2f, 9.4f));
                s->AddLine(D2D1::Point2F(4.2f, 12.4f));
                s->AddLine(D2D1::Point2F(4.6f, 9.4f));
                s->AddLine(D2D1::Point2F(2.8f, 9.4f));
                s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(1.7f, 9.4f), D2D1::Point2F(1.0f, 8.7f), D2D1::Point2F(1.0f, 7.6f)));
                s->AddLine(D2D1::Point2F(1.0f, 3.2f));
                s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(1.0f, 2.1f), D2D1::Point2F(1.7f, 1.4f), D2D1::Point2F(2.8f, 1.4f)));
                s->EndFigure(D2D1_FIGURE_END_CLOSED);
            }, 15.0f);
            drawGeom(g.get(), filled, true, 1.25f);
            if (filled) {
                winrt::com_ptr<ID2D1SolidColorBrush> dotBrush;
                if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, color.a), dotBrush.put())) && dotBrush) {
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(4.8f, 5.4f), 0.85f, 0.85f), dotBrush.get());
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(7.5f, 5.4f), 0.85f, 0.85f), dotBrush.get());
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(10.2f, 5.4f), 0.85f, 0.85f), dotBrush.get());
                }
            }
            break;
        }
        case VectorIconId::SpeakerOn:
        case VectorIconId::SpeakerOff: {
            auto spk = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(1.5f, 4.4f), D2D1_FIGURE_BEGIN_FILLED);
                s->AddLine(D2D1::Point2F(3.8f, 4.4f));
                s->AddLine(D2D1::Point2F(6.8f, 1.9f));
                s->AddLine(D2D1::Point2F(6.8f, 10.1f));
                s->AddLine(D2D1::Point2F(3.8f, 7.6f));
                s->AddLine(D2D1::Point2F(1.5f, 7.6f));
                s->EndFigure(D2D1_FIGURE_END_CLOSED);
            });
            drawGeom(spk.get(), true, false, 0.0f);
            if (id == VectorIconId::SpeakerOn) {
                auto waves = makePath([](ID2D1GeometrySink* s) {
                    s->BeginFigure(D2D1::Point2F(8.3f, 3.9f), D2D1_FIGURE_BEGIN_HOLLOW);
                    s->AddArc(D2D1::ArcSegment(D2D1::Point2F(8.3f, 8.1f), D2D1::SizeF(2.8f, 2.8f), 0.0f,
                                               D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                    s->EndFigure(D2D1_FIGURE_END_OPEN);
                    s->BeginFigure(D2D1::Point2F(9.9f, 2.5f), D2D1_FIGURE_BEGIN_HOLLOW);
                    s->AddArc(D2D1::ArcSegment(D2D1::Point2F(9.9f, 9.5f), D2D1::SizeF(4.4f, 4.4f), 0.0f,
                                               D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                    s->EndFigure(D2D1_FIGURE_END_OPEN);
                });
                drawGeom(waves.get(), false, true, 1.25f);
            } else {
                rt->DrawLine(D2D1::Point2F(8.3f, 4.2f), D2D1::Point2F(11.1f, 7.8f), brush.get(), 1.3f, roundStyle.get());
                rt->DrawLine(D2D1::Point2F(11.1f, 4.2f), D2D1::Point2F(8.3f, 7.8f), brush.get(), 1.3f, roundStyle.get());
            }
            break;
        }
        case VectorIconId::BrightnessSun: {
            ApplyIconTransform(rt, left, top, size, 12.0f);
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(6.0f, 6.0f), 2.3f, 2.3f), brush.get(), 1.3f);
            for (int k = 0; k < 8; ++k) {
                float a = k * (3.14159265f / 4.0f);
                rt->DrawLine(
                    D2D1::Point2F(6.0f + std::cos(a) * 3.7f, 6.0f + std::sin(a) * 3.7f),
                    D2D1::Point2F(6.0f + std::cos(a) * 5.0f, 6.0f + std::sin(a) * 5.0f),
                    brush.get(), 1.2f, roundStyle.get());
            }
            break;
        }
        case VectorIconId::KeyLock: {
            ApplyIconTransform(rt, left, top, size, 12.0f);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(2.5f, 5.2f, 9.5f, 10.4f), 1.4f, 1.4f), brush.get(), 1.25f);
            auto shackle = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(3.8f, 5.2f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(3.8f, 3.8f));
                s->AddArc(D2D1::ArcSegment(D2D1::Point2F(8.2f, 3.8f), D2D1::SizeF(2.2f, 2.2f), 0.0f,
                                           D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                s->AddLine(D2D1::Point2F(8.2f, 5.2f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
            });
            drawGeom(shackle.get(), false, true, 1.25f);
            break;
        }
        case VectorIconId::PowerBolt: {
            auto bolt = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(6.8f, 1.2f), D2D1_FIGURE_BEGIN_FILLED);
                s->AddLine(D2D1::Point2F(2.8f, 6.5f));
                s->AddLine(D2D1::Point2F(5.8f, 6.5f));
                s->AddLine(D2D1::Point2F(5.0f, 10.8f));
                s->AddLine(D2D1::Point2F(9.2f, 5.2f));
                s->AddLine(D2D1::Point2F(6.2f, 5.2f));
                s->EndFigure(D2D1_FIGURE_END_CLOSED);
            });
            drawGeom(bolt.get(), true, false, 0.0f);
            break;
        }
        case VectorIconId::CheckMark: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(2.2f, 6.0f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(4.8f, 8.6f));
                s->AddLine(D2D1::Point2F(9.8f, 3.2f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
            });
            drawGeom(g.get(), false, true, scaledSw * 1.15f);
            break;
        }
        case VectorIconId::Plus: {
            ApplyIconTransform(rt, left, top, size, 12.0f);
            rt->DrawLine(D2D1::Point2F(6.0f, 2.2f), D2D1::Point2F(6.0f, 9.8f), brush.get(), 1.6f, roundStyle.get());
            rt->DrawLine(D2D1::Point2F(2.2f, 6.0f), D2D1::Point2F(9.8f, 6.0f), brush.get(), 1.6f, roundStyle.get());
            break;
        }
        case VectorIconId::CloseX: {
            ApplyIconTransform(rt, left, top, size, 12.0f);
            rt->DrawLine(D2D1::Point2F(3.0f, 3.0f), D2D1::Point2F(9.0f, 9.0f), brush.get(), 1.55f, roundStyle.get());
            rt->DrawLine(D2D1::Point2F(9.0f, 3.0f), D2D1::Point2F(3.0f, 9.0f), brush.get(), 1.55f, roundStyle.get());
            break;
        }
        case VectorIconId::UploadTray: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(6.0f, 1.5f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(6.0f, 8.2f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
                s->BeginFigure(D2D1::Point2F(3.3f, 4.2f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(6.0f, 1.5f));
                s->AddLine(D2D1::Point2F(8.7f, 4.2f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
                s->BeginFigure(D2D1::Point2F(1.6f, 9.0f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(1.6f, 10.4f));
                s->AddLine(D2D1::Point2F(10.4f, 10.4f));
                s->AddLine(D2D1::Point2F(10.4f, 9.0f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
            });
            drawGeom(g.get(), false, true, 1.25f);
            break;
        }
        case VectorIconId::EditPencil: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(2.0f, 10.0f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(2.6f, 7.4f));
                s->AddLine(D2D1::Point2F(8.3f, 1.7f));
                s->AddLine(D2D1::Point2F(10.3f, 3.7f));
                s->AddLine(D2D1::Point2F(4.6f, 9.4f));
                s->EndFigure(D2D1_FIGURE_END_CLOSED);
            });
            drawGeom(g.get(), false, true, 1.2f);
            break;
        }
        case VectorIconId::RefreshSpin: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(9.6f, 4.5f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddArc(D2D1::ArcSegment(D2D1::Point2F(9.2f, 8.2f), D2D1::SizeF(3.8f, 3.8f), 0.0f,
                                           D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
                s->BeginFigure(D2D1::Point2F(7.2f, 2.2f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(9.8f, 2.2f));
                s->AddLine(D2D1::Point2F(9.8f, 4.8f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
            });
            drawGeom(g.get(), false, true, 1.25f);
            break;
        }
        case VectorIconId::FolderOpen: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(1.6f, 3.5f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(1.6f, 9.4f));
                s->AddLine(D2D1::Point2F(10.4f, 9.4f));
                s->AddLine(D2D1::Point2F(10.4f, 4.5f));
                s->AddLine(D2D1::Point2F(5.7f, 4.5f));
                s->AddLine(D2D1::Point2F(4.5f, 3.0f));
                s->AddLine(D2D1::Point2F(1.6f, 3.0f));
                s->EndFigure(D2D1_FIGURE_END_CLOSED);
            });
            drawGeom(g.get(), false, true, 1.2f);
            break;
        }
        case VectorIconId::UndoArrow: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(3.0f, 4.6f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(7.6f, 4.6f));
                s->AddArc(D2D1::ArcSegment(D2D1::Point2F(7.6f, 9.6f), D2D1::SizeF(2.5f, 2.5f), 0.0f,
                                           D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
                s->AddLine(D2D1::Point2F(5.5f, 9.6f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
                s->BeginFigure(D2D1::Point2F(4.6f, 2.5f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(2.4f, 4.6f));
                s->AddLine(D2D1::Point2F(4.6f, 6.7f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
            });
            drawGeom(g.get(), false, true, 1.2f);
            break;
        }
        case VectorIconId::RedoArrow: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(9.0f, 4.6f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(4.4f, 4.6f));
                s->AddArc(D2D1::ArcSegment(D2D1::Point2F(4.4f, 9.6f), D2D1::SizeF(2.5f, 2.5f), 0.0f,
                                           D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
                s->AddLine(D2D1::Point2F(6.5f, 9.6f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
                s->BeginFigure(D2D1::Point2F(7.4f, 2.5f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(9.6f, 4.6f));
                s->AddLine(D2D1::Point2F(7.4f, 6.7f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
            });
            drawGeom(g.get(), false, true, 1.2f);
            break;
        }
        case VectorIconId::LapFlag: {
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(3.0f, 10.4f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(3.0f, 1.8f));
                s->AddLine(D2D1::Point2F(9.6f, 3.6f));
                s->AddLine(D2D1::Point2F(3.0f, 6.0f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
            });
            drawGeom(g.get(), false, true, 1.25f);
            break;
        }
        case VectorIconId::SwitchView: {
            ApplyIconTransform(rt, left, top, size, 12.0f);
            rt->DrawLine(D2D1::Point2F(2.0f, 3.2f), D2D1::Point2F(10.0f, 3.2f), brush.get(), 1.3f, roundStyle.get());
            rt->DrawLine(D2D1::Point2F(2.0f, 6.0f), D2D1::Point2F(10.0f, 6.0f), brush.get(), 1.3f, roundStyle.get());
            rt->DrawLine(D2D1::Point2F(2.0f, 8.8f), D2D1::Point2F(7.4f, 8.8f), brush.get(), 1.3f, roundStyle.get());
            break;
        }
        case VectorIconId::SearchGlass: {
            ApplyIconTransform(rt, left, top, size, 12.0f);
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(5.0f, 5.0f), 3.4f, 3.4f), brush.get(), 1.25f);
            rt->DrawLine(D2D1::Point2F(7.6f, 7.6f), D2D1::Point2F(10.5f, 10.5f), brush.get(), 1.35f, roundStyle.get());
            break;
        }
        case VectorIconId::CopyDocs: {
            ApplyIconTransform(rt, left, top, size, 12.0f);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(4.0f, 4.0f, 10.0f, 10.5f), 0.8f, 0.8f), brush.get(), 1.2f);
            auto g = makePath([](ID2D1GeometrySink* s) {
                s->BeginFigure(D2D1::Point2F(2.0f, 7.5f), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine(D2D1::Point2F(2.0f, 2.0f));
                s->AddLine(D2D1::Point2F(7.5f, 2.0f));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
            });
            if (g) rt->DrawGeometry(g.get(), brush.get(), 1.2f, roundStyle.get());
            break;
        }
    }

    rt->SetTransform(prevXf);
}

void FillGlassCard(
    ID2D1DCRenderTarget* rt,
    float x,
    float y,
    float w,
    float h,
    float radius,
    bool hovered,
    float alpha,
    bool frameless) {
    if (!rt || w <= 1.0f || h <= 1.0f) return;

    float bgA = frameless ? (hovered ? 0.075f : 0.0f) : (hovered ? 0.088f : 0.048f);
    float brA = frameless ? 0.0f : (hovered ? 0.145f : 0.078f);

    if (bgA > 0.001f) {
        winrt::com_ptr<ID2D1SolidColorBrush> fillBrush;
        rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, bgA * alpha), fillBrush.put());
        if (fillBrush) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), radius, radius), fillBrush.get());
        }
    }
    if (brA > 0.001f) {
        winrt::com_ptr<ID2D1SolidColorBrush> borderBrush;
        rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, brA * alpha), borderBrush.put());
        if (borderBrush) {
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x + 0.5f, y + 0.5f, x + w - 0.5f, y + h - 0.5f), radius, radius), borderBrush.get(), 0.85f);
        }
    }
}

void FillSoftPill(
    ID2D1DCRenderTarget* rt,
    float x,
    float y,
    float w,
    float h,
    float radius,
    bool hovered,
    float alpha,
    const D2D1_COLOR_F* tint) {
    if (!rt || w <= 1.0f || h <= 1.0f) return;
    D2D1_COLOR_F col = tint
        ? D2D1::ColorF(tint->r, tint->g, tint->b, (hovered ? tint->a * 1.45f : tint->a) * alpha)
        : D2D1::ColorF(1.0f, 1.0f, 1.0f, (hovered ? 0.16f : 0.085f) * alpha);
    winrt::com_ptr<ID2D1SolidColorBrush> b;
    if (SUCCEEDED(rt->CreateSolidColorBrush(col, b.put())) && b) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), radius, radius), b.get());
    }
}

void DrawSlimScrollbar(
    ID2D1DCRenderTarget* rt,
    float x,
    float y,
    float h,
    float scrollOffset,
    float maxScroll,
    float viewportH,
    float alpha) {
    if (!rt || maxScroll <= 1.0f || h <= 12.0f) return;
    float totalH = viewportH + maxScroll;
    float thumbH = std::clamp((viewportH / std::max(1.0f, totalH)) * (h - 6.0f), 14.0f, h - 8.0f);
    float thumbY = y + 3.0f + (std::clamp(scrollOffset / maxScroll, 0.0f, 1.0f) * (h - 6.0f - thumbH));

    winrt::com_ptr<ID2D1SolidColorBrush> tb;
    if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.28f * alpha), tb.put())) && tb) {
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, thumbY, x + 3.2f, thumbY + thumbH), 1.6f, 1.6f), tb.get());
    }
}

void DrawRoundStrokedGeometry(
    ID2D1DCRenderTarget* rt,
    ID2D1Factory* factory,
    ID2D1Geometry* geom,
    ID2D1Brush* brush,
    float strokeWidth) {
    if (!rt || !factory || !geom || !brush) return;
    winrt::com_ptr<ID2D1StrokeStyle> roundStyle;
    factory->CreateStrokeStyle(RoundStrokeProps(), nullptr, 0, roundStyle.put());
    rt->DrawGeometry(geom, brush, strokeWidth, roundStyle.get());
}

void DrawRoundedBitmap(
    ID2D1DCRenderTarget* rt,
    ID2D1Bitmap* bmp,
    float x,
    float y,
    float w,
    float h,
    float radius,
    float alpha) {
    if (!rt || !bmp || w <= 0.5f || h <= 0.5f) return;
    D2D1_SIZE_F bmpSz = bmp->GetSize();
    if (bmpSz.width <= 0.1f || bmpSz.height <= 0.1f) return;

    winrt::com_ptr<ID2D1BitmapBrush> brush;
    if (FAILED(rt->CreateBitmapBrush(bmp, D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR), brush.put())) || !brush) {
        return;
    }

    float scale = std::max(w / bmpSz.width, h / bmpSz.height);
    float dw = bmpSz.width * scale;
    float dh = bmpSz.height * scale;
    float ox = x + (w - dw) * 0.5f;
    float oy = y + (h - dh) * 0.5f;

    brush->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) * D2D1::Matrix3x2F::Translation(ox, oy));
    brush->SetOpacity(alpha);
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), radius, radius), brush.get());
}

} // namespace pn
