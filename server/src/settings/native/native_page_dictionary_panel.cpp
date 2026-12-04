#include "settings/native/native_page_dictionary_panel.h"
#include "msime_i18n/i18n.h"

#include "ipc/candidate_display_text.h"
#include "settings/foreign_dictionary.h"
#include "msimeui/DeviceResources.h"
#include "msimeui/Window.h"

#include <shobjidl.h>
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>

using Microsoft::WRL::ComPtr;

namespace native_settings
{
namespace
{
constexpr size_t kNone = static_cast<size_t>(-1);
constexpr size_t kPageSize = 100; // DICTIONARY_PAGE_SIZE
// DictInput's trailing control: the gap on each side of it, and half the divider's height.
constexpr float kTrailingInset = 5.0f;
constexpr float kDividerHalfHeight = 10.0f;

// 上一页的起点；第一页停在 0。
size_t PreviousPageOffset(size_t offset)
{
    return offset >= kPageSize ? offset - kPageSize : 0;
}

// Table cells inherit the body's 16px.
TextStyle CellStyle()
{
    TextStyle style;
    style.size = kFontDefault;
    return style;
}

TextStyle HeaderStyle()
{
    TextStyle style = CellStyle();
    style.weight = DWRITE_FONT_WEIGHT_MEDIUM;
    return style;
}

// `.dict-row-action` is a <button> without `font: inherit`: system font at 13.333px.
TextStyle ActionStyle()
{
    TextStyle style = ControlStyle();
    style.size = 13.333f;
    return style;
}

constexpr float kCheckSize = 18.0f;

// 表格里的勾选框，外观与 CheckOption 一致：18px 圆角框、2px 边框、勾选时实心加白勾。
void DrawCheckbox(msimeui::DeviceResources &dr, const RectF &box, bool checked, bool hot)
{
    const Palette &p = CurrentPalette();
    if (checked)
    {
        FillRounded(dr, box, 2.0f, p.checkboxChecked);
        StrokeRounded(dr, box, 2.0f, p.checkboxChecked, 2.0f);
        ID2D1RenderTarget *target = dr.GetRenderTarget();
        if (ID2D1SolidColorBrush *white = dr.GetSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)))
        {
            const PointF center = {box.x + 2.0f + 4.0f + 3.0f, box.y + 2.0f + 1.0f + 5.5f};
            D2D1_MATRIX_3X2_F previous;
            target->GetTransform(&previous);
            target->SetTransform(D2D1::Matrix3x2F::Rotation(45.0f) * D2D1::Matrix3x2F::Translation(center.x, center.y) *
                                 previous);
            target->FillRectangle(D2D1::RectF(1.0f, -5.5f, 3.0f, 5.5f), white);
            target->FillRectangle(D2D1::RectF(-3.0f, 3.5f, 3.0f, 5.5f), white);
            target->SetTransform(previous);
        }
        return;
    }
    StrokeRounded(dr, box, 2.0f, hot ? p.checkboxBorderHover : p.checkboxBorder, 2.0f);
}

// Single-line text clipped with an ellipsis (text-overflow: ellipsis).
void DrawCell(msimeui::DeviceResources &dr, const std::wstring &text, const TextStyle &style, const RectF &rect,
              const D2D1_COLOR_F &color, bool center)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    IDWriteFactory *factory = DWriteFactory();
    if (!target || !factory || text.empty() || rect.width <= 0.0f)
        return;
    ComPtr<IDWriteTextFormat> format;
    const std::wstring &family = style.family.empty() ? UiFontFamily() : style.family;
    if (FAILED(factory->CreateTextFormat(family.c_str(), nullptr, style.weight, DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL, style.size, msime::i18n::ActiveDirectWriteLocale(),
                                         format.GetAddressOf())))
        return;
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    format->SetTextAlignment(center ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    ComPtr<IDWriteInlineObject> ellipsis;
    if (!center && SUCCEEDED(factory->CreateEllipsisTrimmingSign(format.Get(), ellipsis.GetAddressOf())))
    {
        DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        format->SetTrimming(&trimming, ellipsis.Get());
    }
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format.Get(), rect.width,
                                         rect.height, layout.GetAddressOf())))
        return;
    if (ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(color))
        target->DrawTextLayout(D2D1::Point2F(rect.x, rect.y), layout.Get(), brush,
                               D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

msimeui::ScrollViewer::Appearance TableScrollbar()
{
    const Palette &p = CurrentPalette();
    msimeui::ScrollViewer::Appearance appearance;
    appearance.reservedWidth = 8.0f;
    appearance.trackWidth = 8.0f;
    appearance.thumbWidth = 8.0f;
    appearance.cornerRadius = 2.0f;
    appearance.drawTrack = false;
    appearance.thumbMinLength = 24.0f;
    appearance.thumbColor = p.scrollbarThumb;
    appearance.thumbHoverColor = p.scrollbarThumbHover;
    appearance.hoverThumbOnly = true;
    appearance.wheelStep = 100.0f;
    appearance.smoothScrollMs = 260.0;
    return appearance;
}

std::wstring DecodeDictionaryBytes(const std::string &bytes, bool &ok)
{
    ok = true;
    const auto widen = [&](const char *data, int size, UINT codePage, DWORD flags, std::wstring &out) {
        if (size == 0)
        {
            out.clear();
            return true;
        }
        const int length = MultiByteToWideChar(codePage, flags, data, size, nullptr, 0);
        if (length <= 0)
            return false;
        out.assign(static_cast<size_t>(length), L'\0');
        return MultiByteToWideChar(codePage, flags, data, size, out.data(), length) == length;
    };
    const unsigned char *raw = reinterpret_cast<const unsigned char *>(bytes.data());
    const int size = static_cast<int>(bytes.size());
    std::wstring text;
    if (size >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF)
    {
        ok = widen(bytes.data() + 3, size - 3, CP_UTF8, MB_ERR_INVALID_CHARS, text);
        return text;
    }
    if (size >= 2 && ((raw[0] == 0xFF && raw[1] == 0xFE) || (raw[0] == 0xFE && raw[1] == 0xFF)))
    {
        const bool bigEndian = raw[0] == 0xFE;
        for (int i = 2; i + 1 < size; i += 2)
        {
            const wchar_t unit = bigEndian ? static_cast<wchar_t>((raw[i] << 8) | raw[i + 1])
                                           : static_cast<wchar_t>(raw[i] | (raw[i + 1] << 8));
            text.push_back(unit);
        }
        return text;
    }
    if (widen(bytes.data(), size, CP_UTF8, MB_ERR_INVALID_CHARS, text))
        return text;
    if (widen(bytes.data(), size, 54936 /* GB18030 */, 0, text))
        return text;
    widen(bytes.data(), size, CP_UTF8, 0, text);
    return text;
}

std::wstring Trim(const std::wstring &text)
{
    const size_t first = text.find_first_not_of(L" \t\r\n　");
    if (first == std::wstring::npos)
        return {};
    const size_t last = text.find_last_not_of(L" \t\r\n　");
    return text.substr(first, last - first + 1);
}

// Number(value) of the page: empty is 0, anything that is not an integer is not sent.
std::optional<int64_t> ParseWeight(const std::wstring &text)
{
    const std::wstring trimmed = Trim(text);
    if (trimmed.empty())
        return 0;
    try
    {
        size_t used = 0;
        const double value = std::stod(trimmed, &used);
        if (used != trimmed.size() || !std::isfinite(value) || std::floor(value) != value)
            return std::nullopt;
        return static_cast<int64_t>(value);
    }
    catch (...)
    {
        return std::nullopt;
    }
}

std::wstring DictionaryLabel(const std::string &dictionary)
{
    if (dictionary == "quanpin")
        return msime::i18n::trw(msime::i18n::StringId::settings_dict_s_3a4e8335);
    if (dictionary == "wubi")
        return msime::i18n::trw(msime::i18n::StringId::settings_dict_s_031ab35d);
    if (dictionary == "wubi98")
        return msime::i18n::trw(msime::i18n::StringId::settings_dict_s_8fd48d83);
    if (dictionary == "wubixsj")
        return msime::i18n::trw(msime::i18n::StringId::settings_dict_s_edc1e7a4);
    if (dictionary == "english")
        return msime::i18n::trw(msime::i18n::StringId::settings_dict_s_4f550070);
    if (dictionary == "latin")
        return msime::i18n::trw(msime::i18n::StringId::settings_dict_s_46cad4fd);
    return {};
}
} // namespace

std::string WubiDictionaryId(const std::string &wubiSchema)
{
    if (wubiSchema == "wubi98" || wubiSchema == "wubixsj")
        return wubiSchema;
    return "wubi";
}

bool IsWubiDictionaryId(const std::string &dictionary)
{
    return dictionary == "wubi" || dictionary == "wubi98" || dictionary == "wubixsj";
}

std::wstring WubiDictionaryLabel(const std::string &dictionary)
{
    return IsWubiDictionaryId(dictionary) ? DictionaryLabel(dictionary) : std::wstring{};
}

// ---------------------------------------------------------------------------------
// PageCard
// ---------------------------------------------------------------------------------
PageCard::PageCard(VisualPtr child, Style style, Thickness padding)
    : msimeui::Container(std::move(child)), style_(style), inner_(padding)
{
}

