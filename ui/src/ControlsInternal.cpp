// Helpers shared by the control implementations: the shared DirectWrite factory, hit testing, text
// measurement, the cached text-format layout factory and rounded-rect/label drawing.
#include "msimeui/Controls.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Fonts.h"
#include "msimeui/Theme.h"

#include "ControlsInternal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

namespace msimeui
{
namespace controls_detail
{
namespace
{
RectF MakeInsetRect(const RectF &rect, float insetX, float insetY)
{
    return {rect.x + insetX, rect.y + insetY, std::max(rect.width - insetX * 2.0f, 0.0f),
            std::max(rect.height - insetY * 2.0f, 0.0f)};
}
} // namespace

IDWriteFactory *GetSharedDWriteFactory()
{
    static ComPtr<IDWriteFactory> factory;
    if (!factory)
    {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown **>(factory.GetAddressOf()));
    }

    return factory.Get();
}

bool IsCircledCombiningMarks(const std::wstring &text)
{
    return text.size() > 1 && text.front() == L'\u25CC' && std::all_of(text.begin() + 1, text.end(), [](wchar_t c) {
               return (c >= 0x0300 && c <= 0x036F) || (c >= 0x1AB0 && c <= 0x1AFF) || (c >= 0x1DC0 && c <= 0x1DFF) ||
                      (c >= 0x20D0 && c <= 0x20FF) || (c >= 0x3099 && c <= 0x309A) || (c >= 0xFE20 && c <= 0xFE2F);
           });
}

bool PointInRect(const RectF &rect, const PointF &point)
{
    return point.x >= rect.x && point.x <= (rect.x + rect.width) && point.y >= rect.y &&
           point.y <= (rect.y + rect.height);
}

bool PointInRoundedRect(const RectF &rect, float radius, const PointF &point)
{
    if (!PointInRect(rect, point))
    {
        return false;
    }

    const float clampedRadius = std::min(radius, std::min(rect.width, rect.height) * 0.5f);
    if (clampedRadius <= 0.0f)
    {
        return true;
    }

    const float left = rect.x;
    const float top = rect.y;
    const float right = rect.x + rect.width;
    const float bottom = rect.y + rect.height;

    if ((point.x >= left + clampedRadius && point.x <= right - clampedRadius) ||
        (point.y >= top + clampedRadius && point.y <= bottom - clampedRadius))
    {
        return true;
    }

    const float centerX = point.x < left + clampedRadius ? left + clampedRadius : right - clampedRadius;
    const float centerY = point.y < top + clampedRadius ? top + clampedRadius : bottom - clampedRadius;
    const float dx = point.x - centerX;
    const float dy = point.y - centerY;
    return (dx * dx + dy * dy) <= (clampedRadius * clampedRadius);
}

SizeF MeasureText(IDWriteFactory *factory, const std::wstring &rawText, float fontSize, bool bold, float maxWidth)
{
    const std::wstring text = DisplayText(rawText);
    if (!factory)
    {
        return {maxWidth, std::ceil(fontSize * 1.5f)};
    }

    ComPtr<IDWriteTextFormat> format;
    if (FAILED(factory->CreateTextFormat(
            L"Segoe UI", nullptr, bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, fontSize, L"", format.GetAddressOf())))
    {
        return {maxWidth, std::ceil(fontSize * 1.5f)};
    }

    format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);

    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format.Get(), maxWidth,
                                         std::numeric_limits<float>::max(), layout.GetAddressOf())))
    {
        return {maxWidth, std::ceil(fontSize * 1.5f)};
    }

    DWRITE_TEXT_METRICS metrics = {};
    if (FAILED(layout->GetMetrics(&metrics)))
    {
        return {maxWidth, std::ceil(fontSize * 1.5f)};
    }

    return {std::ceil(metrics.widthIncludingTrailingWhitespace), std::ceil(metrics.height)};
}

