#include "settings/native/native_settings_search_field.h"

#include "settings/native/native_settings_icons.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Window.h"

#include <algorithm>

namespace native_settings
{
namespace
{
// Reshaped TextField, size small: 28px tall, radius 4px, the 13px search icon 8px in and the text
// at 27px (icon + 6px gap).
constexpr float kHeight = 28.0f;
constexpr float kRadius = 4.0f;
constexpr float kTextInset = 27.0f;
constexpr float kGlyphSize = 13.0f;
constexpr float kGlyphInset = 8.0f;
constexpr float kClearSize = 20.0f;

// Segoe Fluent Icons code point.
constexpr wchar_t kGlyphClear[] = L"\xE894";

void DrawGlyph(msimeui::DeviceResources &dr, const wchar_t *glyph, float size, const RectF &box,
               const D2D1_COLOR_F &color)
{
    TextStyle style;
    style.family = IconFontFamily();
    style.size = size;
    style.lineHeight = 1.0f;
    DrawTextInRect(dr, glyph, style, box, color, true);
}
} // namespace

const FluentColors &Fluent(const Palette &p)
{
    static const FluentColors light = {
        Rgba(255, 255, 255, 0.70f), Rgba(249, 249, 249, 0.50f), Hex(0xFFFFFF),
        Rgba(0, 0, 0, 0.06f),       Rgba(0, 0, 0, 0.45f),       Rgba(0, 0, 0, 0.037f),
        Rgba(0, 0, 0, 0.024f),      Rgba(0, 0, 0, 0.62f),       Hex(0xF9F9F9),
        Rgba(0, 0, 0, 0.06f),
    };
    static const FluentColors dark = {
        Rgba(255, 255, 255, 0.06f), Rgba(255, 255, 255, 0.08f), Rgba(30, 30, 30, 0.70f),
        Rgba(255, 255, 255, 0.07f), Rgba(255, 255, 255, 0.54f), Rgba(255, 255, 255, 0.06f),
        Rgba(255, 255, 255, 0.04f), Rgba(255, 255, 255, 0.79f), Hex(0x2C2C2C),
        Rgba(255, 255, 255, 0.08f),
    };
    return p.light ? light : dark;
}

void HoverTextBox::SetOnHoverChanged(std::function<void(bool hovered)> handler)
{
    onHoverChanged_ = std::move(handler);
}

void HoverTextBox::OnMouseEnter()
{
    msimeui::TextBox::OnMouseEnter();
    if (onHoverChanged_)
        onHoverChanged_(true);
}

void HoverTextBox::OnMouseLeave()
{
    msimeui::TextBox::OnMouseLeave();
    if (onHoverChanged_)
        onHoverChanged_(false);
}

bool HoverTextBox::KeepsPopupsOpenOnClick() const
{
    return true;
}

SearchField::SearchField()
{
    box_ = std::make_shared<HoverTextBox>(kHeight, L"搜索设置");
    box_->SetChromeVisible(false);
    // 12px/18px, the controls' text size.
    box_->SetFontSize(12.0f);
    box_->SetPlaceholderFontSize(12.0f);
    box_->SetOnHoverChanged([this](bool hovered) {
        boxHovered_ = hovered;
        InvalidateVisual();
    });
    box_->SetOnTextChanged([this](const std::wstring &text) {
        InvalidateArrange();
        if (onChanged_)
            onChanged_(text);
    });
    box_->SetOnFocusChanged([this](bool focused) {
        InvalidateArrange();
        InvalidateVisual();
        if (onFocusChanged_)
            onFocusChanged_(focused);
    });
    box_->SetOnSubmit([this]() {
        if (onSubmit_)
            onSubmit_();
    });
    AdoptChild(box_);
}

void SearchField::SetOnChanged(std::function<void(const std::wstring &)> handler)
{
    onChanged_ = std::move(handler);
}

void SearchField::SetOnSubmit(std::function<void()> handler)
{
    onSubmit_ = std::move(handler);
}

void SearchField::SetOnFocusChanged(std::function<void(bool focused)> handler)
{
    onFocusChanged_ = std::move(handler);
}

std::wstring SearchField::GetText() const
{
    return box_->GetText();
}

void SearchField::Clear()
{
    box_->SetText(L"");
    InvalidateArrange();
    if (onChanged_)
        onChanged_(std::wstring());
}

bool SearchField::IsFocused() const
{
    return box_->IsFocused();
}

void SearchField::Focus()
{
    if (window_)
        window_->FocusVisual(box_.get());
}

SizeF SearchField::Measure(const SizeF &availableSize)
{
    box_->MeasureInLayout({availableSize.width, kHeight});
    return {availableSize.width, kHeight};
}

void SearchField::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    const float right = ClearVisible() ? ClearRect().x : bounds_.x + bounds_.width - kGlyphInset;
    box_->ArrangeInLayout({bounds_.x + kTextInset, bounds_.y, std::max(0.0f, right - bounds_.x - kTextInset), kHeight});
}