SizeF PageCard::Measure(const SizeF &availableSize)
{
    const float border = CssBorder();
    padding_ = {inner_.left + border, inner_.top + border, inner_.right + border, inner_.bottom + border};
    return msimeui::Container::Measure(availableSize);
}

void PageCard::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const bool dict = style_ == Style::DictCard;
    const float radius = dict ? 12.0f : 8.0f;
    msimeui::ShadowPass passes[2] = {};
    for (int i = 0; i < p.cardShadowCount; ++i)
        passes[i] = {p.cardShadow[i].sigma, p.cardShadow[i].alpha, 0.0f, p.cardShadow[i].offsetY};
    shadow_.Render(dr.GetRenderTarget(), bounds_, radius, passes, static_cast<size_t>(p.cardShadowCount));
    FillRounded(dr, bounds_, radius, dict ? p.cardBgSolid : Over(p.cardBg, p.chromeBg));
    StrokeRounded(dr, bounds_, radius, dict ? p.borderStrong : p.border, 1.0f);
    msimeui::Container::Render(dr);
}

// ---------------------------------------------------------------------------------
// DictInput
// ---------------------------------------------------------------------------------
DictInput::DictInput(float fontSize, std::wstring placeholder)
{
    box_ = std::make_shared<msimeui::TextBox>(42.0f, std::move(placeholder));
    box_->SetMultiline(false);
    box_->SetFontSize(fontSize);
    box_->SetPlaceholderFontSize(fontSize);
    SetChild(box_);
}

std::wstring DictInput::GetText() const
{
    return box_->GetText();
}

void DictInput::SetText(const std::wstring &text)
{
    box_->SetText(text);
}

void DictInput::SetPlaceholder(std::wstring placeholder)
{
    box_->SetPlaceholderText(std::move(placeholder));
}

void DictInput::SetOnSubmit(std::function<void()> handler)
{
    box_->SetOnSubmit(std::move(handler));
}

void DictInput::SetMultiline(bool multiline)
{
    box_->SetMultiline(multiline);
    multiline_ = multiline;
    height_ = multiline ? 96.0f : 42.0f;
    box_->SetPreferredHeight(height_);
    appliedState_ = -1;
    InvalidateMeasure();
}

void DictInput::SetHeight(float height)
{
    if (multiline_ || height <= 0.0f)
        return;
    height_ = height;
    box_->SetPreferredHeight(height_);
    InvalidateMeasure();
}

void DictInput::ApplyAppearance(bool focused)
{
    const Palette &p = CurrentPalette();
    const int state = (focused ? 2 : 0) | (p.light ? 1 : 0);
    if (state == appliedState_)
        return;
    appliedState_ = state;
    msimeui::TextBox::Appearance appearance;
    appearance.cornerRadius = 8.0f;
    appearance.borderWidth = CssBorder();
    // Single line: padding 0 13px inside the 1px border, the line centered vertically.
    // Multi-line: padding 10px 11px, so the first line sits where the single-line boxes'
    // text does (about 10px under the border) instead of against the top border.
    appearance.paddingX = (multiline_ ? 11.0f : 13.0f) + CssBorder();
    appearance.paddingY = multiline_ ? 10.0f + CssBorder() : 0.0f;
    appearance.fill = focused ? p.controlBg : p.surfaceSunken;
    appearance.border = p.controlBorder;
    appearance.focusBorder = p.accent;
    appearance.text = p.text;
    appearance.selection = WithAlpha(p.accent, 0.45f);
    appearance.placeholder = p.textSubtle;
    appearance.fontFamily = UiFontFamily();
    box_->SetAppearance(appearance);
}

void DictInput::SetTrailing(VisualPtr trailing)
{
    if (trailing_)
        ReleaseChild(trailing_);
    trailing_ = std::move(trailing);
    if (trailing_)
        AdoptChild(trailing_);
    // The box draws the chrome itself so that it surrounds the trailing control too.
    box_->SetChromeVisible(!trailing_);
    InvalidateMeasure();
    InvalidateVisual();
}

SizeF DictInput::Measure(const SizeF &availableSize)
{
    if (!trailing_)
    {
        box_->MeasureInLayout(availableSize);
        return {availableSize.width, height_};
    }
    trailingSize_ = trailing_->MeasureInLayout({availableSize.width * 0.5f, height_});
    const float textWidth = std::max(availableSize.width - trailingSize_.width - kTrailingInset * 2.0f, 0.0f);
    box_->MeasureInLayout({textWidth, height_});
    return {availableSize.width, height_};
}

float DictInput::DividerX() const
{
    return bounds_.x + bounds_.width - CssBorder() - kTrailingInset - trailingSize_.width - kTrailingInset;
}

void DictInput::Arrange(const RectF &finalRect)
{
    if (!trailing_)
    {
        msimeui::Container::Arrange(finalRect);
        return;
    }
    bounds_ = finalRect;
    const float divider = DividerX();
    box_->ArrangeInLayout({bounds_.x, bounds_.y, std::max(divider - bounds_.x, 0.0f), bounds_.height});
    trailing_->ArrangeInLayout({divider + kTrailingInset, bounds_.y + (bounds_.height - trailingSize_.height) * 0.5f,
                                trailingSize_.width, trailingSize_.height});
}

void DictInput::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const bool focused = box_->IsFocused();
    ApplyAppearance(focused);
    if (focused)
    {
        // box-shadow: 0 0 0 2px color-mix(in srgb, var(--accent-color) 22%, transparent)
        FillRounded(dr, Inflate(bounds_, 2.0f), 10.0f, WithAlpha(p.accent, 0.22f));
    }
    if (!trailing_)
    {
        box_->Render(dr);
        return;
    }
    // The chrome TextBox would draw for `.dict-input`, around the text and the trailing control.
    FillRounded(dr, bounds_, 8.0f, focused ? p.controlBg : p.surfaceSunken);
    StrokeRounded(dr, bounds_, 8.0f, focused ? p.accent : p.controlBorder, CssBorder());
    box_->Render(dr);
    const float divider = DividerX();
    const float middle = bounds_.y + bounds_.height * 0.5f;
    DrawLine(dr, {divider, middle - kDividerHalfHeight}, {divider, middle + kDividerHalfHeight}, p.controlBorder,
             CssBorder());
    trailing_->Render(dr);
}

void DictInput::Attach(msimeui::Window *window)
{
    msimeui::Container::Attach(window);
    if (trailing_)
        trailing_->Attach(window);
}

msimeui::Visual *DictInput::FindVisualAt(const PointF &point)
{
    if (trailing_ && trailing_->HitTest(point))
        return trailing_->FindVisualAt(point);
    return msimeui::Container::FindVisualAt(point);
}

msimeui::Visual *DictInput::FindFocusableAt(const PointF &point)
{
    if (trailing_ && trailing_->HitTest(point))
        return trailing_->FindFocusableAt(point);
    return msimeui::Container::FindFocusableAt(point);
}

std::shared_ptr<Label> MakeDialogTitle(const std::wstring &title)
{
    TextStyle style;
    style.size = 20.0f;
    style.weight = DWRITE_FONT_WEIGHT_SEMI_BOLD;
    auto label = std::make_shared<Label>(title, style);
    // margin-bottom 20px collapses with the first field's 14px margin-top.
    label->SetMargin({0.0f, 0.0f, 0.0f, 6.0f});
    return label;
}

VisualPtr MakeDialogField(const std::wstring &label, const std::shared_ptr<DictInput> &input)
{
    auto column = std::make_shared<Column>(7.0f);
    column->SetMargin({0.0f, 14.0f, 0.0f, 0.0f});
    column->Add(std::make_shared<Label>(label, BodyStyle(), TextRole::Secondary));
    column->Add(input);
    return column;
}

