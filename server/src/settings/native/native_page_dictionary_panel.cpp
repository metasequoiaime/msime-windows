#include "settings/native/native_page_dictionary_panel.h"
#include "settings/native/native_page_help_widgets.h"
#include "settings/native/native_settings_icons.h"

#include "engine/contracts/long_commit_text.h"
#include "ipc/candidate_display_text.h"
#include "settings/foreign_dictionary.h"
#include "msimeui/DeviceResources.h"
#include "msimeui/Fonts.h"
#include "msimeui/Scene.h"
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
// DictInput's end-slot control sits 3px inside the field's border.
constexpr float kTrailingInset = 3.0f;

// 上一页的起点；第一页停在 0。
size_t PreviousPageOffset(size_t offset)
{
    return offset >= kPageSize ? offset - kPageSize : 0;
}

// Table cells: body-2.
TextStyle CellStyle()
{
    TextStyle style = BodyStyle();
    style.size = kFontBody;
    style.lineHeight = kLineHeightBody;
    return style;
}

TextStyle HeaderStyle()
{
    TextStyle style = CellStyle();
    style.weight = kWeightBold;
    return style;
}

// The row actions are <Button size="small" variant="ghost">: 12px medium label.
TextStyle ActionStyle()
{
    TextStyle style = ControlStyle();
    style.weight = kWeightMedium;
    return style;
}

constexpr float kCheckSize = 16.0f;
// <Table.Cell>: 12px on every side; the check column has 16px at the sides.
constexpr float kCellPadding = 12.0f;
constexpr float kCheckInset = 16.0f;
// 行高按 26px 的操作区留；「编辑」「删除」本身是更紧凑的小幽灵按钮：22px 高、左右各 5px 内边距、
// 两个按钮之间只隔 2px，两组字之间约一个字宽。与 msime-design 参考稿的 `.row-action` 一致。
constexpr float kActionHeight = 26.0f;
constexpr float kActionButtonHeight = 22.0f;
constexpr float kActionPaddingX = 5.0f;
constexpr float kActionGap = 2.0f;