void SearchField::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    if (themedLight_ != (p.light ? 1 : 0))
    {
        themedLight_ = p.light ? 1 : 0;
        msimeui::TextBox::Appearance appearance;
        appearance.borderWidth = 0.0f;
        appearance.paddingX = 0.0f;
        appearance.paddingY = (kHeight - 18.0f) * 0.5f;
        appearance.fontFamily = UiFontFamily();
        appearance.text = p.fgNeutral;
        appearance.placeholder = p.fgNeutralFaded;
        appearance.selection = WithAlpha(p.bgPrimary, 0.3f);
        box_->SetAppearance(appearance);
    }

    // elevation-base fill and a neutral border; focus adds a 1px primary ring inside it.
    const bool focused = box_->IsFocused();
    FillRounded(dr, bounds_, kRadius, p.bgElevationBase);
    StrokeRounded(dr, bounds_, kRadius, focused ? p.borderPrimary : p.borderNeutral, CssBorder());
    if (focused)
    {
        const float border = CssBorder();
        StrokeRounded(dr, Inflate(bounds_, -border), std::max(kRadius - border, 0.0f), WithAlpha(p.borderPrimary, 0.6f),
                      border);
    }

    box_->Render(dr);

    if (ClearVisible())
    {
        const RectF clear = ClearRect();
        if (clearPressed_ && clearHovered_)
            FillRounded(dr, clear, kRadius, p.bgNeutral);
        else if (clearHovered_)
            FillRounded(dr, clear, kRadius, p.bgNeutralFaded);
        DrawGlyph(dr, kGlyphClear, 9.0f, clear, p.fgNeutralFaded);
    }
    DrawIcon(dr, icons::kSearch, GlyphRect(), p.fgNeutralFaded, 0.8f);
}
void SearchField::Attach(msimeui::Window *window)
{
    msimeui::Visual::Attach(window);
    box_->Attach(window);
}

msimeui::Visual *SearchField::FindVisualAt(const PointF &point)
{
    if (!Contains(bounds_, point))
        return nullptr;
    if (box_->HitTest(point) && !(ClearVisible() && Contains(ClearRect(), point)))
        return box_.get();
    return this;
}

msimeui::Visual *SearchField::FindFocusableAt(const PointF &point)
{
    if (!Contains(bounds_, point))
        return nullptr;
    // The clear button keeps whatever focus there is; anywhere else in the field focuses the
    // text, like clicking the padding of an <input>. Returning this (not focusable) rather than
    // nullptr matters: the window blurs the focused visual on a click with no focus target, and
    // the button is only live while the text box is focused.
    if (ClearVisible() && Contains(ClearRect(), point))
        return this;
    // The search icon and the padding around the text belong to the field too.
    return box_.get();
}

msimeui::Visual *SearchField::FindFirstFocusableDescendant()
{
    return box_.get();
}

bool SearchField::OnMouseDown(const POINT &point, WPARAM)
{
    if (!window_)
        return false;
    const PointF dip = window_->ClientPixelsToDips(point);
    if (ClearVisible() && Contains(ClearRect(), dip))
    {
        clearPressed_ = true;
        InvalidateVisual();
        return true;
    }
    Focus();
    return true;
}

bool SearchField::OnMouseUp(const POINT &point, WPARAM)
{
    if (!clearPressed_)
        return false;
    clearPressed_ = false;
    InvalidateVisual();
    if (window_ && ClearVisible() && Contains(ClearRect(), window_->ClientPixelsToDips(point)))
    {
        Clear();
        Focus();
    }
    return true;
}

bool SearchField::OnMouseMove(const POINT &point, WPARAM)
{
    const bool over = window_ && ClearVisible() && Contains(ClearRect(), window_->ClientPixelsToDips(point));
    if (over != clearHovered_)
    {
        clearHovered_ = over;
        InvalidateVisual();
    }
    return true;
}

void SearchField::OnMouseEnter()
{
    selfHovered_ = true;
    InvalidateVisual();
}

void SearchField::OnMouseLeave()
{
    selfHovered_ = false;
    clearHovered_ = false;
    clearPressed_ = false;
    InvalidateVisual();
}

HCURSOR SearchField::GetCursor() const
{
    return LoadCursor(nullptr, clearHovered_ ? IDC_ARROW : IDC_IBEAM);
}

bool SearchField::KeepsPopupsOpenOnClick() const
{
    return true;
}

bool SearchField::ClearVisible() const
{
    return box_->IsFocused() && !box_->GetText().empty();
}

RectF SearchField::GlyphRect() const
{
    return {bounds_.x + kGlyphInset, bounds_.y + (bounds_.height - kGlyphSize) * 0.5f, kGlyphSize, kGlyphSize};
}

RectF SearchField::ClearRect() const
{
    const float inset = (bounds_.height - kClearSize) * 0.5f;
    return {bounds_.x + bounds_.width - inset - kClearSize, bounds_.y + inset, kClearSize, kClearSize};
}
} // namespace native_settings