// ---------------------------------------------------------------------------------
// Table
// ---------------------------------------------------------------------------------
namespace
{
struct DictColumnLayout
{
    std::array<bool, 3> shown;
    bool index = true;
    float budget = 0.0f;
    float percentSum = 0.0f;
};

// 正常宽度按原百分比排版，剩下的空白按 64:124 分给序号列和操作列（table-layout: fixed）。
// 放不下时整列收起，绝不把文字列压成空白：固定列（勾选 / 序号 / 操作）必须先留住，
// 否则它们会被滚动区裁掉，「删除」既看不见也点不到。
DictColumnLayout LayoutDictColumns(const DictColumns &columns, float width)
{
    DictColumnLayout layout{};
    for (size_t i = 0; i < 3; ++i)
        layout.shown[i] = columns.percents[i] > 0.0f;
    const size_t liveColumns = static_cast<size_t>(layout.shown[0]) + static_cast<size_t>(layout.shown[1]) +
                               static_cast<size_t>(layout.shown[2]);
    size_t remaining = liveColumns;

    const auto percentSum = [&]() {
        float sum = 0.0f;
        for (size_t i = 0; i < 3; ++i)
            sum += layout.shown[i] ? columns.percents[i] : 0.0f;
        return sum;
    };
    const auto textBudget = [&]() {
        const float fixed = kDictCheckColumn + (layout.index ? kDictIndexWidth : 0.0f) + kDictActionWidth;
        return std::max(width - fixed, 0.0f);
    };
    // 收起过列之后剩下的列把预算吃满，省下来的宽度不白留在操作列里。
    const auto budget = [&]() {
        const float available = textBudget();
        return remaining < liveColumns ? available : std::min(available, percentSum() * width);
    };
    const auto narrowest = [&]() {
        const float sum = percentSum();
        if (sum <= 0.0f)
            return std::numeric_limits<float>::max();
        float smallest = std::numeric_limits<float>::max();
        for (size_t i = 0; i < 3; ++i)
        {
            if (layout.shown[i])
                smallest = std::min(smallest, columns.percents[i] * budget() / sum);
        }
        return smallest;
    };

    // 收起的顺序：权重 → 编码 → 序号；词条最能说明这一行是什么，留到最后。
    while (narrowest() < kDictMinTextColumn)
    {
        if (remaining > 1 && layout.shown[2])
            layout.shown[2] = false;
        else if (remaining > 1 && layout.shown[0])
            layout.shown[0] = false;
        else if (layout.index)
            layout.index = false;
        else
            break;
        remaining = static_cast<size_t>(layout.shown[0]) + static_cast<size_t>(layout.shown[1]) +
                    static_cast<size_t>(layout.shown[2]);
    }

    layout.budget = budget();
    layout.percentSum = percentSum();
    return layout;
}
} // namespace

std::array<float, 7> DictColumns::Edges(float width) const
{
    const DictColumnLayout layout = LayoutDictColumns(*this, width);
    const float leftover = std::max(
        width - kDictCheckColumn - (layout.index ? kDictIndexWidth : 0.0f) - kDictActionWidth - layout.budget, 0.0f);
    const float indexWidth = layout.index ? kDictIndexWidth + leftover * 64.0f / 188.0f : 0.0f;
    // 表格比勾选列加操作列还窄时，操作列只能跟着缩——它是唯一还能救回一点点点击区域的东西，
    // 让它溢出到表外反而什么都点不到。
    const float actionLimit = std::max(width - kDictCheckColumn, 0.0f);
    const float actionWidth =
        std::min(kDictActionWidth + leftover * (layout.index ? 124.0f / 188.0f : 1.0f), actionLimit);
    const float unit = layout.percentSum > 0.0f ? layout.budget / layout.percentSum : 0.0f;

    std::array<float, 7> edges{};
    edges[0] = 0.0f;
    edges[1] = kDictCheckColumn;
    edges[2] = edges[1] + indexWidth;
    // 收起的列把右边界停在上一条边上，单元格宽度成了 0 或负值，DrawCell 直接不画。
    for (size_t i = 0; i < 3; ++i)
        edges[i + 3] = edges[i + 2] + (layout.shown[i] ? percents[i] * unit : 0.0f);
    edges[6] = std::max(edges[5] + actionWidth, width);
    return edges;
}

std::array<bool, 4> DictColumns::VisibleColumns(float width) const
{
    const DictColumnLayout layout = LayoutDictColumns(*this, width);
    return {layout.index, layout.shown[0], layout.shown[1], layout.shown[2]};
}

DictTableHeader::DictTableHeader(DictColumns columns) : columns_(columns)
{
}

void DictTableHeader::SetLabels(std::array<std::wstring, 4> labels)
{
    labels_ = std::move(labels);
    InvalidateVisual();
}

void DictTableHeader::SetScrollbarReserve(float width)
{
    if (reserve_ == width)
        return;
    reserve_ = width;
    InvalidateVisual();
}

void DictTableHeader::SetOnSelectAll(std::function<void()> handler)
{
    onSelectAll_ = std::move(handler);
}

void DictTableHeader::SetAllSelected(bool selected)
{
    if (allSelected_ == selected)
        return;
    allSelected_ = selected;
    InvalidateVisual();
}

RectF DictTableHeader::CheckRect() const
{
    const float top = bounds_.y + (bounds_.height - kCheckSize) * 0.5f;
    return {bounds_.x + (kDictCheckColumn - kCheckSize) * 0.5f, top, kCheckSize, kCheckSize};
}

bool DictTableHeader::HitCheck(const PointF &point) const
{
    return selectable_ && Contains(bounds_, point) && Contains(CheckRect(), point);
}

void DictTableHeader::SetSelectable(bool selectable)
{
    selectable_ = selectable;
    hovered_ = pressed_ = false;
    InvalidateVisual();
}

SizeF DictTableHeader::Measure(const SizeF &availableSize)
{
    // border-top of the wrap + 13px padding + line + 13px padding + border-bottom
    return {availableSize.width, CssBorder() + 13.0f + LineHeight(HeaderStyle()) + 13.0f + CssBorder()};
}

void DictTableHeader::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void DictTableHeader::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const float border = CssBorder();
    FillRect(dr, bounds_, p.tableHeaderBg);
    FillRect(dr, {bounds_.x, bounds_.y, bounds_.width, border}, p.border);
    FillRect(dr, {bounds_.x, bounds_.y + bounds_.height - border, bounds_.width, border}, p.tableBorder);
    const float width = std::max(bounds_.width - reserve_, 0.0f);
    const auto edges = columns_.Edges(width);
    const RectF row = {bounds_.x, bounds_.y + border, width, bounds_.height - border * 2.0f};
    if (selectable_)
        DrawCheckbox(dr, CheckRect(), allSelected_, hovered_);
    DrawCell(dr, msime::i18n::trw(msime::i18n::StringId::dict_table_col_no), HeaderStyle(),
             {row.x + edges[1] + 10.0f, row.y, edges[2] - edges[1] - 20.0f, row.height}, p.textMuted, true);
    for (size_t i = 0; i < 4; ++i)
    {
        // th:last-child { padding-left: 26px }
        const float left = row.x + edges[i + 2] + (i == 3 ? 26.0f : 18.0f);
        const float right = row.x + edges[i + 3] - 18.0f;
        DrawCell(dr, labels_[i], HeaderStyle(), {left, row.y, std::max(right - left, 0.0f), row.height}, p.textMuted,
                 false);
    }
}

bool DictTableHeader::OnMouseMove(const POINT &point, WPARAM)
{
    if (!window_)
        return false;
    const bool hot = HitCheck(window_->ClientPixelsToDips(point));
    if (hot != hovered_)
    {
        hovered_ = hot;
        InvalidateVisual();
    }
    return true;
}

void DictTableHeader::OnMouseLeave()
{
    if (hovered_)
    {
        hovered_ = false;
        InvalidateVisual();
    }
}

bool DictTableHeader::OnMouseDown(const POINT &point, WPARAM)
{
    if (!window_)
        return false;
    pressed_ = HitCheck(window_->ClientPixelsToDips(point));
    return pressed_;
}

bool DictTableHeader::OnMouseUp(const POINT &point, WPARAM)
{
    if (!pressed_ || !window_)
        return false;
    const bool still = HitCheck(window_->ClientPixelsToDips(point));
    pressed_ = false;
    if (still && onSelectAll_)
    {
        const auto handler = onSelectAll_;
        handler();
    }
    return true;
}

HCURSOR DictTableHeader::GetCursor() const
{
    return LoadCursor(nullptr, hovered_ ? IDC_HAND : IDC_ARROW);
}

DictTableBody::DictTableBody(DictColumns columns) : columns_(columns)
{
}

void DictTableBody::SetRows(std::vector<std::array<std::wstring, 3>> rows, size_t firstIndex)
{
    rows_ = std::move(rows);
    firstIndex_ = firstIndex;
    hovered_ = pressed_ = {kNone, false};
    hoveredCheck_ = pressedCheck_ = kNone;
    const bool hadSelection = !selection_.empty();
    selection_.clear();
    InvalidateMeasure();
    InvalidateVisual();
    if (hadSelection)
        NotifySelection();
}

void DictTableBody::SetEmpty(std::wstring message)
{
    rows_.clear();
    empty_ = std::move(message);
    hovered_ = pressed_ = {kNone, false};
    hoveredCheck_ = pressedCheck_ = kNone;
    const bool hadSelection = !selection_.empty();
    selection_.clear();
    InvalidateMeasure();
    InvalidateVisual();
    if (hadSelection)
        NotifySelection();
}

void DictTableBody::SetOnAction(ActionHandler handler)
{
    onAction_ = std::move(handler);
}

void DictTableBody::SetReadOnly(bool readOnly)
{
    readOnly_ = readOnly;
    hovered_ = pressed_ = {kNone, false};
    hoveredCheck_ = pressedCheck_ = kNone;
    InvalidateVisual();
    ClearSelection();
}

void DictTableBody::SetOnSelectionChanged(SelectionHandler handler)
{
    onSelectionChanged_ = std::move(handler);
}

bool DictTableBody::IsSelected(size_t row) const
{
    return std::find(selection_.begin(), selection_.end(), row) != selection_.end();
}

bool DictTableBody::AllSelected() const
{
    return !rows_.empty() && selection_.size() == rows_.size();
}

void DictTableBody::SetAllSelected(bool selected)
{
    selection_.clear();
    if (selected)
        for (size_t row = 0; row < rows_.size(); ++row)
            selection_.push_back(row);
    hoveredCheck_ = pressedCheck_ = kNone;
    InvalidateVisual();
    NotifySelection();
}

