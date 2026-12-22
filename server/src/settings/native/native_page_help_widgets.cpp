#include "settings/native/native_page_help_widgets.h"

#include "settings/native/native_settings_icons.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Fonts.h"
#include "msimeui/Window.h"

#include <dwrite_1.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace native_settings
{
namespace
{
bool Hit(msimeui::Window *window, const msimeui::Visual &visual, const POINT &point)
{
    return window && visual.HitTest(window->ClientPixelsToDips(point));
}
} // namespace

TextStyle DocStyle(float size, DWRITE_FONT_WEIGHT weight, float lineHeight, bool wrap)
{
    TextStyle style;
    style.size = size;
    style.weight = weight;
    style.lineHeight = lineHeight;
    style.wrap = wrap;
    return style;
}

TextStyle MonoStyle(float size, DWRITE_FONT_WEIGHT weight)
{
    TextStyle style;
    style.size = size;
    style.weight = weight;
    style.family = L"Consolas";
    return style;
}

std::shared_ptr<Label> MakeLabel(std::wstring text, TextStyle style, TextRole role)
{
    return std::make_shared<Label>(std::move(text), std::move(style), role);
}

// ---------------------------------------------------------------------------------
PaddedSection::PaddedSection(VisualPtr child, Thickness padding) : Section(std::move(child)), cssPadding_(padding)
{
}

SizeF PaddedSection::Measure(const SizeF &availableSize)
{
    const float border = CssBorder();
    padding_ = {cssPadding_.left + border, cssPadding_.top + border, cssPadding_.right + border,
                cssPadding_.bottom + border};
    return msimeui::Container::Measure(availableSize);
}

// ---------------------------------------------------------------------------------
CssButton::CssButton(std::wstring text, Style style)
    : text_(std::move(text)), style_(style), fill_(style.transitionMs), border_(style.transitionMs),
      text_color_(style.transitionMs)
{
}

void CssButton::SetText(std::wstring text)
{
    if (text == text_)
        return;
    text_ = std::move(text);
    InvalidateMeasure();
    InvalidateVisual();
}

void CssButton::SetOnClick(std::function<void()> handler)
{
    onClick_ = std::move(handler);
}

void CssButton::SetDisabled(bool disabled)
{
    if (disabled_ == disabled)
        return;
    disabled_ = disabled;
    if (disabled)
        pressed_ = false;
    InvalidateVisual();
}

namespace
{
// Reshaped Button, size medium: 28px tall, 12px padding, the 12px medium label, 4px radius.
// The pages' old per-rule sizes give way to it; only the look (solid primary, outline,
// outline critical) and a design-given minimum width remain.
TextStyle CssButtonText()
{
    TextStyle style = ControlStyle();
    style.weight = kWeightMedium;
    return style;
}
} // namespace

SizeF CssButton::Measure(const SizeF &availableSize)
{
    const float padding = style_.compact ? 16.0f : 24.0f;
    const float width = std::max(style_.minWidth, MeasureTextWidth(text_, CssButtonText()) + padding);
    return {std::min(width, availableSize.width), style_.compact ? 26.0f : 28.0f};
}

void CssButton::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void CssButton::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const bool hot = (hovered_ || pressed_) && !disabled_;
    const D2D1_COLOR_F outlineFill = hot ? Over(p.bgNeutralFaded, p.bgElevationBase) : p.bgElevationBase;
    D2D1_COLOR_F fill = outlineFill;
    D2D1_COLOR_F border = p.borderNeutral;
    D2D1_COLOR_F text = p.fgNeutral;
    switch (style_.look)
    {
    case Look::Secondary:
        break;
    case Look::Accent:
    case Look::StatsPrimary:
        fill = hot ? p.bgPrimaryHighlighted : p.bgPrimary;
        border = D2D1::ColorF(0, 0.0f);
        text = p.onPrimary;
        break;
    case Look::StatsDanger:
        border = p.borderCriticalFaded;
        text = p.fgCritical;
        break;
    }
    if (disabled_)
    {
        const bool solid = style_.look == Look::Accent || style_.look == Look::StatsPrimary;
        fill = solid ? p.bgDisabled : p.bgDisabledFaded;
        border = solid ? D2D1::ColorF(0, 0.0f) : p.borderDisabled;
        text = p.fgDisabled;
    }
    fill_.SetTarget(fill, window_);
    border_.SetTarget(border, window_);
    text_color_.SetTarget(text, window_);
    const float radius = style_.rounded ? bounds_.height * 0.5f : 4.0f;
    FillRounded(dr, bounds_, radius, fill_.Value(window_));
    const D2D1_COLOR_F stroke = border_.Value(window_);
    if (stroke.a > 0.0f)
        StrokeRounded(dr, bounds_, radius, stroke, 1.0f);
    DrawTextInRect(dr, text_, CssButtonText(), bounds_, text_color_.Value(window_), true);
}
bool CssButton::IsFocusable() const
{
    return !disabled_;
}

