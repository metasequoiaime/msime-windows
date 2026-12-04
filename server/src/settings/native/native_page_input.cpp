#include "settings/native/native_page_voice_fields.h"
#include "msime_i18n/i18n.h"
#include "settings/native/native_settings_pages.h"

#include "cloud/bilibili_translation.h"
#include "config/ai_provider.h"
#include "config/ime_config.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Fonts.h"
#include "msimeui/Window.h"

#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <regex>

// partials/input.html + modules/input.ts (+ the input parts of config-sync.ts, shared.ts,
// credential-test.ts) and styles/modules/input.css.
namespace native_settings
{
namespace
{
using Microsoft::WRL::ComPtr;

constexpr float kUnbounded = 100000.0f;

bool HitSelf(msimeui::Window *window, const msimeui::Visual &visual, const POINT &point)
{
    return window && visual.HitTest(window->ClientPixelsToDips(point));
}

// ---------------------------------------------------------------------------------
// One-shot / repeating timers on the window thread (TIMERPROC, so the window's own
// WM_TIMER handling is not involved).
// ---------------------------------------------------------------------------------
class PageTimers
{
  public:
    static UINT_PTR Start(HWND hwnd, UINT ms, bool repeat, std::function<void()> callback)
    {
        const UINT_PTR id = next_++;
        entries_[id] = {hwnd, repeat, std::move(callback)};
        SetTimer(hwnd, id, ms, &PageTimers::Proc);
        return id;
    }

    static void Stop(UINT_PTR &id)
    {
        if (id == 0)
            return;
        auto it = entries_.find(id);
        if (it != entries_.end())
        {
            KillTimer(it->second.hwnd, id);
            entries_.erase(it);
        }
        id = 0;
    }

  private:
    struct Entry
    {
        HWND hwnd;
        bool repeat;
        std::function<void()> callback;
    };

    static void CALLBACK Proc(HWND hwnd, UINT, UINT_PTR id, DWORD)
    {
        auto it = entries_.find(id);
        if (it == entries_.end())
        {
            KillTimer(hwnd, id);
            return;
        }
        std::function<void()> callback = it->second.callback;
        if (!it->second.repeat)
        {
            KillTimer(hwnd, id);
            entries_.erase(it);
        }
        callback();
    }

    static inline UINT_PTR next_ = 0x7100;
    static inline std::map<UINT_PTR, Entry> entries_;
};

// ---------------------------------------------------------------------------------
// Inline text with differently styled runs: `<code>` in descriptions, the model name
// with its meta span and the 浏览器下载 link.
// ---------------------------------------------------------------------------------
struct Span
{
    std::wstring text;
    float size = kFontCaption;
    std::function<D2D1_COLOR_F()> color;
    std::wstring family;
    DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
    std::function<void()> onClick;
    float marginLeft = 0.0f;
};

class RichText : public msimeui::Visual
{
  public:
    RichText(float baseSize, float lineHeight, DWRITE_WORD_WRAPPING wrapping)
        : baseSize_(baseSize), lineHeight_(lineHeight), wrapping_(wrapping)
    {
    }

    void SetSpans(std::vector<Span> spans)
    {
        spans_ = std::move(spans);
        layout_.Reset();
        InvalidateMeasure();
        InvalidateVisual();
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        IDWriteTextLayout *layout = Layout(availableSize.width);
        if (!layout)
            return {};
        DWRITE_TEXT_METRICS metrics{};
        layout->GetMetrics(&metrics);
        return {std::min(std::ceil(metrics.widthIncludingTrailingWhitespace), availableSize.width), metrics.height};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        ID2D1RenderTarget *target = dr.GetRenderTarget();
        IDWriteTextLayout *layout = Layout(bounds_.width);
        if (!target || !layout)
            return;
        UINT32 start = 0;
        for (size_t i = 0; i < spans_.size(); ++i)
        {
            const UINT32 length = static_cast<UINT32>(Text(i).size());
            const D2D1_COLOR_F color = spans_[i].color ? spans_[i].color() : CurrentPalette().text;
            if (ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(color))
                layout->SetDrawingEffect(brush, {start, length});
            layout->SetUnderline(static_cast<int>(i) == hovered_ && spans_[i].onClick, {start, length});
            start += length;
        }
        if (ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(CurrentPalette().text))
            target->DrawTextLayout(D2D1::Point2F(bounds_.x, bounds_.y), layout, brush,
                                   D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    }

    bool OnMouseMove(const POINT &point, WPARAM) override
    {
        const int span = SpanAt(point);
        if (span != hovered_)
        {
            hovered_ = span;
            InvalidateVisual();
        }
        return false;
    }

    void OnMouseLeave() override
    {
        if (hovered_ >= 0)
        {
            hovered_ = -1;
            InvalidateVisual();
        }
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = SpanAt(point);
        return pressed_ >= 0 && spans_[pressed_].onClick;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        const int span = SpanAt(point);
        const bool clicked = span >= 0 && span == pressed_ && spans_[span].onClick;
        pressed_ = -1;
        if (clicked)
            spans_[span].onClick();
        return clicked;
    }

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, hovered_ >= 0 && spans_[hovered_].onClick ? IDC_HAND : IDC_ARROW);
    }

  private:
    // A margin-left becomes leading spaces' worth of advance via a narrow no-break space run.
    std::wstring Text(size_t i) const
    {
        return spans_[i].text;
    }

    int SpanAt(const POINT &point)
    {
        if (!window_ || !layout_)
            return -1;
        const PointF dip = window_->ClientPixelsToDips(point);
        BOOL trailing = FALSE;
        BOOL inside = FALSE;
        DWRITE_HIT_TEST_METRICS metrics{};
        layout_->HitTestPoint(dip.x - bounds_.x, dip.y - bounds_.y, &trailing, &inside, &metrics);
        if (!inside)
            return -1;
        UINT32 start = 0;
        for (size_t i = 0; i < spans_.size(); ++i)
        {
            const UINT32 length = static_cast<UINT32>(Text(i).size());
            if (metrics.textPosition >= start && metrics.textPosition < start + length)
                return static_cast<int>(i);
            start += length;
        }
        return -1;
    }

    IDWriteTextLayout *Layout(float maxWidth)
    {
        const float width = wrapping_ == DWRITE_WORD_WRAPPING_NO_WRAP ? kUnbounded : std::max(maxWidth, 1.0f);
        if (layout_ && width_ == width)
            return layout_.Get();
        layout_.Reset();
        width_ = width;
        IDWriteFactory *factory = DWriteFactory();
        if (!factory)
            return nullptr;
        std::wstring text;
        for (size_t i = 0; i < spans_.size(); ++i)
            text += Text(i);
        ComPtr<IDWriteTextFormat> format;
        if (FAILED(factory->CreateTextFormat(UiFontFamily().c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, baseSize_,
                                             msime::i18n::ActiveDirectWriteLocale(), format.GetAddressOf())))
            return nullptr;
        msimeui::ApplyUiFontFallback(factory, format.Get());
        if (FAILED(factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format.Get(), width,
                                             kUnbounded, layout_.GetAddressOf())))
            return nullptr;
        layout_->SetWordWrapping(wrapping_);
        UINT32 start = 0;
        for (size_t i = 0; i < spans_.size(); ++i)
        {
            const DWRITE_TEXT_RANGE range = {start, static_cast<UINT32>(Text(i).size())};
            layout_->SetFontSize(spans_[i].size, range);
            layout_->SetFontWeight(spans_[i].weight, range);
            if (!spans_[i].family.empty())
                layout_->SetFontFamilyName(spans_[i].family.c_str(), range);
            start += range.length;
        }
        if (lineHeight_ > 0.0f)
        {
            DWRITE_LINE_METRICS line{};
            UINT32 count = 0;
            layout_->GetLineMetrics(&line, 1, &count);
            if (count > 0)
            {
                const float spacing = baseSize_ * lineHeight_;
                layout_->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, spacing,
                                        line.baseline + (spacing - line.height) * 0.5f);
            }
        }
        return layout_.Get();
    }

    float baseSize_ = kFontCaption;
    float lineHeight_ = 0.0f;
    DWRITE_WORD_WRAPPING wrapping_ = DWRITE_WORD_WRAPPING_WRAP;
    std::vector<Span> spans_;
    float width_ = -1.0f;
    ComPtr<IDWriteTextLayout> layout_;
    int hovered_ = -1;
    int pressed_ = -1;
};

std::function<D2D1_COLOR_F()> Muted()
{
    return [] { return CurrentPalette().textMuted; };
}

// `<code>` inside a 12px description: the default monospace font for zh-CN pages
// (NSimSun) at the inherited 12px.
Span Code(std::wstring text)
{
    Span span{std::move(text), kFontCaption, Muted(), L"NSimSun"};
    return span;
}

Span Plain(std::wstring text)
{
    return Span{std::move(text), kFontCaption, Muted()};
}

// ---------------------------------------------------------------------------------
// Small layout helpers
// ---------------------------------------------------------------------------------

// `.section-item-row`: padding 12px 0 with a 1px divider on top.
class ItemRow : public msimeui::Container
{
  public:
    ItemRow(VisualPtr child, bool last) : msimeui::Container(std::move(child)), last_(last)
    {
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        padding_ = {0.0f, 12.0f + CssBorder(), 0.0f, last_ ? 0.0f : 12.0f};
        return msimeui::Container::Measure(availableSize);
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        FillRect(dr, {bounds_.x, bounds_.y, bounds_.width, CssBorder()}, CurrentPalette().divider);
        msimeui::Container::Render(dr);
    }

  private:
    bool last_ = false;
};

// border-top separated block (`.word-to-character-keys-row`: padding-top 16px).
class TopRuled : public msimeui::Container
{
  public:
    TopRuled(VisualPtr child, float paddingTop) : msimeui::Container(std::move(child)), paddingTop_(paddingTop)
    {
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        padding_ = {0.0f, paddingTop_ + CssBorder(), 0.0f, 0.0f};
        return msimeui::Container::Measure(availableSize);
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        FillRect(dr, {bounds_.x, bounds_.y, bounds_.width, CssBorder()}, CurrentPalette().divider);
        msimeui::Container::Render(dr);
    }

  private:
    float paddingTop_ = 0.0f;
};

// Plain padded box.
VisualPtr Padded(VisualPtr child, Thickness padding)
{
    auto box = std::make_shared<msimeui::Container>(std::move(child));
    box->SetPadding(padding);
    return box;
}

// `opacity` without blocking input.
class OpacityBox : public msimeui::Container
{
  public:
    explicit OpacityBox(VisualPtr child) : msimeui::Container(std::move(child))
    {
    }

    void SetDimmed(bool dimmed)
    {
        if (dimmed_ == dimmed)
            return;
        dimmed_ = dimmed;
        InvalidateVisual();
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        if (!dimmed_)
        {
            msimeui::Container::Render(dr);
            return;
        }
        PushOpacity(dr, 0.45f);
        msimeui::Container::Render(dr);
        PopOpacity(dr);
    }

  private:
    bool dimmed_ = false;
};

// `.input-mode-options`: grid 1fr auto 1fr, gap 12px (the divider in the auto track is empty).
class TwoColumns : public msimeui::Panel
{
  public:
    TwoColumns(VisualPtr left, VisualPtr right)
    {
        AddChild(std::move(left));
        AddChild(std::move(right));
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        const float column = std::max((availableSize.width - 24.0f) * 0.5f, 0.0f);
        float height = 0.0f;
        for (const auto &child : children_)
            height = std::max(height, child->MeasureInLayout({column, availableSize.height}).height);
        height_ = height;
        return {availableSize.width, height};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        const float column = std::max((finalRect.width - 24.0f) * 0.5f, 0.0f);
        for (size_t i = 0; i < children_.size(); ++i)
        {
            const SizeF size = children_[i]->MeasureInLayout({column, finalRect.height});
            children_[i]->ArrangeInLayout({finalRect.x + static_cast<float>(i) * (column + 24.0f),
                                           finalRect.y + (finalRect.height - size.height) * 0.5f, size.width,
                                           size.height});
        }
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        for (const auto &child : children_)
            child->Render(dr);
    }

  private:
    float height_ = 0.0f;
};

// Title (+ description) where the title is a sub item (`.section-item-row .section-title`).
VisualPtr SubBlock(std::wstring title, std::wstring description, bool descriptionMargin = true)
{
    auto column = std::make_shared<Column>(0.0f);
    column->Add(MakeSubTitle(std::move(title), description));
    if (!description.empty())
    {
        auto desc = MakeDescription(std::move(description));
        if (!descriptionMargin)
            desc->SetMargin({0.0f, 0.0f, 0.0f, 0.0f});
        column->Add(desc);
    }
    return column;
}

std::shared_ptr<Label> Description(std::wstring text, float marginTop = 4.0f)
{
    auto label = MakeDescription(std::move(text));
    label->SetMargin({0.0f, marginTop, 0.0f, 0.0f});
    return label;
}

// `.helpcode-custom-button`: transparent, muted 12px text, 30px tall, 6px radius.
class GhostButton : public msimeui::Visual
{
  public:
    explicit GhostButton(std::wstring text) : text_(std::move(text))
    {
        SetMargin({0.0f, 2.0f, 0.0f, 0.0f});
    }

    void SetOnClick(std::function<void()> handler)
    {
        onClick_ = std::move(handler);
    }

    SizeF Measure(const SizeF &) override
    {
        return {MeasureTextWidth(text_, Style()) + 20.0f + CssBorder() * 2.0f, 30.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        if (hovered_)
            FillRounded(dr, bounds_, 6.0f, p.buttonSecondaryBg);
        StrokeRounded(dr, bounds_, 6.0f, p.border, 1.0f);
        DrawTextInRect(dr, text_, Style(), bounds_, hovered_ ? p.text : p.textMuted, true);
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = HitSelf(window_, *this, point);
        return pressed_;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (!pressed_)
            return false;
        pressed_ = false;
        if (HitSelf(window_, *this, point) && onClick_)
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

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, IDC_HAND);
    }

  private:
    static TextStyle Style()
    {
        TextStyle style;
        style.size = kFontCaption;
        return style;
    }

