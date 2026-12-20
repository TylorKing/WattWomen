// Small drawing helpers on top of Direct2D and DirectWrite.
#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <map>
#include <string>

#include "theme.h"

namespace um::ui {

enum class Align { Left, Center, Right };
enum class Weight { Light, Regular, Bold };

class Painter {
public:
    Painter();

    // Binds the helpers to a render target for one frame.
    bool begin(ID2D1RenderTarget* target);
    ID2D1RenderTarget* target() const { return target_; }

    void fill(D2D1_RECT_F r, COLORREF color, float alpha = 1.0f, float radius = 0);
    void frame(D2D1_RECT_F r, COLORREF color, float width = 1.0f, float radius = 0, float alpha = 1.0f);
    void line(float x1, float y1, float x2, float y2, COLORREF color, float width = 1.0f, float alpha = 1.0f,
              bool dashed = false);
    // Text is vertically centred in the rectangle and clipped to it.
    void text(const std::wstring& value, D2D1_RECT_F r, float size, COLORREF color, Align align = Align::Left,
              Weight weight = Weight::Regular, float alpha = 1.0f);
    float width(const std::wstring& value, float size, Weight weight = Weight::Regular);
    ID2D1SolidColorBrush* brush(COLORREF color, float alpha = 1.0f);
    ID2D1StrokeStyle* dashes() const { return dashes_.Get(); }

private:
    IDWriteTextFormat* format(float size, Align align, Weight weight);

    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    std::map<int, Microsoft::WRL::ComPtr<IDWriteTextFormat>> formats_;
    ID2D1RenderTarget* target_ = nullptr;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> dashes_;
};

inline bool contains(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

}  // namespace um::ui