bool CssButton::OnMouseDown(const POINT &point, WPARAM)
{
    pressed_ = !disabled_ && Hit(window_, *this, point);
    InvalidateVisual();
    return pressed_;
}

bool CssButton::OnMouseUp(const POINT &point, WPARAM)
{
    if (!pressed_)
        return false;
    pressed_ = false;
    InvalidateVisual();
    if (!disabled_ && Hit(window_, *this, point) && onClick_)
    {
        // A handler that closes the dialog destroys this button and onClick_ mid-call.
        const auto handler = onClick_;
        handler();
    }
    return true;
}

void CssButton::OnMouseEnter()
{
    hovered_ = true;
    InvalidateVisual();
}

void CssButton::OnMouseLeave()
{
    hovered_ = false;
    pressed_ = false;
    InvalidateVisual();
}

HCURSOR CssButton::GetCursor() const
{
    return LoadCursor(nullptr, disabled_ ? IDC_ARROW : IDC_HAND);
}

// ---------------------------------------------------------------------------------
TitleNoteRow::TitleNoteRow(std::wstring title, std::wstring note)
{
    title_ = MakeTitle(std::move(title));
    TextStyle style = DocStyle(12.0f);
    style.wrap = true;
    note_ = MakeLabel(std::move(note), style, TextRole::Subtle);
    AddChild(title_);
    AddChild(note_);
}

SizeF TitleNoteRow::Measure(const SizeF &availableSize)
{
    titleSize_ = title_->MeasureInLayout(availableSize);
    const float room = std::max(availableSize.width - titleSize_.width - 10.0f, 0.0f);
    noteSize_ = note_->MeasureInLayout({room, availableSize.height});
    // A flex item that had to wrap shrinks to the room it got, not to its longest line.
    if (noteSize_.height > LineHeight(DocStyle(12.0f)) + 0.5f)
        noteSize_.width = room;
    return {availableSize.width, std::max(titleSize_.height, noteSize_.height)};
}

void TitleNoteRow::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    title_->ArrangeInLayout({finalRect.x, finalRect.y + (finalRect.height - titleSize_.height) * 0.5f, titleSize_.width,
                             titleSize_.height});
    note_->ArrangeInLayout({finalRect.x + finalRect.width - noteSize_.width,
                            finalRect.y + (finalRect.height - noteSize_.height) * 0.5f, noteSize_.width,
                            noteSize_.height});
}

void TitleNoteRow::Render(msimeui::DeviceResources &dr)
{
    title_->Render(dr);
    note_->Render(dr);
}

// ---------------------------------------------------------------------------------
StyledInput::StyledInput(std::wstring placeholder, float fontSize) : fontSize_(fontSize)
{
    box_ = std::make_shared<msimeui::TextBox>(30.0f, std::move(placeholder));
    box_->SetFontSize(fontSize);
    box_->SetPlaceholderFontSize(fontSize);
    box_->SetOnFocusChanged([this](bool focused) {
        focused_ = focused;
        appliedTheme_ = -1;
        if (!focused)
        {
            const std::wstring text = box_->GetText();
            if (text != committed_)
            {
                committed_ = text;
                if (onCommit_)
                {
                    const auto handler = onCommit_;
                    handler(text);
                }
            }
        }
        InvalidateVisual();
    });
    box_->SetOnSubmit([this]() {
        const std::wstring text = box_->GetText();
        if (text != committed_)
        {
            committed_ = text;
            if (onCommit_)
            {
                const auto handler = onCommit_;
                handler(text);
            }
        }
    });
    SetChild(box_);
}

