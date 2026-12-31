// CandidateList: a vertical or horizontal list of candidates with labels, annotations and translations,
// plus its text-metric cache.
#include "msimeui/Controls.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Theme.h"
#include "msimeui/Window.h"

#include "ControlsInternal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <utility>

namespace msimeui
{
using namespace controls_detail;

namespace
{
// NO_SNAP: SnapTextOriginToPixelGrid already put the baseline on a whole pixel. D2D's own snap would add
// a sub-pixel offset that depends on the composition atlas translation.
constexpr D2D1_DRAW_TEXT_OPTIONS kColorClipTextOptions = static_cast<D2D1_DRAW_TEXT_OPTIONS>(
    D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT | D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);

constexpr float kCandidateItemGap = 1.0f;

// Per-corner radii in top-left, top-right, bottom-right, bottom-left order.
void FillRoundedRectCorners(DeviceResources &deviceResources, const RectF &bounds, const float (&radii)[4],
                            D2D1_COLOR_F fill)
{
    ID2D1RenderTarget *target = deviceResources.GetRenderTarget();
    ID2D1SolidColorBrush *fillBrush = deviceResources.GetSolidColorBrush(fill);
    if (!target || !fillBrush)
    {
        return;
    }

    const float limit = std::max(std::min(bounds.width, bounds.height) * 0.5f, 0.0f);
    const float tl = std::clamp(radii[0], 0.0f, limit);
    const float tr = std::clamp(radii[1], 0.0f, limit);
    const float br = std::clamp(radii[2], 0.0f, limit);
    const float bl = std::clamp(radii[3], 0.0f, limit);
    const float left = bounds.x;
    const float top = bounds.y;
    const float right = bounds.x + bounds.width;
    const float bottom = bounds.y + bounds.height;

    ComPtr<ID2D1Factory> factory;
    target->GetFactory(factory.GetAddressOf());
    ComPtr<ID2D1PathGeometry> geometry;
    ComPtr<ID2D1GeometrySink> sink;
    if (!factory || FAILED(factory->CreatePathGeometry(geometry.GetAddressOf())) ||
        FAILED(geometry->Open(sink.GetAddressOf())))
    {
        return;
    }

    const auto arcTo = [&sink](float x, float y, float radius) {
        if (radius > 0.0f)
        {
            sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(x, y), D2D1::SizeF(radius, radius), 0.0f,
                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        }
    };
    sink->BeginFigure(D2D1::Point2F(left + tl, top), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(right - tr, top));
    arcTo(right, top + tr, tr);
    sink->AddLine(D2D1::Point2F(right, bottom - br));
    arcTo(right - br, bottom, br);
    sink->AddLine(D2D1::Point2F(left + bl, bottom));
    arcTo(left, bottom - bl, bl);
    sink->AddLine(D2D1::Point2F(left, top + tl));
    arcTo(left + tl, top, tl);
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (SUCCEEDED(sink->Close()))
    {
        target->FillGeometry(geometry.Get(), fillBrush);
    }
}
} // namespace

CandidateList::CandidateList(float itemHeight)
{
    appearance_.itemHeight = itemHeight;
}

void CandidateList::AddItem(Item item)
{
    items_.push_back(std::move(item));
    InvalidateMeasure();
}

void CandidateList::SetItems(std::vector<Item> items)
{
    items_ = std::move(items);
    if (selectedIndex_ >= items_.size())
    {
        selectedIndex_ = items_.empty() ? 0 : items_.size() - 1;
    }
    pressedIndex_ = static_cast<size_t>(-1);
    hoveredIndex_ = static_cast<size_t>(-1);
    InvalidateMeasure();
}

void CandidateList::ClearItems()
{
    items_.clear();
    selectedIndex_ = 0;
    pressedIndex_ = static_cast<size_t>(-1);
    InvalidateMeasure();
}

void CandidateList::SetSelectedIndex(size_t index)
{
    if (items_.empty())
    {
        selectedIndex_ = 0;
        return;
    }

    const size_t clamped = std::min(index, items_.size() - 1);
    if (selectedIndex_ == clamped)
    {
        return;
    }

    selectedIndex_ = clamped;
    if (onSelectionChanged_)
    {
        const auto handler = onSelectionChanged_;
        handler(selectedIndex_);
    }
    InvalidateVisual();
}

size_t CandidateList::GetSelectedIndex() const
{
    return selectedIndex_;
}

void CandidateList::SetOnSelectionChanged(SelectionChangedHandler handler)
{
    onSelectionChanged_ = std::move(handler);
}

void CandidateList::SetOnItemActivated(ItemActivatedHandler handler)
{
    onItemActivated_ = std::move(handler);
}

void CandidateList::SetOnContextMenu(ContextMenuHandler handler)
{
    onContextMenu_ = std::move(handler);
}

const CandidateList::Item *CandidateList::GetItem(size_t index) const
{
    return index < items_.size() ? &items_[index] : nullptr;
}

size_t CandidateList::GetItemCount() const
{
    return items_.size();
}

const CandidateList::Appearance &CandidateList::GetAppearance() const
{
    return appearance_;
}

float CandidateList::UniformRowHeight() const
{
    // 参照串只含汉字与拉丁字母：行高跟字体走，不跟某个候选里的 emoji 或冷僻字回落字体走。
    const float text = MeasureTextHeight(L"国Ag", appearance_.fontSize, 4096.0f);
    const float annotation = MeasureTextHeight(L"Ag", appearance_.annotationFontSize, 4096.0f);
    // 默认的翻译字号比正文小，不影响行高；单独设了字号才把它算进来，免得大字号的翻译被裁掉。
    const float translation =
        appearance_.translationFontSize > 0.0f
            ? MeasureTextHeight(L"国Ag", appearance_.translationFontSize, 4096.0f, ResolvedTranslationFontFamily())
            : 0.0f;
    return std::max({appearance_.itemHeight, text, annotation, translation});
}

size_t CandidateList::CountItemsOnFirstLine() const
{
    if (itemGeometry_.size() != items_.size() || itemGeometry_.empty())
        return items_.size();
    const float firstLineY = itemGeometry_.front().bounds.y;
    size_t count = 0;
    while (count < itemGeometry_.size() && itemGeometry_[count].bounds.y == firstLineY)
        ++count;
    return count;
}

size_t CandidateList::CountItemsEndingAbove(float bottom) const
{
    if (itemGeometry_.size() != items_.size() || itemGeometry_.empty())
        return items_.size();
    // 半个 DIP 的余量吸收浮点误差，不能因此把刚好放下的最后一行算成放不下。
    const float limit = bottom - bounds_.y + 0.5f;
    size_t count = 0;
    while (count < itemGeometry_.size())
    {
        const RectF &bounds = itemGeometry_[count].bounds;
        if (bounds.y + bounds.height > limit)
            break;
        ++count;
    }
    return count;
}

void CandidateList::TruncateItems(size_t count)
{
    if (count >= items_.size())
        return;
    items_.resize(count);
    itemGeometry_.clear();
    if (selectedIndex_ >= items_.size() && !items_.empty())
        selectedIndex_ = items_.size() - 1;
    hoveredIndex_ = static_cast<size_t>(-1);
    pressedIndex_ = static_cast<size_t>(-1);
    InvalidateMeasure();
}

void CandidateList::SetAppearance(Appearance appearance)
{
    appearance_ = appearance;
    // The fallback and language font lists are part of every layout and metric but not of their keys.
    textLayoutCache_.clear();
    textMetricCache_.clear();
    InvalidateMeasure();
}

const std::wstring &CandidateList::ResolvedFontFamily() const
{
    const Theme &theme = ThemeManager::GetCurrent();
    return appearance_.fontFamily.empty() ? theme.textInputFontFamily : appearance_.fontFamily;
}

const std::wstring &CandidateList::ResolvedTranslationFontFamily() const
{
    return appearance_.translationFontFamily.empty() ? ResolvedFontFamily() : appearance_.translationFontFamily;
}

std::wstring CandidateList::LanguageFontFor(const std::wstring &fontFamily) const
{
    if (appearance_.languageFontFamily.empty() || fontFamily != ResolvedFontFamily())
        return {};
    return appearance_.languageFontFamily;
}

float CandidateList::TranslationFontSize() const
{
    return appearance_.translationFontSize > 0.0f ? appearance_.translationFontSize : appearance_.fontSize * 0.78f;
}

namespace
{
// The exact bits of every number go into the key, so only an identical
// measurement shares an entry. The family ends with a NUL so it cannot run
// into the text.
std::wstring TextCacheKey(wchar_t kind, const std::wstring &fontFamily, const std::wstring &text,
                          std::initializer_list<float> numbers)
{
    static_assert(sizeof(float) == sizeof(uint32_t));
    std::wstring key;
    key.reserve(fontFamily.size() + text.size() + 2 + numbers.size() * 2);
    key.push_back(kind);
    for (const float number : numbers)
    {
        uint32_t bits = 0;
        std::memcpy(&bits, &number, sizeof(bits));
        key.push_back(static_cast<wchar_t>(bits & 0xFFFF));
        key.push_back(static_cast<wchar_t>(bits >> 16));
    }
    key.append(fontFamily);
    key.push_back(L'\0');
    key.append(text);
    return key;
}

// Enough for several pages of candidates with labels, annotations and
// translations; past it the cache simply starts over.
constexpr size_t kMaxTextMetricEntries = 2048;
// Layouts hold shaped glyph runs, so far fewer are kept: a few pages' worth.
constexpr size_t kMaxTextLayoutEntries = 256;
} // namespace

bool CandidateList::LookupTextMetric(wchar_t kind, const std::wstring &fontFamily, const std::wstring &text,
                                     float fontSize, float width, float &value) const
{
    const auto found = textMetricCache_.find(TextCacheKey(kind, fontFamily, text, {fontSize, width}));
    if (found == textMetricCache_.end())
    {
        return false;
    }
    value = found->second;
    return true;
}

void CandidateList::StoreTextMetric(wchar_t kind, const std::wstring &fontFamily, const std::wstring &text,
                                    float fontSize, float width, float value) const
{
    if (textMetricCache_.size() >= kMaxTextMetricEntries)
    {
        textMetricCache_.clear();
    }
    textMetricCache_[TextCacheKey(kind, fontFamily, text, {fontSize, width})] = value;
}

ComPtr<IDWriteTextLayout> CandidateList::TextLayoutFor(IDWriteFactory *factory, const std::wstring &fontFamily,
                                                       const std::wstring &text, float fontSize, const RectF &box)
{
    if (text.empty())
    {
        return {};
    }
    const float width = std::max(box.width, 1.0f);
    const float height = std::max(box.height, 1.0f);
    std::wstring key = TextCacheKey(L'l', fontFamily, text, {fontSize, width, height});
    const std::wstring languageFont = LanguageFontFor(fontFamily);
    if (!languageFont.empty())
    {
        key.push_back(L'\0');
        key.append(languageFont);
    }
    if (const auto found = textLayoutCache_.find(key); found != textLayoutCache_.end())
    {
        return found->second;
    }
    ComPtr<IDWriteTextLayout> layout = CreateCachedTextLayout(
        factory, fontFamily, text, fontSize, DWRITE_FONT_WEIGHT_NORMAL, width, height, DWRITE_TEXT_ALIGNMENT_LEADING,
        DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
        // 定高行只有一行，折行的第二行会被裁掉一半，不如在行尾截断。
        appearance_.uniformRowHeight && orientation_ == Orientation::Vertical ? DWRITE_WORD_WRAPPING_NO_WRAP
                                                                              : DWRITE_WORD_WRAPPING_WRAP,
        appearance_.fallbackFontFamilies, languageFont);
    if (!layout)
    {
        return {};
    }
    if (textLayoutCache_.size() >= kMaxTextLayoutEntries)
    {
        textLayoutCache_.clear();
    }
    textLayoutCache_.emplace(std::move(key), layout);
    return layout;
}

void CandidateList::SetOrientation(Orientation orientation)
{
    orientation_ = orientation;
    InvalidateMeasure();
}

void CandidateList::SetHoverEnabled(bool enabled)
{
    if (hoverEnabled_ == enabled)
    {
        return;
    }
    hoverEnabled_ = enabled;
    if (!enabled)
    {
        hoveredIndex_ = static_cast<size_t>(-1);
    }
    InvalidateVisual();
}

float CandidateList::EstimateTextWidth(const std::wstring &text, float fontSize) const
{
    return EstimateTextWidth(text, fontSize, ResolvedFontFamily());
}

float CandidateList::EstimateTextWidth(const std::wstring &text, float fontSize, const std::wstring &fontFamily) const
{
    if (text.empty())
    {
        return 0.0f;
    }

    const std::wstring languageFont = LanguageFontFor(fontFamily);
    const std::wstring cacheFont = languageFont.empty() ? fontFamily : fontFamily + L'\x1f' + languageFont;
    float cached = 0.0f;
    if (LookupTextMetric(L'w', cacheFont, text, fontSize, 0.0f, cached))
    {
        return cached;
    }

    IDWriteFactory *factory = GetSharedDWriteFactory();
    ComPtr<IDWriteTextLayout> layout = CreateCachedTextLayout(
        factory, fontFamily, text, fontSize, DWRITE_FONT_WEIGHT_NORMAL, 4096.0f, std::max(fontSize * 2.0f, 1.0f),
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, DWRITE_WORD_WRAPPING_NO_WRAP,
        appearance_.fallbackFontFamilies, languageFont);
    if (!layout)
    {
        float width = 0.0f;
        for (const wchar_t ch : text)
        {
            width += (ch < 128) ? fontSize * 0.72f : fontSize;
        }
        return width;
    }

    DWRITE_TEXT_METRICS metrics = {};
    layout->GetMetrics(&metrics);
    DWRITE_OVERHANG_METRICS overhang = {};
    layout->GetOverhangMetrics(&overhang);
    float textRight = metrics.widthIncludingTrailingWhitespace + std::max(overhang.right, 0.0f);
    // 包围记号、双字记号伸出排版宽度，而 overhang.right 相对 4096 的排版框，要换算回来。
    if (IsCircledCombiningMarks(text))
        textRight = std::max(textRight, 4096.0f + overhang.right);
    const float width = std::ceil(textRight + 1.0f);
    StoreTextMetric(L'w', cacheFont, text, fontSize, 0.0f, width);
    return width;
}

float CandidateList::MeasureTextHeight(const std::wstring &text, float fontSize, float width) const
{
    return MeasureTextHeight(text, fontSize, width, ResolvedFontFamily());
}

float CandidateList::MeasureTextHeight(const std::wstring &text, float fontSize, float width,
                                       const std::wstring &fontFamily) const
{
    if (text.empty())
        return 0.0f;
    const std::wstring languageFont = LanguageFontFor(fontFamily);
    const std::wstring cacheFont = languageFont.empty() ? fontFamily : fontFamily + L'\x1f' + languageFont;
    float cached = 0.0f;
    if (LookupTextMetric(L'h', cacheFont, text, fontSize, width, cached))
        return cached;
    const auto layout =
        CreateCachedTextLayout(GetSharedDWriteFactory(), fontFamily, text, fontSize, DWRITE_FONT_WEIGHT_NORMAL, width,
                               65536.0f, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
                               DWRITE_WORD_WRAPPING_WRAP, appearance_.fallbackFontFamilies, languageFont);
    DWRITE_TEXT_METRICS metrics{};
    if (layout && SUCCEEDED(layout->GetMetrics(&metrics)))
    {
        const float height = std::ceil(metrics.height);
        StoreTextMetric(L'h', cacheFont, text, fontSize, width, height);
        return height;
    }
    return std::ceil(EstimateTextWidth(text, fontSize, fontFamily) / width) * fontSize * 1.25f;
}

CandidateList::ItemGeometry CandidateList::MeasureItem(size_t index, float width) const
{
    const auto &item = items_[index];
    ItemGeometry geometry;
    const float labelX = appearance_.contentPadLeft + appearance_.textPadLeft;
    const float labelW = std::max(EstimateTextWidth(item.label, appearance_.labelFontSize), 9.0f);
    const float textX = labelX + labelW + appearance_.labelGap;
    const float contentWidth = std::max(width - textX - appearance_.contentPadRight, 1.0f);
    const float textW = std::min(std::max(EstimateTextWidth(item.text, appearance_.fontSize), 8.0f), contentWidth);
    if (appearance_.uniformRowHeight && orientation_ == Orientation::Vertical)
    {
        // 定高行：文字、辅助码、翻译都排在同一行里，行高不看内容；放不下的部分在行内裁掉。
        const float rowH = UniformRowHeight();
        geometry.label = {labelX, 0.0f, labelW, rowH};
        geometry.text = {textX, 0.0f, textW, rowH};
        float lineEnd = textW;
        if (!item.annotation.empty())
        {
            const float annotationW = std::min(EstimateTextWidth(item.annotation, appearance_.annotationFontSize),
                                               std::max(contentWidth - lineEnd - 4.0f, 0.0f));
            geometry.annotation = {textX + lineEnd + 4.0f, 0.0f, annotationW, rowH};
            lineEnd += 4.0f + annotationW;
        }
        if (!item.translation.empty())
        {
            const float fontSize = TranslationFontSize();
            const float gap = appearance_.fontSize * 0.65f;
            const float translationW =
                std::min(EstimateTextWidth(item.translation, fontSize, ResolvedTranslationFontFamily()),
                         std::max(contentWidth - lineEnd - gap, 0.0f));
            geometry.translation = {textX + lineEnd + gap, 0.0f, translationW, rowH};
        }
        geometry.bounds = {0.0f, 0.0f, width, rowH};
        return geometry;
    }
    const float textH = std::max(appearance_.itemHeight, MeasureTextHeight(item.text, appearance_.fontSize, textW));
    geometry.label = {labelX, 0.0f, labelW, appearance_.itemHeight};
    geometry.text = {textX, 0.0f, textW, textH};
    float height = textH;
    float lineEnd = textW;
    // height 末尾属于行底内边距的部分：只有单行高度（itemHeight）里才含这段内边距，
    // 换到下方的辅助码和翻译从它上面开始排，排完再把它补回最后一行下面。
    const float padBottom = std::clamp(appearance_.contentPadBottom, 0.0f, appearance_.itemHeight * 0.5f);
    float padBelow = textH > appearance_.itemHeight ? 0.0f : padBottom;

    // 短字段保持原有并排方式；空间不足时让辅助码和翻译完整换行。
    if (!item.annotation.empty())
    {
        const float annotationW =
            std::min(EstimateTextWidth(item.annotation, appearance_.annotationFontSize), contentWidth);
        const bool inlineAnnotation = lineEnd + 4.0f + annotationW <= contentWidth;
        const float annotationH = std::max(
            appearance_.itemHeight, MeasureTextHeight(item.annotation, appearance_.annotationFontSize, annotationW));
        geometry.annotation = {textX + (inlineAnnotation ? lineEnd + 4.0f : 0.0f),
                               inlineAnnotation ? 0.0f : height - padBelow, annotationW, annotationH};
        if (geometry.annotation.y + annotationH > height)
        {
            height = geometry.annotation.y + annotationH;
            padBelow = annotationH > appearance_.itemHeight ? 0.0f : padBottom;
        }
        lineEnd = geometry.annotation.x - textX + annotationW;
    }
    if (!item.translation.empty())
    {
        const float fontSize = TranslationFontSize();
        const std::wstring &family = ResolvedTranslationFontFamily();
        const float gap = appearance_.fontSize * 0.65f;
        const float naturalTranslationWidth = EstimateTextWidth(item.translation, fontSize, family);
        const float translationW = std::min(naturalTranslationWidth, contentWidth);
        const bool inlineTranslation = orientation_ == Orientation::Vertical && geometry.annotation.y == 0.0f &&
                                       lineEnd + gap + translationW <= contentWidth;
        const float translationH =
            inlineTranslation ? std::max(textH, MeasureTextHeight(item.translation, fontSize, translationW, family))
                              : (naturalTranslationWidth <= contentWidth
                                     ? fontSize * 1.25f
                                     : std::max(fontSize * 1.25f,
                                                MeasureTextHeight(item.translation, fontSize, translationW, family)));
        geometry.translation = {textX + (inlineTranslation ? lineEnd + gap : 0.0f),
                                inlineTranslation ? 0.0f : height - padBelow, translationW, translationH};
        height = std::max(height, geometry.translation.y + translationH + (inlineTranslation ? 0.0f : padBelow));
    }
    geometry.bounds = {0.0f, 0.0f, width, height};
    return geometry;
}

RectF CandidateList::ItemRect(size_t index) const
{
    if (index >= itemGeometry_.size())
        return {};
    RectF rect = itemGeometry_[index].bounds;
    rect.x += bounds_.x;
    rect.y += bounds_.y;
    // 竖排：每行都应铺满列表实际宽度（列表已被拉伸到卡片内宽），使选中高亮与命中区域
    // 覆盖整行。这里直接用列表的最终布局宽度 bounds_，而非候选项自然宽度，从而不受测量/
    // 布局缓存影响（绘制前 Present 可能以不同可用宽度重新测量，把每项宽度还原为自然宽度）。
    // 右侧留白由外层卡片内边距提供，与左侧保持一致。
    if (orientation_ == Orientation::Vertical)
    {
        rect.x = bounds_.x;
        rect.width = bounds_.width;
    }
    else if (appearance_.justifyHorizontalRows)
    {
        // 横排铺满：列表比这一行的自然宽度宽时（卡片保持了同一输入下更宽的尺寸），把多出的宽度
        // 均分给这一行的每一项，末项右边贴着列表右边，高亮不会在行尾留下一截空白。
        const float lineY = itemGeometry_[index].bounds.y;
        size_t first = index;
        while (first > 0 && itemGeometry_[first - 1].bounds.y == lineY)
            --first;
        size_t last = index;
        while (last + 1 < itemGeometry_.size() && itemGeometry_[last + 1].bounds.y == lineY)
            ++last;
        const RectF &tail = itemGeometry_[last].bounds;
        const float extra = bounds_.width - (tail.x + tail.width);
        if (extra > 0.0f)
        {
            const float share = extra / static_cast<float>(last - first + 1);
            rect.x += share * static_cast<float>(index - first);
            rect.width += share;
        }
    }
    return rect;
}

RectF CandidateList::GetItemBounds(size_t index) const
{
    return ItemRect(index);
}

SizeF CandidateList::Measure(const SizeF &availableSize)
{
    itemGeometry_.clear();
    const float availableWidth = std::max(availableSize.width, 1.0f);
    const float gap = appearance_.itemGap;
    const bool horizontal = orientation_ == Orientation::Horizontal;
    std::vector<float> widths;
    float maxWidth = appearance_.fitContent ? 0.0f : 80.0f;
    // 等宽网格：可用宽度按最小列宽能放下几列（不超过 gridColumns）均分，项宽取整列。
    const bool grid = horizontal && appearance_.gridColumns > 0 && availableWidth < 100000.0f;
    int columns = 1;
    float cellWidth = availableWidth;
    if (grid)
    {
        const float minCell = std::max(appearance_.minItemWidth, 1.0f);
        columns = std::clamp(static_cast<int>(std::floor((availableWidth + gap) / (minCell + gap))), 1,
                             appearance_.gridColumns);
        cellWidth =
            std::max((availableWidth - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns), 1.0f);
    }
    for (const auto &item : items_)
    {
        // fitContent keeps only the gap MeasureItem puts before an inline annotation.
        const float textSlack = !appearance_.fitContent ? 6.0f : (item.annotation.empty() ? 0.0f : 4.0f);
        const float textWidth = EstimateTextWidth(item.text, appearance_.fontSize) + textSlack +
                                EstimateTextWidth(item.annotation, appearance_.annotationFontSize);
        const float translationWidth =
            EstimateTextWidth(item.translation, TranslationFontSize(), ResolvedTranslationFontFamily());
        const float contentWidth =
            horizontal
                ? std::max(textWidth, translationWidth)
                : textWidth + (item.translation.empty() ? 0.0f : appearance_.fontSize * 0.65f + translationWidth);
        float width = appearance_.contentPadLeft + appearance_.textPadLeft +
                      std::max(EstimateTextWidth(item.label, appearance_.labelFontSize), 9.0f) + appearance_.labelGap +
                      contentWidth + appearance_.contentPadRight;
        if (grid)
        {
            const int span =
                std::clamp(static_cast<int>(std::ceil((width + gap) / (cellWidth + gap) - 0.001f)), 1, columns);
            width = cellWidth * static_cast<float>(span) + gap * static_cast<float>(span - 1);
        }
        else if (horizontal)
            width = std::max(width, appearance_.minItemWidth);
        widths.push_back(std::min(width, availableWidth));
        maxWidth = std::max(maxWidth, width);
    }
    const float verticalWidth = std::min(maxWidth, availableWidth);
    float x = 0.0f;
    float y = 0.0f;
    float rowHeight = 0.0f;
    float measuredWidth = horizontal ? 0.0f : verticalWidth;
    for (size_t i = 0; i < items_.size(); ++i)
    {
        auto geometry = MeasureItem(i, horizontal ? widths[i] : verticalWidth);
        // 网格的整列宽度是除出来的，末列可能因为浮点误差多出一点点，不能因此换行。
        if (horizontal && x > 0.0f && x + geometry.bounds.width > availableWidth + (grid ? 0.5f : 0.0f))
        {
            y += rowHeight + gap;
            x = 0.0f;
            rowHeight = 0.0f;
        }
        geometry.bounds.x = x;
        geometry.bounds.y = y;
        itemGeometry_.push_back(geometry);
        measuredWidth = std::max(measuredWidth, x + geometry.bounds.width);
        rowHeight = std::max(rowHeight, geometry.bounds.height);
        if (horizontal)
            x += geometry.bounds.width + gap;
        else if (i + 1 < items_.size())
        {
            y += geometry.bounds.height + gap;
            rowHeight = 0.0f;
        }
    }
    layoutWidth_ = measuredWidth;
    const float emptyHeight = appearance_.uniformRowHeight && !horizontal ? UniformRowHeight() : appearance_.itemHeight;
    const float height = items_.empty() ? emptyHeight : y + rowHeight;
    return {measuredWidth, std::min(height, availableSize.height)};
}

void CandidateList::Arrange(const RectF &finalRect)
{
    if (std::abs(finalRect.width - layoutWidth_) > 0.5f)
        Measure({finalRect.width, std::numeric_limits<float>::max()});
    bounds_ = finalRect;
}

void CandidateList::Render(DeviceResources &deviceResources)
{
    ID2D1RenderTarget *target = deviceResources.GetRenderTarget();
    IDWriteFactory *factory = deviceResources.GetDWriteFactory();
    if (!target || !factory || itemGeometry_.size() != items_.size())
    {
        return;
    }

    const std::wstring &fontFamily = ResolvedFontFamily();
    const std::wstring &translationFontFamily = ResolvedTranslationFontFamily();
    const float translationFontSize = TranslationFontSize();

    // The list's corners in list coordinates: its arranged width (the list is
    // stretched to its container) and the bottom of the last row of items.
    // Only item corners that really sit on them take outerCornerRadius, so a
    // full-bleed highlight never rounds a corner in the middle of the frame.
    const float contentRight = bounds_.width;
    float contentBottom = 0.0f;
    for (size_t index = 0; index < items_.size(); ++index)
    {
        const RectF itemRect = ItemRect(index);
        contentBottom = std::max(contentBottom, itemRect.y - bounds_.y + itemRect.height);
    }

    for (size_t index = 0; index < items_.size(); ++index)
    {
        const RectF itemRect = ItemRect(index);
        const bool selected = appearance_.selectable && index == selectedIndex_;
        const bool hovered = hoverEnabled_ && index == hoveredIndex_;
        const bool pressed = pressed_ && index == pressedIndex_;

        // 关掉选中底色只去掉选中态的底色和侧边标记，悬停与按下的反馈照常画。
        const bool selectedFill = selected && appearance_.firstBackground;
        if (selectedFill || pressed || hovered)
        {
            const D2D1_COLOR_F fill = pressed ? appearance_.rowFillPressed
                                              : (selectedFill ? appearance_.rowFillSelected : appearance_.rowFillHover);
            if (fill.a > 0.001f)
            {
                if (appearance_.outerCornerRadius > 0.0f)
                {
                    constexpr float kEdgeEpsilon = 0.5f;
                    const float x = itemRect.x - bounds_.x;
                    const float y = itemRect.y - bounds_.y;
                    const bool top = appearance_.outerTopCornersEnabled && y <= kEdgeEpsilon;
                    const bool bottom = y + itemRect.height >= contentBottom - kEdgeEpsilon;
                    const bool left = x <= kEdgeEpsilon;
                    const bool right = x + itemRect.width >= contentRight - kEdgeEpsilon;
                    const float inner = appearance_.cornerRadius;
                    const float outer = appearance_.outerCornerRadius;
                    const float radii[4] = {top && left ? outer : inner, top && right ? outer : inner,
                                            bottom && right ? outer : inner, bottom && left ? outer : inner};
                    FillRoundedRectCorners(deviceResources, itemRect, radii, fill);
                }
                else
                {
                    FillRoundedRect(deviceResources, itemRect, appearance_.cornerRadius, fill, fill, 0.0f);
                }
            }

            if (appearance_.showSelectedBar && (selectedFill || pressed))
            {
                const float barWidth = (std::max)(appearance_.selectedBarWidth, 3.0f);
                const float barHeight = (std::max)(appearance_.selectedBarHeight, barWidth * 2.0f);
                const float barY = itemRect.y + std::max((itemRect.height - barHeight) * 0.5f, 0.0f);
                const float barX = appearance_.selectedBarInside ? itemRect.x : itemRect.x - barWidth * 0.5f;
                const RectF selectedBar = {barX, barY, barWidth, barHeight};
                FillRoundedRect(deviceResources, selectedBar, barWidth * 0.5f, appearance_.selectedBarColor,
                                appearance_.selectedBarColor, 0.0f);
            }
        }

        const auto &geometry = itemGeometry_[index];
        const auto absolute = [&](RectF rect) {
            rect.x += itemRect.x;
            rect.y += itemRect.y;
            return rect;
        };
        const RectF labelRect = absolute(geometry.label);
        const RectF textRect = absolute(geometry.text);
        const RectF annotationRect = absolute(geometry.annotation);
        const RectF translationRect = absolute(geometry.translation);

        const Item &item = items_[index];
        const ComPtr<IDWriteTextLayout> labelLayout =
            TextLayoutFor(factory, fontFamily, item.label, appearance_.labelFontSize, labelRect);
        const ComPtr<IDWriteTextLayout> textLayout =
            TextLayoutFor(factory, fontFamily, item.text, appearance_.fontSize, textRect);
        const ComPtr<IDWriteTextLayout> annotationLayout =
            TextLayoutFor(factory, fontFamily, item.annotation, appearance_.annotationFontSize, annotationRect);
        const ComPtr<IDWriteTextLayout> translationLayout =
            TextLayoutFor(factory, translationFontFamily, item.translation, translationFontSize, translationRect);

        // 选中底色关掉时不套皮肤的选中文字色：它是配着选中底色设计的（如深底白字），
        // 没了底色会压在窗口底色上看不清。
        const bool highlighted = selectedFill || pressed;
        D2D1_COLOR_F labelColor = highlighted && appearance_.rowLabelSelected.a > 0.001f ? appearance_.rowLabelSelected
                                                                                         : appearance_.labelColor;
        D2D1_COLOR_F textColor =
            item.pinned && appearance_.pinnedTextColor.a > 0.001f ? appearance_.pinnedTextColor : appearance_.textColor;
        if (highlighted && item.pinned && appearance_.rowPinnedTextSelected.a > 0.001f)
            textColor = appearance_.rowPinnedTextSelected;
        else if (highlighted && appearance_.rowTextSelected.a > 0.001f)
            textColor = appearance_.rowTextSelected;
        D2D1_COLOR_F annotationColor = highlighted && appearance_.rowTextSelected.a > 0.001f
                                           ? appearance_.rowTextSelected
                                           : appearance_.annotationColor;
        // 用户指定的选中文字色跟着选中项走，与底色开关无关，盖过皮肤的选中色和置顶色。
        if (selected && appearance_.firstTextColor.a > 0.001f)
        {
            labelColor = appearance_.firstTextColor;
            textColor = appearance_.firstTextColor;
            annotationColor = appearance_.firstTextColor;
        }
        ID2D1SolidColorBrush *labelBrush = deviceResources.GetSolidColorBrush(labelColor);
        ID2D1SolidColorBrush *textBrush = deviceResources.GetSolidColorBrush(textColor);
        // 辅助码与翻译在 CSS 里都是 .text 的子节点（.cand-content / .cand-translation），
        // 颜色继承自 .text，选中行的 `.first .text { color: ... }` 会一并覆盖它们。
        // D2D 端分开绘制，所以上面让辅助码显式跟随选中行文字色，translation 再乘 CSS 的 opacity .62。
        ID2D1SolidColorBrush *annotationBrush = deviceResources.GetSolidColorBrush(annotationColor);
        D2D1_COLOR_F translationColor = highlighted && appearance_.rowTranslationSelected.a > 0.001f
                                            ? appearance_.rowTranslationSelected
                                            : appearance_.translationColor;
        if (translationColor.a <= 0.001f)
        {
            translationColor = annotationColor;
            translationColor.a *= 0.62f;
        }
        ID2D1SolidColorBrush *translationBrush = deviceResources.GetSolidColorBrush(translationColor);
        if (translationLayout)
        {
            // 布局按文本缓存、各行共用，所以每次绘制都先清掉上一次留下的分段画刷。
            translationLayout->SetDrawingEffect(nullptr, {0, static_cast<UINT32>(item.translation.size())});
        }
        if (translationLayout && !item.translationRuns.empty())
        {
            // 选中行先看选中专用色，再看普通色，都没有就与本行翻译同色，对应 CSS 里
            // .first .cand-pos → .cand-pos → 继承 .cand-translation。
            const auto runColor = [&](const D2D1_COLOR_F &selectedColor, const D2D1_COLOR_F &normalColor) {
                if (highlighted && selectedColor.a > 0.001f)
                    return selectedColor;
                return normalColor.a > 0.001f ? normalColor : translationColor;
            };
            ID2D1SolidColorBrush *secondaryBrush = deviceResources.GetSolidColorBrush(
                runColor(appearance_.rowTranslationSecondarySelected, appearance_.translationSecondaryColor));
            ID2D1SolidColorBrush *delimiterBrush = deviceResources.GetSolidColorBrush(
                runColor(appearance_.rowTranslationDelimiterSelected, appearance_.translationDelimiterColor));
            for (const TextRun &run : item.translationRuns)
            {
                translationLayout->SetDrawingEffect(
                    run.role == TextRunRole::Delimiter ? delimiterBrush : secondaryBrush, {run.start, run.length});
            }
        }
        if (labelLayout && labelBrush)
        {
            target->DrawTextLayout(
                SnapTextOriginToPixelGrid(target, labelLayout.Get(), D2D1::Point2F(labelRect.x, labelRect.y)),
                labelLayout.Get(), labelBrush, kColorClipTextOptions);
        }
        if (textLayout && textBrush)
        {
            target->DrawTextLayout(
                SnapTextOriginToPixelGrid(target, textLayout.Get(), D2D1::Point2F(textRect.x, textRect.y)),
                textLayout.Get(), textBrush, kColorClipTextOptions);
        }
        if (annotationLayout && annotationBrush)
        {
            target->DrawTextLayout(SnapTextOriginToPixelGrid(target, annotationLayout.Get(),
                                                             D2D1::Point2F(annotationRect.x, annotationRect.y)),
                                   annotationLayout.Get(), annotationBrush, kColorClipTextOptions);
        }
        if (translationLayout && translationBrush)
        {
            target->DrawTextLayout(SnapTextOriginToPixelGrid(target, translationLayout.Get(),
                                                             D2D1::Point2F(translationRect.x, translationRect.y)),
                                   translationLayout.Get(), translationBrush, kColorClipTextOptions);
        }
    }
}

bool CandidateList::HitTest(const PointF &point) const
{
    return PointInRect(bounds_, point);
}

bool CandidateList::IsFocusable() const
{
    return true;
}

void CandidateList::OnFocusChanged(bool focused)
{
    focused_ = focused;
    InvalidateVisual();
}

bool CandidateList::OnMouseDown(const POINT &point, WPARAM keyState)
{
    (void)keyState;
    if (!window_)
    {
        return false;
    }

    const PointF dipPoint = window_->ClientPixelsToDips(point);
    const size_t hit = HitTestItem(dipPoint);
    if (hit == static_cast<size_t>(-1))
    {
        return false;
    }

    pressed_ = true;
    pressedIndex_ = hit;
    InvalidateVisual();
    return true;
}

bool CandidateList::OnMouseUp(const POINT &point, WPARAM keyState)
{
    (void)keyState;
    if (!window_ || !pressed_)
    {
        return false;
    }

    const PointF dipPoint = window_->ClientPixelsToDips(point);
    const size_t hit = HitTestItem(dipPoint);
    const size_t pressedIndex = pressedIndex_;
    pressed_ = false;
    pressedIndex_ = static_cast<size_t>(-1);

    if (hit != static_cast<size_t>(-1) && hit == pressedIndex)
    {
        SetSelectedIndex(hit);
        if (onItemActivated_)
        {
            const auto handler = onItemActivated_;
            handler(hit);
        }
    }

    InvalidateVisual();
    return true;
}

bool CandidateList::OnContextMenu(const POINT &point, WPARAM keyState)
{
    (void)keyState;
    if (!window_)
    {
        return false;
    }

    const PointF dipPoint = window_->ClientPixelsToDips(point);
    const size_t hit = HitTestItem(dipPoint);
    if (hit == static_cast<size_t>(-1))
    {
        return false;
    }

    SetSelectedIndex(hit);
    InvalidateVisual();
    if (onContextMenu_)
    {
        const auto handler = onContextMenu_;
        handler(hit, point);
    }
    return true;
}

bool CandidateList::OnMouseMove(const POINT &point, WPARAM keyState)
{
    (void)keyState;
    if (!window_ || !hoverEnabled_)
    {
        return false;
    }

    const PointF dipPoint = window_->ClientPixelsToDips(point);
    const size_t hit = HitTestItem(dipPoint);
    if (hoveredIndex_ == hit)
    {
        return hit != static_cast<size_t>(-1);
    }

    hoveredIndex_ = hit;
    InvalidateVisual();
    return hit != static_cast<size_t>(-1);
}

void CandidateList::OnMouseLeave()
{
    if (hoveredIndex_ == static_cast<size_t>(-1))
    {
        return;
    }

    hoveredIndex_ = static_cast<size_t>(-1);
    InvalidateVisual();
}

bool CandidateList::OnKeyDown(WPARAM key, LPARAM lParam)
{
    (void)lParam;
    if (items_.empty())
    {
        return false;
    }

    size_t next = selectedIndex_;
    switch (key)
    {
    case VK_UP:
    case VK_LEFT:
        next = selectedIndex_ == 0 ? items_.size() - 1 : selectedIndex_ - 1;
        break;
    case VK_DOWN:
    case VK_RIGHT:
        next = selectedIndex_ + 1 >= items_.size() ? 0 : selectedIndex_ + 1;
        break;
    case VK_HOME:
        next = 0;
        break;
    case VK_END:
        next = items_.size() - 1;
        break;
    case VK_PRIOR:
        next = selectedIndex_ > 3 ? selectedIndex_ - 3 : 0;
        break;
    case VK_NEXT:
        next = (std::min)(selectedIndex_ + 3, items_.size() - 1);
        break;
    default:
        return false;
    }
    SetSelectedIndex(next);
    return true;
}

HCURSOR CandidateList::GetCursor() const
{
    return LoadCursor(nullptr, IDC_ARROW);
}

size_t CandidateList::HitTestItem(const PointF &point) const
{
    if (!HitTest(point) || items_.empty())
    {
        return static_cast<size_t>(-1);
    }

    for (size_t i = 0; i < items_.size(); ++i)
    {
        const RectF rect = ItemRect(i);
        if (PointInRect(rect, point))
        {
            return i;
        }
    }
    return static_cast<size_t>(-1);
}
} // namespace msimeui