    std::wstring text_;
    bool hovered_ = false;
    bool pressed_ = false;
    std::function<void()> onClick_;
};

// `.credential-test-button`: 12px system font, line-height 1.4, padding 4px 10px, 5px radius.
class TestButton : public msimeui::Visual
{
  public:
    explicit TestButton(std::wstring text) : idle_(text), text_(std::move(text))
    {
    }

    void SetOnClick(std::function<void()> handler)
    {
        onClick_ = std::move(handler);
    }

    void SetBusy(bool busy)
    {
        busy_ = busy;
        text_ = busy ? msime::i18n::trw(msime::i18n::StringId::settings_input_s_49562bf1) : idle_;
        InvalidateMeasure();
        InvalidateVisual();
    }

    SizeF Measure(const SizeF &) override
    {
        const float width = std::max(64.0f, MeasureTextWidth(text_, Style()) + 20.0f + CssBorder() * 2.0f);
        return {width, kFontCaption * 1.4f + 8.0f + CssBorder() * 2.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        if (busy_)
            PushOpacity(dr, 0.65f);
        FillRounded(dr, bounds_, 5.0f, hovered_ && !busy_ ? p.buttonSecondaryHover : p.buttonSecondaryBg);
        StrokeRounded(dr, bounds_, 5.0f, p.controlBorder, 1.0f);
        DrawTextInRect(dr, text_, Style(), bounds_, p.buttonSecondaryText, true);
        if (busy_)
            PopOpacity(dr);
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = !busy_ && HitSelf(window_, *this, point);
        return pressed_;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (!pressed_)
            return false;
        pressed_ = false;
        if (HitSelf(window_, *this, point) && onClick_)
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

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, busy_ ? IDC_WAIT : IDC_HAND);
    }

  private:
    static TextStyle Style()
    {
        TextStyle style = ControlStyle();
        style.size = kFontCaption;
        style.lineHeight = 1.4f;
        return style;
    }

    std::wstring idle_;
    std::wstring text_;
    bool busy_ = false;
    bool hovered_ = false;
    bool pressed_ = false;
    std::function<void()> onClick_;
};

// A label-less `<input type="radio">` in the model rows. Unlike `.radio-option` the page
// does not restyle it, so it is Chrome's own 13px radio (margin 3px 3px 0 5px) in the
// page's color scheme.
class BareRadio : public msimeui::Visual
{
  public:
    void SetOnSelected(std::function<void()> handler)
    {
        onSelected_ = std::move(handler);
    }

    void SetState(bool checked, bool disabled)
    {
        if (checked_ == checked && disabled_ == disabled)
            return;
        checked_ = checked;
        disabled_ = disabled;
        InvalidateVisual();
    }

    SizeF Measure(const SizeF &) override
    {
        return {5.0f + 13.0f + 3.0f, 3.0f + 13.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const bool light = CurrentPalette().light;
        // Chrome's form-control palette: accent #0075ff (light) / #99c8ff (dark).
        const D2D1_COLOR_F accent = light ? Hex(0x0075FF) : Hex(0x99C8FF);
        const D2D1_COLOR_F ring = light ? Hex(0x767676) : Hex(0x858585);
        const D2D1_COLOR_F fill = light ? Hex(0xFFFFFF) : Hex(0x3B3B3B);
        if (disabled_)
            PushOpacity(dr, 0.5f);
        const RectF box = {bounds_.x + 5.0f, bounds_.y + (bounds_.height - 16.0f) * 0.5f + 3.0f, 13.0f, 13.0f};
        FillRounded(dr, box, 6.5f, checked_ ? Over(WithAlpha(fill, 1.0f), CurrentPalette().chromeBg) : fill);
        StrokeRounded(dr, box, 6.5f, checked_ ? accent : ring, checked_ ? 1.5f : 1.0f);
        if (checked_)
            FillRounded(dr, {box.x + 3.5f, box.y + 3.5f, 6.0f, 6.0f}, 3.0f, accent);
        if (disabled_)
            PopOpacity(dr);
    }
    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = !disabled_ && HitSelf(window_, *this, point);
        return pressed_;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (!pressed_)
            return false;
        pressed_ = false;
        if (HitSelf(window_, *this, point) && !checked_ && onSelected_)
        {
            const auto handler = onSelected_;
            handler();
        }
        return true;
    }

  private:
    bool checked_ = false;
    bool disabled_ = false;
    bool pressed_ = false;
    std::function<void()> onSelected_;
};

// ---------------------------------------------------------------------------------
// `.translation-api-field`: label over a Consolas input on --surface-sunken, with the
// eye toggle for secrets.
// ---------------------------------------------------------------------------------
const char *kEyeShow =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" )"
    R"(stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">)"
    R"(<path d="M2.5 12s3.5-6 9.5-6 9.5 6 9.5 6-3.5 6-9.5 6-9.5-6-9.5-6Z"/><circle cx="12" cy="12" r="2.6"/></svg>)";
const char *kEyeHide =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" )"
    R"(stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round">)"
    R"(<path d="m3 3 18 18"/><path d="M10.6 6.1A9.6 9.6 0 0 1 12 6c6 0 9.5 6 9.5 6a16 16 0 0 1-2.2 3"/>)"
    R"(<path d="M6.2 6.3C3.8 8.1 2.5 12 2.5 12s3.5 6 9.5 6a9 9 0 0 0 3-.5"/></svg>)";

class ApiField : public msimeui::Panel
{
  public:
    ApiField(std::wstring label, std::wstring placeholder, bool password, bool readOnly)
        : password_(password), readOnly_(readOnly), placeholder_(placeholder)
    {
        TextStyle labelStyle;
        labelStyle.size = kFontCaption;
        labelStyle.weight = DWRITE_FONT_WEIGHT_MEDIUM;
        label_ = std::make_shared<Label>(std::move(label), labelStyle, TextRole::Secondary);
        AddChild(label_);
        if (!readOnly_)
        {
            box_ = std::make_shared<msimeui::TextBox>(InputHeight(), placeholder);
            box_->SetChromeVisible(false);
            box_->SetPasswordMode(password_);
            box_->SetFontSize(13.0f);
            box_->SetPlaceholderFontSize(13.0f);
            box_->SetOnFocusChanged([this](bool focused) {
                if (!focused)
                    Commit();
                InvalidateVisual();
            });
            box_->SetOnSubmit([this]() { Commit(); });
            AddChild(box_);
        }
    }

    void SetText(const std::wstring &text)
    {
        if (box_ && box_->IsFocused())
            return;
        value_ = text;
        committed_ = text;
        if (box_)
            box_->SetText(text);
        InvalidateVisual();
    }

    // What the input holds: the live text while editing, else the last set/committed value
    // (the box only takes text once it is attached to the window).
    std::wstring GetText() const
    {
        return box_ && box_->IsFocused() ? box_->GetText() : value_;
    }

    void SetOnCommit(std::function<void(const std::wstring &)> handler)
    {
        onCommit_ = std::move(handler);
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        ApplyAppearance();
        const SizeF label = label_->MeasureInLayout(availableSize);
        labelHeight_ = label.height;
        if (box_)
            box_->MeasureInLayout({InputWidth(availableSize.width), InputHeight()});
        return {availableSize.width, labelHeight_ + 7.0f + InputHeight()};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        label_->ArrangeInLayout({finalRect.x, finalRect.y, finalRect.width, labelHeight_});
        if (box_)
            box_->ArrangeInLayout({finalRect.x, InputRect().y, InputWidth(finalRect.width), InputHeight()});
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        if (appliedLight_ != CurrentPalette().light)
            ApplyAppearance();
        const Palette &p = CurrentPalette();
        label_->Render(dr);
        const RectF input = InputRect();
        const bool focused = box_ && box_->IsFocused();
        if (focused)
        {
            // box-shadow: 0 0 0 2px color-mix(accent 20%)
            FillRounded(dr, Inflate(input, 2.0f), 8.0f, WithAlpha(p.accent, 0.2f));
        }
        FillRounded(dr, input, 6.0f, Over(focused ? p.controlBg : p.surfaceSunken, Over(p.cardBg, p.chromeBg)));
        StrokeRounded(dr, input, 6.0f, focused ? p.accent : p.controlBorder, 1.0f);
        if (box_)
        {
            box_->Render(dr);
        }
        else
        {
            const RectF text = {input.x + 12.0f + CssBorder(), input.y, input.width - 24.0f, input.height};
            if (value_.empty())
                DrawTextInRect(dr, placeholder_, InputStyle(), text, p.textSubtle);
            else
                DrawTextInRect(dr, value_, InputStyle(), text, p.text);
        }
        if (password_)
        {
            const RectF eye = EyeRect();
            if (eyeHot_)
                FillRounded(dr, eye, 5.0f, WithAlpha(p.text, 0.08f));
            const D2D1_COLOR_F color = eyeHot_ ? p.text : p.textMuted;
            const std::string markup = TintSvg(revealed_ ? kEyeHide : kEyeShow, color);
            DrawSvg(dr, markup, {eye.x + 7.0f, eye.y + 7.0f, 18.0f, 18.0f});
        }
    }

    msimeui::Visual *FindVisualAt(const PointF &point) override
    {
        if (!HitTest(point))
            return nullptr;
        if (password_ && Contains(EyeRect(), point))
            return this;
        if (box_ && box_->HitTest(point))
            return box_.get();
        return this;
    }

    msimeui::Visual *FindFocusableAt(const PointF &point) override
    {
        if (password_ && Contains(EyeRect(), point))
            return nullptr;
        return box_ && box_->HitTest(point) ? box_.get() : nullptr;
    }

    bool OnMouseMove(const POINT &point, WPARAM) override
    {
        const bool hot = password_ && window_ && Contains(EyeRect(), window_->ClientPixelsToDips(point));
        if (hot != eyeHot_)
        {
            eyeHot_ = hot;
            InvalidateVisual();
        }
        return true;
    }

    void OnMouseLeave() override
    {
        eyeHot_ = false;
        InvalidateVisual();
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        return password_ && window_ && Contains(EyeRect(), window_->ClientPixelsToDips(point));
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (password_ && window_ && Contains(EyeRect(), window_->ClientPixelsToDips(point)))
        {
            revealed_ = !revealed_;
            box_->SetPasswordMode(!revealed_);
            InvalidateVisual();
            return true;
        }
        return false;
    }

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, eyeHot_ ? IDC_HAND : IDC_ARROW);
    }

  private:
    static TextStyle InputStyle()
    {
        TextStyle style;
        style.size = 13.0f;
        style.family = L"Consolas";
        return style;
    }

    static float InputHeight()
    {
        // padding 10px 12px, 13px Consolas, 1px border
        return LineHeight(InputStyle()) + 20.0f + CssBorder() * 2.0f;
    }

    // The secret input reserves 42px on the right for the eye button.
    float InputWidth(float width) const
    {
        return std::max(width - (password_ ? 30.0f : 0.0f), 0.0f);
    }

    RectF InputRect() const
    {
        return {bounds_.x, bounds_.y + labelHeight_ + 7.0f, bounds_.width, InputHeight()};
    }

    RectF EyeRect() const
    {
        const RectF input = InputRect();
        return {input.x + input.width - 5.0f - 32.0f, input.y + (input.height - 32.0f) * 0.5f, 32.0f, 32.0f};
    }

    void ApplyAppearance()
    {
        if (!box_)
            return;
        const Palette &p = CurrentPalette();
        appliedLight_ = p.light;
        msimeui::TextBox::Appearance appearance;
        appearance.cornerRadius = 6.0f;
        appearance.borderWidth = CssBorder();
        appearance.paddingX = 12.0f;
        appearance.paddingY = 10.0f;
        appearance.text = p.text;
        appearance.selection = WithAlpha(p.accent, 0.45f);
        appearance.placeholder = p.textSubtle;
        appearance.fontFamily = L"Consolas";
        box_->SetAppearance(appearance);
    }

    void Commit()
    {
        std::wstring text = box_->GetText();
        const auto first = text.find_first_not_of(L" \t\r\n");
        const auto last = text.find_last_not_of(L" \t\r\n");
        text = first == std::wstring::npos ? std::wstring() : text.substr(first, last - first + 1);
        if (text != box_->GetText())
            box_->SetText(text);
        value_ = text;
        if (text == committed_)
            return;
        committed_ = text;
        if (onCommit_)
        {
            const auto handler = onCommit_;
            handler(text);
        }
    }

    bool password_ = false;
    bool readOnly_ = false;
    bool revealed_ = false;
    bool eyeHot_ = false;
    bool appliedLight_ = false;
    std::wstring placeholder_;
    std::wstring value_;
    std::wstring committed_;
    float labelHeight_ = 0.0f;
    std::shared_ptr<Label> label_;
    std::shared_ptr<msimeui::TextBox> box_;
    std::function<void(const std::wstring &)> onCommit_;
};

// `.translation-api-grid`: two columns, gap 16px; wide fields span both.
class FieldGrid : public msimeui::Panel
{
  public:
    void Add(VisualPtr field, bool wide)
    {
        wide_.push_back(wide);
        AddChild(std::move(field));
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        Place(availableSize.width, false, 0.0f, 0.0f);
        return {availableSize.width, height_};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        Place(finalRect.width, true, finalRect.x, finalRect.y);
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        for (const auto &child : children_)
            child->Render(dr);
    }

  private:
    void Place(float width, bool arrange, float x0, float y0)
    {
        const float column = std::max((width - 16.0f) * 0.5f, 0.0f);
        float y = 0.0f;
        size_t i = 0;
        height_ = 0.0f;
        while (i < children_.size())
        {
            if (wide_[i])
            {
                const SizeF size = children_[i]->MeasureInLayout({width, kUnbounded});
                if (arrange)
                    children_[i]->ArrangeInLayout({x0, y0 + y, width, size.height});
                y += size.height + 16.0f;
                ++i;
                continue;
            }
            float rowHeight = 0.0f;
            size_t count = 0;
            while (i + count < children_.size() && !wide_[i + count] && count < 2)
            {
                rowHeight = std::max(rowHeight, children_[i + count]->MeasureInLayout({column, kUnbounded}).height);
                ++count;
            }
            for (size_t k = 0; k < count && arrange; ++k)
                children_[i + k]->ArrangeInLayout(
                    {x0 + static_cast<float>(k) * (column + 16.0f), y0 + y, column, rowHeight});
            y += rowHeight + 16.0f;
            i += count;
        }
        height_ = std::max(y - 16.0f, 0.0f);
    }