void StyledInput::SetText(const std::wstring &text)
{
    if (focused_)
        return;
    committed_ = text;
    box_->SetText(text);
}

std::wstring StyledInput::GetText() const
{
    return box_->GetText();
}

bool StyledInput::IsFocused() const
{
    return focused_;
}

void StyledInput::SetDisabled(bool disabled)
{
    disabled_ = disabled;
    box_->SetEnabled(!disabled);
    appliedTheme_ = -1;
    InvalidateVisual();
}

void StyledInput::SetInvalid(bool invalid)
{
    if (invalid_ == invalid)
        return;
    invalid_ = invalid;
    appliedTheme_ = -1;
    InvalidateVisual();
}

void StyledInput::SetPlaceholder(std::wstring placeholder)
{
    box_->SetPlaceholderText(std::move(placeholder));
}

void StyledInput::SetOnCommit(std::function<void(const std::wstring &)> handler)
{
    onCommit_ = std::move(handler);
}

void StyledInput::ApplyAppearance()
{
    const Palette &p = CurrentPalette();
    appliedTheme_ = p.light ? 1 : 0;
    msimeui::TextBox::Appearance appearance;
    // TextField size="medium" (outline): elevation-base fill, neutral border, 4px radius,
    // 28px tall; primary border while focused, critical while invalid, disabled tones when off.
    appearance.cornerRadius = 4.0f;
    appearance.borderWidth = CssBorder();
    appearance.paddingX = 10.0f;
    appearance.paddingY = std::max((28.0f - LineHeight(DocStyle(fontSize_))) * 0.5f - CssBorder(), 0.0f);
    appearance.fill = disabled_ ? Over(p.bgDisabledFaded, p.bgElevationBase) : p.bgElevationBase;
    appearance.border = invalid_ ? p.borderCritical : (disabled_ ? p.borderDisabled : p.borderNeutral);
    appearance.focusBorder = p.borderPrimary;
    appearance.text = disabled_ ? p.fgDisabled : p.text;
    appearance.selection = WithAlpha(p.accent, 0.45f);
    appearance.placeholder = disabled_ ? p.fgDisabled : p.textSubtle;
    appearance.fontFamily = UiFontFamily();
    box_->SetAppearance(appearance);
}

SizeF StyledInput::Measure(const SizeF &availableSize)
{
    const float height = 28.0f;
    box_->SetPreferredHeight(height);
    box_->MeasureInLayout({availableSize.width, height});
    return {availableSize.width, height};
}

void StyledInput::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    box_->ArrangeInLayout(finalRect);
}

void StyledInput::Render(msimeui::DeviceResources &dr)
{
    if (appliedTheme_ != (CurrentPalette().light ? 1 : 0))
        ApplyAppearance();
    box_->Render(dr);
}

// ---------------------------------------------------------------------------------
namespace
{
std::map<UINT_PTR, UiTimer *> &Timers()
{
    static std::map<UINT_PTR, UiTimer *> timers;
    return timers;
}
} // namespace

UiTimer::UiTimer(HWND hwnd, UINT intervalMs, std::function<void()> tick) : hwnd_(hwnd), tick_(std::move(tick))
{
    const UINT_PTR id = reinterpret_cast<UINT_PTR>(this);
    Timers()[id] = this;
    SetTimer(hwnd_, id, intervalMs, &UiTimer::Proc);
}

UiTimer::~UiTimer()
{
    const UINT_PTR id = reinterpret_cast<UINT_PTR>(this);
    KillTimer(hwnd_, id);
    Timers().erase(id);
}

void CALLBACK UiTimer::Proc(HWND, UINT, UINT_PTR id, DWORD)
{
    const auto it = Timers().find(id);
    if (it == Timers().end())
        return;
    // Copied: the tick may destroy the timer.
    const std::function<void()> tick = it->second->tick_;
    if (tick)
        tick();
}

namespace
{
struct BackgroundJob
{
    std::string result;
    std::function<void(const std::string &)> callback;
};

// Only touched on the window thread; the worker hands its job back by id.
std::map<WPARAM, std::shared_ptr<BackgroundJob>> &Jobs()
{
    static std::map<WPARAM, std::shared_ptr<BackgroundJob>> jobs;
    return jobs;
}
} // namespace