// 表格里的勾选框，外观与 CheckOption 一致：16px 圆角框，未勾选时 1px 边框，勾选时实心加勾。
void DrawCheckbox(msimeui::DeviceResources &dr, const RectF &box, bool checked, bool hot)
{
    const Palette &p = CurrentPalette();
    if (checked)
    {
        FillRounded(dr, box, 4.0f, p.bgPrimary);
        DrawIcon(dr, icons::kCheck, box, p.onPrimary);
        return;
    }
    FillRounded(dr, box, 4.0f, p.bgElevationBase);
    StrokeRounded(dr, box, 4.0f, hot ? p.fgNeutralFaded : p.borderNeutral, CssBorder());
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
                                         DWRITE_FONT_STRETCH_NORMAL, style.size, L"zh-cn", format.GetAddressOf())))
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
    const std::wstring shown = msimeui::DisplayText(text);
    if (FAILED(factory->CreateTextLayout(shown.c_str(), static_cast<UINT32>(shown.size()), format.Get(), rect.width,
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
    // 滚到顶或底后继续滚，交给外面的页面接着滚。
    appearance.chainWheelAtEdge = true;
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
        return L"全拼词库";
    if (dictionary == "wubi")
        return L"86 五笔词库";
    if (dictionary == "wubi98")
        return L"98 五笔词库";
    if (dictionary == "wubixsj")
        return L"新世纪五笔词库";
    if (dictionary == "english")
        return L"英文词库";
    if (dictionary == "japanese")
        return L"日语词库";
    if (dictionary == "latin")
        return L"字母词";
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
    // The same <Card> as Section: both styles now share its look; only the padding differs.
    const Palette &p = CurrentPalette();
    constexpr float kRadius = 10.0f;
    const RectF box = bounds_;
    shadow_.Render(dr, box, kRadius, p.shadowOutline, std::size(p.shadowOutline));
    FillRounded(dr, box, kRadius, p.bgElevationBase);
    StrokeRounded(dr, box, kRadius, p.borderNeutralFaded, 1.0f);
    msimeui::Container::Render(dr);
}

// ---------------------------------------------------------------------------------
// DictInput
// ---------------------------------------------------------------------------------
DictInput::DictInput(float fontSize, std::wstring placeholder)
{
    box_ = std::make_shared<msimeui::TextBox>(height_, std::move(placeholder));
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
    height_ = multiline ? 96.0f : 28.0f;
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
    appliedState_ = -1;
    InvalidateMeasure();
}

void DictInput::SetFaded(bool faded)
{
    faded_ = faded;
    appliedState_ = -1;
    InvalidateVisual();
}

void DictInput::ApplyAppearance(bool focused)
{
    const Palette &p = CurrentPalette();
    const int state = (focused ? 2 : 0) | (p.light ? 1 : 0);
    if (state == appliedState_)
        return;
    appliedState_ = state;
    msimeui::TextBox::Appearance appearance;
    // <TextField>: 4px radius, 10px (large: 12px) side padding; outline (elevation-base fill,
    // neutral border) or faded (neutral-faded fill, no border); primary border while focused.
    appearance.cornerRadius = 4.0f;
    appearance.borderWidth = CssBorder();
    appearance.paddingX = (height_ >= 36.0f ? 12.0f : 10.0f) + CssBorder();
    appearance.paddingY = multiline_ ? 6.0f + CssBorder() : 0.0f;
    appearance.fill = faded_ ? Over(p.bgNeutralFaded, p.bgElevationBase) : p.bgElevationBase;
    appearance.border = faded_ ? appearance.fill : p.borderNeutral;
    appearance.focusBorder = p.borderPrimary;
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
    const float textWidth = std::max(availableSize.width - trailingSize_.width - kTrailingInset - CssBorder(), 0.0f);
    box_->MeasureInLayout({textWidth, height_});
    return {availableSize.width, height_};
}

float DictInput::DividerX() const
{
    return bounds_.x + bounds_.width - CssBorder() - kTrailingInset - trailingSize_.width;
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
    trailing_->ArrangeInLayout({divider, bounds_.y + (bounds_.height - trailingSize_.height) * 0.5f,
                                trailingSize_.width, trailingSize_.height});
}

void DictInput::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const bool focused = box_->IsFocused();
    ApplyAppearance(focused);
    if (!trailing_)
    {
        box_->Render(dr);
        return;
    }
    // The chrome TextBox would draw, around the text and the end-slot control.
    const D2D1_COLOR_F fill = faded_ ? Over(p.bgNeutralFaded, p.bgElevationBase) : p.bgElevationBase;
    FillRounded(dr, bounds_, 4.0f, fill);
    StrokeRounded(dr, bounds_, 4.0f, focused ? p.borderPrimary : (faded_ ? fill : p.borderNeutral), CssBorder());
    box_->Render(dr);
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
    return {bounds_.x + kCheckInset, top, kCheckSize, kCheckSize};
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
    // top rule + 12px padding + line + 12px padding + bottom rule
    return {availableSize.width, CssBorder() + kCellPadding + LineHeight(HeaderStyle()) + kCellPadding + CssBorder()};
}

void DictTableHeader::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void DictTableHeader::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const float border = CssBorder();
    FillRect(dr, {bounds_.x, bounds_.y, bounds_.width, border}, p.borderNeutralFaded);
    FillRect(dr, {bounds_.x, bounds_.y + bounds_.height - border, bounds_.width, border}, p.borderNeutralFaded);
    const float width = std::max(bounds_.width - reserve_, 0.0f);
    const auto edges = columns_.Edges(width);
    const RectF row = {bounds_.x, bounds_.y + border, width, bounds_.height - border * 2.0f};
    if (selectable_)
        DrawCheckbox(dr, CheckRect(), allSelected_, hovered_);
    DrawCell(dr, L"No.", HeaderStyle(),
             {row.x + edges[1] + kCellPadding, row.y, edges[2] - edges[1] - kCellPadding * 2.0f, row.height}, p.text,
             false);
    for (size_t i = 0; i < 4; ++i)
    {
        const float left = row.x + edges[i + 2] + kCellPadding;
        const float right = row.x + edges[i + 3] - kCellPadding;
        DrawCell(dr, labels_[i], HeaderStyle(), {left, row.y, std::max(right - left, 0.0f), row.height}, p.text, false);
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
    HideTip();
    tips_.clear();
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
    HideTip();
    tips_.clear();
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
    HideTip();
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
    // The tallest cell is the 26px ghost button.
    return kCellPadding + std::max(LineHeight(CellStyle()), kActionHeight) + kCellPadding + CssBorder();
}

SizeF DictTableBody::Measure(const SizeF &availableSize)
{
    if (rows_.empty())
        return {availableSize.width, 24.0f + LineHeight(CellStyle()) + 24.0f + CssBorder()};
    return {availableSize.width, RowHeight() * static_cast<float>(rows_.size())};
}

void DictTableBody::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

RectF DictTableBody::ActionRect(size_t row, bool remove) const
{
    const auto edges = columns_.Edges(bounds_.width);
    const float editWidth = MeasureTextWidth(L"编辑", ActionStyle()) + kActionPaddingX * 2.0f;
    const float removeWidth = MeasureTextWidth(L"删除", ActionStyle()) + kActionPaddingX * 2.0f;
    const float height = kActionButtonHeight;
    const float top = bounds_.y + RowHeight() * static_cast<float>(row);
    const float y = top + (RowHeight() - CssBorder() - height) * 0.5f;
    const float width = remove ? removeWidth : editWidth;
    const float left = bounds_.x + edges[5];
    const float right = bounds_.x + edges[6];
    // 按钮整体左移一个内边距，让「编辑」两字与表头「操作」左对齐。
    float x = left + kCellPadding - kActionPaddingX + (remove ? editWidth + kActionGap : 0.0f);
    // 表窄到操作列被压完时，按钮不能照旧按列起点摆：钳回表内，否则会被画到表外裁掉。
    if (x + width > right)
        x = std::max(left, right - width);
    return {x, y, std::min(width, std::max(right - x, 0.0f)), height};
}

RectF DictTableBody::CheckRect(size_t row) const
{
    const float top = bounds_.y + RowHeight() * static_cast<float>(row);
    return {bounds_.x + kCheckInset, top + (RowHeight() - CssBorder() - kCheckSize) * 0.5f, kCheckSize, kCheckSize};
}

void DictTableBody::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const float border = CssBorder();
    if (rows_.empty())
    {
        const float height = bounds_.height;
        DrawCell(dr, empty_, CellStyle(), {bounds_.x + 48.0f, bounds_.y, bounds_.width - 96.0f, height - border},
                 p.fgNeutralFaded, true);
        FillRect(dr, {bounds_.x, bounds_.y + height - border, bounds_.width, border}, p.borderNeutralFaded);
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
                 {row.x + edges[1] + kCellPadding, row.y, edges[2] - edges[1] - kCellPadding * 2.0f, textHeight},
                 p.fgNeutralFaded, false);
        for (size_t c = 0; c < 3; ++c)
        {
            const float left = row.x + edges[c + 2] + kCellPadding;
            const float right = row.x + edges[c + 3] - kCellPadding;
            DrawCell(dr, rows_[r][c], CellStyle(), {left, row.y, std::max(right - left, 0.0f), textHeight}, p.text,
                     false);
        }
        for (bool remove : {false, true})
        {
            if (readOnly_)
                break;
            // <Button size="small" variant="ghost" color="primary|critical">
            const RectF action = ActionRect(r, remove);
            const bool hot = hovered_.first == r && hovered_.second == remove;
            if (hot)
                FillRounded(dr, action, 4.0f, remove ? p.bgCriticalFaded : p.bgPrimaryFaded);
            DrawCell(dr, remove ? L"删除" : L"编辑", ActionStyle(), action, remove ? p.fgCritical : p.fgPrimary, true);
        }
        FillRect(dr, {row.x, row.y + rowHeight - border, row.width, border}, p.borderNeutralFaded);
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
    UpdateTip(dips);
    return true;
}

