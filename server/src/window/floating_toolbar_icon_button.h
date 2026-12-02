#pragma once

#include "msimeui/Controls.h"
#include "msimeui/DeviceResources.h"
#include "msimeui/Fonts.h"
#include "msimeui/Layout.h"
#include "msimeui/Window.h"

#include <algorithm>
#include <d2d1.h>
#include <dwrite.h>
#include <functional>
#include <memory>
#include <string>
#include <wrl/client.h>

namespace FanyImeUi
{
using msimeui::SizeF;

constexpr float kToolbarGlyphFontSizeFactor = 0.82f;
constexpr float kToolbarUnderlinedTextFontSizeFactor = 0.58f;

class ToolbarIconButton : public msimeui::Visual
{
  public:
    using ClickHandler = std::function<void()>;

    ToolbarIconButton(wchar_t glyph, std::wstring glyphFamily, std::wstring text, float width, float height)
        : glyph_(glyph), glyphFamily_(std::move(glyphFamily)), text_(std::move(text)), width_(width), height_(height),
          size_((std::min)(width, height)), glyphSize_(size_ * kToolbarGlyphFontSizeFactor)
    {
        SetWidth(width_);
        SetHeight(height_);
    }

    // 皮肤单独指定的图标字号，不跟按钮框走。
    void SetGlyphSize(float size)
    {
        glyphSize_ = size;
        InvalidateVisual();
    }

    // 皮肤给的按钮图，铺在按钮框里（等比）；空路径画回矢量图标。
    void SetImage(const std::wstring &path)
    {
        image_.reset();
        if (!path.empty())
        {
            image_ = std::make_shared<msimeui::Image>(path);
            image_->SetStretch(msimeui::ImageStretch::Uniform);
        }
        InvalidateVisual();
    }

    // 皮肤给的按钮底图（如圆底），拉满按钮框，画在按钮图或图标下面；空路径不画。
    void SetBackground(const std::wstring &path)
    {
        background_.reset();
        if (!path.empty())
        {
            background_ = std::make_shared<msimeui::Image>(path);
            background_->SetStretch(msimeui::ImageStretch::Fill);
        }
        InvalidateVisual();
    }

    void SetOnClick(ClickHandler handler)
    {
        onClick_ = std::move(handler);
    }

    void SetColors(const D2D1_COLOR_F &glyph, const D2D1_COLOR_F &hover, float hoverRadius)
    {
        glyphColor_ = glyph;
        hoverFill_ = hover;
        hoverRadius_ = hoverRadius;
        InvalidateVisual();
    }

    void SetUnderline(bool underline)
    {
        underline_ = underline;
        InvalidateVisual();
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        (void)availableSize;
        return {width_, height_};
    }

    void Arrange(const msimeui::RectF &finalRect) override
    {
        bounds_ = finalRect;
        for (const auto &layer : {background_, image_})
        {
            if (layer)
            {
                layer->Arrange(finalRect);
            }
        }
    }