UINT BackgroundJobMessage()
{
    static const UINT message = RegisterWindowMessageW(L"MetasequoiaImeSettings.BackgroundJobDone");
    return message;
}

void CompleteBackgroundJob(WPARAM id)
{
    const auto it = Jobs().find(id);
    if (it == Jobs().end())
        return;
    const std::shared_ptr<BackgroundJob> job = it->second;
    Jobs().erase(it);
    if (job->callback)
        job->callback(job->result);
}

void RunInBackground(HWND hwnd, std::function<std::string()> work, std::function<void(const std::string &)> done)
{
    static WPARAM nextId = 0;
    const WPARAM id = ++nextId;
    auto job = std::make_shared<BackgroundJob>();
    job->callback = std::move(done);
    Jobs()[id] = job;
    // The result comes back as a posted message rather than through a polling timer:
    // Windows holds back WM_TIMER for a window that is covered or minimized, which left
    // the about page's update check hanging until the next input arrived.
    std::thread([hwnd, id, job = std::move(job), work = std::move(work)]() {
        std::string result;
        try
        {
            result = work();
        }
        catch (...)
        {
        }
        job->result = std::move(result);
        PostMessageW(hwnd, BackgroundJobMessage(), id, 0);
    }).detach();
}

// ---------------------------------------------------------------------------------
// Document pages (msime-design `.doc-*`)
// ---------------------------------------------------------------------------------
namespace
{
// The doc-card clips its rows (`overflow: hidden`) to its 10px radius inside the 1px border.
constexpr float kDocCardInnerRadius = 9.0f;

// One path, so a translucent fill is not darkened where a rounded and a square piece would overlap.
void FillCornerRounded(msimeui::DeviceResources &dr, const RectF &rect, float radius, bool top, bool bottom,
                       const D2D1_COLOR_F &color)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    if (!target || rect.width <= 0.0f || rect.height <= 0.0f || color.a <= 0.0f)
        return;
    if (!top && !bottom)
    {
        FillRect(dr, rect, color);
        return;
    }
    ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(color);
    ComPtr<ID2D1Factory> factory;
    target->GetFactory(factory.GetAddressOf());
    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    if (!brush || !factory || FAILED(factory->CreatePathGeometry(path.GetAddressOf())) ||
        FAILED(path->Open(sink.GetAddressOf())))
        return;
    const float r = std::min(radius, std::min(rect.width, rect.height) * 0.5f);
    const float rt = top ? r : 0.0f;
    const float rb = bottom ? r : 0.0f;
    const float l = rect.x, t = rect.y, rr = rect.x + rect.width, b = rect.y + rect.height;
    const auto arc = [&](float x, float y, float size) {
        if (size > 0.0f)
            sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(x, y), D2D1::SizeF(size, size), 0.0f,
                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    };
    sink->BeginFigure(D2D1::Point2F(l, t + rt), D2D1_FIGURE_BEGIN_FILLED);
    arc(l + rt, t, rt);
    sink->AddLine(D2D1::Point2F(rr - rt, t));
    arc(rr, t + rt, rt);
    sink->AddLine(D2D1::Point2F(rr, b - rb));
    arc(rr - rb, b, rb);
    sink->AddLine(D2D1::Point2F(l + rb, b));
    arc(l, b - rb, rb);
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    target->FillGeometry(path.Get(), brush);
}

constexpr float kDocArrowSize = 16.0f;
} // namespace

DocIconTile::DocIconTile(std::string_view markup, Look look) : markup_(markup), look_(look)
{
}

SizeF DocIconTile::Measure(const SizeF &)
{
    return {look_.size, look_.size};
}