void DictTableBody::OnMouseLeave()
{
    // 可能是移进了 tips（它盖在表格上面）：交给宽限计时，进了 tips 会取消。
    ScheduleHideTip();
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
    HideTip();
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

DictTableBody::~DictTableBody() = default;

void DictTableBody::SetCellTips(std::vector<std::wstring> tips)
{
    HideTip();
    tips_ = std::move(tips);
}

std::wstring DictTableBody::ShownTip() const
{
    return *tipShown_ && tip_ ? tip_->Text() : std::wstring();
}

RectF DictTableBody::TipCellRect(size_t row) const
{
    const auto edges = columns_.Edges(bounds_.width);
    const float top = bounds_.y + RowHeight() * static_cast<float>(row);
    return {bounds_.x + edges[3], top, std::max(edges[4] - edges[3], 0.0f), RowHeight() - CssBorder()};
}

size_t DictTableBody::HitTip(const PointF &point) const
{
    if (rows_.empty() || tips_.size() != rows_.size() || !Contains(bounds_, point))
        return kNone;
    const size_t row = static_cast<size_t>((point.y - bounds_.y) / RowHeight());
    if (row >= rows_.size() || tips_[row].empty())
        return kNone;
    const RectF cell = TipCellRect(row);
    if (!Contains(cell, point))
        return kNone;
    // 显示的就是全部内容、而且放得下：没有需要补看的东西。
    const std::wstring &shown = rows_[row][1];
    if (tips_[row] == shown && MeasureTextWidth(shown, CellStyle()) <= cell.width - kCellPadding * 2.0f)
        return kNone;
    return row;
}

void DictTableBody::UpdateTip(const PointF &point)
{
    const size_t row = HitTip(point);
    if (row == kNone)
    {
        // 指针可能正往 tips 上移：显示着就留一点宽限，没显示就连同等待一起取消。
        ScheduleHideTip();
        return;
    }
    CancelHideTip();
    if (row == tipRow_)
        return;
    tipRow_ = row;
    if (*tipShown_)
    {
        // tips 已经显示着：换到另一行就立即跟过去。
        ShowTip();
        return;
    }
    // 与标题栏、搜索建议的 tips 一样停 500ms 才显示。
    tipDelay_.reset();
    if (window_ && window_->GetHandle())
        tipDelay_ = std::make_unique<UiTimer>(window_->GetHandle(), 500, [this]() {
            tipDelay_.reset();
            ShowTip();
        });
}

void DictTableBody::ShowTip()
{
    msimeui::Scene *scene = window_ ? window_->GetScene() : nullptr;
    if (!scene || tipRow_ >= tips_.size())
        return;
    if (!tip_)
    {
        tip_ = std::make_shared<PhraseToolTip>();
        // tips 可能比表体活得久（弹层里还挂着它），回调只在表体还在时才转回来。
        std::weak_ptr<bool> alive = tipShown_;
        tip_->SetOnHoverChanged([this, alive](bool hovered) {
            if (!alive.lock())
                return;
            if (hovered)
                CancelHideTip();
            else
                ScheduleHideTip();
        });
    }
    tip_->Show(tips_[tipRow_], TipCellRect(tipRow_));
    if (!*tipShown_)
    {
        // 别处关掉弹层（切页、打开下拉框、点到别处）时，这里也要知道 tips 已经不在了。回调可能
        // 比表体活得久，所以只经由表体独占的标志回写。
        std::weak_ptr<bool> shown = tipShown_;
        scene->AddPopup(tip_, [shown]() {
            if (auto flag = shown.lock())
                *flag = false;
        });
        *tipShown_ = true;
    }
    scene->RelayoutPopups();
    window_->Invalidate();
}

void DictTableBody::HideTip()
{
    tipRow_ = kNone;
    tipDelay_.reset();
    tipHide_.reset();
    if (!*tipShown_)
        return;
    *tipShown_ = false;
    if (msimeui::Scene *scene = window_ ? window_->GetScene() : nullptr)
    {
        scene->RemovePopup(tip_.get(), false);
        window_->Invalidate();
    }
}

void DictTableBody::ScheduleHideTip()
{
    if (!*tipShown_)
    {
        HideTip();
        return;
    }
    if (tipHide_ || !window_ || !window_->GetHandle())
        return;
    // 单元格和 tips 首尾相接，指针从一个挪到另一个用不了这么久。
    tipHide_ = std::make_unique<UiTimer>(window_->GetHandle(), 200, [this]() {
        tipHide_.reset();
        HideTip();
    });
}

void DictTableBody::CancelHideTip()
{
    tipHide_.reset();
}

const PhraseToolTip *DictTableBody::ShownTipView() const
{
    return *tipShown_ ? tip_.get() : nullptr;
}

bool DictTableBody::OnMouseWheel(const POINT &, short, WPARAM)
{
    // 内容要滚走了，tips 会指着别的行：先收起来，滚轮照常交给外面的滚动区域。
    HideTip();
    return false;
}

std::wstring QuickPhraseToolTipText(const std::wstring &text)
{
    std::wstring out;
    out.reserve(text.size());
    for (const wchar_t ch : text)
    {
        if (ch != L'\r')
            out.push_back(ch);
    }
    return out;
}

namespace
{
constexpr float kPhraseTipPaddingX = 8.0f;
constexpr float kPhraseTipPaddingY = 5.0f;
constexpr float kPhraseTipMargin = 8.0f;
// 能滚动时正文给滚动条让出的宽度：3px 滑块加两侧各 1.5px。
constexpr float kPhraseTipScrollbarReserve = 6.0f;

TextStyle PhraseTipStyle()
{
    TextStyle style;
    style.size = kFontCaption;
    style.lineHeight = kLineHeightCaption;
    style.wrap = true;
    return style;
}
} // namespace

void PhraseToolTip::Show(const std::wstring &text, const RectF &anchor)
{
    const bool changed = text != text_.Text();
    text_.Set(text, PhraseTipStyle());
    anchor_ = anchor;
    if (changed)
        offset_ = 0.0f;
    fade_.Start(0.0f, 1.0f, 120.0, msimeui::Easing::Ease(), msimeui::NowMs());
    InvalidateMeasure();
    if (window_)
        window_->RequestAnimationFrame();
}

float PhraseToolTip::MaxScrollOffset() const
{
    return std::max(0.0f, contentHeight_ - (bounds_.height - kPhraseTipPaddingY * 2.0f));
}

float PhraseToolTip::TextWidth() const
{
    return textWidth_;
}

SizeF PhraseToolTip::Measure(const SizeF &availableSize)
{
    const float maxHeight = std::min(kMaxHeight, availableSize.height);
    float width = std::max(0.0f, std::min(kMaxWidth, availableSize.width) - kPhraseTipPaddingX * 2.0f);
    SizeF text = text_.Measure(width);
    scrollable_ = text.height + kPhraseTipPaddingY * 2.0f > maxHeight;
    if (scrollable_)
    {
        // 放不下：给滚动条让出位置后重排，行数可能多出来。
        width = std::max(0.0f, width - kPhraseTipScrollbarReserve);
        text = text_.Measure(width);
    }
    textWidth_ = std::min(width, std::ceil(text.width));
    contentHeight_ = text.height;
    const float reserve = scrollable_ ? kPhraseTipScrollbarReserve : 0.0f;
    return {textWidth_ + reserve + kPhraseTipPaddingX * 2.0f,
            std::min(text.height + kPhraseTipPaddingY * 2.0f, maxHeight)};
}

void PhraseToolTip::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    offset_ = std::clamp(offset_, 0.0f, MaxScrollOffset());
}