D2D1_POINT_2F SnapTextOriginToPixelGrid(ID2D1RenderTarget *target, IDWriteTextLayout *layout, D2D1_POINT_2F origin)
{
    if (!target || !layout)
        return origin;
    float dpiX = 96.0f;
    float dpiY = 96.0f;
    target->GetDpi(&dpiX, &dpiY);
    D2D1_MATRIX_3X2_F transform = {};
    target->GetTransform(&transform);
    if (dpiX <= 0.0f || dpiY <= 0.0f || transform._12 != 0.0f || transform._21 != 0.0f || transform._11 <= 0.0f ||
        transform._22 <= 0.0f)
        return origin;
    DWRITE_TEXT_METRICS metrics = {};
    if (FAILED(layout->GetMetrics(&metrics)) || metrics.lineCount == 0)
        return origin;
    std::vector<DWRITE_LINE_METRICS> lines(metrics.lineCount);
    UINT32 lineCount = 0;
    if (FAILED(layout->GetLineMetrics(lines.data(), static_cast<UINT32>(lines.size()), &lineCount)) || lineCount == 0)
        return origin;
    const DWRITE_LINE_METRICS &firstLine = lines.front();

    // The atlas offset is whole device pixels but reaches here as DIPs (x 96/dpi) and comes back with
    // float noise, e.g. 30.999998 one frame and 31.000002 the next. Treat a near-whole translation as
    // whole, so the rounding below depends only on the layout and is the same every frame.
    const auto toPixelTranslation = [](float translation) {
        const float whole = std::round(translation);
        return std::fabs(translation - whole) < 0.01f ? whole : translation;
    };
    const float scaleX = transform._11 * dpiX / 96.0f;
    const float scaleY = transform._22 * dpiY / 96.0f;
    const float translationX = toPixelTranslation(transform._31 * dpiX / 96.0f);
    const float translationY = toPixelTranslation(transform._32 * dpiY / 96.0f);

    // Horizontally, start the layout on a whole pixel. At 125% a CJK glyph is 22.5 px wide, so items after
    // a growing candidate land on alternating half pixels and their glyphs rasterize differently each key.
    const float left = origin.x * scaleX + translationX;
    origin.x += (std::round(left) - left) / scaleX;
    const float baseline = (origin.y + metrics.top + firstLine.baseline) * scaleY + translationY;
    origin.y += (std::round(baseline) - baseline) / scaleY;
    return origin;
}

namespace
{
bool IsCjkCodepoint(std::uint32_t codepoint)
{
    static constexpr std::uint32_t kRanges[][2] = {
        {0x2E80, 0x2EFF},   {0x2F00, 0x2FDF},   {0x3000, 0x303F},   {0x3040, 0x30FF},   {0x3100, 0x312F},
        {0x31A0, 0x31BF},   {0x31C0, 0x31EF},   {0x3200, 0x32FF},   {0x3300, 0x33FF},   {0x3400, 0x4DBF},
        {0x4E00, 0x9FFF},   {0xF900, 0xFAFF},   {0xFF00, 0xFFEF},   {0x20000, 0x2A6DF}, {0x2A700, 0x2B73F},
        {0x2B740, 0x2B81F}, {0x2B820, 0x2CEAF}, {0x2CEB0, 0x2EBEF}, {0x30000, 0x3134F},
    };
    for (const auto &range : kRanges)
    {
        if (codepoint >= range[0] && codepoint <= range[1])
            return true;
    }
    return false;
}
} // namespace

void ApplyLanguageFontFamily(IDWriteTextLayout *layout, const std::wstring &text, const std::wstring &fontFamily)
{
    if (!layout || fontFamily.empty() || text.empty())
        return;
    const UINT32 length = static_cast<UINT32>(text.size());
    bool hasRun = false;
    bool runIsCjk = false;
    UINT32 runStart = 0;
    for (UINT32 i = 0; i < length;)
    {
        std::uint32_t codepoint = static_cast<std::uint32_t>(text[i]);
        UINT32 units = 1;
        if (codepoint >= 0xD800 && codepoint <= 0xDBFF && i + 1 < length)
        {
            const std::uint32_t low = static_cast<std::uint32_t>(text[i + 1]);
            if (low >= 0xDC00 && low <= 0xDFFF)
            {
                codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (low - 0xDC00);
                units = 2;
            }
        }
        const bool cjk = IsCjkCodepoint(codepoint);
        if (!hasRun)
        {
            hasRun = true;
            runStart = i;
            runIsCjk = cjk;
        }
        else if (cjk != runIsCjk)
        {
            if (runIsCjk)
                layout->SetFontFamilyName(fontFamily.c_str(), {runStart, i - runStart});
            runStart = i;
            runIsCjk = cjk;
        }
        i += units;
    }
    if (hasRun && runIsCjk)
        layout->SetFontFamilyName(fontFamily.c_str(), {runStart, length - runStart});
}