void DocIconTile::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void DocIconTile::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const RectF box = {bounds_.x, bounds_.y, look_.size, look_.size};
    FillRounded(dr, box, look_.radius, p.bgNeutralFaded);
    if (look_.border)
        StrokeRounded(dr, box, look_.radius, p.borderNeutralFaded, CssBorder());
    const RectF icon = {box.x + (box.width - look_.iconWidth) * 0.5f, box.y + (box.height - look_.iconHeight) * 0.5f,
                        look_.iconWidth, look_.iconHeight};
    switch (look_.ink)
    {
    case Ink::Original: {
        static std::map<const char *, std::string> copies;
        auto it = copies.find(markup_.data());
        if (it == copies.end())
            it = copies.emplace(markup_.data(), std::string(markup_)).first;
        DrawSvg(dr, it->second, icon);
        break;
    }
    case Ink::Fixed:
        DrawIcon(dr, markup_, icon, look_.color);
        break;
    case Ink::Neutral:
        DrawIcon(dr, markup_, icon, p.fgNeutral);
        break;
    case Ink::Faded:
    default:
        DrawIcon(dr, markup_, icon, p.fgNeutralFaded);
        break;
    }
}

DocRow::DocRow(VisualPtr leading, VisualPtr body, VisualPtr trailing, Look look)
    : leading_(std::move(leading)), body_(std::move(body)), trailing_(std::move(trailing)), look_(look)
{
    if (leading_)
        AddChild(leading_);
    AddChild(body_);
    if (trailing_)
        AddChild(trailing_);
}

void DocRow::SetOnClick(std::function<void()> handler)
{
    onClick_ = std::move(handler);
}

SizeF DocRow::Measure(const SizeF &availableSize)
{
    const float inner = std::max(availableSize.width - look_.paddingX * 2.0f, 0.0f);
    float rest = inner;
    leadingSize_ = leading_ ? leading_->MeasureInLayout({inner, availableSize.height}) : SizeF{};
    if (leading_)
        rest -= leadingSize_.width + look_.gap;
    trailingSize_ = trailing_ ? trailing_->MeasureInLayout({std::max(rest, 0.0f), availableSize.height}) : SizeF{};
    if (trailing_)
        rest -= trailingSize_.width + look_.gap;
    if (look_.arrow)
        rest -= kDocArrowSize + look_.gap;
    bodySize_ = body_->MeasureInLayout({std::max(rest, 0.0f), availableSize.height});
    bodySize_.width = std::max(rest, 0.0f);
    const float content =
        std::max({leadingSize_.height, bodySize_.height, trailingSize_.height, look_.arrow ? kDocArrowSize : 0.0f});
    return {availableSize.width, std::max(look_.minHeight, content + look_.paddingY * 2.0f)};
}

void DocRow::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    const float top = finalRect.y + look_.paddingY;
    const float height = std::max(finalRect.height - look_.paddingY * 2.0f, 0.0f);
    const auto y = [&](float h) { return look_.alignTop ? top : top + (height - h) * 0.5f; };
    float x = finalRect.x + look_.paddingX;
    if (leading_)
    {
        leading_->ArrangeInLayout({x, y(leadingSize_.height), leadingSize_.width, leadingSize_.height});
        x += leadingSize_.width + look_.gap;
    }
    body_->ArrangeInLayout({x, y(bodySize_.height), bodySize_.width, bodySize_.height});
    if (trailing_)
    {
        float right = finalRect.x + finalRect.width - look_.paddingX;
        if (look_.arrow)
            right -= kDocArrowSize + look_.gap;
        trailing_->ArrangeInLayout(
            {right - trailingSize_.width, y(trailingSize_.height), trailingSize_.width, trailingSize_.height});
    }
}

void DocRow::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const bool hot = hovered_ && onClick_;
    if (look_.boxed)
    {
        // `.doc-resource`, `:hover` -> background-neutral and border-neutral.
        FillRounded(dr, bounds_, 8.0f, hot ? p.bgNeutral : p.bgNeutralFaded);
        StrokeRounded(dr, bounds_, 8.0f, hot ? p.borderNeutral : p.borderNeutralFaded, CssBorder());
    }
    else if (hot)
    {
        FillCornerRounded(dr, bounds_, kDocCardInnerRadius, look_.roundTop, look_.roundBottom, p.bgNeutralFaded);
    }
    if (look_.divider)
        FillRect(dr, {bounds_.x, bounds_.y, bounds_.width, CssBorder()}, p.borderDivider);
    if (leading_)
        leading_->Render(dr);
    body_->Render(dr);
    if (trailing_)
        trailing_->Render(dr);
    if (look_.arrow)
    {
        // `.doc-resource:hover .doc-resource-arrow { transform: translate(1px, -1px) }`.
        const float shift = hot && look_.boxed ? 1.0f : 0.0f;
        const float top =
            look_.alignTop ? bounds_.y + look_.paddingY : bounds_.y + (bounds_.height - kDocArrowSize) * 0.5f;
        DrawIcon(dr, icons::doc::kArrowUpRight,
                 {bounds_.x + bounds_.width - look_.paddingX - kDocArrowSize + shift, top - shift, kDocArrowSize,
                  kDocArrowSize},
                 hot ? p.fgNeutral : p.fgNeutralFaded);
    }
}