void DictTableBody::ClearSelection()
{
    if (selection_.empty())
        return;
    selection_.clear();
    InvalidateVisual();
    NotifySelection();
}

void DictTableBody::NotifySelection()
{
    if (onSelectionChanged_)
    {
        const auto handler = onSelectionChanged_;
        handler();
    }
}

float DictTableBody::RowHeight() const
{
    return 13.0f + LineHeight(CellStyle()) + 13.0f + CssBorder();
}

SizeF DictTableBody::Measure(const SizeF &availableSize)
{
    if (rows_.empty())
        return {availableSize.width, 48.0f + LineHeight(CellStyle()) + 48.0f + CssBorder()};
    return {availableSize.width, RowHeight() * static_cast<float>(rows_.size())};
}

void DictTableBody::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

RectF DictTableBody::ActionRect(size_t row, bool remove) const
{
    const auto edges = columns_.Edges(bounds_.width);
    const float lineHeight = LineHeight(ActionStyle());
    const float editWidth =
        MeasureTextWidth(msime::i18n::trw(msime::i18n::StringId::common_edit), ActionStyle()) + 16.0f;
    const float removeWidth =
        MeasureTextWidth(msime::i18n::trw(msime::i18n::StringId::common_delete), ActionStyle()) + 16.0f;
    const float height = lineHeight + 8.0f;
    const float top = bounds_.y + RowHeight() * static_cast<float>(row);
    const float y = top + (RowHeight() - CssBorder() - height) * 0.5f;
    const float width = remove ? removeWidth : editWidth;
    const float left = bounds_.x + edges[5];
    const float right = bounds_.x + edges[6];
    float x = left + 18.0f + (remove ? editWidth : 0.0f);
    // 表窄到操作列被压完时，按钮不能照旧按列起点摆：钳回表内，否则会被画到表外裁掉。
    if (x + width > right)
        x = std::max(left, right - width);
    return {x, y, std::min(width, std::max(right - x, 0.0f)), height};
}

RectF DictTableBody::CheckRect(size_t row) const
{
    const float top = bounds_.y + RowHeight() * static_cast<float>(row);
    return {bounds_.x + (kDictCheckColumn - kCheckSize) * 0.5f, top + (RowHeight() - CssBorder() - kCheckSize) * 0.5f,
            kCheckSize, kCheckSize};
}

void DictTableBody::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const float border = CssBorder();
    if (rows_.empty())
    {
        const float height = bounds_.height;
        DrawCell(dr, empty_, CellStyle(), {bounds_.x + 48.0f, bounds_.y, bounds_.width - 96.0f, height - border},
                 p.textSubtle, true);
        FillRect(dr, {bounds_.x, bounds_.y + height - border, bounds_.width, border}, p.tableBorder);
        return;
    }
    const auto edges = columns_.Edges(bounds_.width);
    const float rowHeight = RowHeight();
    for (size_t r = 0; r < rows_.size(); ++r)
    {
        const RectF row = {bounds_.x, bounds_.y + rowHeight * static_cast<float>(r), bounds_.width, rowHeight};
        if (!dr.IsVisible(row))
            continue;
        const float textHeight = rowHeight - border;
        if (!readOnly_)
            DrawCheckbox(dr, CheckRect(r), IsSelected(r), hoveredCheck_ == r);
        DrawCell(dr, std::to_wstring(firstIndex_ + r + 1), CellStyle(),
                 {row.x + edges[1] + 10.0f, row.y, edges[2] - edges[1] - 20.0f, textHeight}, p.textMuted, true);
        for (size_t c = 0; c < 3; ++c)
        {
            const float left = row.x + edges[c + 2] + 18.0f;
            const float right = row.x + edges[c + 3] - 18.0f;
            DrawCell(dr, rows_[r][c], CellStyle(), {left, row.y, std::max(right - left, 0.0f), textHeight}, p.text,
                     false);
        }
        for (bool remove : {false, true})
        {
            if (readOnly_)
                break;
            const RectF action = ActionRect(r, remove);
            const bool hot = hovered_.first == r && hovered_.second == remove;
            D2D1_COLOR_F color = p.textMuted;
            if (hot)
                color = remove ? p.dangerHover : p.text;
            DrawCell(dr,
                     remove ? msime::i18n::trw(msime::i18n::StringId::common_delete)
                            : msime::i18n::trw(msime::i18n::StringId::common_edit),
                     ActionStyle(), action, color, true);
        }
        FillRect(dr, {row.x, row.y + rowHeight - border, row.width, border}, p.tableBorder);
    }
}

std::pair<size_t, bool> DictTableBody::HitAction(const PointF &point) const
{
    if (readOnly_ || rows_.empty() || !Contains(bounds_, point))
        return {kNone, false};
    const size_t row = static_cast<size_t>((point.y - bounds_.y) / RowHeight());
    if (row >= rows_.size())
        return {kNone, false};
    for (bool remove : {false, true})
    {
        if (Contains(ActionRect(row, remove), point))
            return {row, remove};
    }
    return {kNone, false};
}

size_t DictTableBody::HitCheck(const PointF &point) const
{
    if (readOnly_ || rows_.empty() || !Contains(bounds_, point))
        return kNone;
    const size_t row = static_cast<size_t>((point.y - bounds_.y) / RowHeight());
    if (row >= rows_.size() || !Contains(CheckRect(row), point))
        return kNone;
    return row;
}

bool DictTableBody::OnMouseMove(const POINT &point, WPARAM)
{
    if (!window_)
        return false;
    const PointF dips = window_->ClientPixelsToDips(point);
    const size_t check = HitCheck(dips);
    const auto hit = HitAction(dips);
    if (check != hoveredCheck_ || hit != hovered_)
    {
        hoveredCheck_ = check;
        hovered_ = hit;
        InvalidateVisual();
    }
    return true;
}

void DictTableBody::OnMouseLeave()
{
    if (hovered_.first != kNone || hoveredCheck_ != kNone)
    {
        hovered_ = {kNone, false};
        hoveredCheck_ = kNone;
        InvalidateVisual();
    }
}

bool DictTableBody::OnMouseDown(const POINT &point, WPARAM)
{
    if (!window_)
        return false;
    const PointF dips = window_->ClientPixelsToDips(point);
    pressedCheck_ = HitCheck(dips);
    if (pressedCheck_ != kNone)
    {
        pressed_ = {kNone, false};
        return true;
    }
    pressed_ = HitAction(dips);
    return pressed_.first != kNone;
}

bool DictTableBody::OnMouseUp(const POINT &point, WPARAM)
{
    if (!window_)
        return false;
    const PointF dips = window_->ClientPixelsToDips(point);
    if (pressedCheck_ != kNone)
    {
        const size_t pressed = pressedCheck_;
        pressedCheck_ = kNone;
        if (HitCheck(dips) != pressed)
            return true;
        const auto found = std::find(selection_.begin(), selection_.end(), pressed);
        if (found == selection_.end())
            selection_.push_back(pressed);
        else
            selection_.erase(found);
        InvalidateVisual();
        NotifySelection();
        return true;
    }
    if (pressed_.first == kNone)
        return false;
    const auto hit = HitAction(dips);
    const auto pressed = pressed_;
    pressed_ = {kNone, false};
    if (hit == pressed && onAction_)
    {
        const auto handler = onAction_;
        handler(pressed.first, pressed.second);
    }
    return true;
}

HCURSOR DictTableBody::GetCursor() const
{
    return LoadCursor(nullptr, hovered_.first != kNone || hoveredCheck_ != kNone ? IDC_HAND : IDC_ARROW);
}

DictTableScroll::DictTableScroll(std::shared_ptr<DictTableBody> body, HostServices &host)
    : body_(std::move(body)), host_(host)
{
    scroll_ = std::make_shared<msimeui::ScrollViewer>(body_);
    scroll_->SetAppearance(TableScrollbar());
    AdoptChild(scroll_);
}

float DictTableScroll::MaxHeight() const
{
    // max-height: clamp(180px, calc(100vh - 350px), 550px)
    RECT client{};
    GetClientRect(host_.Hwnd(), &client);
    const float scale = static_cast<float>(GetDpiForWindow(host_.Hwnd())) / 96.0f;
    const float viewport = static_cast<float>(client.bottom - client.top) / std::max(scale, 0.01f);
    return std::clamp(viewport - 350.0f, 180.0f, 550.0f);
}

bool DictTableScroll::HasScrollbar() const
{
    return contentHeight_ > bounds_.height + 0.5f;
}

void DictTableScroll::ScrollToTop()
{
    scroll_->SetScrollOffset(0.0f);
}