    std::vector<bool> wide_;
    float height_ = 0.0f;
};

// ---------------------------------------------------------------------------------
// Credential test (credential-test.ts)
// ---------------------------------------------------------------------------------
using ConfigMap = std::map<std::string, std::string>;

class CredentialTest
{
  public:
    CredentialTest(PageContext &context, std::function<std::string()> service, std::function<ConfigMap()> config,
                   std::function<ConfigMap()> snapshot)
        : context_(context), service_(std::move(service)), config_(std::move(config)), snapshot_(std::move(snapshot))
    {
        button_ = std::make_shared<TestButton>(msime::i18n::trw(msime::i18n::StringId::settings_input_s_42f67e46));
        TextStyle style = CaptionStyle();
        style.lineHeight = 1.45f;
        style.wrap = true;
        status_ = std::make_shared<Label>(L"", style, TextRole::Muted);
        statusBox_ = std::make_shared<Hideable>(status_, false);
        auto row = std::make_shared<Row>(12.0f);
        row->Add(button_);
        row->Add(statusBox_, 1.0f);
        row->SetMargin({0.0f, 14.0f, 0.0f, 0.0f});
        row_ = row;
        button_->SetOnClick([this]() { Start(); });
        context.OnMessage("apiCredentialTestResult", [this](const Json &message) { OnResult(message); });
    }

    VisualPtr View() const
    {
        return row_;
    }

  private:
    void SetStatus(const std::wstring &text, int kind)
    {
        status_->SetText(text);
        if (kind > 0)
            status_->SetColor(Hex(0x4CAF72));
        else if (kind < 0)
            status_->SetColor(Hex(0xD96767));
        else
            status_->SetRole(TextRole::Muted);
        statusBox_->SetVisible(!text.empty());
    }

    void Finish()
    {
        PageTimers::Stop(timer_);
        requestId_.clear();
        button_->SetBusy(false);
    }

    void Start()
    {
        if (!requestId_.empty())
            return;
        requestId_ = context_.model.NewRequestId("credential");
        pendingService_ = service_();
        pendingSnapshot_ = snapshot_();
        Json config = Json::object();
        for (const auto &[key, value] : config_())
            config[key] = value;
        const std::string id = requestId_;
        timer_ = PageTimers::Start(context_.host.Hwnd(), 30000, false, [this, id]() {
            if (requestId_ != id)
                return;
            timer_ = 0;
            Finish();
            SetStatus(msime::i18n::trw(msime::i18n::StringId::settings_input_s_7e0d1d3d), -1);
        });
        button_->SetBusy(true);
        SetStatus(msime::i18n::trw(msime::i18n::StringId::settings_input_s_ca069145), 0);
        context_.model.Post("apiCredentialTest",
                            Json{{"requestId", requestId_}, {"service", pendingService_}, {"config", config}});
    }

    void OnResult(const Json &message)
    {
        if (requestId_.empty() || message.value("requestId", std::string()) != requestId_)
            return;
        const bool matches = pendingService_ == service_() && pendingSnapshot_ == snapshot_();
        Finish();
        if (!matches)
        {
            SetStatus(msime::i18n::trw(msime::i18n::StringId::settings_input_s_71283656), 0);
            return;
        }
        SetStatus(Widen(message.value("message", std::string())), message.value("ok", false) ? 1 : -1);
    }

    PageContext &context_;
    std::function<std::string()> service_;
    std::function<ConfigMap()> config_;
    std::function<ConfigMap()> snapshot_;
    std::shared_ptr<TestButton> button_;
    std::shared_ptr<Label> status_;
    std::shared_ptr<Hideable> statusBox_;
    VisualPtr row_;
    std::string requestId_;
    std::string pendingService_;
    ConfigMap pendingSnapshot_;
    UINT_PTR timer_ = 0;
};

// ---------------------------------------------------------------------------------
// Model rows (shared.ts: seedCollocationRows / applyCollocationModelStatus /
// applyNeuralModelStatus)
// ---------------------------------------------------------------------------------
bool IsBusy(const std::string &state)
{
    return state == "downloading" || state == "importing";
}

bool UpdatePending(const Json *status)
{
    return status && status->is_object() && status->value("updatePending", false);
}

bool UpdateAvailable(const Json *status)
{
    return status && status->is_object() && status->value("updateAvailable", false);
}

std::wstring StatusText(const Json *status)
{
    if (UpdatePending(status))
        return msime::i18n::trw(msime::i18n::StringId::settings_input_s_2999e733);
    const std::string state = status && status->is_object() ? status->value("state", std::string("absent")) : "absent";
    if (state == "ready")
        return UpdateAvailable(status) ? msime::i18n::trw(msime::i18n::StringId::settings_input_s_5a1be6b7)
                                       : msime::i18n::trw(msime::i18n::StringId::settings_input_s_94f1f1b3);
    if (state == "downloading")
    {
        const int progress =
            status->contains("progress") && (*status)["progress"].is_number() ? (*status)["progress"].get<int>() : 0;
        return std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_input_s_1982152e)) +
               std::to_wstring(progress) + L"%";
    }
    if (state == "importing")
        return msime::i18n::trw(msime::i18n::StringId::settings_input_s_5f8da80b);
    if (state == "error")
    {
        std::string error = status->value("error", std::string());
        return std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_input_s_b0578cac)) +
               (error.empty() ? std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_input_s_b98c9d9d))
                              : Widen(error));
    }
    return msime::i18n::trw(msime::i18n::StringId::settings_input_s_01984cff);
}

std::string StateOf(const Json *status)
{
    return status && status->is_object() ? status->value("state", std::string("absent")) : "absent";
}

struct ModelRow
{
    std::string id;
    std::string url;
    std::shared_ptr<RichText> name;
    std::shared_ptr<Label> status;
    std::shared_ptr<BareRadio> radio;
    std::shared_ptr<Button> download;
    std::function<void()> downloadAction;
    std::function<void()> restartAction;
    std::shared_ptr<Hideable> importBox;
    std::shared_ptr<Button> import;
    std::shared_ptr<Hideable> removeBox;
    VisualPtr view;
};

std::vector<Span> NameSpans(const std::wstring &name, const std::wstring &meta, bool showLink,
                            std::function<void()> onLink)
{
    std::vector<Span> spans;
    spans.push_back({name, 13.0f, [] { return CurrentPalette().text; }});
    if (!meta.empty())
        spans.push_back({L" " + meta, kFontCaption, Muted()});
    if (showLink)
        spans.push_back({msime::i18n::trw(msime::i18n::StringId::settings_input_s_eb0e7472),
                         kFontCaption,
                         [] { return CurrentPalette().accentStrong; },
                         {},
                         DWRITE_FONT_WEIGHT_NORMAL,
                         std::move(onLink)});
    return spans;
}

ModelRow MakeModelRow(PageContext &context, const std::string &id, const std::wstring &name, const std::wstring &meta,
                      const std::string &url, bool withRadio, const char *downloadType, const char *importType,
                      const char *deleteType)
{
    ModelRow row;
    row.id = id;
    row.url = url;
    SettingsModel *model = &context.model;
    row.name = std::make_shared<RichText>(13.0f, 0.0f, DWRITE_WORD_WRAPPING_WRAP);
    const std::string link = url;
    row.name->SetSpans(NameSpans(name, meta, !link.empty(), [model, link]() { model->Post("openExternalUrl", link); }));
    auto info = std::make_shared<Column>(0.0f);
    info->Add(row.name);
    row.status = Description(msime::i18n::trw(msime::i18n::StringId::settings_input_s_01984cff));
    info->Add(row.status);

    auto actions = std::make_shared<Row>(8.0f);
    const bool hasId = !id.empty();
    const Json data = hasId ? Json{{"modelId", id}} : Json(nullptr);
    if (withRadio)
    {
        row.radio = std::make_shared<BareRadio>();
        row.radio->SetOnSelected([model, id]() { model->Update("association.sentence_collocation_model", id); });
        actions->Add(row.radio);
    }
    row.download = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_input_s_2b9d0131),
                                            ButtonKind::Secondary);
    row.downloadAction = [model, downloadType, data]() { model->Post(downloadType, data); };
    // 待重启时同一个按钮换成「重启」，直接走设置页已有的 restartServer 动作。
    row.restartAction = [model]() { model->Post("restartServer"); };
    row.download->SetOnClick(row.downloadAction);
    actions->Add(row.download);
    row.import = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_input_s_60e2bcad),
                                          ButtonKind::Secondary);
    row.import->SetOnClick([model, importType, data]() { model->Post(importType, data); });
    row.importBox = std::make_shared<Hideable>(row.import, true);
    actions->Add(row.importBox);
    auto remove =
        std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::common_delete), ButtonKind::Secondary);
    remove->SetOnClick([model, deleteType, data]() { model->Post(deleteType, data); });
    row.removeBox = std::make_shared<Hideable>(remove, false);
    actions->Add(row.removeBox);

    auto line = std::make_shared<Row>(12.0f);
    line->Add(info, 1.0f);
    line->Add(actions);
    row.view = line;
    return row;
}

// ---------------------------------------------------------------------------------
// Page state
// ---------------------------------------------------------------------------------
struct InputPage
{
    PageContext *context = nullptr;

    // Input mode
    std::vector<std::shared_ptr<Hideable>> chineseSections;
    // 只在中文模式且选中对应输入方案时显示的分区。
    std::vector<std::shared_ptr<Hideable>> quanpinSections;
    std::vector<std::shared_ptr<Hideable>> shuangpinSections;
    std::vector<std::shared_ptr<Hideable>> wubiSections;
    std::shared_ptr<Hideable> japaneseSection;
    std::string mode = "chinese";
    std::string schema = "quanpin";
    std::shared_ptr<RadioGroup> modeGroup = std::make_shared<RadioGroup>();
    std::shared_ptr<RadioGroup> schemeGroup = std::make_shared<RadioGroup>();
    std::shared_ptr<Hideable> zhuyinSchemeOption;
    std::shared_ptr<RadioGroup> japaneseGroup = std::make_shared<RadioGroup>();
    std::shared_ptr<Dropdown> shuangpin;
    std::shared_ptr<Label> shuangpinDirectory;
    std::shared_ptr<Hideable> shuangpinDirectoryBox;
    UINT_PTR shuangpinRefreshTimer = 0;
    bool shuangpinRefreshPending = false;

    // Word to character
    std::shared_ptr<RadioGroup> wordKeys = std::make_shared<RadioGroup>();
    std::shared_ptr<RadioOption> wordKeysBrackets;
    std::shared_ptr<RadioOption> wordKeysMinusEqual;
    std::shared_ptr<RadioGroup> punctuationLock = std::make_shared<RadioGroup>();

    // Fuzzy / smart punctuation
    std::vector<std::shared_ptr<Dimmable>> fuzzyRules;
    std::shared_ptr<Hideable> fuzzyHint;
    std::vector<std::shared_ptr<ToggleSwitch>> smartOptions;
    std::shared_ptr<Hideable> smartHint;

    void SyncSections()
    {
        const bool japanese = mode == "japanese";
        for (auto &section : chineseSections)
            section->SetVisible(!japanese);
        const auto show = [japanese, this](std::vector<std::shared_ptr<Hideable>> &sections, const char *id) {
            for (auto &section : sections)
                section->SetVisible(!japanese && schema == id);
        };
        show(quanpinSections, "quanpin");
        show(shuangpinSections, "shuangpin");
        show(wubiSections, "wubi");
        if (zhuyinSchemeOption)
            zhuyinSchemeOption->SetVisible(IsZhuyinDictionaryAvailable() || schema == "zhuyin");
        japaneseSection->SetVisible(japanese);
    }
};

// 「翻译与英文候选」页上一边（中文候选或英文候选）的在线翻译服务：所选那家的凭据、缺凭据的提示和
// 「测试配置」。各家凭据存在各自的配置段里，两边选了同一家时两边的输入框写的是同一组键。
struct TranslationServicePanel
{
    PageContext *context = nullptr;
    std::string provider = "bilibili";
    std::map<std::string, std::shared_ptr<Hideable>> providerFields;
    std::map<std::string, std::shared_ptr<ApiField>> fields;
    std::shared_ptr<ApiField> aiSummary;
    std::shared_ptr<Label> warning;
    std::shared_ptr<Hideable> warningBox;
    std::unique_ptr<CredentialTest> credentialTest;
    // 凭据输入框提交之后：页面借它把另一边同一个输入框也改过来。
    std::function<void(const std::string &id, const std::wstring &text)> onFieldCommitted;
    VisualPtr view;

    static std::string KnownProvider(const std::string &value)
    {
        return value == "aliyun" || value == "niutrans" || value == "custom" || value == "ai" || value == "bilibili"
                   ? value
                   : "tencent";
    }

    // 与「整句与云候选」页的 AI 联想共用同一份解析：分槽优先、单值键只在它就是当前服务商时作数，
    // 可用性判定与后端 AiTranslation::IsUsableConfig 同一口径。
    voice_fields::ActiveAiConfig AiState() const
    {
        return voice_fields::ReadActiveAiConfig(context->model);
    }

    std::string Field(const char *key) const
    {
        auto it = fields.find(key);
        if (it == fields.end())
            return {};
        std::wstring text = it->second->GetText();
        const auto first = text.find_first_not_of(L" \t\r\n");
        const auto last = text.find_last_not_of(L" \t\r\n");
        return Narrow(first == std::wstring::npos ? std::wstring() : text.substr(first, last - first + 1));
    }