msimeui::Visual *DocRow::FindVisualAt(const PointF &point)
{
    if (onClick_)
        return HitTest(point) ? this : nullptr;
    return msimeui::Panel::FindVisualAt(point);
}

bool DocRow::OnMouseDown(const POINT &point, WPARAM)
{
    pressed_ = onClick_ && Hit(window_, *this, point);
    return pressed_;
}

bool DocRow::OnMouseUp(const POINT &point, WPARAM)
{
    if (!pressed_)
        return false;
    pressed_ = false;
    if (onClick_ && Hit(window_, *this, point))
    {
        // The handler may tear down the page that owns this row.
        const auto handler = onClick_;
        handler();
    }
    return true;
}

void DocRow::OnMouseEnter()
{
    hovered_ = true;
    InvalidateVisual();
}

void DocRow::OnMouseLeave()
{
    hovered_ = false;
    pressed_ = false;
    InvalidateVisual();
}

HCURSOR DocRow::GetCursor() const
{
    return LoadCursor(nullptr, onClick_ ? IDC_HAND : IDC_ARROW);
}

// ---------------------------------------------------------------------------------
namespace
{
constexpr float kKbdFontSize = 11.0f;
constexpr float kKbdPaddingX = 7.0f;
constexpr float kKbdHeight = 20.0f;
constexpr float kKbdSepMargin = 4.0f;

// Leading space on the first character of `range` and trailing space on its last.
void PadRange(IDWriteTextLayout *layout, DWRITE_TEXT_RANGE range, float leading, float trailing)
{
    ComPtr<IDWriteTextLayout1> layout1;
    if (range.length == 0 || FAILED(layout->QueryInterface(IID_PPV_ARGS(layout1.GetAddressOf()))))
        return;
    const UINT32 last = range.startPosition + range.length - 1;
    layout1->SetCharacterSpacing(leading, range.length == 1 ? trailing : 0.0f, 0.0f, {range.startPosition, 1});
    if (range.length > 1)
        layout1->SetCharacterSpacing(0.0f, trailing, 0.0f, {last, 1});
}
} // namespace

DocText::DocText(std::vector<Run> runs, float fontSize, float lineHeight, TextRole role)
    : runs_(std::move(runs)), fontSize_(fontSize), lineHeight_(lineHeight), role_(role)
{
}

IDWriteTextLayout *DocText::Get(float width)
{
    width = std::max(width, 1.0f);
    if (layout_ && width_ == width)
        return layout_.Get();
    layout_.Reset();
    width_ = width;
    IDWriteFactory *factory = DWriteFactory();
    if (!factory)
        return nullptr;
    ComPtr<IDWriteTextFormat> format;
    if (FAILED(factory->CreateTextFormat(UiFontFamily().c_str(), nullptr, kWeightRegular, DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL, fontSize_, L"zh-cn", format.GetAddressOf())))
        return nullptr;
    msimeui::ApplyUiFontFallback(factory, format.Get());
    std::wstring text;
    std::vector<std::pair<Kind, DWRITE_TEXT_RANGE>> spans;
    for (const Run &run : runs_)
    {
        const std::wstring shown = msimeui::DisplayText(run.text);
        if (run.kind != Kind::Plain)
            spans.push_back({run.kind, {static_cast<UINT32>(text.size()), static_cast<UINT32>(shown.size())}});
        text += shown;
    }
    if (FAILED(factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format.Get(), width, 100000.0f,
                                         layout_.GetAddressOf())))
        return nullptr;
    layout_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    for (const auto &[kind, range] : spans)
    {
        switch (kind)
        {
        case Kind::Code:
            StyleCodeRun(layout_.Get(), range, fontSize_ * kCodeFontScale);
            break;
        case Kind::Kbd:
            layout_->SetFontSize(kKbdFontSize, range);
            // padding 1px 7px inside the 1px border.
            PadRange(layout_.Get(), range, kKbdPaddingX + 1.0f, kKbdPaddingX + 1.0f);
            break;
        case Kind::KbdSep:
            layout_->SetFontSize(kKbdFontSize, range);
            PadRange(layout_.Get(), range, kKbdSepMargin, kKbdSepMargin);
            break;
        default:
            break;
        }
    }
    // line-height as a multiple of the font size, the extra space split above and below each line.
    if (lineHeight_ > 0.0f)
    {
        UINT32 count = 0;
        layout_->GetLineMetrics(nullptr, 0, &count);
        std::vector<DWRITE_LINE_METRICS> lines(std::max<UINT32>(count, 1));
        layout_->GetLineMetrics(lines.data(), static_cast<UINT32>(lines.size()), &count);
        if (count > 0 && lines[0].height > 0.0f)
        {
            const float spacing = fontSize_ * lineHeight_;
            layout_->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, spacing,
                                    lines[0].baseline + (spacing - lines[0].height) * 0.5f);
        }
    }
    spans_ = std::move(spans);
    return layout_.Get();
}