void PhraseToolTip::LayoutOverlay(const SizeF &viewportSize)
{
    const float maxWidth = std::max(0.0f, viewportSize.width - kPhraseTipMargin * 2.0f);
    const float maxHeight = std::max(0.0f, viewportSize.height - kPhraseTipMargin * 2.0f);
    const SizeF size = MeasureInLayout({maxWidth, maxHeight});
    const float x = std::clamp(anchor_.x, kPhraseTipMargin,
                               std::max(kPhraseTipMargin, viewportSize.width - size.width - kPhraseTipMargin));
    // 紧贴单元格的下边（放不下时贴上边），中间没有缝，指针能直接移进来。
    const float bottom = viewportSize.height - kPhraseTipMargin;
    float y = anchor_.y + anchor_.height;
    if (y + size.height > bottom)
    {
        const float above = anchor_.y - size.height;
        y = above >= kPhraseTipMargin ? above : bottom - size.height;
    }
    ArrangeInLayout({x, std::max(kPhraseTipMargin, y), size.width, size.height});
}

void PhraseToolTip::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const double now = window_ ? window_->GetFrameTime() : msimeui::NowMs();
    const float opacity = fade_.Value(now);
    if (fade_.IsRunning(now) && window_)
        window_->RequestAnimationFrame();
    PushOpacity(dr, opacity);
    FillRounded(dr, bounds_, 4.0f, p.tooltipBg);
    StrokeRounded(dr, bounds_, 4.0f, p.tooltipBorder, CssBorder());
    // 正文只在上下内边距之间可见，滚动时从内边距处裁掉。整像素偏移，文字不会在滚动时发虚。
    const RectF viewport = {bounds_.x, bounds_.y + kPhraseTipPaddingY, bounds_.width,
                            std::max(0.0f, bounds_.height - kPhraseTipPaddingY * 2.0f)};
    const float scale = window_ ? window_->GetDpi() / 96.0f : 1.0f;
    const float offset = std::round(offset_ * scale) / scale;
    dr.PushClip(viewport);
    text_.Draw(dr, {bounds_.x + kPhraseTipPaddingX, viewport.y - offset}, p.tooltipText, textWidth_);
    dr.PopClip();
    if (scrollable_ && MaxScrollOffset() > 0.0f)
    {
        // 细滚动条：3px 宽、圆角，离右边 1.5px，上下各留 4px。
        const float track = bounds_.height - 8.0f;
        const float thumb = std::max(16.0f, track * viewport.height / contentHeight_);
        const float y = bounds_.y + 4.0f + (track - thumb) * (offset_ / MaxScrollOffset());
        FillRounded(dr, {bounds_.x + bounds_.width - 1.5f - 3.0f, y, 3.0f, thumb}, 1.5f, p.scrollbarThumb);
    }
    PopOpacity(dr);
}

bool PhraseToolTip::HitTest(const PointF &point) const
{
    return Contains(bounds_, point);
}

msimeui::Visual *PhraseToolTip::FindVisualAt(const PointF &point)
{
    return HitTest(point) ? this : nullptr;
}

// 按在框里的点不能落到下面的表格上（Window 会把按下交给这里返回的那个）。
msimeui::Visual *PhraseToolTip::FindFocusableAt(const PointF &point)
{
    return HitTest(point) ? this : nullptr;
}

bool PhraseToolTip::OnMouseDown(const POINT &, WPARAM)
{
    return true;
}

bool PhraseToolTip::OnMouseUp(const POINT &, WPARAM)
{
    return true;
}

bool PhraseToolTip::OnMouseWheel(const POINT &point, short delta, WPARAM)
{
    if (!window_ || !HitTest(window_->ClientPixelsToDips(point)))
        return false;
    // 指针在框里时滚轮只滚框里的内容；滚到头也不交给页面，免得 tips 跟着页面跑。
    const float viewport = std::max(0.0f, bounds_.height - kPhraseTipPaddingY * 2.0f);
    const float lineStep = LineHeight(PhraseTipStyle()) * 3.0f;
    const float notch = msimeui::WheelNotchDistance(msimeui::SystemWheelScrollLines(), lineStep, viewport);
    const float offset = std::clamp(offset_ + msimeui::WheelScrollDelta(delta, notch), 0.0f, MaxScrollOffset());
    if (offset != offset_)
    {
        offset_ = offset;
        InvalidateVisual();
    }
    return true;
}

void PhraseToolTip::OnMouseEnter()
{
    if (onHoverChanged_)
    {
        const auto handler = onHoverChanged_;
        handler(true);
    }
}

void PhraseToolTip::OnMouseLeave()
{
    if (onHoverChanged_)
    {
        const auto handler = onHoverChanged_;
        handler(false);
    }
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
    // Pixels per layout unit, which includes the page zoom.
    const float scale = LayoutScale();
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
std::optional<std::wstring> DictionaryPanel::ReadDictionaryFile(const std::filesystem::path &path, bool &readFailed)
{
    readFailed = false;
    // 批量导入一次只读一个文件：内容留在局部变量里，请求发出去就释放，几十 MB 的 txt 不会攒成一堆。
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        readFailed = true;
        return std::nullopt;
    }
    const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    bool ok = true;
    std::wstring text = DecodeDictionaryBytes(bytes, ok);
    if (!ok)
    {
        readFailed = true;
        return std::nullopt;
    }
    return text;
}