ComPtr<IDWriteTextLayout> CreateCachedTextLayout(
    IDWriteFactory *factory, const std::wstring &fontFamily, const std::wstring &text, float fontSize,
    DWRITE_FONT_WEIGHT fontWeight, float width, float height, DWRITE_TEXT_ALIGNMENT textAlignment,
    DWRITE_PARAGRAPH_ALIGNMENT paragraphAlignment, DWRITE_WORD_WRAPPING wordWrapping,
    const std::vector<std::wstring> &fallbackFamilies, const std::wstring &languageFontFamily)
{
    ComPtr<IDWriteTextLayout> layout;
    if (!factory)
    {
        return layout;
    }

    ComPtr<IDWriteTextFormat> format;
    struct TextFormatKey
    {
        std::wstring family;
        std::vector<std::wstring> fallbackFamilies;
        float size = 0.0f;
        DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
        DWRITE_TEXT_ALIGNMENT textAlignment = DWRITE_TEXT_ALIGNMENT_LEADING;
        DWRITE_PARAGRAPH_ALIGNMENT paragraphAlignment = DWRITE_PARAGRAPH_ALIGNMENT_NEAR;
        DWRITE_WORD_WRAPPING wordWrapping = DWRITE_WORD_WRAPPING_NO_WRAP;
        ComPtr<IDWriteTextFormat> format;
    };
    static std::vector<TextFormatKey> formatCache;
    for (auto &entry : formatCache)
    {
        if (entry.family == fontFamily && entry.fallbackFamilies == fallbackFamilies && entry.size == fontSize &&
            entry.weight == fontWeight && entry.textAlignment == textAlignment &&
            entry.paragraphAlignment == paragraphAlignment && entry.wordWrapping == wordWrapping && entry.format)
        {
            format = entry.format;
            break;
        }
    }
    if (!format)
    {
        if (FAILED(factory->CreateTextFormat(fontFamily.c_str(), nullptr, fontWeight, DWRITE_FONT_STYLE_NORMAL,
                                             DWRITE_FONT_STRETCH_NORMAL, fontSize, L"", format.GetAddressOf())))
        {
            if (FAILED(factory->CreateTextFormat(UiFontFallbackFamily(), nullptr, fontWeight, DWRITE_FONT_STYLE_NORMAL,
                                                 DWRITE_FONT_STRETCH_NORMAL, fontSize, L"", format.GetAddressOf())))
            {
                return layout;
            }
        }
        format->SetTextAlignment(textAlignment);
        format->SetParagraphAlignment(paragraphAlignment);
        format->SetWordWrapping(wordWrapping);
        ApplyFontFallback(factory, format.Get(), fallbackFamilies);
        TextFormatKey entry;
        entry.fallbackFamilies = fallbackFamilies;
        entry.family = fontFamily;
        entry.size = fontSize;
        entry.weight = fontWeight;
        entry.textAlignment = textAlignment;
        entry.paragraphAlignment = paragraphAlignment;
        entry.wordWrapping = wordWrapping;
        entry.format = format;
        formatCache.push_back(std::move(entry));
    }

    const std::wstring displayText = DisplayText(text);
    if (FAILED(factory->CreateTextLayout(displayText.c_str(), static_cast<UINT32>(displayText.size()), format.Get(),
                                         width, height, layout.GetAddressOf())))
    {
        layout.Reset();
    }
    ApplyLanguageFontFamily(layout.Get(), displayText, languageFontFamily);
    // 很多字体把记号画到圆圈的排版宽度之外、被裁掉；Segoe UI 能叠在圆圈上。
    if (layout && IsCircledCombiningMarks(displayText))
        layout->SetFontFamilyName(L"Segoe UI", {0, static_cast<UINT32>(displayText.size())});
    ApplyKeycapFont(layout.Get(), displayText);

    return layout;
}

void FillRoundedRect(DeviceResources &deviceResources, const RectF &bounds, float radius, D2D1_COLOR_F fill,
                     D2D1_COLOR_F stroke, float strokeWidth)
{
    ID2D1RenderTarget *target = deviceResources.GetRenderTarget();
    if (!target)
    {
        return;
    }

    ID2D1SolidColorBrush *fillBrush = deviceResources.GetSolidColorBrush(fill);
    ID2D1SolidColorBrush *strokeBrush = deviceResources.GetSolidColorBrush(stroke);
    if (!fillBrush || !strokeBrush)
    {
        return;
    }

    const auto rounded = D2D1::RoundedRect(
        D2D1::RectF(bounds.x, bounds.y, bounds.x + bounds.width, bounds.y + bounds.height), radius, radius);
    target->FillRoundedRectangle(rounded, fillBrush);
    if (strokeWidth > 0.0f)
    {
        target->DrawRoundedRectangle(rounded, strokeBrush, strokeWidth);
    }
}

void DrawLabel(DeviceResources &deviceResources, const std::wstring &text, float fontSize, bool bold,
               D2D1_COLOR_F color, const RectF &rect, DWRITE_TEXT_ALIGNMENT alignment,
               DWRITE_PARAGRAPH_ALIGNMENT paragraphAlignment, DWRITE_WORD_WRAPPING wrapping)
{
    ID2D1RenderTarget *target = deviceResources.GetRenderTarget();
    if (!target)
    {
        return;
    }

    const Theme &theme = ThemeManager::GetCurrent();
    IDWriteTextFormat *format = deviceResources.GetTextFormat(
        theme.uiFontFamily, fontSize, bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, alignment,
        paragraphAlignment, wrapping);
    ID2D1SolidColorBrush *brush = deviceResources.GetSolidColorBrush(color);
    if (!format || !brush)
    {
        return;
    }

    const std::wstring displayText = DisplayText(text);
    target->DrawTextW(displayText.c_str(), static_cast<UINT32>(displayText.size()), format,
                      D2D1::RectF(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height), brush);
}
} // namespace controls_detail
} // namespace msimeui