SizeF DictTableScroll::Measure(const SizeF &availableSize)
{
    contentHeight_ = body_->MeasureInLayout({availableSize.width, 100000.0f}).height;
    const float height = std::min(contentHeight_, MaxHeight());
    // Only when the theme changed: SetAppearance invalidates the measure pass that is running.
    if (appliedLight_ != static_cast<int>(CurrentPalette().light))
    {
        appliedLight_ = static_cast<int>(CurrentPalette().light);
        scroll_->SetAppearance(TableScrollbar());
    }
    scroll_->MeasureInLayout({availableSize.width, height});
    // 内容超出可视高度时滚动条会占掉 8px：表头得留出同样的宽度，否则表头和表体的列错开。
    const float reserve = contentHeight_ > height + 0.5f ? TableScrollbar().reservedWidth : 0.0f;
    if (reserve != appliedReserve_)
    {
        appliedReserve_ = reserve;
        if (onScrollbarReserve_)
            onScrollbarReserve_(reserve);
    }
    return {availableSize.width, height};
}

void DictTableScroll::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    scroll_->ArrangeInLayout(finalRect);
}

void DictTableScroll::Render(msimeui::DeviceResources &dr)
{
    scroll_->Render(dr);
}

void DictTableScroll::SetOnAttach(std::function<void()> handler)
{
    onAttach_ = std::move(handler);
}

void DictTableScroll::SetOnScrollbarReserve(std::function<void(float)> handler)
{
    onScrollbarReserve_ = std::move(handler);
}

void DictTableScroll::Attach(msimeui::Window *window)
{
    msimeui::Visual::Attach(window);
    scroll_->Attach(window);
    if (onAttach_)
        onAttach_();
}

msimeui::Visual *DictTableScroll::FindVisualAt(const PointF &point)
{
    return Contains(bounds_, point) ? scroll_->FindVisualAt(point) : nullptr;
}

msimeui::Visual *DictTableScroll::FindFocusableAt(const PointF &point)
{
    return Contains(bounds_, point) ? scroll_->FindFocusableAt(point) : nullptr;
}

// ---------------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------------
std::optional<std::wstring> PickAndReadTextFile(HWND owner, bool allowYaml, bool &readFailed)
{
    readFailed = false;
    std::filesystem::path selected;
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return std::nullopt;
    const COMDLG_FILTERSPEC withYaml[] = {
        {msime::i18n::trw(msime::i18n::StringId::settings_dict_s_7cf395c3), L"*.txt;*.yaml;*.yml"},
        {msime::i18n::trw(msime::i18n::StringId::common_all_files), L"*.*"}};
    const COMDLG_FILTERSPEC textOnly[] = {{msime::i18n::trw(msime::i18n::StringId::settings_dict_s_a472d26f), L"*.txt"},
                                          {msime::i18n::trw(msime::i18n::StringId::common_all_files), L"*.*"}};
    if (allowYaml)
        dialog->SetFileTypes(ARRAYSIZE(withYaml), withYaml);
    else
        dialog->SetFileTypes(ARRAYSIZE(textOnly), textOnly);
    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options)))
        dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
    ComPtr<IShellItem> item;
    if (FAILED(dialog->Show(owner)) || FAILED(dialog->GetResult(&item)))
        return std::nullopt;
    PWSTR path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        return std::nullopt;
    selected = path;
    CoTaskMemFree(path);

    std::ifstream file(selected, std::ios::binary);
    if (!file)
    {
        readFailed = true;
        return std::wstring();
    }
    const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    bool ok = true;
    std::wstring text = DecodeDictionaryBytes(bytes, ok);
    if (!ok)
    {
        readFailed = true;
        return std::wstring();
    }
    return text;
}

bool SaveTextFile(HWND owner, const std::wstring &filename, const std::string &content)
{
    ComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return false;
    const COMDLG_FILTERSPEC filters[] = {{msime::i18n::trw(msime::i18n::StringId::settings_dict_s_a472d26f), L"*.txt"},
                                         {msime::i18n::trw(msime::i18n::StringId::common_all_files), L"*.*"}};
    dialog->SetFileTypes(ARRAYSIZE(filters), filters);
    dialog->SetDefaultExtension(L"txt");
    dialog->SetFileName(filename.c_str());
    ComPtr<IShellItem> item;
    if (FAILED(dialog->Show(owner)) || FAILED(dialog->GetResult(&item)))
        return false;
    PWSTR path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        return false;
    const std::filesystem::path target = path;
    CoTaskMemFree(path);
    std::ofstream file(target, std::ios::binary | std::ios::trunc);
    if (!file)
        return false;
    file.write("\xEF\xBB\xBF", 3);
    file.write(content.data(), static_cast<std::streamsize>(content.size()));
    return static_cast<bool>(file);
}

// ---------------------------------------------------------------------------------
// DictionaryPanel
// ---------------------------------------------------------------------------------
size_t OffsetAfterWrite(const std::string &action, size_t offset, ListOrder order)
{
    if (order == ListOrder::ByUpdatedAt && (action == "create" || action == "update"))
        return 0;
    return offset;
}

size_t LastPageOffset(size_t total, size_t pageSize)
{
    return total > 0 && pageSize > 0 ? ((total - 1) / pageSize) * pageSize : 0;
}

std::wstring PageStatus(size_t offset, size_t count, size_t total)
{
    return count ? std::wstring(msime::i18n::trw(msime::i18n::StringId::candidate_s_f495347d)) +
                       std::to_wstring(offset + 1) + L"–" + std::to_wstring(offset + count) +
                       std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_b2b61f4a)) +
                       std::to_wstring(total) +
                       std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_eb8c2d5a))
                 : std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_b1e1339d)) +
                       std::to_wstring(total) +
                       std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_eb8c2d5a));
}

DictionaryPanel::DictionaryPanel(PageContext &context, Kind kind)
    : context_(context), kind_(kind), dictionary_(kind == Kind::Quick  ? "quick"
                                                  : kind == Kind::Seed ? "seeds"
                                                                       : "quanpin"),
      prefix_(kind == Kind::Quick  ? "quick-"
              : kind == Kind::Seed ? "seed-"
                                   : "dict-")
{
    DictColumns columns;
    if (kind_ == Kind::Quick)
        columns.percents = {0.20f, 0.34f, 0.15f};
    search_ = std::make_shared<DictInput>(
        kFontDefault, kind_ == Kind::Quick ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_ca6bd553) : L"");
    search_->SetOnSubmit([this]() { Query(0, true); });
    // 清空搜索框就回到默认视图。输入过程中不查，否则每敲一个键都要打一次库。
    search_->Box()->SetOnTextChanged([this](const std::wstring &text) {
        if (!loaded_ || !Trim(text).empty() || lastQuery_.empty())
            return;
        Query(0, true);
    });
    if (kind_ == Kind::Quick)
    {
        Dropdown::Options options;
        options.embedded = true;
        options.checkSelected = true;
        options.minWidth = 0.0f;
        options.paddingLeft = 8.0f;
        options.paddingRight = 8.0f;
        options.menuMinWidth = 112.0f;
        match_ = std::make_shared<Dropdown>(
            std::vector<DropdownOption>{{msime::i18n::trw(msime::i18n::StringId::settings_dict_s_036f0092), "prefix"},
                                        {msime::i18n::trw(msime::i18n::StringId::settings_dict_s_99c60b77), "exact"}},
            options);
        match_->SetValue("prefix");
        match_->SetOnChanged([this](size_t, const DropdownOption &) {
            // 换了匹配方式就按框里现在的编码重查；还没显示过的页面等 Attach 再查。
            if (loaded_)
            {
                scroll_->ScrollToTop();
                Query(0, true);
            }
        });
        search_->SetTrailing(match_);
    }
    TextStyle hint;
    hint.size = 13.0f;
    hint.wrap = true;
    hint_ = std::make_shared<Label>(
        kind_ == Kind::Quick ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_beaf6df6) : L"", hint,
        TextRole::Muted);
    // .dict-hint { padding: 0 22px 16px }
    hint_->SetMargin({22.0f, 0.0f, 22.0f, 16.0f});
    header_ = std::make_shared<DictTableHeader>(columns);
    body_ = std::make_shared<DictTableBody>(columns);
    header_->SetOnSelectAll([this]() {
        if (!deletingRequestId_.empty())
            return;
        body_->SetAllSelected(!body_->AllSelected());
    });
    body_->SetOnSelectionChanged([this]() { SyncSelection(); });
    body_->SetOnAction([this](size_t row, bool remove) {
        if (row >= rows_.size())
            return;
        const Entry data = rows_[row];
        if (!remove)
        {
            OpenDialog(&data);
            return;
        }
        const std::string rowDictionary = dictionary_;
        context_.host.Confirm(std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_0175407a)) +
                                  Widen(data.word) +
                                  std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_2dc0f4d2)),
                              [this, data, rowDictionary](bool confirmed) {
                                  if (!confirmed)
                                      return;
                                  if (rowDictionary == "english")
                                  {
                                      Post("delete", {{"dictionary", rowDictionary},
                                                      {"oldWord", data.word},
                                                      {"oldDisplay", data.display.empty() ? data.word : data.display},
                                                      {"word", data.word},
                                                      {"display", data.display.empty() ? data.word : data.display}});
                                      return;
                                  }
                                  Json payload = {{"dictionary", rowDictionary},
                                                  {"oldCode", data.code},
                                                  {"oldWord", data.word},
                                                  {"code", data.code},
                                                  {"word", data.word}};
                                  if (data.hasWeight)
                                      payload["weight"] = data.weight;
                                  Post("delete", std::move(payload));
                              });
    });
    scroll_ = std::make_shared<DictTableScroll>(body_, context_.host);
    scroll_->SetOnScrollbarReserve([this](float reserve) { header_->SetScrollbarReserve(reserve); });

    TextStyle status;
    status.size = kFontDefault;
    status_ = std::make_shared<Label>(L"", status);
    first_ = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_ff93ad0e),
                                      ButtonKind::Neutral);
    previous_ = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_b41561d8),
                                         ButtonKind::Neutral);
    next_ = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_67a246a3),
                                     ButtonKind::Neutral);
    last_ = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_ef44f694),
                                     ButtonKind::Neutral);
    first_->SetOnClick([this]() {
        scroll_->ScrollToTop();
        Query(0, false);
    });
    previous_->SetOnClick([this]() {
        scroll_->ScrollToTop();
        Query(PreviousPageOffset(offset_), false);
    });
    next_->SetOnClick([this]() {
        scroll_->ScrollToTop();
        Query(offset_ + kPageSize, false);
    });
    last_->SetOnClick([this]() {
        scroll_->ScrollToTop();
        Query(LastPageOffset(total_, kPageSize), false);
    });
    removeSelected_ =
        std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_42b7a0e0), ButtonKind::Danger);
    removeSelected_->SetDisabled(true);
    removeSelected_->SetOnClick([this]() { DeleteSelected(); });

    if (kind_ == Kind::Quick || kind_ == Kind::Seed)
    {
        header_->SetLabels(HeaderLabels());
        body_->SetEmpty(EmptyText());
        if (kind_ == Kind::Seed)
            hint_->SetText(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_e8443415));
        SyncPager();
    }
    else
    {
        SetDictionary("quanpin");
    }
}