    ConfigMap TestConfig() const
    {
        if (provider == "ai")
            return {};
        if (provider == "bilibili")
            return {{"model", context->model.GetString("bilibili_translate.model")}};
        if (provider == "aliyun")
            return {{"accessKeyId", Field("aliyunAccessKeyId")}, {"accessKeySecret", Field("aliyunAccessKeySecret")}};
        if (provider == "niutrans")
            return {{"appId", Field("niutransAppId")}, {"apiKey", Field("niutransApiKey")}};
        if (provider == "custom")
            return {{"endpoint", Field("customTranslationEndpoint")}, {"apiKey", Field("customTranslationApiKey")}};
        return {{"secretId", Field("tencentTmtSecretId")}, {"secretKey", Field("tencentTmtSecretKey")}};
    }

    // 所选服务的凭据齐不齐；不齐时 text 是提示。
    bool CredentialsReady(std::wstring &text) const
    {
        if (provider == "bilibili")
            return true; // 免费接口不需要凭据，选中即可用。
        if (provider == "ai")
        {
            // 选择器模式下这里的 provider 已经解析成「生成式上次用的那家」，所以不再是 jev。
            // AI 联想总开关与这里无关，只要凭据齐就能用。
            text = msime::i18n::trw(msime::i18n::StringId::settings_input_s_da306cb0);
            return AiState().usable;
        }
        if (provider == "custom")
        {
            text = msime::i18n::trw(msime::i18n::StringId::settings_input_s_9b7e63a2);
            static const std::regex url(R"(^https?://\S+$)", std::regex::icase);
            return std::regex_match(Field("customTranslationEndpoint"), url);
        }
        if (provider == "aliyun")
        {
            text = msime::i18n::trw(msime::i18n::StringId::settings_input_s_bbeeca05);
            return !Field("aliyunAccessKeyId").empty() && !Field("aliyunAccessKeySecret").empty();
        }
        if (provider == "niutrans")
        {
            text = msime::i18n::trw(msime::i18n::StringId::settings_input_s_b42f5f8a);
            return !Field("niutransAppId").empty() && !Field("niutransApiKey").empty();
        }
        text = msime::i18n::trw(msime::i18n::StringId::settings_input_s_fb0fe76b);
        return !Field("tencentTmtSecretId").empty() && !Field("tencentTmtSecretKey").empty();
    }

    void SyncWarning()
    {
        std::wstring text;
        const bool ready = CredentialsReady(text);
        if (!ready)
            warning->SetText(text);
        warningBox->SetVisible(!ready);
    }

    void Sync()
    {
        for (auto &[name, box] : providerFields)
            box->SetVisible(name == provider);
        const voice_fields::ActiveAiConfig state = AiState();
        // 摘要用显示名而不是内部 id。
        if (state.usable)
            aiSummary->SetText(
                voice_fields::AiProviderLabel(state.provider, context->model.Find("ai_assistant.providers")) + L" · " +
                Widen(state.model));
        else
            aiSummary->SetText(std::wstring());
        SyncWarning();
    }

    void LoadFields()
    {
        const SettingsModel &model = context->model;
        fields["tencentTmtSecretId"]->SetText(Widen(model.GetString("tencent_tmt.secret_id")));
        fields["tencentTmtSecretKey"]->SetText(Widen(model.GetString("tencent_tmt.secret_key")));
        fields["aliyunAccessKeyId"]->SetText(Widen(model.GetString("aliyun_mt.secret_id")));
        fields["aliyunAccessKeySecret"]->SetText(Widen(model.GetString("aliyun_mt.secret_key")));
        fields["niutransAppId"]->SetText(Widen(model.GetString("niutrans.app_id")));
        fields["niutransApiKey"]->SetText(Widen(model.GetString("niutrans.apikey")));
        fields["customTranslationEndpoint"]->SetText(Widen(model.GetString("custom_translation.endpoint")));
        fields["customTranslationApiKey"]->SetText(Widen(model.GetString("custom_translation.api_key")));
    }
};

// 「翻译与英文候选」页的状态。这一块原先是「输入」页里的候选词翻译分区，后来单独成页。中文候选与
// 英文候选各占一张卡片：开关、目标语种、词性与单条释义、在线翻译服务和它的凭据都各管各的。
struct TranslationPage
{
    std::shared_ptr<ToggleSwitch> translationsToggle;
    std::shared_ptr<ToggleSwitch> englishTranslationsToggle;
    // 开关关着时整张卡片的其余部分变灰、不接收输入（Dimmable 的默认透明度）。
    std::shared_ptr<Dimmable> chineseOptionsBlock;
    std::shared_ptr<Dimmable> englishOptionsBlock;
    // 中文候选的目标语种是英语时才有「显示音标」。
    std::shared_ptr<Hideable> chinesePhoneticsRow;
    TranslationServicePanel chinese;
    TranslationServicePanel english;

    void SyncTarget(const std::string &language)
    {
        chinesePhoneticsRow->SetVisible(language == "en");
    }

    void Sync()
    {
        chineseOptionsBlock->SetDisabled(!translationsToggle->IsChecked());
        englishOptionsBlock->SetDisabled(!englishTranslationsToggle->IsChecked());
        chinese.Sync();
        english.Sync();
    }
};
// 「整句与云候选」页上整句模型与云候选分区的状态。这一块原先在「输入」页，现在挂在 AI 联想的前面。
struct SentenceSection
{
    ModelRow lattice;
    std::shared_ptr<ToggleSwitch> latticeToggle;
    UINT_PTR latticePoll = 0;
    bool latticeLinkShown = false;
    std::string latticeUrl;
    ModelRow neural;
    std::shared_ptr<ToggleSwitch> neuralToggle;
    UINT_PTR neuralPoll = 0;
    bool neuralLinkShown = false;
    std::string neuralUrl;
    std::shared_ptr<Column> collocationList;
    std::vector<ModelRow> collocationRows;
    std::shared_ptr<ToggleSwitch> collocationToggle;
    UINT_PTR collocationPoll = 0;
};

// Section card that can be hidden (`hidden` attribute) without leaving its margin behind.
std::shared_ptr<Hideable> AddHideableSection(PageBuilder &page, VisualPtr content, bool visible = true)
{
    auto section = std::make_shared<Section>(std::move(content));
    section->SetMargin({0.0f, 0.0f, 0.0f, 18.0f});
    auto box = std::make_shared<Hideable>(section, visible);
    page.AddRaw(box, 0.0f);
    return box;
}

// `.content-page-option`: column, margin-top 8px, items separated by .input-option-divider.
std::shared_ptr<Column> OptionList(const std::vector<VisualPtr> &items, float marginTop = 8.0f)
{
    auto column = std::make_shared<Column>(0.0f);
    column->SetMargin({0.0f, marginTop, 0.0f, 0.0f});
    for (size_t i = 0; i < items.size(); ++i)
    {
        if (i > 0)
            column->Add(std::make_shared<Divider>(Divider::Kind::Option));
        column->Add(items[i]);
    }
    return column;
}

std::shared_ptr<RadioOption> PaddedRadio(std::shared_ptr<RadioOption> radio)
{
    radio->SetInnerPadding({4.0f, 8.0f, 4.0f, 8.0f});
    return radio;
}

std::shared_ptr<Label> DisabledHint()
{
    TextStyle style;
    style.size = kFontCaption;
    auto label = std::make_shared<Label>(msime::i18n::trw(msime::i18n::StringId::settings_input_s_d751ffaf), style,
                                         TextRole::Muted);
    label->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
    return label;
}

// `.toggle-section-details .section-header { padding: 2px 0 }`
VisualPtr DetailsRow(std::wstring title, std::wstring description, VisualPtr control)
{
    return Padded(
        std::make_shared<SettingRow>(SubBlock(std::move(title), std::move(description), false), std::move(control)),
        {0.0f, 2.0f, 0.0f, 2.0f});
}

// `.frequency-option-row { padding: 10px 0 }`
VisualPtr FrequencyRow(VisualPtr left, VisualPtr control)
{
    return Padded(std::make_shared<SettingRow>(std::move(left), std::move(control)), {0.0f, 10.0f, 0.0f, 10.0f});
}

// `.translation-language-row { padding: 14px 0; gap: 16px }`
VisualPtr LanguageRow(std::wstring title, std::wstring description, VisualPtr control)
{
    auto left = SubBlock(std::move(title), std::move(description));
    left->SetMargin({0.0f, 0.0f, 6.0f, 0.0f});
    return Padded(std::make_shared<SettingRow>(left, std::move(control)), {0.0f, 14.0f, 0.0f, 14.0f});
}

// The expandable header (`.toggle-section-header`) with its master switch, and the details.
struct ToggleSection
{
    std::shared_ptr<Expander> expander;
    std::shared_ptr<Hideable> details;
};

ToggleSection MakeToggleSection(std::wstring title, VisualPtr detailsContent)
{
    ToggleSection section;
    section.expander = MakeExpander(std::move(title));
    detailsContent->SetMargin({18.0f, 4.0f, 0.0f, 0.0f});
    section.details = std::make_shared<Hideable>(detailsContent, false);
    BindExpander(section.expander, section.details);
    return section;
}
} // namespace

namespace
{
std::shared_ptr<Column> Col(std::initializer_list<VisualPtr> items, float gap = 0.0f)
{
    auto column = std::make_shared<Column>(gap);
    for (const auto &item : items)
        column->Add(item);
    return column;
}

std::shared_ptr<ToggleSwitch> Toggle(PageContext &context, const char *path)
{
    return BindToggle(context, path);
}

VisualPtr WithMarginTop(VisualPtr visual, float top)
{
    visual->SetMargin({0.0f, top, 0.0f, 0.0f});
    return visual;
}

std::vector<DropdownOption> BuiltinShuangpin()
{
    return Options({{"xiaohe", msime::i18n::trw(msime::i18n::StringId::settings_input_s_03aaaf27)},
                    {"ziranma", msime::i18n::trw(msime::i18n::StringId::settings_input_s_c059effa)},
                    {"shoudao", msime::i18n::trw(msime::i18n::StringId::settings_input_s_4b057250)},
                    {"microsoft", msime::i18n::trw(msime::i18n::StringId::settings_input_s_932e9ad1)},
                    {"sogou", msime::i18n::trw(msime::i18n::StringId::settings_input_s_6c6cb823)},
                    {"ziguang", msime::i18n::trw(msime::i18n::StringId::settings_input_s_e418e89a)},
                    {"zhinengabc", msime::i18n::trw(msime::i18n::StringId::settings_input_s_936710a1)},
                    {"guobiao", msime::i18n::trw(msime::i18n::StringId::settings_input_s_37afe6b3)},
                    {"pinyinjiajia", msime::i18n::trw(msime::i18n::StringId::settings_input_s_9945c716)}});
}

VisualPtr ItemSetting(std::wstring title, std::wstring description, VisualPtr control, bool first, bool last)
{
    auto row = std::make_shared<ItemRow>(
        std::make_shared<SettingRow>(SubBlock(std::move(title), std::move(description)), std::move(control)), last);
    if (first)
        row->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
    return row;
}
} // namespace