SizeF DocText::Measure(const SizeF &availableSize)
{
    IDWriteTextLayout *layout = Get(availableSize.width);
    if (!layout)
        return {};
    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);
    return {std::min(std::ceil(metrics.widthIncludingTrailingWhitespace), availableSize.width),
            std::ceil(metrics.height)};
}

void DocText::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void DocText::Render(msimeui::DeviceResources &dr)
{
    IDWriteTextLayout *layout = Get(bounds_.width);
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    if (!layout || !target)
        return;
    const Palette &p = CurrentPalette();
    for (const auto &[kind, range] : spans_)
    {
        if (kind == Kind::Code)
        {
            FillCodeBoxes(dr, layout, {bounds_.x, bounds_.y}, range, fontSize_ * kCodeFontScale);
            continue;
        }
        if (kind != Kind::Kbd)
            continue;
        // The key cap's text is foreground-neutral; the brush is set per frame so a theme switch
        // repaints it in the new color.
        if (ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(p.fgNeutral))
            layout->SetDrawingEffect(brush, range);
        UINT32 count = 0;
        layout->HitTestTextRange(range.startPosition, range.length, bounds_.x, bounds_.y, nullptr, 0, &count);
        std::vector<DWRITE_HIT_TEST_METRICS> runs(count);
        if (count == 0 || FAILED(layout->HitTestTextRange(range.startPosition, range.length, bounds_.x, bounds_.y,
                                                          runs.data(), count, &count)))
            continue;
        for (const DWRITE_HIT_TEST_METRICS &run : runs)
        {
            const float top = std::round(run.top + (run.height - kKbdHeight) * 0.5f);
            const RectF cap = {run.left, top, run.width, kKbdHeight};
            // box-shadow: 0 1px 0 border-neutral-faded under the cap; the cap's bottom edge is the
            // stronger border-neutral.
            FillRounded(dr, {cap.x, cap.y + 1.0f, cap.width, cap.height}, 5.0f, p.borderNeutralFaded);
            FillRounded(dr, cap, 5.0f, Over(p.bgNeutralFaded, p.bgElevationBase));
            StrokeRounded(dr, cap, 5.0f, p.borderNeutralFaded, CssBorder());
            FillRect(dr, {cap.x + 4.0f, cap.y + cap.height - CssBorder(), cap.width - 8.0f, CssBorder()},
                     p.borderNeutral);
        }
    }
    if (ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(RoleColor(role_)))
        target->DrawTextLayout(D2D1::Point2F(bounds_.x, bounds_.y), layout, brush,
                               D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

// ---------------------------------------------------------------------------------
DocChip::DocChip(std::wstring text) : text_(std::move(text))
{
}

namespace
{
TextStyle ChipText()
{
    TextStyle style;
    style.size = 11.0f;
    style.weight = kWeightRegular;
    return style;
}
} // namespace

SizeF DocChip::Measure(const SizeF &)
{
    return {MeasureTextWidth(text_, ChipText()) + 16.0f, 22.0f};
}

void DocChip::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void DocChip::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    FillRounded(dr, bounds_, 6.0f, p.bgNeutralFaded);
    DrawTextInRect(dr, text_, ChipText(), {bounds_.x + 8.0f, bounds_.y, bounds_.width - 16.0f, bounds_.height},
                   p.fgNeutralFaded);
}

// ---------------------------------------------------------------------------------
DocGrid::DocGrid(float minColumn, float gap) : minColumn_(minColumn), gap_(gap)
{
}

DocGrid &DocGrid::Add(VisualPtr child)
{
    AddChild(std::move(child));
    return *this;
}

size_t DocGrid::Columns(float width) const
{
    if (children_.empty())
        return 1;
    const auto fit = static_cast<size_t>(std::max(std::floor((width + gap_) / (minColumn_ + gap_)), 1.0f));
    // auto-fit collapses the empty tracks, so the items share the whole row.
    return std::min(fit, children_.size());
}

SizeF DocGrid::Measure(const SizeF &availableSize)
{
    const size_t columns = Columns(availableSize.width);
    const float cell = (availableSize.width - gap_ * static_cast<float>(columns - 1)) / static_cast<float>(columns);
    rowHeights_.assign((children_.size() + columns - 1) / columns, 0.0f);
    for (size_t i = 0; i < children_.size(); ++i)
    {
        const SizeF size = children_[i]->MeasureInLayout({std::max(cell, 0.0f), availableSize.height});
        rowHeights_[i / columns] = std::max(rowHeights_[i / columns], size.height);
    }
    float height = 0.0f;
    for (size_t row = 0; row < rowHeights_.size(); ++row)
        height += rowHeights_[row] + (row > 0 ? gap_ : 0.0f);
    return {availableSize.width, height};
}

void DocGrid::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    const size_t columns = Columns(finalRect.width);
    const float cell = (finalRect.width - gap_ * static_cast<float>(columns - 1)) / static_cast<float>(columns);
    float y = finalRect.y;
    for (size_t row = 0; row * columns < children_.size(); ++row)
    {
        const float height = row < rowHeights_.size() ? rowHeights_[row] : 0.0f;
        for (size_t column = 0; column < columns && row * columns + column < children_.size(); ++column)
            children_[row * columns + column]->ArrangeInLayout(
                {finalRect.x + (cell + gap_) * static_cast<float>(column), y, std::max(cell, 0.0f), height});
        y += height + gap_;
    }
}