void DictionaryPanel::AddTo(Column &column)
{
    // 监听器活到窗口销毁，页面却会随 DPI 变化重建：只拿弱引用，别碰已销毁的面板。
    context_.OnMessage("dictionaryResponse", [weak = weak_from_this()](const Json &message) {
        if (const auto panel = weak.lock())
            panel->OnResponse(message);
    });
    // 页面被索引器提前建好、缓存着，只有真正显示时才 Attach：默认视图在这一刻才查。
    scroll_->SetOnAttach([weak = weak_from_this()] {
        if (const auto panel = weak.lock())
            panel->EnsureLoaded();
    });
    // 种子词库没有搜索、批量导入和新增：来源的选择、启停和「删除选中」在 SeedDictionaryManager 的工具栏里。
    if (kind_ != Kind::Seed)
    {
        // `.dict-toolbar` 拆成两行：搜索框和「查询」一行，表格级操作一行。原来五个控件挤在一行，
        // 最窄窗口（设置窗最小 600 DIP，工具栏内宽只剩 330 上下）放不下，`Row` 又不裁剪，
        // 末尾的按钮会被压成 0 宽或越过卡片边框。操作那一行还允许换行，再窄也不会溢出去。
        auto toolbar = std::make_shared<Column>(10.0f);
        // .dict-toolbar { padding: 20px 22px 10px }
        toolbar->SetPadding({22.0f, 20.0f, 22.0f, 10.0f});
        auto searchRow = std::make_shared<Row>(10.0f);
        auto searchButton = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_711363c4),
                                                     ButtonKind::Neutral);
        searchButton->SetOnClick([this]() { Query(0, true); });
        searchRow->Add(search_, 1.0f);
        searchRow->Add(searchButton);
        auto actions = std::make_shared<Row>(10.0f);
        actions->SetWrap(true, 10.0f);
        auto importButton = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_14b1962e),
                                                     ButtonKind::Neutral);
        importButton->SetOnClick([this]() { Import("import"); });
        auto addButton = std::make_shared<Button>(
            kind_ == Kind::Quick ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_dbe05780)
                                 : msime::i18n::trw(msime::i18n::StringId::settings_dict_s_9b56203f),
            ButtonKind::Primary);
        addButton->SetOnClick([this]() { OpenDialog(nullptr); });
        actions->Add(importButton);
        actions->Add(removeSelected_);
        actions->Add(addButton);
        toolbar->Add(searchRow);
        toolbar->Add(actions);
        column.Add(toolbar);
        column.Add(hint_);
    }
    else
    {
        // 种子词库：说明在左、「删除选中」在右，同一行贴着表格，勾选和批量删除挨在一起。
        hint_->SetMargin({});
        auto hintRow = std::make_shared<Row>(16.0f);
        hintRow->SetPadding({22.0f, 0.0f, 22.0f, 12.0f});
        hintRow->Add(hint_, 1.0f);
        hintRow->Add(removeSelected_);
        column.Add(hintRow);
    }
    column.Add(header_);
    column.Add(scroll_);

    // .dict-pagination { gap: 8px; margin: 12px 0; padding: 0 18px }
    auto pager = std::make_shared<Row>(8.0f);
    pager->SetPadding({18.0f, 0.0f, 18.0f, 0.0f});
    pager->SetMargin({0.0f, 12.0f, 0.0f, 12.0f});
    pager->Add(status_, 1.0f);
    pager->Add(first_);
    pager->Add(previous_);
    pager->Add(next_);
    pager->Add(last_);
    column.Add(pager);
}

void DictionaryPanel::EnsureLoaded()
{
    if (loaded_)
        return;
    loaded_ = true;
    if (kind_ != Kind::Seed || !sourceId_.empty())
        PostQuery(0);
}

std::array<std::wstring, 4> DictionaryPanel::HeaderLabels() const
{
    if (kind_ == Kind::Quick)
        return {msime::i18n::trw(msime::i18n::StringId::settings_dict_s_c94faa71),
                msime::i18n::trw(msime::i18n::StringId::settings_dict_s_a428a35c),
                msime::i18n::trw(msime::i18n::StringId::settings_dict_s_5b7bfdcd),
                msime::i18n::trw(msime::i18n::StringId::settings_dict_s_f3ea6d34)};
    if (kind_ == Kind::Seed)
        return {msime::i18n::trw(msime::i18n::StringId::settings_dict_s_8cf7de9b),
                msime::i18n::trw(msime::i18n::StringId::settings_dict_s_2357050e),
                msime::i18n::trw(msime::i18n::StringId::settings_dict_s_5b7bfdcd),
                msime::i18n::trw(msime::i18n::StringId::settings_dict_s_f3ea6d34)};
    if (dictionary_ == "english")
        return {msime::i18n::trw(msime::i18n::StringId::settings_dict_s_d14d00db),
                msime::i18n::trw(msime::i18n::StringId::settings_dict_s_102d692a),
                msime::i18n::trw(msime::i18n::StringId::settings_dict_s_5b7bfdcd),
                msime::i18n::trw(msime::i18n::StringId::settings_dict_s_f3ea6d34)};
    if (dictionary_ == "latin")
        return {msime::i18n::trw(msime::i18n::StringId::settings_dict_s_8cf7de9b),
                msime::i18n::trw(msime::i18n::StringId::settings_dict_s_2357050e),
                msime::i18n::trw(msime::i18n::StringId::settings_dict_s_5b7bfdcd),
                msime::i18n::trw(msime::i18n::StringId::settings_dict_s_f3ea6d34)};
    return {msime::i18n::trw(msime::i18n::StringId::settings_dict_s_c94faa71),
            msime::i18n::trw(msime::i18n::StringId::settings_dict_s_2357050e),
            msime::i18n::trw(msime::i18n::StringId::settings_dict_s_5b7bfdcd),
            msime::i18n::trw(msime::i18n::StringId::settings_dict_s_f3ea6d34)};
}

void DictionaryPanel::SetDictionary(const std::string &dictionary)
{
    dictionary_ = dictionary;
    latestQueryId_.clear();
    lastQuery_.clear();
    offset_ = 0;
    total_ = 0;
    hasMore_ = false;
    loading_ = false;
    status_->SetText(L"");
    SyncPager();
    const bool english = dictionary_ == "english";
    const bool quanpin = dictionary_ == "quanpin";
    const bool latin = dictionary_ == "latin";
    search_->SetText(L"");
    search_->SetPlaceholder(english   ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_dd7a8d91)
                            : quanpin ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_d9bd9578)
                            : latin   ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_f281d89a)
                                      : msime::i18n::trw(msime::i18n::StringId::settings_dict_s_7eb3f382));
    hint_->SetText(english   ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_99f9d52a)
                   : quanpin ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_b45343cc)
                   : latin   ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_b8e75836)
                             : std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_4989b5cf)) +
                                 DictionaryLabel(dictionary_) +
                                 std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_0d423e95)));
    header_->SetLabels(HeaderLabels());
    rows_.clear();
    body_->SetEmpty(EmptyText());
    // 查询排在回调之前：那个回调可能销毁本面板，之后再碰 this 就是悬空。
    if (loaded_)
        PostQuery(0);
    if (onModeChanged_)
    {
        // A handler may tear down the panel that owns onModeChanged_ while it runs.
        const auto handler = onModeChanged_;
        handler();
    }
}