    void Render(msimeui::DeviceResources &deviceResources) override
    {
        ID2D1RenderTarget *target = deviceResources.GetRenderTarget();
        if (!target)
        {
            return;
        }
        if (background_)
        {
            background_->Render(deviceResources);
        }
        if (image_)
        {
            // 贴图按钮的悬停底色盖在图上：图通常不透明，垫在下面就看不见了。
            image_->Render(deviceResources);
            FillHover(deviceResources, target);
            return;
        }
        FillHover(deviceResources, target);

        IDWriteFactory *factory = deviceResources.GetDWriteFactory();
        ID2D1SolidColorBrush *brush = deviceResources.GetSolidColorBrush(glyphColor_);
        if (!factory || !brush)
        {
            return;
        }

        const bool useGlyph = glyph_ != 0 && !glyphFamily_.empty();
        const std::wstring family = useGlyph ? glyphFamily_ : std::wstring(msimeui::UiFontFamily());
        // 带下划线的 "En" 比图标字形小一号，比例跟着图标字号走。
        const float fontSize =
            underline_ ? glyphSize_ * (kToolbarUnderlinedTextFontSizeFactor / kToolbarGlyphFontSizeFactor) : glyphSize_;
        IDWriteTextFormat *format =
            deviceResources.GetTextFormat(family, fontSize, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER,
                                          DWRITE_PARAGRAPH_ALIGNMENT_CENTER, DWRITE_WORD_WRAPPING_NO_WRAP);
        if (!format)
        {
            return;
        }

        wchar_t glyphText[2] = {glyph_, L'\0'};
        const wchar_t *drawText = useGlyph ? glyphText : text_.c_str();
        const UINT32 length = useGlyph ? 1u : static_cast<UINT32>(text_.size());
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        if (FAILED(factory->CreateTextLayout(drawText, length, format, bounds_.width, bounds_.height, &layout)))
        {
            return;
        }
        target->DrawTextLayout(D2D1::Point2F(bounds_.x, bounds_.y), layout.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);

        if (underline_ && bounds_.width > 4.0f)
        {
            const float inset = bounds_.width * 0.08f;
            const float y = bounds_.y + bounds_.height - std::max(2.0f, size_ * 0.12f);
            target->DrawLine(D2D1::Point2F(bounds_.x + inset, y), D2D1::Point2F(bounds_.x + bounds_.width - inset, y),
                             brush, std::max(1.0f, size_ * 0.06f));
        }
    }

    bool HitTest(const msimeui::PointF &point) const override
    {
        return point.x >= bounds_.x && point.x < bounds_.x + bounds_.width && point.y >= bounds_.y &&
               point.y < bounds_.y + bounds_.height;
    }

    bool OnMouseDown(const POINT &point, WPARAM keyState) override
    {
        (void)keyState;
        if (!window_)
        {
            return false;
        }
        pressed_ = HitTest(window_->ClientPixelsToDips(point));
        InvalidateVisual();
        return pressed_;
    }

    bool OnMouseUp(const POINT &point, WPARAM keyState) override
    {
        (void)keyState;
        if (!window_ || !pressed_)
        {
            return false;
        }
        const bool shouldClick = HitTest(window_->ClientPixelsToDips(point));
        pressed_ = false;
        InvalidateVisual();
        if (shouldClick && onClick_)
        {
            // A handler may tear down the visual that owns onClick_ while it runs.
            const auto handler = onClick_;
            handler();
        }
        return true;
    }

    void OnMouseEnter() override
    {
        hovered_ = true;
        InvalidateVisual();
    }

    void OnMouseLeave() override
    {
        hovered_ = false;
        pressed_ = false;
        InvalidateVisual();
    }

  private:
    void FillHover(msimeui::DeviceResources &deviceResources, ID2D1RenderTarget *target)
    {
        if (!hovered_ && !pressed_)
        {
            return;
        }
        if (ID2D1SolidColorBrush *hover = deviceResources.GetSolidColorBrush(hoverFill_))
        {
            const float radius = std::min(hoverRadius_, size_ * 0.5f);
            const auto rounded = D2D1::RoundedRect(
                D2D1::RectF(bounds_.x, bounds_.y, bounds_.x + bounds_.width, bounds_.y + bounds_.height), radius,
                radius);
            target->FillRoundedRectangle(rounded, hover);
        }
    }

    wchar_t glyph_ = 0;
    std::wstring glyphFamily_;
    std::wstring text_;
    float width_ = 24.0f;
    float height_ = 24.0f;
    // 按钮框的短边；悬停底色的圆角与下划线粗细按它算。
    float size_ = 24.0f;
    float glyphSize_ = 24.0f * kToolbarGlyphFontSizeFactor;
    bool underline_ = false;
    bool hovered_ = false;
    bool pressed_ = false;
    D2D1_COLOR_F glyphColor_ = D2D1::ColorF(0xFFFFFF);
    D2D1_COLOR_F hoverFill_ = D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f);
    float hoverRadius_ = 6.0f;
    ClickHandler onClick_;
    std::shared_ptr<msimeui::Image> image_;
    std::shared_ptr<msimeui::Image> background_;
};

} // namespace FanyImeUi