void DocGrid::Render(msimeui::DeviceResources &dr)
{
    for (const auto &child : children_)
        child->Render(dr);
}

DocNoteCard::DocNoteCard(VisualPtr child) : msimeui::Container(std::move(child))
{
}

SizeF DocNoteCard::Measure(const SizeF &availableSize)
{
    const float border = CssBorder();
    padding_ = {border, border, border, border};
    return msimeui::Container::Measure(availableSize);
}

void DocNoteCard::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    // --rs-radius-large, as Section.
    constexpr float kRadius = 10.0f;
    FillRounded(dr, bounds_, kRadius, Over(p.bgNeutralFaded, p.bgPageFaded));
    StrokeRounded(dr, bounds_, kRadius, p.borderNeutralFaded, CssBorder());
    msimeui::Container::Render(dr);
}

std::shared_ptr<Column> MakeDocHeroBody(const std::wstring &eyebrow, const std::wstring &title,
                                        const std::wstring &text, float lineHeight)
{
    auto column = std::make_shared<Column>(4.0f);
    TextStyle eyebrowStyle = CaptionStyle();
    eyebrowStyle.weight = kWeightBold;
    eyebrowStyle.letterSpacing = eyebrowStyle.size * 0.08f;
    column->Add(MakeLabel(eyebrow, eyebrowStyle, TextRole::Muted));
    auto heading = MakeLabel(title, DocStyle(kFontPageTitle, kWeightBold), TextRole::Primary);
    IndexSettingTitle(heading, title, text);
    column->Add(heading);
    column->Add(MakeLabel(text, DocStyle(kFontBody, kWeightRegular, lineHeight, true), TextRole::Muted));
    return column;
}
} // namespace native_settings