void DictionaryPanel::SetSourceId(const std::string &sourceId)
{
    if (kind_ != Kind::Seed || sourceId_ == sourceId)
        return;
    sourceId_ = sourceId;
    latestQueryId_.clear();
    loading_ = false;
    offset_ = 0;
    total_ = 0;
    hasMore_ = false;
    rows_.clear();
    if (sourceId_.empty())
    {
        body_->SetEmpty(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_27fb5b7a));
        status_->SetText(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_dbc96489));
        SyncPager();
    }
    else if (loaded_)
    {
        PostQuery(0);
    }
}

void DictionaryPanel::SetOnModeChanged(std::function<void()> handler)
{
    onModeChanged_ = std::move(handler);
}

std::string DictionaryPanel::Post(const std::string &action, Json data)
{
    const std::string requestId = prefix_ + std::to_string(++counter_);
    std::string target = dictionary_;
    if (data.contains("dictionary") && data["dictionary"].is_string())
        target = data["dictionary"].get<std::string>();
    pending_[requestId] = {action, target, kind_ == Kind::Seed ? sourceId_ : std::string{}};
    if (action == "query")
    {
        latestQueryId_ = requestId;
        loading_ = true;
        status_->SetText(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_15954fd6));
        SyncPager();
    }
    data["requestId"] = requestId;
    data["action"] = action;
    data["dictionary"] = target;
    // 种子词条的查询、修改、删除都按来源定位。
    if (kind_ == Kind::Seed && !data.contains("sourceId"))
        data["sourceId"] = sourceId_;
    context_.model.Post("dictionaryRequest", std::move(data));
    return requestId;
}

void DictionaryPanel::Query(size_t offset, bool fromInput)
{
    if (fromInput || offset == 0)
        lastQuery_ = Trim(search_->GetText());
    // 词库留空不是没有查询，而是默认视图：列出用户自己新增或改过的词条。
    PostQuery(offset);
}

void DictionaryPanel::PostQuery(size_t offset)
{
    Json data = {{"offset", offset}, {"limit", kPageSize}};
    if (kind_ == Kind::Seed)
        data["sourceId"] = sourceId_;
    const bool user_entries = kind_ == Kind::Dictionary && lastQuery_.empty();
    if (user_entries)
        data["scope"] = "user";
    else if (kind_ == Kind::Dictionary && dictionary_ == "english")
        data["word"] = Narrow(lastQuery_);
    else
        data["code"] = Narrow(lastQuery_);
    if (ExactMatch())
        data["match"] = "exact";
    Post("query", std::move(data));
}

bool DictionaryPanel::ExactMatch() const
{
    return match_ && match_->GetValue() == "exact";
}

void DictionaryPanel::RefreshQuery(const std::string &action)
{
    // 只有按 updated_at 排序的列表（拼音用户词库）会把写过的行顶到第一页。
    const ListOrder order =
        kind_ == Kind::Dictionary && lastQuery_.empty() ? ListOrder::ByUpdatedAt : ListOrder::ByWeight;
    offset_ = OffsetAfterWrite(action, offset_, order);
    scroll_->ScrollToTop();
    PostQuery(offset_);
}

void DictionaryPanel::SyncPager()
{
    first_->SetDisabled(loading_ || offset_ == 0);
    previous_->SetDisabled(loading_ || offset_ == 0);
    next_->SetDisabled(loading_ || !hasMore_);
    last_->SetDisabled(loading_ || !hasMore_);
}

void DictionaryPanel::SyncSelection()
{
    if (!removeSelected_)
        return;
    const size_t count = body_->Selection().size();
    // 上一批还在路上：按钮按住不放，否则会把同一批发第二次。
    removeSelected_->SetDisabled(count == 0 || !deletingRequestId_.empty());
    removeSelected_->SetText(count == 0
                                 ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_42b7a0e0)
                                 : std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_eec1a270)) +
                                       std::to_wstring(count) + L")");
    header_->SetAllSelected(body_->AllSelected());
}

void DictionaryPanel::DeleteSelected()
{
    if (!deletingRequestId_.empty())
        return;
    const std::vector<size_t> selected = body_->Selection();
    if (selected.empty())
        return;
    Json entries = Json::array();
    for (const size_t index : selected)
    {
        if (index >= rows_.size())
            continue;
        const Entry &data = rows_[index];
        Json entry = {{"code", data.code}, {"word", data.word}};
        // 英文词库的删除按「单词 + 显示内容」定位，显示内容留空时用单词本身。
        if (dictionary_ == "english")
            entry["display"] = data.display.empty() ? data.word : data.display;
        entries.push_back(std::move(entry));
    }
    if (entries.empty())
        return;
    const std::string target = dictionary_;
    const std::wstring count = std::to_wstring(entries.size());
    const std::wstring message =
        std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_835fa578)) + count +
        (kind_ == Kind::Quick ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_50ee0522)
                              : msime::i18n::trw(msime::i18n::StringId::settings_dict_s_ffa5e41e));
    context_.host.Confirm(message, [this, entries, target](bool confirmed) {
        if (!confirmed || !deletingRequestId_.empty())
            return;
        deletingRequestId_ = Post("deleteMany", {{"dictionary", target}, {"entries", entries}});
        SyncSelection();
    });
}

void DictionaryPanel::Import(const std::string &action)
{
    const std::string target = dictionary_;
    bool failed = false;
    const auto content =
        PickAndReadTextFile(context_.host.Hwnd(), kind_ == Kind::Dictionary && action == "import", failed);
    if (!content)
        return;
    if (failed)
    {
        context_.host.ShowToast(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_901273eb), false);
        return;
    }
    if (Trim(*content).empty())
    {
        context_.host.ShowToast(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_fc15ad62), false);
        return;
    }
    Post(action, {{"dictionary", target}, {"content", Narrow(*content)}});
}

void DictionaryPanel::ImportForeign(const std::string &format, const std::string &name)
{
    const ForeignDictionary::Format *info = ForeignDictionary::FindFormat(format);
    if (!info)
        return;
    for (const auto &item : pending_)
    {
        if (item.second.action == "importForeign")
        {
            context_.host.ShowToast(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_dc406143), true);
            return;
        }
    }

    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return;
    const std::wstring title =
        std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_70b20820)) + info->label();
    const COMDLG_FILTERSPEC filters[] = {{info->filterName(), info->filterPattern},
                                         {msime::i18n::trw(msime::i18n::StringId::common_all_files), L"*.*"}};
    dialog->SetTitle(title.c_str());
    dialog->SetFileTypes(ARRAYSIZE(filters), filters);
    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options)))
        dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
    ComPtr<IShellItem> item;
    if (FAILED(dialog->Show(context_.host.Hwnd())) || FAILED(dialog->GetResult(&item)))
        return;
    PWSTR path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        return;
    const std::wstring selected = path;
    CoTaskMemFree(path);

    // 大词库要读、解析、逐条校验写库，几十万条得十几秒，先告诉用户在做了。
    context_.host.ShowToast(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_dc406143), true);
    Json data = {{"dictionary", "quanpin"}, {"format", format}, {"path", Narrow(selected)}};
    if (!name.empty())
        data["name"] = name;
    Post("importForeign", std::move(data));
}

void DictionaryPanel::Export(const std::string &dictionary)
{
    Post("export", {{"dictionary", dictionary}});
}

void DictionaryPanel::OpenDialog(const Entry *row)
{
    editingExisting_ = row != nullptr;
    editing_ = row ? std::optional<Entry>(*row) : std::nullopt;
    editingDictionary_ = dictionary_;
    const bool english = dictionary_ == "english";
    const bool quick = kind_ == Kind::Quick;
    std::wstring title;
    if (quick)
        title = row ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_e24aa00e)
                    : msime::i18n::trw(msime::i18n::StringId::settings_dict_s_5d6e1f26);
    else
        title = row ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_0d55bad7)
                    : msime::i18n::trw(msime::i18n::StringId::settings_dict_s_9b56203f);
    // Labels inherit the dialog's 14px, and so do the inputs (font: inherit).
    dialogCode_ = std::make_shared<DictInput>(kFontBody, L"");
    dialogWord_ = std::make_shared<DictInput>(kFontBody, L"");
    dialogWeight_ = std::make_shared<DictInput>(kFontBody, L"");
    if (quick)
        dialogWord_->SetMultiline(true);
    std::wstring codeLabel = msime::i18n::trw(msime::i18n::StringId::settings_dict_s_c94faa71);
    std::wstring wordLabel = quick ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_00c62297)
                                   : msime::i18n::trw(msime::i18n::StringId::settings_dict_s_2357050e);
    if (!quick)
    {
        codeLabel = english ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_d14d00db)
                    : dictionary_ == "quanpin" || kind_ == Kind::Seed
                        ? msime::i18n::trw(msime::i18n::StringId::tray_scheme_quanpin)
                    : dictionary_ == "latin" ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_b4dfc0ef)
                                             : msime::i18n::trw(msime::i18n::StringId::settings_dict_s_36eb2700);
        wordLabel = english ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_102d692a)
                            : msime::i18n::trw(msime::i18n::StringId::settings_dict_s_2357050e);
    }
    if (row)
    {
        dialogCode_->SetText(Widen(english ? row->word : row->code));
        dialogWord_->SetText(Widen(english ? (row->display.empty() ? row->word : row->display) : row->word));
        dialogWeight_->SetText(row->hasWeight ? std::to_wstring(row->weight) : L"10");
    }
    else
    {
        dialogWeight_->SetText(L"10");
    }
    dialogCode_->SetOnSubmit([this]() { SaveDialog(); });
    dialogWord_->SetOnSubmit([this]() { SaveDialog(); });
    dialogWeight_->SetOnSubmit([this]() { SaveDialog(); });

    auto column = std::make_shared<Column>(0.0f);
    column->Add(MakeDialogTitle(title));
    column->Add(MakeDialogField(codeLabel, dialogCode_));
    column->Add(MakeDialogField(wordLabel, dialogWord_));
    column->Add(MakeDialogField(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_5b7bfdcd), dialogWeight_));
    auto actions = std::make_shared<Row>(10.0f);
    actions->SetJustify(Row::Justify::End);
    actions->SetMargin({0.0f, 24.0f, 0.0f, 0.0f});
    auto cancel = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::common_cancel), ButtonKind::Neutral);
    auto save = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::common_save), ButtonKind::Primary);
    cancel->SetOnClick([this]() {
        dialogOpen_ = false;
        context_.host.CloseModal();
    });
    save->SetOnClick([this]() { SaveDialog(); });
    actions->Add(cancel);
    actions->Add(save);
    column->Add(actions);
    dialogOpen_ = true;
    context_.host.ShowModal(column, [this]() { dialogOpen_ = false; });
}