VisualPtr BuildInputPage(PageContext &context)
{
    auto state = std::make_shared<InputPage>();
    state->context = &context;
    InputPage *s = state.get();
    SettingsModel *model = &context.model;
    HostServices *host = &context.host;
    PageBuilder page(msime::i18n::trw(msime::i18n::StringId::settings_nav_input));

    // ---- 输入模式 ----
    {
        auto chinese = s->modeGroup->Add(msime::i18n::trw(msime::i18n::StringId::tray_chinese), "chinese");
        auto japanese =
            s->modeGroup->Add(msime::i18n::trw(msime::i18n::StringId::settings_input_s_8e457b2e), "japanese");
        s->modeGroup->SetValue("chinese");
        s->modeGroup->SetOnChanged([s, model](const std::string &mode) {
            s->mode = mode;
            s->SyncSections();
            model->Update("input.mode", mode);
        });
        auto grid = std::make_shared<TwoColumns>(chinese, japanese);
        page.AddSection(Col({MakeTitleBlock(msime::i18n::trw(msime::i18n::StringId::settings_input_s_4b06c1bc),
                                            msime::i18n::trw(msime::i18n::StringId::settings_input_s_41702e04)),
                             WithMarginTop(grid, 12.0f)}));
    }

    // ---- 输入方案 ----
    {
        auto quanpin = s->schemeGroup->Add(msime::i18n::trw(msime::i18n::StringId::tray_scheme_quanpin), "quanpin");
        auto shuangpin =
            s->schemeGroup->Add(msime::i18n::trw(msime::i18n::StringId::tray_scheme_shuangpin), "shuangpin");
        auto wubi = s->schemeGroup->Add(msime::i18n::trw(msime::i18n::StringId::tray_scheme_wubi), "wubi");
        auto zhuyin = s->schemeGroup->Add(msime::i18n::trw(msime::i18n::StringId::tray_scheme_zhuyin), "zhuyin");
        s->schemeGroup->SetValue("quanpin");
        s->schemeGroup->SetOnChanged([s, model](const std::string &value) {
            s->schema = value;
            s->SyncSections();
            model->Update("input.schema", value);
        });
        s->zhuyinSchemeOption = std::make_shared<Hideable>(
            Col({std::make_shared<Divider>(Divider::Kind::Option), zhuyin}, 8.0f), IsZhuyinDictionaryAvailable());
        // .input-option-content: margin-top 12px, gap 8px
        auto options = Col({quanpin, std::make_shared<Divider>(Divider::Kind::Option), shuangpin,
                            std::make_shared<Divider>(Divider::Kind::Option), wubi, s->zhuyinSchemeOption},
                           8.0f);
        options->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
        s->chineseSections.push_back(AddHideableSection(
            page, Col({MakeTitle(msime::i18n::trw(msime::i18n::StringId::tray_s_98a699fd)), options})));
    }

    // ---- 候选词调频 ----
    // 每个输入方案一块，跟在该方案自己的分区后面、只在选中它时显示。全拼与双拼查的是同一份拼音词库，
    // 共用拼音的调频方式（frequency_adjustment.mode）；五笔用自己的（wubi_mode，默认关闭）。触发频次
    // 与线性调频步长三个方案共用，同一个配置项在三块里各有一个控件，改一处另外两处跟着变。
    // 触发频次只在调频开着时有用，线性调频步长只在线性调频下有用：两行随这一块自己的调频方式显隐，
    // 连同各自上面的分隔线一起收起。
    const auto frequencySection = [&context](std::wstring title, std::wstring description, const char *modePath) {
        Dropdown::Options frequency;
        frequency.minWidth = 110.0f;
        frequency.menuMinWidth = 110.0f;
        auto trigger = std::make_shared<Hideable>(
            Col({std::make_shared<Divider>(Divider::Kind::Option),
                 FrequencyRow(MakeSubTitle(msime::i18n::trw(msime::i18n::StringId::settings_input_s_557fc01b)),
                              BindDropdown(context, "frequency_adjustment.trigger_count", NumberOptions(1, 6),
                                           frequency, ValueKind::Integer))}),
            false);
        auto step = std::make_shared<Hideable>(
            Col({std::make_shared<Divider>(Divider::Kind::Option),
                 FrequencyRow(MakeSubTitle(msime::i18n::trw(msime::i18n::StringId::settings_input_s_3f9adb29)),
                              BindDropdown(context, "frequency_adjustment.linear_step", NumberOptions(1, 6), frequency,
                                           ValueKind::Integer))}),
            false);
        const auto sync = [weakTrigger = std::weak_ptr<Hideable>(trigger),
                           weakStep = std::weak_ptr<Hideable>(step)](const std::string &mode) {
            if (auto box = weakTrigger.lock())
                box->SetVisible(!mode.empty() && mode != "disabled");
            if (auto box = weakStep.lock())
                box->SetVisible(mode == "linear");
        };
        auto mode =
            BindDropdown(context, modePath,
                         Options({{"disabled", msime::i18n::trw(msime::i18n::StringId::common_close)},
                                  {"pin", msime::i18n::trw(msime::i18n::StringId::settings_input_s_73156904)},
                                  {"halve", msime::i18n::trw(msime::i18n::StringId::settings_input_s_5b9ee893)},
                                  {"linear", msime::i18n::trw(msime::i18n::StringId::settings_input_s_446173d9)},
                                  {"promote", msime::i18n::trw(msime::i18n::StringId::settings_input_s_e29c4787)}}),
                         frequency, ValueKind::String, sync);
        context.OnConfig(
            [sync, model = &context.model, path = std::string(modePath)]() { sync(model->GetString(path)); });
        auto content =
            Col({FrequencyRow(MakeSubTitle(msime::i18n::trw(msime::i18n::StringId::settings_input_s_b1fb2bf1)), mode),
                 trigger, step});
        content->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        return Col({MakeTitleBlock(std::move(title), std::move(description)), content});
    };
    const std::wstring pinyinFrequencyNote = msime::i18n::trw(msime::i18n::StringId::settings_input_s_7ea0793a);

    // ---- 双拼方案 ----
    {
        Dropdown::Options settings;
        settings.paddingLeft = 9.0f;
        settings.minWidth = 110.0f;
        settings.menuMinWidth = 110.0f;
        s->shuangpin = BindDropdown(context, "input.shuangpin_schema", BuiltinShuangpin(), settings);
        s->shuangpinSections.push_back(AddHideableSection(
            page, MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_e84f0c32), L"", s->shuangpin),
            false));
    }

    // ---- 自定义双拼 ----
    {
        // The NSimSun runs make each line box taller than 1.6 x 12px (31 device px at 150%).
        auto description = std::make_shared<RichText>(kFontCaption, 20.67f / kFontCaption, DWRITE_WORD_WRAPPING_WRAP);
        description->SetSpans(
            {Plain(msime::i18n::trw(msime::i18n::StringId::settings_input_s_d18e3b4a)), Code(L".toml"),
             Plain(msime::i18n::trw(msime::i18n::StringId::settings_input_s_4fe34ca3)), Code(L"zero_initial_rule"),
             Plain(msime::i18n::trw(msime::i18n::StringId::settings_input_s_af98980f)), Code(L"[initials]"),
             Plain(msime::i18n::trw(msime::i18n::StringId::settings_input_s_a68f4d32)), Code(L"[finals]"),
             Plain(msime::i18n::trw(msime::i18n::StringId::settings_input_s_3c7ea596)),
             Code(L"docs/custom-shuangpin.example.toml"),
             Plain(msime::i18n::trw(msime::i18n::StringId::settings_input_s_5b0c8de5))});
        description->SetMargin({0.0f, 4.0f, 0.0f, 0.0f});
        s->shuangpinDirectory = std::make_shared<Label>(L"", CaptionStyle(), TextRole::Muted);
        s->shuangpinDirectory->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        s->shuangpinDirectoryBox = std::make_shared<Hideable>(s->shuangpinDirectory, false);
        auto left = Col({MakeTitle(msime::i18n::trw(msime::i18n::StringId::settings_input_s_e51605bd)), description,
                         s->shuangpinDirectoryBox});

        auto open = std::make_shared<GhostButton>(msime::i18n::trw(msime::i18n::StringId::settings_input_s_031c1055));
        open->SetOnClick([model]() { model->Post("openShuangpinDirectory"); });
        auto refresh =
            std::make_shared<GhostButton>(msime::i18n::trw(msime::i18n::StringId::settings_input_s_40d9a495));
        refresh->SetOnClick([s, model, host]() {
            // Wait for the rescanned snapshot; report a failure if it does not come back.
            PageTimers::Stop(s->shuangpinRefreshTimer);
            s->shuangpinRefreshPending = true;
            s->shuangpinRefreshTimer = PageTimers::Start(host->Hwnd(), 5000, false, [s, host]() {
                s->shuangpinRefreshTimer = 0;
                if (!s->shuangpinRefreshPending)
                    return;
                s->shuangpinRefreshPending = false;
                host->ShowToast(msime::i18n::trw(msime::i18n::StringId::settings_input_s_c0d1b824), false);
            });
            model->Post("configRequest");
        });
        auto actions = std::make_shared<Row>(8.0f);
        actions->SetAlign(Row::Align::Start);
        actions->Add(open);
        actions->Add(refresh);
        // .section-header:has(> .helpcode-custom-actions) { align-items: flex-start; gap: 16px }
        auto row = std::make_shared<Row>(16.0f);
        row->SetAlign(Row::Align::Start);
        row->Add(left, 1.0f);
        row->Add(actions);
        s->shuangpinSections.push_back(AddHideableSection(page, row, false));
    }

    // ---- 双拼候选词调频 ----
    s->shuangpinSections.push_back(
        AddHideableSection(page,
                           frequencySection(msime::i18n::trw(msime::i18n::StringId::settings_input_s_2dea6f0f),
                                            pinyinFrequencyNote, "frequency_adjustment.mode"),
                           false));

    // ---- 五笔方案 ----
    {
        Dropdown::Options settings;
        settings.paddingLeft = 9.0f;
        settings.minWidth = 110.0f;
        settings.menuMinWidth = 110.0f;
        auto scheme =
            BindDropdown(context, "input.wubi_schema",
                         Options({{"wubi86", msime::i18n::trw(msime::i18n::StringId::settings_input_s_b706fcfe)},
                                  {"wubi98", msime::i18n::trw(msime::i18n::StringId::settings_input_s_4d0a5ac0)},
                                  {"wubixsj", msime::i18n::trw(msime::i18n::StringId::settings_input_s_fdbd6bf0)}}),
                         settings);
        // z 键只剩通配两态，配置值仍是字符串 off | wildcard。
        auto zMode = std::make_shared<ToggleSwitch>(false);
        zMode->SetOnChanged([model](bool on) { model->Update("input.wubi_z_mode", on ? "wildcard" : "off"); });
        std::weak_ptr<ToggleSwitch> weakZ = zMode;
        context.OnConfig([weakZ, model]() {
            if (auto toggle = weakZ.lock())
                toggle->SetChecked(model->GetString("input.wubi_z_mode") == "wildcard");
        });
        s->wubiSections.push_back(AddHideableSection(
            page,
            Col({MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_98f3434e), L"", scheme),
                 ItemSetting(msime::i18n::trw(msime::i18n::StringId::settings_input_s_b65677e7),
                             msime::i18n::trw(msime::i18n::StringId::settings_input_s_0b372f4b),
                             Toggle(context, "input.wubi_mixed_pinyin"), true, false),
                 ItemSetting(msime::i18n::trw(msime::i18n::StringId::settings_input_s_95801bb3),
                             msime::i18n::trw(msime::i18n::StringId::settings_input_s_90caaab3),
                             Toggle(context, "input.wubi_code_hint"), false, false),
                 ItemSetting(msime::i18n::trw(msime::i18n::StringId::settings_input_s_354cea3d),
                             msime::i18n::trw(msime::i18n::StringId::settings_input_s_88953c4f), zMode, false, false),
                 ItemSetting(msime::i18n::trw(msime::i18n::StringId::settings_input_s_d8d16f36),
                             msime::i18n::trw(msime::i18n::StringId::settings_input_s_b35f2e4e),
                             Toggle(context, "input.wubi_four_code_auto_commit"), false, false),
                 ItemSetting(msime::i18n::trw(msime::i18n::StringId::settings_input_s_0ed32125),
                             msime::i18n::trw(msime::i18n::StringId::settings_input_s_027b85d5),
                             Toggle(context, "input.wubi_fifth_code_top_commit"), false, true)}),
            false));
    }

    // ---- 五笔候选词调频 ----
    s->wubiSections.push_back(
        AddHideableSection(page,
                           frequencySection(msime::i18n::trw(msime::i18n::StringId::settings_input_s_70dc5293),
                                            msime::i18n::trw(msime::i18n::StringId::settings_input_s_bae6966b),
                                            "frequency_adjustment.wubi_mode"),
                           false));

    // ---- 日语方案 ----
    {
        auto romaji =
            s->japaneseGroup->Add(msime::i18n::trw(msime::i18n::StringId::settings_input_s_ec316108), "romaji");
        s->japaneseGroup->SetValue("romaji");
        s->japaneseGroup->SetOnChanged([model](const std::string &value) {
            if (value == "romaji")
                model->Update("input.japanese_schema", value);
        });
        auto options = Col({romaji}, 8.0f);
        options->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
        s->japaneseSection = AddHideableSection(
            page,
            Col({MakeTitle(msime::i18n::trw(msime::i18n::StringId::settings_input_s_c187cc7e)), options,
                 Description(msime::i18n::trw(msime::i18n::StringId::settings_input_s_f9a165ad), 10.0f)}),
            false);
    }

    // ---- 输入纠错 ----
    // 与模糊音同一种折叠标题，默认收起；它没有总开关，五个开关都在展开的内容里。
    {
        auto details = Col({Description(msime::i18n::trw(msime::i18n::StringId::settings_input_s_2bc63dc7), 0.0f),
                            ItemSetting(msime::i18n::trw(msime::i18n::StringId::settings_input_s_f583a061),
                                        msime::i18n::trw(msime::i18n::StringId::settings_input_s_81065a08),
                                        Toggle(context, "quanpin.autocorrect_transposition"), true, false),
                            ItemSetting(msime::i18n::trw(msime::i18n::StringId::settings_input_s_f6003867),
                                        msime::i18n::trw(msime::i18n::StringId::settings_input_s_5b615d2b),
                                        Toggle(context, "quanpin.autocorrect_neighbor"), false, false),
                            ItemSetting(msime::i18n::trw(msime::i18n::StringId::settings_input_s_78051018),
                                        msime::i18n::trw(msime::i18n::StringId::settings_input_s_619a102a),
                                        Toggle(context, "quanpin.autocorrect_deletion"), false, false),
                            ItemSetting(msime::i18n::trw(msime::i18n::StringId::settings_input_s_6d95e07e),
                                        msime::i18n::trw(msime::i18n::StringId::settings_input_s_79f43798),
                                        Toggle(context, "quanpin.autocorrect_insertion"), false, false),
                            ItemSetting(msime::i18n::trw(msime::i18n::StringId::settings_input_s_c397932c),
                                        msime::i18n::trw(msime::i18n::StringId::settings_input_s_c03d32b5),
                                        Toggle(context, "quanpin.autocorrect_marker"), false, true)});
        auto section = MakeToggleSection(msime::i18n::trw(msime::i18n::StringId::settings_input_s_3bc98f88), details);
        s->quanpinSections.push_back(AddHideableSection(page, Col({section.expander, section.details})));
    }

    // ---- 模糊音 ----
    {
        auto master = BindToggle(context, "input.fuzzy_pinyin");
        const std::vector<std::pair<const wchar_t *, const char *>> initialRules = {
            {L"z ⇄ zh", "fuzzy_z_zh"}, {L"c ⇄ ch", "fuzzy_c_ch"}, {L"s ⇄ sh", "fuzzy_s_sh"},
            {L"n ⇄ l", "fuzzy_n_l"},   {L"f ⇄ h", "fuzzy_f_h"},   {L"r ⇄ l", "fuzzy_r_l"}};
        const std::vector<std::pair<const wchar_t *, const char *>> finalRules = {{L"an ⇄ ang", "fuzzy_an_ang"},
                                                                                  {L"en ⇄ eng", "fuzzy_en_eng"},
                                                                                  {L"in ⇄ ing", "fuzzy_in_ing"},
                                                                                  {L"ian ⇄ iang", "fuzzy_ian_iang"},
                                                                                  {L"uan ⇄ uang", "fuzzy_uan_uang"}};
        std::vector<VisualPtr> initials;
        for (const auto &[label, key] : initialRules)
            initials.push_back(BindCheck(context, label, std::string("input.") + key));
        std::vector<VisualPtr> finals;
        for (const auto &[label, key] : finalRules)
            finals.push_back(BindCheck(context, label, std::string("input.") + key));
        auto initialList = OptionList(initials);
        auto finalList = OptionList(finals);
        s->fuzzyRules = {std::make_shared<Dimmable>(initialList), std::make_shared<Dimmable>(finalList)};
        s->fuzzyHint = std::make_shared<Hideable>(DisabledHint(), false);
        auto details = Col({Description(msime::i18n::trw(msime::i18n::StringId::settings_input_s_b7afce66), 0.0f),
                            Padded(MakeSubTitle(msime::i18n::trw(msime::i18n::StringId::settings_input_s_f58a76b8)),
                                   {0.0f, 2.0f, 0.0f, 2.0f}),
                            s->fuzzyRules[0],
                            Padded(MakeSubTitle(msime::i18n::trw(msime::i18n::StringId::settings_input_s_2cb90386)),
                                   {0.0f, 2.0f, 0.0f, 2.0f}),
                            s->fuzzyRules[1], s->fuzzyHint});
        auto section = MakeToggleSection(msime::i18n::trw(msime::i18n::StringId::settings_input_s_64fe6835), details);
        s->quanpinSections.push_back(
            AddHideableSection(page, Col({std::make_shared<SettingRow>(section.expander, master), section.details})));
    }

    // ---- 全拼候选词调频 ----
    s->quanpinSections.push_back(
        AddHideableSection(page, frequencySection(msime::i18n::trw(msime::i18n::StringId::settings_input_s_3f8d451e),
                                                  pinyinFrequencyNote, "frequency_adjustment.mode")));

    // ---- 以词定字 ----
    {
        s->wordKeysBrackets = PaddedRadio(s->wordKeys->Add(L"[ / ]", "brackets"));
        s->wordKeysMinusEqual = PaddedRadio(s->wordKeys->Add(L"- / =", "minus_equal"));
        s->wordKeys->SetValue("brackets");
        s->wordKeysMinusEqual->SetDisabled(true);
        s->wordKeys->SetOnChanged(
            [model](const std::string &value) { model->Update("input.word_to_character_keys", value); });
        auto keys = std::make_shared<TopRuled>(
            Col({MakeSubTitle(msime::i18n::trw(msime::i18n::StringId::settings_input_s_9bc8ec2b)),
                 OptionList({s->wordKeysBrackets, s->wordKeysMinusEqual})}),
            16.0f);
        keys->SetMargin({0.0f, 18.0f, 0.0f, 0.0f});
        page.AddSection(Col({MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_26a02e22),
                                     msime::i18n::trw(msime::i18n::StringId::settings_input_s_2ccb01db),
                                     Toggle(context, "input.word_to_character")),
                             keys}));
    }

    page.AddSection(MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_218962a0),
                            msime::i18n::trw(msime::i18n::StringId::settings_input_s_ae09ff42),
                            Toggle(context, "input.escape_keeps_selected_word")));
    page.AddSection(MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_6de176c9),
                            msime::i18n::trw(msime::i18n::StringId::settings_input_s_35a8daed),
                            Toggle(context, "input.enter_learns_english_word")));
    // 英文候选模式的补空格、音标与释义在「翻译与英文候选」页。

    // ---- 固定标点 ----
    {
        auto follow = PaddedRadio(
            s->punctuationLock->Add(msime::i18n::trw(msime::i18n::StringId::settings_input_s_eab67e84), "follow"));
        auto chinese = PaddedRadio(
            s->punctuationLock->Add(msime::i18n::trw(msime::i18n::StringId::settings_input_s_150f4889), "chinese"));
        auto english = PaddedRadio(
            s->punctuationLock->Add(msime::i18n::trw(msime::i18n::StringId::settings_input_s_48eab3b8), "english"));
        s->punctuationLock->SetValue("follow");
        s->punctuationLock->SetOnChanged(
            [model](const std::string &value) { model->Update("input.punctuation_lock", value); });
        page.AddSection(Col({MakeTitle(msime::i18n::trw(msime::i18n::StringId::settings_input_s_656a41cf)),
                             Description(msime::i18n::trw(msime::i18n::StringId::settings_input_s_3513672d)),
                             OptionList({follow, chinese, english})}));
    }

    // ---- 顿号自定义 ----
    {
        std::vector<VisualPtr> keys;
        for (auto &check :
             AtLeastOneChecks(context, {{msime::i18n::trw(msime::i18n::StringId::settings_input_s_55978026),
                                         "input.enumeration_comma_backslash"},
                                        {msime::i18n::trw(msime::i18n::StringId::settings_input_s_79a8b6e5),
                                         "input.enumeration_comma_slash"}}))
            keys.push_back(check);
        page.AddSection(
            Col({MakeTitle(msime::i18n::trw(msime::i18n::StringId::settings_input_s_551a3c72)),
                 Description(msime::i18n::trw(msime::i18n::StringId::settings_input_s_bfcef6e5)), OptionList(keys)}));
    }

    // ---- 智能标点 ----
    {
        auto master = BindToggle(context, "input.smart_punctuation");
        auto option = [s, &context](const char *path) {
            auto toggle = BindToggle(context, path);
            s->smartOptions.push_back(toggle);
            return toggle;
        };
        s->smartHint = std::make_shared<Hideable>(DisabledHint(), false);
        auto details = Col({Description(msime::i18n::trw(msime::i18n::StringId::settings_input_s_1af2e95a), 0.0f),
                            DetailsRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_02c2a61e),
                                       msime::i18n::trw(msime::i18n::StringId::settings_input_s_27218531),
                                       option("input.smart_punctuation_space_convert")),
                            DetailsRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_af9d8a7d),
                                       msime::i18n::trw(msime::i18n::StringId::settings_input_s_669307c9),
                                       option("input.smart_punctuation_repeat_to_chinese")),
                            DetailsRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_320c6b8e),
                                       msime::i18n::trw(msime::i18n::StringId::settings_input_s_a0f7f0e9),
                                       option("input.smart_punctuation_direct_digit")),
                            DetailsRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_000533b7),
                                       msime::i18n::trw(msime::i18n::StringId::settings_input_s_b14b1e4f),
                                       option("input.smart_punctuation_direct_letter")),
                            s->smartHint});
        auto section = MakeToggleSection(msime::i18n::trw(msime::i18n::StringId::settings_input_s_3e51e72f), details);
        page.AddSection(Col({std::make_shared<SettingRow>(section.expander, master), section.details}));
    }

    page.AddSection(MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_d63d08df),
                            msime::i18n::trw(msime::i18n::StringId::settings_input_s_589d5561),
                            Toggle(context, "input.paired_punctuation")));
    page.AddSection(
        MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_9415bbe1), L"",
                BindDropdown(context, "input.default_ime_mode",
                             Options({{"chinese", msime::i18n::trw(msime::i18n::StringId::tray_chinese)},
                                      {"english", msime::i18n::trw(msime::i18n::StringId::tray_english)}}))));
    page.AddSection(MakeRow(
        msime::i18n::trw(msime::i18n::StringId::settings_input_s_a63172c4), L"",
        BindDropdown(context, "input.ime_mode_scope",
                     Options({{"app", msime::i18n::trw(msime::i18n::StringId::settings_input_s_9221581b)},
                              {"global", msime::i18n::trw(msime::i18n::StringId::settings_input_s_f6ad2504)}}))));
    page.AddSection(
        MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_329d4a1c), L"",
                BindDropdown(context, "input.character_set",
                             Options({{"simplified", msime::i18n::trw(msime::i18n::StringId::tray_simplified)},
                                      {"traditional", msime::i18n::trw(msime::i18n::StringId::tray_traditional)}}))));

    // ---- Snapshot -> page (config-sync.ts) ----
    context.OnConfig([s, state, model, host]() {
        (void)state;
        const std::string mode = model->GetString("input.mode") == "japanese" ? "japanese" : "chinese";
        s->modeGroup->SetValue(mode);
        s->mode = mode;
        const std::string schema = model->GetString("input.schema");
        if (schema == "quanpin" || schema == "shuangpin" || schema == "wubi" || schema == "zhuyin")
        {
            s->schemeGroup->SetValue(schema);
            s->schema = schema;
        }
        s->SyncSections();
        s->japaneseGroup->SetValue("romaji");

        // Custom shuangpin schemas follow the built-in ones; broken ones are listed greyed out.
        if (const Json *schemas = model->Find("input.custom_shuangpin_schemas"); schemas && schemas->is_array())
        {
            std::vector<DropdownOption> options = BuiltinShuangpin();
            size_t broken = 0;
            size_t count = 0;
            for (const Json &entry : *schemas)
            {
                if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_string() ||
                    !entry.contains("name") || !entry["name"].is_string())
                    continue;
                ++count;
                const bool error = !entry.value("error", std::string()).empty();
                broken += error ? 1 : 0;
                options.push_back({Widen(entry["name"].get<std::string>()), entry["id"].get<std::string>(), error, {}});
            }
            if (options.size() != s->shuangpin->GetOptions().size() || count > 0)
            {
                s->shuangpin->SetOptions(std::move(options));
                s->shuangpin->SetValue(model->GetString("input.shuangpin_schema"));
            }
            if (s->shuangpinRefreshPending)
            {
                s->shuangpinRefreshPending = false;
                PageTimers::Stop(s->shuangpinRefreshTimer);
                if (count == 0)
                    host->ShowToast(msime::i18n::trw(msime::i18n::StringId::settings_input_s_833a2382), true);
                else if (broken > 0)
                    host->ShowToast(
                        std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_input_s_9ea6b41a)) +
                            std::to_wstring(count) +
                            std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_input_s_befb2a37)) +
                            std::to_wstring(broken) +
                            std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_input_s_1ee1b6ad)),
                        false);
                else
                    host->ShowToast(
                        std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_input_s_a8292e6d)) +
                            std::to_wstring(count) +
                            std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_input_s_75b9c1cf)),
                        true);
            }
        }
        if (const Json *directory = model->Find("input.custom_shuangpin_directory");
            directory && directory->is_string())
        {
            s->shuangpinDirectory->SetText(
                std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_input_s_38ab33bf)) +
                Widen(directory->get<std::string>()));
            s->shuangpinDirectoryBox->SetVisible(true);
        }

        // 以词定字: a key pair that pages candidates cannot also pick characters.
        if (const Json *paging = model->Find("general.paging_brackets"); paging && paging->is_boolean())
            s->wordKeysBrackets->SetDisabled(paging->get<bool>());
        if (const Json *paging = model->Find("general.paging_minus_equal"); paging && paging->is_boolean())
            s->wordKeysMinusEqual->SetDisabled(paging->get<bool>());
        if (const Json *keys = model->Find("input.word_to_character_keys"); keys && keys->is_string())
            s->wordKeys->SetValue(keys->get<std::string>());
        const std::string lock = model->GetString("input.punctuation_lock");
        if (lock == "follow" || lock == "chinese" || lock == "english")
            s->punctuationLock->SetValue(lock);

        if (const Json *smart = model->Find("input.smart_punctuation"); smart && smart->is_boolean())
        {
            for (auto &toggle : s->smartOptions)
                toggle->SetDisabled(!smart->get<bool>());
            s->smartHint->SetVisible(!smart->get<bool>());
        }
        if (const Json *fuzzy = model->Find("input.fuzzy_pinyin"); fuzzy && fuzzy->is_boolean())
        {
            for (auto &rules : s->fuzzyRules)
                rules->SetDisabled(!fuzzy->get<bool>());
            s->fuzzyHint->SetVisible(!fuzzy->get<bool>());
        }
    });

    return page.Build();
}

