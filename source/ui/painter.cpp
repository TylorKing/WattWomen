#include "painter.h"

#include <stdexcept>

namespace um::ui {

Painter::Painter() {
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf())))) {
        throw std::runtime_error("DirectWrite is not available");
    }
}

bool Painter::begin(ID2D1RenderTarget* target) {
    target_ = target;
    brush_.Reset();
    dashes_.Reset();
    if (FAILED(target->CreateSolidColorBrush(D2D1::ColorF(0), &brush_))) return false;
    Microsoft::WRL::ComPtr<ID2D1Factory> factory;
    target->GetFactory(&factory);
    const float pattern[] = {4.0f, 3.0f};
    factory->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
                                                           D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_MITER, 10.0f,
                                                           D2D1_DASH_STYLE_CUSTOM),
                               pattern, 2, &dashes_);
    return true;
}

ID2D1SolidColorBrush* Painter::brush(COLORREF color, float alpha) {
    brush_->SetColor(d2d(color, alpha));
    return brush_.Get();
}

void Painter::fill(D2D1_RECT_F r, COLORREF color, float alpha, float radius) {
    if (radius > 0) {
        target_->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush(color, alpha));
    } else {
        target_->FillRectangle(r, brush(color, alpha));
    }
}

void Painter::frame(D2D1_RECT_F r, COLORREF color, float width, float radius, float alpha) {
    // Half a width inwards keeps one-pixel lines sharp.
    const float h = width / 2;
    const auto inner = D2D1::RectF(r.left + h, r.top + h, r.right - h, r.bottom - h);
    if (radius > 0) {
        target_->DrawRoundedRectangle(D2D1::RoundedRect(inner, radius, radius), brush(color, alpha), width);
    } else {
        target_->DrawRectangle(inner, brush(color, alpha), width);
    }
}

void Painter::line(float x1, float y1, float x2, float y2, COLORREF color, float width, float alpha, bool dashed) {
    target_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush(color, alpha), width,
                      dashed ? dashes_.Get() : nullptr);
}

IDWriteTextFormat* Painter::format(float size, Align align, Weight weight) {
    const int key = static_cast<int>(size * 10) * 100 + static_cast<int>(align) * 10 + static_cast<int>(weight);
    auto& f = formats_[key];
    if (!f) {
        const DWRITE_FONT_WEIGHT w = weight == Weight::Light  ? DWRITE_FONT_WEIGHT_LIGHT
                                     : weight == Weight::Bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD
                                                              : DWRITE_FONT_WEIGHT_NORMAL;
        if (FAILED(dwrite_->CreateTextFormat(L"Segoe UI", nullptr, w, DWRITE_FONT_STYLE_NORMAL,
                                             DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &f))) {
            throw std::runtime_error("Could not create a text format");
        }
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        f->SetTextAlignment(align == Align::Left     ? DWRITE_TEXT_ALIGNMENT_LEADING
                            : align == Align::Center ? DWRITE_TEXT_ALIGNMENT_CENTER
                                                     : DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
    return f.Get();
}

void Painter::text(const std::wstring& value, D2D1_RECT_F r, float size, COLORREF color, Align align, Weight weight,
                   float alpha) {
    target_->DrawTextW(value.c_str(), static_cast<UINT32>(value.size()), format(size, align, weight), r,
                       brush(color, alpha), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

float Painter::width(const std::wstring& value, float size, Weight weight) {
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(value.c_str(), static_cast<UINT32>(value.size()),
                                         format(size, Align::Left, weight), 4000.0f, 200.0f, &layout))) {
        return 0;
    }
    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);
    return metrics.widthIncludingTrailingWhitespace;
}

}  // namespace um::ui