void DictionaryPanel::SaveDialog()
{
    if (!dialogOpen_)
        return;
    const std::wstring code = Trim(dialogCode_->GetText());
    // 快捷短语保留首尾换行：模板类短语常以空行结尾（#826），Trim 会把它们吃掉。
    const std::wstring word = kind_ == Kind::Quick ? dialogWord_->GetText() : Trim(dialogWord_->GetText());
    const auto weight = ParseWeight(dialogWeight_->GetText());
    if (kind_ == Kind::Quick && word.size() > 199)
    {
        context_.host.ShowToast(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_60ad488f), false);
        return;
    }
    // Number('abc') is NaN, which the page posts and the host contract rejects.
    if (!weight)
        return;
    const std::string action = editingExisting_ ? "update" : "create";
    Json data;
    data["dictionary"] = editingDictionary_;
    if (editingDictionary_ == "english")
    {
        data["word"] = Narrow(code);
        data["display"] = Narrow(word);
        data["weight"] = *weight;
        if (editing_)
        {
            data["oldWord"] = editing_->word;
            data["oldDisplay"] = editing_->display.empty() ? editing_->word : editing_->display;
        }
    }
    else
    {
        data["code"] = Narrow(code);
        data["word"] = Narrow(word);
        data["weight"] = *weight;
        if (editing_)
        {
            data["oldCode"] = editing_->code;
            data["oldWord"] = editing_->word;
        }
    }
    Post(action, std::move(data));
}

std::wstring DictionaryPanel::EmptyText() const
{
    if (kind_ == Kind::Seed)
        return sourceId_.empty() ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_27fb5b7a)
                                 : msime::i18n::trw(msime::i18n::StringId::settings_dict_s_a0862914);
    if (!lastQuery_.empty())
        return kind_ == Kind::Quick ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_eacd30f4)
                                    : msime::i18n::trw(msime::i18n::StringId::settings_dict_s_ad3b5612);
    return kind_ == Kind::Quick ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_60a81272)
                                : msime::i18n::trw(msime::i18n::StringId::settings_dict_s_65bd903a);
}

void DictionaryPanel::RenderRows()
{
    std::vector<std::array<std::wstring, 3>> cells;
    cells.reserve(rows_.size());
    const bool english = kind_ == Kind::Dictionary && dictionary_ == "english";
    for (const Entry &row : rows_)
    {
        const std::wstring weight = std::to_wstring(row.weight);
        if (english)
            cells.push_back({Widen(row.word), Widen(row.display.empty() ? row.word : row.display), weight});
        else if (kind_ == Kind::Quick)
            cells.push_back({Widen(row.code), FanyImeIpc::QuickPhraseDisplayText(Widen(row.word)), weight});
        else
            cells.push_back({Widen(row.code), Widen(row.word), weight});
    }
    if (cells.empty())
        body_->SetEmpty(EmptyText());
    else
        body_->SetRows(std::move(cells), offset_);
}

void DictionaryPanel::OnResponse(const Json &message)
{
    const std::string requestId = message.value("requestId", std::string());
    if (requestId.rfind(prefix_, 0) != 0)
        return;
    const auto found = pending_.find(requestId);
    if (found == pending_.end())
        return;
    const Pending context = found->second;
    pending_.erase(found);
    if (requestId == deletingRequestId_)
    {
        deletingRequestId_.clear();
        SyncSelection();
    }
    if (context.action == "query" && requestId != latestQueryId_)
        return;
    if (kind_ == Kind::Dictionary && context.action == "query" && context.dictionary != dictionary_)
        return;
    if (kind_ == Kind::Seed && context.action == "query" && context.sourceId != sourceId_)
        return;
    const bool ok = message.value("ok", false);
    // 批量删除里没删掉几条：删掉的那部分仍然算成功（列表要刷新、勾选要清），
    // 但提示不能报成绿的，否则用户以为整批都删了。
    const bool partial = message.value("failed", 0) > 0;
    if (context.action == "query")
    {
        loading_ = false;
        if (ok)
        {
            const size_t start = message.contains("offset") && message["offset"].is_number_integer()
                                     ? message["offset"].get<size_t>()
                                     : 0;
            const size_t count = message.contains("rows") && message["rows"].is_array() ? message["rows"].size() : 0;
            if (count == 0 && start > 0)
            {
                // 这一页已被删空：退一页再看，不要停在空页上误报「还没有添加过词条」。
                PostQuery(PreviousPageOffset(start));
                return;
            }
            offset_ = start;
            // 总数只在第一页由服务端统计，翻页响应不带 total，保留缓存值。
            if (message.contains("total") && message["total"].is_number_integer())
                total_ = static_cast<size_t>(message["total"].get<int64_t>());
            else if (start == 0)
                total_ = start + count;
            hasMore_ = message.value("hasMore", false);
            status_->SetText(PageStatus(start, count, total_));
        }
        else
        {
            total_ = 0;
            hasMore_ = false;
            status_->SetText(msime::i18n::trw(msime::i18n::StringId::settings_dict_s_6fbfd825));
        }
        SyncPager();
    }

    const bool isImport = context.action == "import" || context.action == "importHans";
    const bool isExport = context.action == "export";
    (void)isImport;
    if (isExport && ok && message.contains("content") && message["content"].is_string() &&
        message.contains("filename") && message["filename"].is_string())
    {
        SaveTextFile(context_.host.Hwnd(), Widen(message["filename"].get<std::string>()),
                     message["content"].get<std::string>());
    }
    // 打开页面和切换词库都会自动查询，查询成功的结果由状态栏说明，不要再弹一次 toast；
    // 失败的原因（如全拼不合法）只有这里能告诉用户，照旧弹出来。
    if (context.action != "query" || !ok)
    {
        std::wstring text = message.contains("message") && message["message"].is_string()
                                ? Widen(message["message"].get<std::string>())
                                : (ok ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_3c5be5f2)
                                      : msime::i18n::trw(msime::i18n::StringId::settings_dict_s_09e424b5));
        if (kind_ == Kind::Dictionary && context.action != "query" && context.dictionary != dictionary_)
        {
            const std::wstring label = DictionaryLabel(context.dictionary);
            if (!label.empty())
                text = label + L"：" + text;
        }
        context_.host.ShowToast(text, ok && !partial);
    }

    if (context.action == "query" && ok)
    {
        rows_.clear();
        for (const Json &item : message["rows"])
        {
            Entry row;
            row.word = item.value("word", std::string());
            row.code = item.value("code", std::string());
            row.display = item.value("display", std::string());
            if (item.contains("weight") && item["weight"].is_number())
            {
                row.weight = item["weight"].get<int64_t>();
                row.hasWeight = true;
            }
            // Quick phrases without a code or weight are not shown (tools-settings.ts).
            if (kind_ == Kind::Quick && (!item.contains("code") || !row.hasWeight))
                continue;
            rows_.push_back(std::move(row));
        }
        RenderRows();
    }
    if (ok && context.action != "query" && !isExport)
    {
        // 删除成功后行号已经对不上了，勾选立刻作废，别让按钮继续顶着上一页的条数。
        // 响应回来时已经换过词库的不能跟着清：新页面的勾选跟这批删除没关系。
        if (context.action == "deleteMany" && context.dictionary == dictionary_)
            body_->ClearSelection();
        if (kind_ == Kind::Quick)
        {
            if (dialogOpen_)
            {
                dialogOpen_ = false;
                context_.host.CloseModal();
            }
            RefreshQuery(context.action);
            return;
        }
        const bool fromDialog = context.action == "create" || context.action == "update";
        if (fromDialog && context.dictionary == editingDictionary_ && dialogOpen_)
        {
            dialogOpen_ = false;
            context_.host.CloseModal();
        }
        if (context.dictionary == dictionary_)
            RefreshQuery(context.action);
    }
}
} // namespace native_settings