bool SaveTextFile(HWND owner, const std::wstring &filename, const std::string &content)
{
    ComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return false;
    const COMDLG_FILTERSPEC filters[] = {{L"文本文件 (*.txt)", L"*.txt"}, {L"所有文件", L"*.*"}};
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

bool PreserveScrollAfterWrite(const std::string &action)
{
    return action == "update" || action == "delete" || action == "deleteMany";
}

size_t LastPageOffset(size_t total, size_t pageSize)
{
    return total > 0 && pageSize > 0 ? ((total - 1) / pageSize) * pageSize : 0;
}

std::wstring PageStatus(size_t offset, size_t count, size_t total)
{
    return count ? L"第 " + std::to_wstring(offset + 1) + L"–" + std::to_wstring(offset + count) + L" 条，共计 " +
                       std::to_wstring(total) + L" 条"
                 : L"没有结果，共计 " + std::to_wstring(total) + L" 条";
}

namespace
{
// <Table border>: a rounded neutral-faded frame over the table; the header's top rule sits
// under the frame's own top edge.
class TableFrame : public msimeui::Container
{
  public:
    explicit TableFrame(VisualPtr child) : msimeui::Container(std::move(child))
    {
    }
    void Render(msimeui::DeviceResources &dr) override
    {
        msimeui::Container::Render(dr);
        StrokeRounded(dr, bounds_, 4.0f, CurrentPalette().borderNeutralFaded, CssBorder());
    }
};
} // namespace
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
    {
        columns.percents = {0.20f, 0.34f, 0.15f};
    }
    search_ = std::make_shared<DictInput>(kFontDefault, kind_ == Kind::Quick ? L"输入编码" : L"");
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
        // <Select> in the TextField's end slot.
        options.checkSelected = true;
        match_ = std::make_shared<Dropdown>(
            std::vector<DropdownOption>{{L"前缀匹配", "prefix"}, {L"精确匹配", "exact"}}, options);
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
        search_->SetHeight(32.0f);
    }
    else
    {
        // <TextField size="large" variant="faded">
        search_->SetFaded(true);
        search_->SetHeight(36.0f);
    }
    TextStyle hint = CaptionStyle();
    hint.wrap = true;
    hint_ = std::make_shared<Label>(
        kind_ == Kind::Quick ? L"编码只能包含英文字母；触发键 K "
                               L"不属于编码内容。批量导入格式为：编码<Tab>短语<Tab>权重（兼容无权重的两列文件），"
                               L"短语里的换行写成 \\n、Tab 写成 \\t。换行能否生效取决于目标输入框，"
                               L"单行输入框会忽略换行"
                             : L"",
        hint, TextRole::Muted);
    // The full-bleed dictionary card insets it 16px; the quick-phrase card's gap spaces it.
    hint_->SetMargin(kind_ == Kind::Quick ? Thickness{} : Thickness{16.0f, 0.0f, 16.0f, 16.0f});
    if (kind_ == Kind::Dictionary)
        dictionaryHint_ = std::make_shared<Hideable>(hint_, true);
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
        context_.host.Confirm(L"确定删除“" + Widen(data.word) + L"”吗？", [this, data, rowDictionary](bool confirmed) {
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

    TextStyle status = CellStyle();
    status_ = std::make_shared<Label>(L"", status);
    first_ = std::make_shared<Button>(L"首页", ButtonKind::Neutral);
    previous_ = std::make_shared<Button>(L"上一页", ButtonKind::Neutral);
    next_ = std::make_shared<Button>(L"下一页", ButtonKind::Neutral);
    last_ = std::make_shared<Button>(L"末页", ButtonKind::Neutral);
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
    removeSelected_ = std::make_shared<Button>(L"删除选中", ButtonKind::Danger);
    removeSelected_->SetDisabled(true);
    removeSelected_->SetOnClick([this]() { DeleteSelected(); });

    if (kind_ == Kind::Quick || kind_ == Kind::Seed)
    {
        header_->SetLabels(HeaderLabels());
        body_->SetEmpty(EmptyText());
        if (kind_ == Kind::Seed)
            hint_->SetText(L"删除的词条不会被重新导入或同步带回；停用的词库可以删除词条，启用后才能修改");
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
    const bool quick = kind_ == Kind::Quick;
    if (kind_ != Kind::Seed)
    {
        // 搜索框和「查询」一行，表格级操作一行；操作那一行允许换行，最窄的窗口里也不会溢出卡片。
        auto toolbar = std::make_shared<Column>(10.0f);
        // 快捷短语卡片：<View gap={2.5} paddingTop={2}>，卡片自己的 16px 内边距之内。
        // 词库卡片通栏：<View gap={2.5} paddingInline={4} paddingTop={5} paddingBottom={2.5}>。
        if (quick)
            toolbar->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        else
            toolbar->SetPadding({16.0f, 20.0f, 16.0f, 10.0f});
        auto searchRow = std::make_shared<Row>(10.0f);
        searchRow->SetAlign(Row::Align::Center);
        auto searchButton = std::make_shared<Button>(L"查询", ButtonKind::Neutral);
        searchButton->SetOnClick([this]() { Query(0, true); });
        // 词库卡片 <View width="360px">：搜索框仍按 grow 吃剩余宽度（窄窗口里先让「查询」站住），
        // 整行封顶到 360 + 间距 + 按钮宽，宽窗口里搜索框就停在 360。
        searchRow->Add(search_, 1.0f);
        searchRow->Add(searchButton);
        if (!quick)
        {
            searchRow->SetMaxWidth(360.0f + 10.0f + searchButton->Measure({10000.0f, 10000.0f}).width);
            searchRow->SetHorizontalAlignment(msimeui::HorizontalAlignment::Leading);
        }
        auto actions = std::make_shared<Row>(10.0f);
        actions->SetWrap(true, 10.0f);
        auto importButton = std::make_shared<Button>(L"批量导入", ButtonKind::Neutral);
        importButton->SetOnClick([this]() { Import("import"); });
        auto addButton = std::make_shared<Button>(quick ? L"新增短语" : L"新增词条", ButtonKind::Primary);
        addButton->SetOnClick([this]() { OpenDialog(nullptr); });
        actions->Add(importButton);
        actions->Add(removeSelected_);
        actions->Add(addButton);
        toolbar->Add(searchRow);
        toolbar->Add(actions);
        column.Add(toolbar);
        if (dictionaryHint_)
            column.Add(dictionaryHint_);
        else
            column.Add(hint_);
    }
    else
    {
        // 种子词库：说明在左、「删除选中」在右，同一行贴着表格，勾选和批量删除挨在一起。
        hint_->SetMargin({});
        auto hintRow = std::make_shared<Row>(16.0f);
        hintRow->SetAlign(Row::Align::Center);
        hintRow->SetPadding({16.0f, 0.0f, 16.0f, 12.0f});
        hintRow->Add(hint_, 1.0f);
        hintRow->Add(removeSelected_);
        column.Add(hintRow);
    }

    // 快捷短语的表格是卡片里一块带边框的 <Table border>；词库卡片里的表格通栏，上下各一条分隔线。
    auto pager = std::make_shared<Row>(8.0f);
    pager->SetAlign(Row::Align::Center);
    pager->Add(status_, 1.0f);
    pager->Add(first_);
    pager->Add(previous_);
    pager->Add(next_);
    pager->Add(last_);
    if (quick)
    {
        auto table = std::make_shared<Column>(0.0f);
        table->Add(header_);
        table->Add(scroll_);
        column.Add(std::make_shared<TableFrame>(table));
        column.Add(pager);
        return;
    }
    column.Add(header_);
    column.Add(scroll_);
    // <View direction="row" align="center" gap={2} paddingInline={4} paddingBlock={3}>
    pager->SetPadding({16.0f, 12.0f, 16.0f, 12.0f});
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
        return {L"编码", L"快捷短语", L"权重", L"操作"};
    if (kind_ == Kind::Seed)
        return {L"读音", L"词条", L"权重", L"操作"};
    if (dictionary_ == "english")
        return {L"单词", L"显示内容", L"权重", L"操作"};
    if (dictionary_ == "latin" || dictionary_ == "japanese")
        return {L"读音", L"词条", L"权重", L"操作"};
    return {L"编码", L"词条", L"权重", L"操作"};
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
    search_->SetPlaceholder(english                     ? L"输入英文前缀，例如 meta"
                            : quanpin                   ? L"输入完整全拼，例如 nihao"
                            : dictionary_ == "japanese" ? L"搜索读音"
                            : latin                     ? L"输入要敲的字母前缀，例如 txu"
                                                        : L"输入五笔编码前缀");
    if (dictionaryHint_)
        dictionaryHint_->SetVisible(dictionary_ != "japanese");
    hint_->SetText(
        english ? L"按英文前缀查询；批量导入格式为：单词<Tab>显示内容<Tab>权重（兼容无权重的两列文件）"
        : quanpin ? L"全拼新增会校验拼音合法性、汉字数量和重复词条；批量导入格式为：词语<Tab>全拼[<Tab>权重]（兼容 "
                    L"Rime userdb.txt / dict.yaml，全拼可用空格或 ' 分音节；含英文字母的词自动按字母词导入）。"
                    L"权重列按文件内的高低换算成 10～1000，没写权重的记 10"
        : dictionary_ == "japanese" ? L""
        : latin
            ? L"字母词由英文字母和汉字组成（T恤、卡拉OK），字母照原样敲、汉字敲全拼；内置字母词只能查询。"
              L"读音写成 t'xu 或 T xu，留空则自动注音；批量导入格式为：词语[<Tab>读音[<Tab>权重]]，"
              L"权重按文件内的高低换算成 10～1000，没写的记 10"
            : L"管理" + DictionaryLabel(dictionary_) +
                  L"（跟随「输入」页选的五笔码表版本）的编码、词条及权重；批量导入格式为：词语<Tab>五笔编码[<Tab>权重]"
                  L"（兼容 Rime dict.yaml）");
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
        body_->SetEmpty(L"还没有导入种子词库");
        status_->SetText(L"没有结果");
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
        status_->SetText(L"查询中…");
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
    if (!PreserveScrollAfterWrite(action))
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
    removeSelected_->SetText(count == 0 ? L"删除选中" : L"删除选中 (" + std::to_wstring(count) + L")");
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
        std::wstring(L"确定删除选中的 ") + count + (kind_ == Kind::Quick ? L" 条快捷短语吗？" : L" 条词条吗？");
    context_.host.Confirm(message, [this, entries, target](bool confirmed) {
        if (!confirmed || !deletingRequestId_.empty())
            return;
        deletingRequestId_ = Post("deleteMany", {{"dictionary", target}, {"entries", entries}});
        SyncSelection();
    });
}

void DictionaryPanel::Import(const std::string &action)
{
    if (batch_)
    {
        context_.host.ShowToast(L"正在导入词库，请稍候", true);
        return;
    }
    // 先定下这次导入的目标词库：文件对话框是模态的，但配置变更仍可能在它打开期间到达，
    // 之后写进哪个词库必须按点下去那一刻算。
    const std::string target = dictionary_;
    // 与改动前的对话框同一组过滤器：整库导入收 yaml，纯汉字导入只收 txt。
    const bool allowYaml = kind_ == Kind::Dictionary && action == "import";
    const wchar_t *filterName = allowYaml ? L"词库文件 (*.txt;*.yaml;*.yml)" : L"文本文件 (*.txt)";
    const wchar_t *filterPattern = allowYaml ? L"*.txt;*.yaml;*.yml" : L"*.txt";
    StartImportBatch(action, target, context_.host.PickFiles(L"选择词库文件", filterName, filterPattern), {}, {});
}

void DictionaryPanel::ImportForeign(const std::string &format, const std::string &name)
{
    const ForeignDictionary::Format *info = ForeignDictionary::FindFormat(format);
    if (!info)
        return;
    if (batch_)
    {
        context_.host.ShowToast(L"正在导入词库，请稍候", true);
        return;
    }
    PickedFiles picked =
        context_.host.PickFiles(std::wstring(L"选择") + info->label, info->filterName, info->filterPattern);
    // 一次选了多个文件时「这一个来源叫什么」没有答案：每个文件各用自己的文件名，丢掉输入框里的名称。
    const std::string target = picked.paths.size() + picked.unresolved > 1 ? std::string{} : name;
    StartImportBatch("importForeign", "quanpin", std::move(picked), format, target);
}

void DictionaryPanel::StartImportBatch(std::string action, std::string dictionary, PickedFiles picked,
                                       std::string format, std::string name)
{
    if (picked.paths.empty() && picked.unresolved == 0)
        return;
    ImportBatch batch;
    batch.action = std::move(action);
    batch.dictionary = std::move(dictionary);
    for (const std::wstring &path : picked.paths)
        batch.files.emplace_back(path);
    batch.format = std::move(format);
    batch.name = std::move(name);
    // 取不到路径的项在开批时就记成失败文件：它们不发请求，但收尾汇总要算上，不能悄悄少几个。
    batch.unresolved = picked.unresolved;
    if (batch.unresolved > 0)
    {
        batch.failed_files = batch.unresolved;
        batch.message = L"无法取得所选文件的路径";
        batch.problems.push_back(std::to_wstring(batch.unresolved) + L" 个所选项无法取得文件路径");
    }
    // 大词库要读、解析、逐条校验写库，几十万条得十几秒，先告诉用户在做了；整批只弹这一次。
    // 单选的 import/importHans 改动前没有这句，结果紧跟着就到，照旧不弹。
    const bool announce = batch.action == "importForeign" || batch.files.size() + batch.unresolved > 1;
    batch_ = std::move(batch);
    if (announce)
        context_.host.ShowToast(L"正在导入词库，请稍候", true);
    AdvanceImport();
}

void DictionaryPanel::AdvanceImport()
{
    if (!batch_)
        return;
    while (batch_->next < batch_->files.size())
    {
        const std::filesystem::path &path = batch_->files[batch_->next];
        if (batch_->action == "importForeign")
        {
            // 外国词库只传路径：服务端自己读、自己开事务，面板不解析格式。
            Json data = {{"dictionary", "quanpin"}, {"format", batch_->format}, {"path", Narrow(path.wstring())}};
            if (!batch_->name.empty())
                data["name"] = batch_->name;
            batch_->requestId = Post(batch_->action, std::move(data));
            return;
        }
        bool readFailed = false;
        const std::optional<std::wstring> content = ReadDictionaryFile(path, readFailed);
        // 读不出来的文件不占一次往返：记一笔，接着下一个，最后并进同一句汇总。
        if (!content || readFailed)
        {
            ++batch_->failed_files;
            // 单选时说的还是改动前那句（不带文件名），多选才需要点名是哪个文件。
            batch_->message = L"读取文件失败";
            if (batch_->problems.size() < 2)
                batch_->problems.push_back(path.filename().wstring() + L"：读取文件失败");
        }
        else if (Trim(*content).empty())
        {
            ++batch_->failed_files;
            batch_->message = L"文件内容为空";
            if (batch_->problems.size() < 2)
                batch_->problems.push_back(path.filename().wstring() + L"：文件内容为空");
        }
        else
        {
            // 一个文件一个请求、一个事务：同一时刻只有这一份内容在内存里。
            batch_->requestId =
                Post(batch_->action, {{"dictionary", batch_->dictionary}, {"content", Narrow(*content)}});
            return;
        }
        ++batch_->next;
    }
    FinishImport();
}

void DictionaryPanel::FinishImport()
{
    if (!batch_)
        return;
    // 用户选中的项数：取不到路径的也算，否则汇总里的文件数对不上用户刚选的。
    const size_t files = batch_->files.size() + batch_->unresolved;
    const auto described = [this]() {
        std::wstring joined;
        for (size_t i = 0; i < batch_->problems.size(); ++i)
        {
            if (i)
                joined += L"；";
            joined += batch_->problems[i];
        }
        return joined;
    };
    // 进了库的那些文件的条目数：部分文件失败时也要说，否则文件内的坏行让 toast 变红却不提一句。
    const auto counted = [this]() {
        std::wstring counts = L"共导入 " + std::to_wstring(batch_->imported) + L" 条";
        if (batch_->skipped > 0)
            counts += L"，跳过 " + std::to_wstring(batch_->skipped) + L" 条";
        if (batch_->failed_entries > 0)
            counts += L"，失败 " + std::to_wstring(batch_->failed_entries) + L" 条";
        return counts;
    };
    std::wstring text;
    // 单选时服务端文案就是最完整的说明（含「第 N 条」，失败时也是），原样用它：
    // 选一个文件的行为必须与改动前逐字节一致。
    if (files == 1)
    {
        text = batch_->message;
    }
    else if (batch_->ok_files == 0)
        text = std::to_wstring(files) + L" 个文件导入失败：" + described();
    else if (batch_->failed_files > 0)
        text = std::to_wstring(files) + L" 个文件中有 " + std::to_wstring(batch_->ok_files) + L" 个导入完成（" +
               counted() + L"），" + std::to_wstring(batch_->failed_files) + L" 个文件失败：" + described();
    else
        text = std::to_wstring(files) + L" 个文件导入完成，" + counted();
    if (files > 1 && batch_->action == "importForeign" && !batch_->created.empty())
    {
        text += L"，新建词库：";
        for (size_t i = 0; i < batch_->created.size() && i < 3; ++i)
        {
            if (i)
                text += L"、";
            text += batch_->created[i];
        }
        if (batch_->created.size() > 3)
            text += L"…";
    }
    // 有文件或条目失败就不是全绿：部分成功也不该报成成功。
    const bool success = batch_->failed_files == 0 && batch_->failed_entries == 0;
    // 批次进行中用户切了词库：点名词库，否则「全拼不合法」不知道说的是哪一个。
    const std::wstring label = DictionaryLabel(batch_->dictionary);
    if (kind_ == Kind::Dictionary && batch_->dictionary != dictionary_ && !label.empty())
        text = label + L"：" + text;
    context_.host.ShowToast(text, success);
    // 快捷短语用模态框编辑：只在导入成功时关，失败就留着用户还没保存的内容。
    if (success && kind_ == Kind::Quick && dialogOpen_)
    {
        dialogOpen_ = false;
        context_.host.CloseModal();
    }
    // 一个文件都没进去时不刷新：改动前导入失败也不发 query，刷了只是多一次往返。
    if (batch_->ok_files > 0 && batch_->dictionary == dictionary_)
        RefreshQuery(batch_->action);
    batch_.reset();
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
        title = row ? L"编辑快捷短语" : L"新增快捷短语";
    else
        title = row ? L"编辑词条" : L"新增词条";
    // Labels inherit the dialog's 14px, and so do the inputs (font: inherit).
    dialogCode_ = std::make_shared<DictInput>(kFontBody, L"");
    dialogWord_ = std::make_shared<DictInput>(kFontBody, L"");
    dialogWeight_ = std::make_shared<DictInput>(kFontBody, L"");
    if (quick)
        dialogWord_->SetMultiline(true);
    std::wstring codeLabel = L"编码";
    std::wstring wordLabel = quick ? L"快捷短语（Enter 换行，Ctrl+Enter 保存）" : L"词条";
    if (!quick)
    {
        codeLabel = english                                           ? L"单词"
                    : dictionary_ == "quanpin" || kind_ == Kind::Seed ? L"全拼"
                    : dictionary_ == "japanese"                       ? L"读音（罗马字或假名）"
                    : dictionary_ == "latin"                          ? L"读音（留空自动注音）"
                                                                      : L"五笔编码";
        wordLabel = english ? L"显示内容" : L"词条";
    }
    if (row)
    {
        dialogCode_->SetText(Widen(english ? row->word : row->code));
        dialogWord_->SetText(Widen(english ? (row->display.empty() ? row->word : row->display) : row->word));
        dialogWeight_->SetText(row->hasWeight ? std::to_wstring(row->weight) : L"10");
    }
    else
    {
        dialogWeight_->SetText(dictionary_ == "japanese" ? L"10000" : L"10");
    }
    dialogCode_->SetOnSubmit([this]() { SaveDialog(); });
    dialogWord_->SetOnSubmit([this]() { SaveDialog(); });
    dialogWeight_->SetOnSubmit([this]() { SaveDialog(); });

    auto column = std::make_shared<Column>(0.0f);
    column->Add(MakeDialogTitle(title));
    column->Add(MakeDialogField(codeLabel, dialogCode_));
    column->Add(MakeDialogField(wordLabel, dialogWord_));
    column->Add(MakeDialogField(L"权重", dialogWeight_));
    auto actions = std::make_shared<Row>(10.0f);
    actions->SetJustify(Row::Justify::End);
    actions->SetMargin({0.0f, 24.0f, 0.0f, 0.0f});
    auto cancel = std::make_shared<Button>(L"取消", ButtonKind::Neutral);
    auto save = std::make_shared<Button>(L"保存", ButtonKind::Primary);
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
    if (kind_ == Kind::Quick && word.size() > FanyImeLongCommitText::kMaxQuickPhraseChars)
    {
        context_.host.ShowToast(L"快捷短语不能超过 4096 个字符", false);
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
        return sourceId_.empty() ? L"还没有导入种子词库" : L"这个词库没有词条";
    if (!lastQuery_.empty())
        return kind_ == Kind::Quick ? L"没有找到快捷短语" : L"没有找到词条";
    return kind_ == Kind::Quick ? L"暂无快捷短语" : L"暂无词条";
}

void DictionaryPanel::RenderRows()
{
    std::vector<std::array<std::wstring, 3>> cells;
    cells.reserve(rows_.size());
    std::vector<std::wstring> tips;
    const bool english = kind_ == Kind::Dictionary && dictionary_ == "english";
    for (const Entry &row : rows_)
    {
        const std::wstring weight = std::to_wstring(row.weight);
        if (english)
            cells.push_back({Widen(row.word), Widen(row.display.empty() ? row.word : row.display), weight});
        else if (kind_ == Kind::Quick)
        {
            const std::wstring word = Widen(row.word);
            cells.push_back({Widen(row.code), FanyImeIpc::QuickPhraseDisplayText(word), weight});
            tips.push_back(QuickPhraseToolTipText(word));
        }
        else
            cells.push_back({Widen(row.code), Widen(row.word), weight});
    }
    if (cells.empty())
        body_->SetEmpty(EmptyText());
    else
    {
        body_->SetRows(std::move(cells), offset_);
        // 只有快捷短语带 tips；其余表格 tips 为空，SetRows 已经清掉。
        if (!tips.empty())
            body_->SetCellTips(std::move(tips));
    }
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
    // 批次里的每个文件各发一个请求：这里不动列表、不弹单条 toast，只累加，
    // 否则逐文件刷新会把用户刚翻到的页反复拉回第一页。
    if (batch_ && requestId == batch_->requestId)
    {
        const bool ok = message.value("ok", false);
        const int64_t inserted = message.value("inserted", int64_t{0});
        const int64_t skipped = message.value("skipped", int64_t{0});
        const int64_t failed = message.value("failed", int64_t{0});
        batch_->imported += static_cast<size_t>(inserted);
        batch_->skipped += static_cast<size_t>(skipped);
        batch_->failed_entries += static_cast<size_t>(failed);
        const std::wstring reason = message.contains("message") && message["message"].is_string()
                                        ? Widen(message["message"].get<std::string>())
                                        : (ok ? L"导入成功" : L"导入失败");
        batch_->message = reason;
        // 服务端的 ok 只表示「这次请求有结果」：词条级 failed > 0 的响应依然是 ok，
        // 那是部分成功而不是整份文件失败——按文件失败算会把「已入库 3 条」报成失败，
        // 也会让 ok_files 归零、整批结束后漏掉列表刷新。
        if (ok)
        {
            ++batch_->ok_files;
            if (batch_->action == "importForeign" && message.contains("sourceName") &&
                message["sourceName"].is_string())
                batch_->created.push_back(Widen(message["sourceName"].get<std::string>()));
        }
        else
        {
            ++batch_->failed_files;
            // 原因最多留两条，再多也读不完；失败文件数在汇总里概括其余的。
            if (batch_->problems.size() < 2 && batch_->next < batch_->files.size())
                batch_->problems.push_back(batch_->files[batch_->next].filename().wstring() + L"：" + reason);
        }
        ++batch_->next;
        AdvanceImport();
        return;
    }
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
            status_->SetText(L"查询失败，请重试");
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
                                : (ok ? L"操作成功" : L"操作失败");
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