namespace
{
// 一边的在线翻译服务面板：六家服务各一块（只显示所选那家）、缺凭据的提示和「测试配置」。
void BuildTranslationServicePanel(PageContext &context, TranslationServicePanel &panel)
{
    TranslationServicePanel *p = &panel;
    SettingsModel *model = &context.model;
    p->context = &context;
    auto heading = [](std::wstring title, std::wstring description) {
        auto block = MakeTitleBlock(std::move(title), std::move(description));
        block->SetMargin({0.0f, 14.0f, 0.0f, 0.0f});
        return block;
    };
    auto field = [p, model](const char *id, const char *path, std::wstring label, std::wstring placeholder,
                            bool secret) {
        auto f = std::make_shared<ApiField>(std::move(label), std::move(placeholder), secret, false);
        const std::string configPath = path;
        const std::string fieldId = id;
        f->SetOnCommit([p, model, configPath, fieldId](const std::wstring &text) {
            model->Update(configPath, Narrow(text));
            p->SyncWarning();
            if (p->onFieldCommitted)
                p->onFieldCommitted(fieldId, text);
        });
        p->fields[id] = f;
        return f;
    };
    auto grid = [](std::vector<std::pair<VisualPtr, bool>> items) {
        auto g = std::make_shared<FieldGrid>();
        for (const auto &[item, wide] : items)
            g->Add(item, wide);
        g->SetMargin({0.0f, 14.0f, 0.0f, 0.0f});
        return g;
    };

    auto tencent = Col(
        {heading(msime::i18n::trw(msime::i18n::StringId::settings_input_s_885b0ee0),
                 msime::i18n::trw(msime::i18n::StringId::settings_input_s_10dd4e77)),
         grid({{field("tencentTmtSecretId", "tencent_tmt.secret_id", L"SecretId", L"AKID...", false), false},
               {field("tencentTmtSecretKey", "tencent_tmt.secret_key", L"SecretKey", L"SecretKey", true), false}})});
    auto aliyun = Col(
        {heading(msime::i18n::trw(msime::i18n::StringId::settings_input_s_214ad9f8),
                 msime::i18n::trw(msime::i18n::StringId::settings_input_s_fa793fe7)),
         grid({{field("aliyunAccessKeyId", "aliyun_mt.secret_id", L"AccessKey ID", L"LTAI...", false), false},
               {field("aliyunAccessKeySecret", "aliyun_mt.secret_key", L"AccessKey Secret", L"AccessKey Secret", true),
                false}})});
    auto niutrans = Col({heading(msime::i18n::trw(msime::i18n::StringId::settings_input_s_74cb3fcb),
                                 msime::i18n::trw(msime::i18n::StringId::settings_input_s_c3ed2688)),
                         grid({{field("niutransAppId", "niutrans.app_id", L"APP ID",
                                      msime::i18n::trw(msime::i18n::StringId::settings_input_s_7d72f7ed), false),
                                false},
                               {field("niutransApiKey", "niutrans.apikey", L"API Key", L"apikey", true), false}})});
    auto custom = Col({heading(msime::i18n::trw(msime::i18n::StringId::settings_input_s_33e71100),
                               msime::i18n::trw(msime::i18n::StringId::settings_input_s_c617df35)),
                       grid({{field("customTranslationEndpoint", "custom_translation.endpoint",
                                    msime::i18n::trw(msime::i18n::StringId::settings_input_s_29f5babe),
                                    L"https://example.com/translate", false),
                              true},
                             {field("customTranslationApiKey", "custom_translation.api_key",
                                    msime::i18n::trw(msime::i18n::StringId::settings_input_s_0bd35ce7),
                                    msime::i18n::trw(msime::i18n::StringId::settings_input_s_8b03f365), true),
                              true}})});
    std::vector<DropdownOption> bilibiliModels;
    for (const auto &info : BilibiliTranslation::Models())
        bilibiliModels.push_back({info.label, info.id});
    Dropdown::Options modelWidth;
    modelWidth.minWidth = 240.0f;
    modelWidth.menuMinWidth = 240.0f;
    auto bilibiliModel = BindDropdown(context, "bilibili_translate.model", std::move(bilibiliModels), modelWidth);
    auto bilibili =
        Col({heading(msime::i18n::trw(msime::i18n::StringId::settings_input_s_e11dd840),
                     msime::i18n::trw(msime::i18n::StringId::settings_input_s_a741d92e)),
             std::make_shared<Divider>(Divider::Kind::Option),
             LanguageRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_87502f39),
                         msime::i18n::trw(msime::i18n::StringId::settings_input_s_f591d8b9), bilibiliModel)});
    p->aiSummary =
        std::make_shared<ApiField>(msime::i18n::trw(msime::i18n::StringId::settings_input_s_8c0a7000),
                                   msime::i18n::trw(msime::i18n::StringId::settings_input_s_63595e95), false, true);
    auto ai = Col({heading(msime::i18n::trw(msime::i18n::StringId::settings_input_s_55e8d2c4),
                           msime::i18n::trw(msime::i18n::StringId::settings_input_s_1ff542c2)),
                   grid({{p->aiSummary, true}})});
    p->providerFields["bilibili"] = std::make_shared<Hideable>(bilibili, true);
    p->providerFields["tencent"] = std::make_shared<Hideable>(tencent, false);
    p->providerFields["aliyun"] = std::make_shared<Hideable>(aliyun, false);
    p->providerFields["niutrans"] = std::make_shared<Hideable>(niutrans, false);
    p->providerFields["custom"] = std::make_shared<Hideable>(custom, false);
    p->providerFields["ai"] = std::make_shared<Hideable>(ai, false);

    TextStyle warningStyle;
    warningStyle.size = kFontCaption;
    p->warning =
        std::make_shared<Label>(msime::i18n::trw(msime::i18n::StringId::settings_input_s_fb0fe76b), warningStyle);
    p->warning->SetColor(Hex(0xD7A64A));
    p->warning->SetMargin({0.0f, 10.0f, 0.0f, 0.0f});
    p->warningBox = std::make_shared<Hideable>(p->warning, false);
    p->credentialTest = std::make_unique<CredentialTest>(
        context, [p]() { return "translation." + p->provider; }, [p]() { return p->TestConfig(); },
        [p]() -> Json {
            if (p->provider != "ai")
                return p->TestConfig();
            // 把当前生效的服务商配置摊平成页面字段，凭据测试据此判断「测试期间配置是否改过」，
            // 宿主再用同一份字段去发请求。
            const voice_fields::ActiveAiConfig state = p->AiState();
            return Json{{"provider", state.provider},
                        {"endpoint", state.endpoint},
                        {"token", state.token},
                        {"model", state.model}};
        });
    p->view = Col({p->providerFields["bilibili"], p->providerFields["tencent"], p->providerFields["aliyun"],
                   p->providerFields["niutrans"], p->providerFields["custom"], p->providerFields["ai"], p->warningBox,
                   p->credentialTest->View()});
}
} // namespace

VisualPtr BuildTranslationPage(PageContext &context)
{
    auto state = std::make_shared<TranslationPage>();
    TranslationPage *s = state.get();
    SettingsModel *model = &context.model;
    PageBuilder page(msime::i18n::trw(msime::i18n::StringId::settings_nav_translation));

    Dropdown::Options language;
    language.minWidth = 140.0f;
    language.menuMinWidth = 140.0f;
    const auto providerOptions = [] {
        return Options({{"bilibili", msime::i18n::trw(msime::i18n::StringId::settings_input_s_da1fd957)},
                        {"tencent", msime::i18n::trw(msime::i18n::StringId::settings_input_s_88f4c71e)},
                        {"aliyun", msime::i18n::trw(msime::i18n::StringId::settings_input_s_20ef379b)},
                        {"niutrans", msime::i18n::trw(msime::i18n::StringId::settings_input_s_cfdf20f3)},
                        {"custom", msime::i18n::trw(msime::i18n::StringId::settings_input_s_08ac80a6)},
                        {"ai", msime::i18n::trw(msime::i18n::StringId::settings_input_s_9efe3ead)}});
    };
    const std::wstring serviceHint = msime::i18n::trw(msime::i18n::StringId::settings_input_s_7a2fa67d);
    const auto option = [] { return std::make_shared<Divider>(Divider::Kind::Option); };
    // 两边选了同一家时，一边改了凭据，另一边的输入框和提示跟着变。
    s->chinese.onFieldCommitted = [s](const std::string &id, const std::wstring &text) {
        s->english.fields[id]->SetText(text);
        s->english.SyncWarning();
    };
    s->english.onFieldCommitted = [s](const std::string &id, const std::wstring &text) {
        s->chinese.fields[id]->SetText(text);
        s->chinese.SyncWarning();
    };
    BuildTranslationServicePanel(context, s->chinese);
    BuildTranslationServicePanel(context, s->english);

    // ---- 中文候选翻译 ----
    {
        auto master = std::make_shared<ToggleSwitch>(false);
        auto target =
            BindDropdown(context, "tencent_tmt.target_language",
                         Options({{"en", msime::i18n::trw(msime::i18n::StringId::settings_input_s_e2c72f15)},
                                  {"fr", msime::i18n::trw(msime::i18n::StringId::settings_input_s_c50fca21)},
                                  {"ja", msime::i18n::trw(msime::i18n::StringId::settings_input_s_cb145f80)},
                                  {"es", msime::i18n::trw(msime::i18n::StringId::settings_input_s_89a1c93f)},
                                  {"ru", msime::i18n::trw(msime::i18n::StringId::settings_input_s_39fd386a)},
                                  {"de", msime::i18n::trw(msime::i18n::StringId::settings_input_s_ba99e16a)},
                                  {"ko", msime::i18n::trw(msime::i18n::StringId::settings_input_s_ed5ea6fe)},
                                  {"th", msime::i18n::trw(msime::i18n::StringId::settings_input_s_6236a5cc)},
                                  {"vi", msime::i18n::trw(msime::i18n::StringId::settings_input_s_c560bc11)},
                                  {"it", msime::i18n::trw(msime::i18n::StringId::settings_input_s_cf53b21a)}}),
                         language, ValueKind::String, [s](const std::string &value) { s->SyncTarget(value); });
        auto provider = BindDropdown(context, "translation.provider", providerOptions(), language, ValueKind::String,
                                     [s](const std::string &value) {
                                         s->chinese.provider = TranslationServicePanel::KnownProvider(value);
                                         s->chinese.Sync();
                                     });
        s->chinesePhoneticsRow = std::make_shared<Hideable>(
            Col({option(), LanguageRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_d41b1cc1),
                                       msime::i18n::trw(msime::i18n::StringId::settings_input_s_176b9eb1),
                                       BindToggle(context, "general.candidate_translation_phonetics"))}),
            true);
        s->chineseOptionsBlock = std::make_shared<Dimmable>(
            Col({LanguageRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_43cc55b8),
                             msime::i18n::trw(msime::i18n::StringId::settings_input_s_f7fbef5b), target),
                 s->chinesePhoneticsRow, option(),
                 LanguageRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_f2973531),
                             msime::i18n::trw(msime::i18n::StringId::settings_input_s_7d3af794),
                             BindToggle(context, "general.candidate_translation_show_pos")),
                 option(),
                 LanguageRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_dbc15f46),
                             msime::i18n::trw(msime::i18n::StringId::settings_input_s_19681a46),
                             BindToggle(context, "general.candidate_translation_single_sense")),
                 option(),
                 LanguageRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_a218f8ea), serviceHint, provider),
                 s->chinese.view}));
        s->translationsToggle = master;
        master->SetOnChanged([s, model](bool on) {
            model->Update("general.candidate_translations", on);
            s->Sync();
        });
        page.AddSection(Col({MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_e4c17395),
                                     msime::i18n::trw(msime::i18n::StringId::settings_input_s_1e05f942), master),
                             option(), s->chineseOptionsBlock}));
    }

    // ---- 英文候选翻译 ----
    {
        auto master = std::make_shared<ToggleSwitch>(false);
        // 英文候选可选的目标语种：中文，加上中文候选那边除英语外的语种。
        auto target =
            BindDropdown(context, "translation.english_target_language",
                         Options({{"zh", msime::i18n::trw(msime::i18n::StringId::tray_chinese)},
                                  {"fr", msime::i18n::trw(msime::i18n::StringId::settings_input_s_c50fca21)},
                                  {"ja", msime::i18n::trw(msime::i18n::StringId::settings_input_s_cb145f80)},
                                  {"es", msime::i18n::trw(msime::i18n::StringId::settings_input_s_89a1c93f)},
                                  {"ru", msime::i18n::trw(msime::i18n::StringId::settings_input_s_39fd386a)},
                                  {"de", msime::i18n::trw(msime::i18n::StringId::settings_input_s_ba99e16a)},
                                  {"ko", msime::i18n::trw(msime::i18n::StringId::settings_input_s_ed5ea6fe)},
                                  {"th", msime::i18n::trw(msime::i18n::StringId::settings_input_s_6236a5cc)},
                                  {"vi", msime::i18n::trw(msime::i18n::StringId::settings_input_s_c560bc11)},
                                  {"it", msime::i18n::trw(msime::i18n::StringId::settings_input_s_cf53b21a)}}),
                         language);
        auto provider = BindDropdown(context, "translation.english_provider", providerOptions(), language,
                                     ValueKind::String, [s](const std::string &value) {
                                         s->english.provider = TranslationServicePanel::KnownProvider(value);
                                         s->english.Sync();
                                     });
        s->englishOptionsBlock = std::make_shared<Dimmable>(
            Col({LanguageRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_43cc55b8),
                             msime::i18n::trw(msime::i18n::StringId::settings_input_s_c5e9122d), target),
                 option(),
                 LanguageRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_f2973531),
                             msime::i18n::trw(msime::i18n::StringId::settings_input_s_7d3af794),
                             BindToggle(context, "general.english_candidate_translation_show_pos")),
                 option(),
                 LanguageRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_dbc15f46),
                             msime::i18n::trw(msime::i18n::StringId::settings_input_s_19681a46),
                             BindToggle(context, "general.english_candidate_translation_single_sense")),
                 option(),
                 LanguageRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_a218f8ea), serviceHint, provider),
                 s->english.view}));
        s->englishTranslationsToggle = master;
        master->SetOnChanged([s, model](bool on) {
            model->Update("general.english_candidate_translations", on);
            s->Sync();
        });
        page.AddSection(Col({MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_d81cd738),
                                     msime::i18n::trw(msime::i18n::StringId::settings_input_s_45fb121a), master),
                             option(), s->englishOptionsBlock}));
    }

    // ---- 英文候选模式 ----
    page.AddSection(MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_645a1efd),
                            msime::i18n::trw(msime::i18n::StringId::settings_input_s_35d663e4),
                            Toggle(context, "general.english_candidate_phonetics")));
    page.AddSection(MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_input_s_be3c8fce),
                            msime::i18n::trw(msime::i18n::StringId::settings_input_s_68170fa2),
                            Toggle(context, "input.english_commit_with_space")));

    context.OnConfig([s, state, model]() {
        (void)state;
        if (const Json *translations = model->Find("general.candidate_translations");
            translations && translations->is_boolean())
            s->translationsToggle->SetChecked(translations->get<bool>());
        if (const Json *translations = model->Find("general.english_candidate_translations");
            translations && translations->is_boolean())
            s->englishTranslationsToggle->SetChecked(translations->get<bool>());
        s->chinese.provider = TranslationServicePanel::KnownProvider(model->GetString("translation.provider"));
        const std::string englishProvider = model->GetString("translation.english_provider");
        s->english.provider =
            englishProvider.empty() ? s->chinese.provider : TranslationServicePanel::KnownProvider(englishProvider);
        const std::string target = model->GetString("tencent_tmt.target_language");
        s->SyncTarget(target.empty() ? "en" : target);
        s->chinese.LoadFields();
        s->english.LoadFields();
        s->Sync();
    });

    return page.Build();
}
void AddSentenceSection(PageBuilder &page, PageContext &context)
{
    auto state = std::make_shared<SentenceSection>();
    SentenceSection *s = state.get();
    SettingsModel *model = &context.model;
    HostServices *host = &context.host;

    // ---- 整句候选 ----
    {
        // 按需下载的模型：紧贴在各自开关下面，标题带折叠箭头，默认折叠。标题比上面开关的标题小一号，
        // 读起来是那个开关的附属项。
        auto downloadSection = [](std::wstring title, std::wstring description, const ModelRow &row) {
            TextStyle titleStyle = SubItemTitleStyle();
            titleStyle.size = 13.0f;
            auto expander = MakeExpander(std::move(title), titleStyle);
            auto list = Col({row.view}, 10.0f);
            list->SetMargin({0.0f, 6.0f, 0.0f, 0.0f});
            auto body = Col({MakeDescription(std::move(description)), list});
            body->SetMargin({18.0f, 4.0f, 10.0f, 0.0f});
            auto details = std::make_shared<Hideable>(body, false);
            BindExpander(expander, details);
            return Padded(Col({expander, details}), {0.0f, 0.0f, 0.0f, 10.0f});
        };

        s->lattice = MakeModelRow(context, "", msime::i18n::trw(msime::i18n::StringId::settings_input_s_89069b03),
                                  msime::i18n::trw(msime::i18n::StringId::settings_input_s_a4439c8c), "", false,
                                  "latticeModelDownload", "latticeModelImport", "latticeModelDelete");
        auto latticeSection =
            downloadSection(msime::i18n::trw(msime::i18n::StringId::settings_input_s_d03eae48),
                            msime::i18n::trw(msime::i18n::StringId::settings_input_s_3d721861), s->lattice);
        s->latticeToggle = BindToggle(context, "association.sentence_wordlattice");

        s->neural = MakeModelRow(context, "", msime::i18n::trw(msime::i18n::StringId::settings_input_s_419bd3e6),
                                 msime::i18n::trw(msime::i18n::StringId::settings_input_s_820b76bf), "", false,
                                 "neuralModelDownload", "neuralModelImport", "neuralModelDelete");
        auto neuralSection =
            downloadSection(msime::i18n::trw(msime::i18n::StringId::settings_input_s_6124cd78),
                            msime::i18n::trw(msime::i18n::StringId::settings_input_s_dd03f48a), s->neural);
        s->neuralToggle = BindToggle(context, "association.sentence_neural_desktop");

        s->collocationList = std::make_shared<Column>(10.0f);
        s->collocationList->SetMargin({0.0f, 6.0f, 0.0f, 0.0f});
        auto collocationBlock = Col(
            {MakeSubTitle(msime::i18n::trw(msime::i18n::StringId::settings_input_s_9172bb8e)),
             MakeDescription(msime::i18n::trw(msime::i18n::StringId::settings_input_s_f7a92980)), s->collocationList});
        collocationBlock->SetMargin({0.0f, 0.0f, 10.0f, 0.0f});
        s->collocationToggle = BindToggle(context, "association.sentence_collocation_enabled");

        auto content = Col({FrequencyRow(SubBlock(msime::i18n::trw(msime::i18n::StringId::settings_input_s_46ac6d83),
                                                  msime::i18n::trw(msime::i18n::StringId::settings_input_s_36e98d92)),
                                         s->latticeToggle),
                            latticeSection,
                            FrequencyRow(SubBlock(msime::i18n::trw(msime::i18n::StringId::settings_input_s_81fd8c2c),
                                                  msime::i18n::trw(msime::i18n::StringId::settings_input_s_0e155018)),
                                         Toggle(context, "association.sentence_google")),
                            FrequencyRow(SubBlock(msime::i18n::trw(msime::i18n::StringId::settings_input_s_019b6c82),
                                                  msime::i18n::trw(msime::i18n::StringId::settings_input_s_6974bd24)),
                                         s->neuralToggle),
                            neuralSection,
                            FrequencyRow(SubBlock(msime::i18n::trw(msime::i18n::StringId::settings_input_s_9095e25d),
                                                  msime::i18n::trw(msime::i18n::StringId::settings_input_s_3328844a)),
                                         Toggle(context, "association.sentence_neural_keyboard")),
                            FrequencyRow(SubBlock(msime::i18n::trw(msime::i18n::StringId::settings_input_s_f4a92c7c),
                                                  msime::i18n::trw(msime::i18n::StringId::settings_input_s_1a5415ba)),
                                         Toggle(context, "association.context_candidate_rerank")),
                            FrequencyRow(SubBlock(msime::i18n::trw(msime::i18n::StringId::settings_input_s_ba8c9783),
                                                  msime::i18n::trw(msime::i18n::StringId::settings_input_s_30bc187e)),
                                         Toggle(context, "association.prefix_completion")),
                            FrequencyRow(SubBlock(msime::i18n::trw(msime::i18n::StringId::settings_input_s_7bc45306),
                                                  msime::i18n::trw(msime::i18n::StringId::settings_input_s_d7b75803)),
                                         Toggle(context, "association.sentence_show_next_on_duplicate")),
                            FrequencyRow(SubBlock(msime::i18n::trw(msime::i18n::StringId::settings_input_s_f98fd576),
                                                  msime::i18n::trw(msime::i18n::StringId::settings_input_s_e9952ad9)),
                                         Toggle(context, "association.sentence_source_badge")),
                            Padded(collocationBlock, {0.0f, 10.0f, 0.0f, 10.0f}),
                            FrequencyRow(SubBlock(msime::i18n::trw(msime::i18n::StringId::settings_input_s_7bcc3d79),
                                                  msime::i18n::trw(msime::i18n::StringId::settings_input_s_d466513f)),
                                         s->collocationToggle),
                            // 这一节里唯一联网的一项。它跟 AI 联想无关：不要 Token，也不用选服务商，
                            // 默认还开着，所以必须留一个能点得到的地方。
                            FrequencyRow(SubBlock(msime::i18n::trw(msime::i18n::StringId::settings_input_s_3f133a54),
                                                  msime::i18n::trw(msime::i18n::StringId::settings_input_s_4d4e569e)),
                                         Toggle(context, "general.cloud_candidates"))});
        content->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        page.AddSection(Col({MakeTitleBlock(msime::i18n::trw(msime::i18n::StringId::settings_nav_ai),
                                            msime::i18n::trw(msime::i18n::StringId::settings_input_s_8900b46d)),
                             content}));
    }

    context.OnConfig([s, state, model, host, &context]() {
        (void)state;
        // Lattice language model row. Server 映射着 sc.lm 时删除只留标记（deletePending），
        // 下载按钮换成「重启输入法」，重启后 Server 在映射前把文件删掉。
        {
            const Json *status = model->Find("association.sentence_wordlattice_model_status");
            const std::string stateName = StateOf(status);
            const bool busy = IsBusy(stateName);
            const bool deletePending = status && status->is_object() && status->value("deletePending", false);
            s->lattice.status->SetText(deletePending
                                           ? msime::i18n::trw(msime::i18n::StringId::settings_input_s_7acbdadb)
                                           : StatusText(status));
            s->lattice.download->SetText(deletePending
                                             ? msime::i18n::trw(msime::i18n::StringId::tray_restart)
                                             : msime::i18n::trw(msime::i18n::StringId::settings_input_s_2b9d0131));
            s->lattice.download->SetOnClick(deletePending ? s->lattice.restartAction : s->lattice.downloadAction);
            s->lattice.download->SetDisabled(!deletePending && (stateName == "ready" || busy));
            s->lattice.importBox->SetVisible(stateName != "ready" && !deletePending);
            s->lattice.import->SetDisabled(busy);
            s->lattice.removeBox->SetVisible(stateName == "ready");
            const std::string url = model->GetString("association.sentence_wordlattice_model_url");
            const bool showLink = !url.empty() && stateName != "ready" && !deletePending;
            if (showLink != s->latticeLinkShown || url != s->latticeUrl)
            {
                s->latticeLinkShown = showLink;
                s->latticeUrl = url;
                s->lattice.name->SetSpans(NameSpans(msime::i18n::trw(msime::i18n::StringId::settings_input_s_89069b03),
                                                    msime::i18n::trw(msime::i18n::StringId::settings_input_s_a4439c8c),
                                                    showLink, [model, url]() { model->Post("openExternalUrl", url); }));
            }
            // 模型没就绪时开关置灰并显示为关：Server 那边同样只在模型在时才出 Trigram 整句。
            // 绑定已按配置值设过一次，这里在它之后跑，只需在未就绪时覆盖成关。
            const bool ready = stateName == "ready";
            s->latticeToggle->SetDisabled(!ready);
            if (!ready)
                s->latticeToggle->SetChecked(false);
            // 待重启期间也轮询：点「重启」后 Server 删掉文件，下一份快照就回到「未下载」。
            if ((busy || deletePending) && s->latticePoll == 0)
                s->latticePoll = PageTimers::Start(host->Hwnd(), 2000, true,
                                                   [model]() { model->Post("latticeModelStatusRequest"); });
            else if (!busy && !deletePending)
                PageTimers::Stop(s->latticePoll);
        }

        // Neural model row (applyNeuralModelStatus).
        {
            const Json *status = model->Find("association.sentence_neural_desktop_model_status");
            const std::string stateName = StateOf(status);
            const bool busy = IsBusy(stateName);
            // state 说的是新版；updateAvailable = 新版没落位而旧版 model-v1 还在，引擎照样在用旧版。
            // 所以「可用」看两者，下载按钮在这种情况下就是「更新」。
            const bool update_available = UpdateAvailable(status);
            const bool usable = stateName == "ready" || update_available;
            std::wstring statusText = StatusText(status);
            if (update_available && !busy)
                statusText =
                    stateName == "error"
                        ? statusText + std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_input_s_b8c48d2b))
                        : msime::i18n::trw(msime::i18n::StringId::settings_input_s_1b3e451e);
            s->neural.status->SetText(statusText);
            s->neural.download->SetText(update_available
                                            ? msime::i18n::trw(msime::i18n::StringId::settings_input_s_d9db02d0)
                                            : msime::i18n::trw(msime::i18n::StringId::settings_input_s_2b9d0131));
            s->neural.download->SetDisabled(stateName == "ready" || busy);
            s->neural.importBox->SetVisible(stateName != "ready");
            s->neural.import->SetDisabled(busy);
            s->neural.removeBox->SetVisible(usable);
            const std::string url = model->GetString("association.sentence_neural_desktop_model_url");
            const bool showLink = !url.empty() && stateName != "ready";
            if (showLink != s->neuralLinkShown || url != s->neuralUrl)
            {
                s->neuralLinkShown = showLink;
                s->neuralUrl = url;
                s->neural.name->SetSpans(NameSpans(msime::i18n::trw(msime::i18n::StringId::settings_input_s_419bd3e6),
                                                   msime::i18n::trw(msime::i18n::StringId::settings_input_s_820b76bf),
                                                   showLink, [model, url]() { model->Post("openExternalUrl", url); }));
            }
            // 同 Trigram：没有可用模型时置灰并显示为关，引擎在模型缺席时本来也不重排。
            s->neuralToggle->SetDisabled(!usable);
            if (!usable)
                s->neuralToggle->SetChecked(false);
            if (busy && s->neuralPoll == 0)
                s->neuralPoll =
                    PageTimers::Start(host->Hwnd(), 2000, true, [model]() { model->Post("neuralModelStatusRequest"); });
            else if (!busy)
                PageTimers::Stop(s->neuralPoll);
        }

        // Collocation rows (seedCollocationRows + applyCollocationModelStatus).
        {
            const Json *catalog = model->Find("association.sentence_collocation_catalog");
            if (s->collocationRows.empty() && catalog && catalog->is_array() && !catalog->empty())
            {
                for (const Json &entry : *catalog)
                {
                    if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_string())
                        continue;
                    const std::string id = entry["id"].get<std::string>();
                    std::wstring meta;
                    for (const char *key : {"sizeHint", "license"})
                    {
                        const std::string part = entry.value(key, std::string());
                        if (part.empty())
                            continue;
                        if (!meta.empty())
                            meta += L" · ";
                        meta += Widen(part);
                    }
                    ModelRow row = MakeModelRow(context, id, Widen(entry.value("displayName", id)), meta,
                                                entry.value("url", std::string()), true, "collocationModelDownload",
                                                "collocationModelImport", "collocationModelDelete");
                    if (msimeui::Window *window = context.host.Window())
                        row.view->Attach(window);
                    s->collocationList->Add(row.view);
                    s->collocationRows.push_back(std::move(row));
                }
            }
            const Json *statuses = model->Find("association.sentence_collocation_model_status");
            const std::string active = model->GetString("association.sentence_collocation_model");
            bool anyBusy = false;
            bool anyPending = false;
            if (statuses && statuses->is_object())
            {
                for (const auto &item : statuses->items())
                {
                    anyBusy = anyBusy || IsBusy(StateOf(&item.value()));
                    anyPending = anyPending || UpdatePending(&item.value());
                }
            }
            for (ModelRow &row : s->collocationRows)
            {
                const Json *status =
                    statuses && statuses->is_object() && statuses->contains(row.id) ? &(*statuses)[row.id] : nullptr;
                const std::string stateName = StateOf(status);
                const bool pending = UpdatePending(status);
                const bool update_available = UpdateAvailable(status);
                row.status->SetText(StatusText(status));
                // 每次快照都重设按钮文本和动作，避免上一次的「更新 / 重启」残留到别的状态。
                // 待重启时按钮直接变成可点的「重启」，点下去走设置页已有的 restartServer。
                row.download->SetText(
                    pending ? msime::i18n::trw(msime::i18n::StringId::tray_restart)
                            : (update_available ? msime::i18n::trw(msime::i18n::StringId::settings_input_s_d9db02d0)
                                                : msime::i18n::trw(msime::i18n::StringId::settings_input_s_2b9d0131)));
                row.download->SetOnClick(pending ? row.restartAction : row.downloadAction);
                row.download->SetDisabled(pending ? false : ((stateName == "ready" && !update_available) || anyBusy));
                row.importBox->SetVisible(stateName != "ready");
                row.import->SetDisabled(anyBusy);
                row.removeBox->SetVisible(stateName == "ready");
                row.radio->SetState(active == row.id, stateName != "ready");
            }
            const Json *activeStatus =
                statuses && statuses->is_object() && statuses->contains(active) ? &(*statuses)[active] : nullptr;
            s->collocationToggle->SetDisabled(StateOf(activeStatus) != "ready");
            // 待重启期间也轮询：点「重启」后 Server 落位完，下一份快照就能把按钮恢复成「下载」。
            if ((anyBusy || anyPending) && s->collocationPoll == 0)
                s->collocationPoll = PageTimers::Start(host->Hwnd(), 2000, true,
                                                       [model]() { model->Post("collocationModelStatusRequest"); });
            else if (!anyBusy && !anyPending)
                PageTimers::Stop(s->collocationPoll);
        }
    });
}
} // namespace native_settings
