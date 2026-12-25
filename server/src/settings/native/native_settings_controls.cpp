#include "settings/native/native_settings_controls.h"
#include "settings/native/native_settings_icons.h"

#include "utils/common_utils.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Fonts.h"
#include "msimeui/Scene.h"
#include "msimeui/ScrollAxis.h"
#include "msimeui/Window.h"

#include <d2d1_1.h>
#include <dwrite_3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace native_settings
{
namespace
{
constexpr float kUnbounded = 100000.0f;
constexpr size_t kNone = static_cast<size_t>(-1);

struct FormatEntry
{
    std::wstring family;
    float size = 0.0f;
    DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
    ComPtr<IDWriteTextFormat> format;
};

IDWriteTextFormat *GetFormat(const std::wstring &family, float size, DWRITE_FONT_WEIGHT weight)
{
    static std::vector<FormatEntry> cache;
    for (const auto &entry : cache)
    {
        if (entry.size == size && entry.weight == weight && entry.family == family)
            return entry.format.Get();
    }
    IDWriteFactory *factory = DWriteFactory();
    if (!factory)
        return nullptr;
    FormatEntry entry{family, size, weight, nullptr};
    if (FAILED(factory->CreateTextFormat(family.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL, size, L"zh-cn", entry.format.GetAddressOf())))
        return nullptr;
    msimeui::ApplyUiFontFallback(factory, entry.format.Get());
    cache.push_back(entry);
    return cache.back().format.Get();
}

const std::wstring &FamilyOf(const TextStyle &style)
{
    return style.family.empty() ? UiFontFamily() : style.family;
}

float DpiOf(msimeui::DeviceResources &dr)
{
    float dpiX = 96.0f;
    float dpiY = 96.0f;
    if (ID2D1RenderTarget *target = dr.GetRenderTarget())
        target->GetDpi(&dpiX, &dpiY);
    return dpiX > 0.0f ? dpiX : 96.0f;
}

// Rounds a rect to device pixels, as the browser snaps boxes before painting them.
RectF Snap(msimeui::DeviceResources &dr, const RectF &rect)
{
    const float scale = DpiOf(dr) / 96.0f;
    const float left = std::round(rect.x * scale) / scale;
    const float top = std::round(rect.y * scale) / scale;
    const float right = std::round((rect.x + rect.width) * scale) / scale;
    const float bottom = std::round((rect.y + rect.height) * scale) / scale;
    return {left, top, std::max(right - left, 0.0f), std::max(bottom - top, 0.0f)};
}

float OnePixel(msimeui::DeviceResources &dr)
{
    return 96.0f / DpiOf(dr);
}

struct LayerStack
{
    std::vector<ComPtr<ID2D1Layer>> free;
    std::vector<ComPtr<ID2D1Layer>> used;
    std::vector<D2D1_TEXT_ANTIALIAS_MODE> textModes;
    ComPtr<ID2D1RenderTarget> target;
};

LayerStack &Layers()
{
    static LayerStack stack;
    return stack;
}

std::wstring Lower(std::wstring text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    return text;
}

bool HitSelf(msimeui::Window *window, const msimeui::Visual &visual, const POINT &point)
{
    return window && visual.HitTest(window->ClientPixelsToDips(point));
}
} // namespace

// ---------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------
IDWriteFactory *DWriteFactory()
{
    static ComPtr<IDWriteFactory> factory = [] {
        ComPtr<IDWriteFactory> created;
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown **>(created.GetAddressOf()));
        return created;
    }();
    return factory.Get();
}

D2D1_RECT_F ToD2D(const RectF &rect)
{
    return D2D1::RectF(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height);
}

bool Contains(const RectF &rect, const PointF &point)
{
    return point.x >= rect.x && point.x < rect.x + rect.width && point.y >= rect.y && point.y < rect.y + rect.height;
}

RectF Inflate(const RectF &rect, float amount)
{
    return {rect.x - amount, rect.y - amount, rect.width + amount * 2.0f, rect.height + amount * 2.0f};
}

RectF Deflate(const RectF &rect, const Thickness &t)
{
    return {rect.x + t.left, rect.y + t.top, std::max(rect.width - t.left - t.right, 0.0f),
            std::max(rect.height - t.top - t.bottom, 0.0f)};
}

void FillRect(msimeui::DeviceResources &dr, const RectF &rect, const D2D1_COLOR_F &color)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    if (!target || color.a <= 0.0f)
        return;
    if (ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(color))
        target->FillRectangle(ToD2D(Snap(dr, rect)), brush);
}

void FillRounded(msimeui::DeviceResources &dr, const RectF &rect, float radius, const D2D1_COLOR_F &color)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    if (!target || color.a <= 0.0f)
        return;
    ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(color);
    if (!brush)
        return;
    const RectF snapped = Snap(dr, rect);
    if (radius <= 0.0f)
    {
        target->FillRectangle(ToD2D(snapped), brush);
        return;
    }
    const float r = std::min(radius, std::min(snapped.width, snapped.height) * 0.5f);
    target->FillRoundedRectangle(D2D1::RoundedRect(ToD2D(snapped), r, r), brush);
}

void StrokeRounded(msimeui::DeviceResources &dr, const RectF &rect, float radius, const D2D1_COLOR_F &color,
                   float width)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    if (!target || color.a <= 0.0f || width <= 0.0f)
        return;
    ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(color);
    if (!brush)
        return;
    // Borders paint in whole device pixels, as the browser rounds them.
    width = CssBorder(width);
    const RectF snapped = Snap(dr, rect);
    const float inset = width * 0.5f;
    const RectF inner = {snapped.x + inset, snapped.y + inset, std::max(snapped.width - width, 0.0f),
                         std::max(snapped.height - width, 0.0f)};
    const float r = std::max(std::min(radius - inset, std::min(inner.width, inner.height) * 0.5f), 0.0f);
    if (r <= 0.0f)
        target->DrawRectangle(ToD2D(inner), brush, width);
    else
        target->DrawRoundedRectangle(D2D1::RoundedRect(ToD2D(inner), r, r), brush, width);
}

void StyleCodeRun(IDWriteTextLayout *layout, DWRITE_TEXT_RANGE range, float fontSize)
{
    if (!layout || range.length == 0)
        return;
    layout->SetFontFamilyName(L"Consolas", range);
    layout->SetFontSize(fontSize, range);
    ComPtr<IDWriteTextLayout1> layout1;
    if (FAILED(layout->QueryInterface(IID_PPV_ARGS(layout1.GetAddressOf()))))
        return;
    constexpr float kPadding = 3.0f;
    const UINT32 last = range.startPosition + range.length - 1;
    layout1->SetCharacterSpacing(kPadding, range.length == 1 ? kPadding : 0.0f, 0.0f, {range.startPosition, 1});
    if (range.length > 1)
        layout1->SetCharacterSpacing(0.0f, kPadding, 0.0f, {last, 1});
}
void FillCodeBoxes(msimeui::DeviceResources &dr, IDWriteTextLayout *layout, PointF origin, DWRITE_TEXT_RANGE range,
                   float fontSize)
{
    if (!layout || range.length == 0)
        return;
    UINT32 count = 0;
    layout->HitTestTextRange(range.startPosition, range.length, origin.x, origin.y, nullptr, 0, &count);
    if (count == 0)
        return;
    std::vector<DWRITE_HIT_TEST_METRICS> runs(count);
    if (FAILED(layout->HitTestTextRange(range.startPosition, range.length, origin.x, origin.y, runs.data(), count,
                                        &count)))
        return;
    // The inline box is Consolas' content area (1.2em), a little below the middle of the line.
    const float boxHeight = fontSize * 1.2f;
    for (UINT32 i = 0; i < count; ++i)
    {
        const DWRITE_HIT_TEST_METRICS &run = runs[i];
        const float top = run.top + (run.height - boxHeight) * 0.5f + 0.3f;
        FillRounded(dr, {run.left, top, run.width, boxHeight}, 4.0f, CurrentPalette().bgNeutralFaded);
    }
}
void DrawLine(msimeui::DeviceResources &dr, PointF from, PointF to, const D2D1_COLOR_F &color, float width)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    if (!target || color.a <= 0.0f)
        return;
    if (ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(color))
        target->DrawLine(D2D1::Point2F(from.x, from.y), D2D1::Point2F(to.x, to.y), brush, width);
}

void DrawChevron(msimeui::DeviceResources &dr, PointF center, float size, float degrees, const D2D1_COLOR_F &color,
                 float strokeWidth)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    ID2D1SolidColorBrush *brush = target ? dr.GetSolidColorBrush(color) : nullptr;
    if (!brush)
        return;
    // A size x size box whose right and bottom borders are `strokeWidth` wide, rotated
    // about its center: the two border strips are filled as rectangles.
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    target->SetTransform(D2D1::Matrix3x2F::Rotation(degrees, D2D1::Point2F(0.0f, 0.0f)) *
                         D2D1::Matrix3x2F::Translation(center.x, center.y) * previous);
    const float half = size * 0.5f;
    target->FillRectangle(D2D1::RectF(half - strokeWidth, -half, half, half), brush);
    target->FillRectangle(D2D1::RectF(-half, half - strokeWidth, half - strokeWidth, half), brush);
    target->SetTransform(previous);
}

void PushOpacity(msimeui::DeviceResources &dr, float opacity)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    if (!target)
        return;
    LayerStack &stack = Layers();
    if (stack.target.Get() != target)
    {
        stack.free.clear();
        stack.used.clear();
        stack.textModes.clear();
        stack.target = target;
    }
    ComPtr<ID2D1Layer> layer;
    if (!stack.free.empty())
    {
        layer = stack.free.back();
        stack.free.pop_back();
    }
    else
    {
        target->CreateLayer(nullptr, layer.GetAddressOf());
    }
    stack.used.push_back(layer);
    // ClearType text drawn into a transparent layer comes out wrong (dark text vanishes);
    // the browser also falls back to grayscale inside an opacity layer.
    stack.textModes.push_back(target->GetTextAntialiasMode());
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                            D2D1::IdentityMatrix(), opacity),
                      layer.Get());
}

ScopedTextAntialias::ScopedTextAntialias(msimeui::DeviceResources &dr, D2D1_TEXT_ANTIALIAS_MODE mode)
    : target_(dr.GetRenderTarget())
{
    if (target_)
    {
        previous_ = target_->GetTextAntialiasMode();
        target_->SetTextAntialiasMode(mode);
    }
}

ScopedTextAntialias::~ScopedTextAntialias()
{
    if (target_)
        target_->SetTextAntialiasMode(previous_);
}

void PopOpacity(msimeui::DeviceResources &dr)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    LayerStack &stack = Layers();
    if (!target || stack.used.empty())
        return;
    target->PopLayer();
    stack.free.push_back(stack.used.back());
    stack.used.pop_back();
    if (!stack.textModes.empty())
    {
        target->SetTextAntialiasMode(stack.textModes.back());
        stack.textModes.pop_back();
    }
}

void BoxShadow::Render(msimeui::DeviceResources &dr, const RectF &box, float radius, const CssShadow *layers,
                       size_t count, float opacity)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    if (!target)
        return;
    // CSS paints the first layer on top: draw from the last.
    for (size_t i = std::min<size_t>(count, std::size(caches_)); i-- > 0;)
    {
        const CssShadow &layer = layers[i];
        if (layer.color.a <= 0.0f)
            continue;
        const RectF cast = Inflate(box, layer.spread);
        if (cast.width <= 0.0f || cast.height <= 0.0f)
            continue;
        const float r = std::max(radius + layer.spread, 0.0f);
        // A CSS blur radius is twice the gaussian's standard deviation.
        const msimeui::ShadowPass pass = {layer.blur * 0.5f, layer.color.a * opacity, layer.x, layer.y};
        const bool black = layer.color.r == 0.0f && layer.color.g == 0.0f && layer.color.b == 0.0f;
        if (black)
            caches_[i].Render(target, cast, r, &pass, 1);
        else
            caches_[i].Render(target, cast, r, &pass, 1,
                              D2D1::ColorF(layer.color.r, layer.color.g, layer.color.b, 1.0f));
    }
}

void DrawSvg(msimeui::DeviceResources &dr, const std::string &markup, const RectF &box, float opacity)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    if (!target || markup.empty() || box.width <= 0.0f || box.height <= 0.0f)
        return;
    const float scale = DpiOf(dr) / 96.0f;
    D2D1_MATRIX_3X2_F transform;
    target->GetTransform(&transform);
    RectF dest = box;
    // Only a translation keeps device pixels on a grid the box can be rounded to.
    if (transform._11 == 1.0f && transform._22 == 1.0f && transform._12 == 0.0f && transform._21 == 0.0f)
    {
        const float width = std::max(std::round(box.width * scale), 1.0f) / scale;
        const float height = std::max(std::round(box.height * scale), 1.0f) / scale;
        // Keep the box centered where it was, then round its origin in device space.
        const float x = box.x + (box.width - width) * 0.5f + transform._31;
        const float y = box.y + (box.height - height) * 0.5f + transform._32;
        dest = {std::round(x * scale) / scale - transform._31, std::round(y * scale) / scale - transform._32, width,
                height};
    }
    if (ID2D1Bitmap *bitmap = dr.GetSvgBitmap(markup, {dest.width, dest.height}))
        target->DrawBitmap(bitmap, ToD2D(dest), opacity);
}

void DrawIcon(msimeui::DeviceResources &dr, std::string_view markup, const RectF &box, const D2D1_COLOR_F &color,
              float opacity)
{
    // The icons are compile-time constants, so their address identifies them; a handful of
    // colors per icon (theme, hover, disabled) keeps this small.
    static std::map<std::pair<const char *, std::string>, std::string> cache;
    if (markup.empty())
        return;
    auto key = std::make_pair(markup.data(), ToCssHex(color) + std::to_string(color.a));
    auto it = cache.find(key);
    if (it == cache.end())
        it = cache.emplace(key, TintSvg(std::string(markup), color)).first;
    DrawSvg(dr, it->second, box, opacity);
}

// ---------------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------------
DWRITE_FONT_WEIGHT DesignWeight(DWRITE_FONT_WEIGHT weight)
{
    // The design maps Reshaped's weight tokens down (regular 400 -> 350, medium 500 -> 450,
    // semibold 600 and bold 700 -> 550); the standard weights the pages ask for follow it.
    switch (weight)
    {
    case DWRITE_FONT_WEIGHT_NORMAL:
        return kWeightRegular;
    case DWRITE_FONT_WEIGHT_MEDIUM:
        return kWeightMedium;
    case DWRITE_FONT_WEIGHT_SEMI_BOLD:
    case DWRITE_FONT_WEIGHT_BOLD:
        return kWeightBold;
    default:
        return weight;
    }
}

void TextLayout::Set(std::wstring text, TextStyle style)
{
    text_ = std::move(text);
    style_ = std::move(style);
    style_.weight = DesignWeight(style_.weight);
    layout_.Reset();
}

void TextLayout::SetText(std::wstring text)
{
    if (text == text_)
        return;
    text_ = std::move(text);
    layout_.Reset();
}

namespace
{
struct BlinkFontMetrics
{
    bool valid = false;
    float ascent = 0.0f;
    float descent = 0.0f;
    float lineGap = 0.0f;
};

// Metrics of the primary font as Blink uses them for line boxes: ascent, descent and line
// gap each rounded to whole pixels. DirectWrite's natural line height keeps the fractions,
// so text lines came out up to a pixel taller or shorter than in the page.
BlinkFontMetrics RoundedFontMetrics(const std::wstring &family, float size, DWRITE_FONT_WEIGHT weight)
{
    struct Entry
    {
        std::wstring family;
        DWRITE_FONT_WEIGHT weight;
        bool found;
        DWRITE_FONT_METRICS metrics;
    };
    static std::vector<Entry> cache;
    const Entry *entry = nullptr;
    for (const auto &item : cache)
    {
        if (item.weight == weight && item.family == family)
        {
            entry = &item;
            break;
        }
    }
    if (!entry)
    {
        Entry created{family, weight, false, {}};
        ComPtr<IDWriteFontCollection> fonts;
        UINT32 index = 0;
        BOOL exists = FALSE;
        ComPtr<IDWriteFontFamily> fontFamily;
        ComPtr<IDWriteFont> font;
        if (DWriteFactory() && SUCCEEDED(DWriteFactory()->GetSystemFontCollection(fonts.GetAddressOf())) &&
            SUCCEEDED(fonts->FindFamilyName(family.c_str(), &index, &exists)) && exists &&
            SUCCEEDED(fonts->GetFontFamily(index, fontFamily.GetAddressOf())) &&
            SUCCEEDED(fontFamily->GetFirstMatchingFont(weight, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                                       font.GetAddressOf())))
        {
            font->GetMetrics(&created.metrics);
            created.found = created.metrics.designUnitsPerEm > 0;
        }
        cache.push_back(created);
        entry = &cache.back();
    }
    BlinkFontMetrics result;
    if (!entry->found)
        return result;
    // Blink rounds at the zoomed font size: the page's px are kPageZoom pixels.
    const float scale = size * kPageZoom / static_cast<float>(entry->metrics.designUnitsPerEm);
    result.valid = true;
    result.ascent = std::round(static_cast<float>(entry->metrics.ascent) * scale) / kPageZoom;
    result.descent = std::round(static_cast<float>(entry->metrics.descent) * scale) / kPageZoom;
    result.lineGap = std::round(static_cast<float>(entry->metrics.lineGap) * scale) / kPageZoom;
    return result;
}
} // namespace

IDWriteTextLayout *TextLayout::Get(float maxWidth)
{
    const bool fixedWidth = style_.wrap || style_.align != DWRITE_TEXT_ALIGNMENT_LEADING;
    const float width = fixedWidth ? std::max(maxWidth, 1.0f) : kUnbounded;
    if (layout_ && width_ == width)
        return layout_.Get();
    layout_.Reset();
    width_ = width;
    const std::wstring shown = msimeui::DisplayText(text_);
    IDWriteTextFormat *format = GetFormat(FamilyOf(style_), style_.size, style_.weight);
    IDWriteFactory *factory = DWriteFactory();
    if (!format || !factory ||
        FAILED(factory->CreateTextLayout(shown.c_str(), static_cast<UINT32>(shown.size()), format, width, kUnbounded,
                                         layout_.GetAddressOf())))
        return nullptr;
    layout_->SetWordWrapping(style_.wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    layout_->SetTextAlignment(style_.align);
    if (style_.letterSpacing != 0.0f)
    {
        ComPtr<IDWriteTextLayout1> layout1;
        if (SUCCEEDED(layout_.As(&layout1)))
            layout1->SetCharacterSpacing(0.0f, style_.letterSpacing, 0.0f,
                                         DWRITE_TEXT_RANGE{0, static_cast<UINT32>(shown.size())});
    }
    // CSS `text-spacing-trim: normal` (trim-adjacent), which Chrome applies: a full-width
    // closing mark followed by another punctuation mark loses the blank half after it, and
    // an opening mark after punctuation loses the blank half before it, so "）。" and
    // "」，" set tight.
    {
        static const std::wstring kClosing = L"、。，．：；！？）」』】〕〉》\x201D\x2019";
        static const std::wstring kOpening = L"（「『【〔〈《\x201C\x2018";
        const auto isClosing = [](wchar_t c) { return kClosing.find(c) != std::wstring::npos; };
        const auto isOpening = [](wchar_t c) { return kOpening.find(c) != std::wstring::npos; };
        ComPtr<IDWriteTextLayout1> layout1;
        const float half = style_.size * 0.5f;
        const bool spacing = SUCCEEDED(layout_.As(&layout1));
        for (size_t i = 0; spacing && i < shown.size(); ++i)
        {
            const wchar_t c = shown[i];
            float leading = 0.0f;
            float trailing = style_.letterSpacing;
            // Only closing brackets carry their blank on the end; 、。， already sit left.
            if (isClosing(c) && i + 1 < shown.size() && (isClosing(shown[i + 1]) || isOpening(shown[i + 1])) &&
                kClosing.find(c) >= 8)
                trailing -= half;
            if (isOpening(c) && i > 0 && (isClosing(shown[i - 1]) || isOpening(shown[i - 1])))
                leading -= half;
            if (leading != 0.0f || trailing != style_.letterSpacing)
                layout1->SetCharacterSpacing(leading, trailing, 0.0f, DWRITE_TEXT_RANGE{static_cast<UINT32>(i), 1});
        }
    }
    // Noto Sans SC is a variable font and the design asks for weights between its named
    // instances (350, 450, 550): set the weight axis itself, as the browser does. Fonts
    // without the axis ignore it.
    {
        ComPtr<IDWriteTextLayout4> layout4;
        if (SUCCEEDED(layout_.As(&layout4)))
        {
            const DWRITE_FONT_AXIS_VALUE weight = {DWRITE_FONT_AXIS_TAG_WEIGHT, static_cast<float>(style_.weight)};
            layout4->SetFontAxisValues(&weight, 1, DWRITE_TEXT_RANGE{0, static_cast<UINT32>(shown.size())});
        }
    }
    // Lines are as tall as the browser makes them: line-height normal is the font's rounded
    // ascent, descent and gap; an explicit line-height splits its extra space above and below.
    const BlinkFontMetrics font = RoundedFontMetrics(FamilyOf(style_), style_.size, style_.weight);
    if (font.valid)
    {
        const float content = font.ascent + font.descent;
        const float spacing = style_.lineHeight > 0.0f ? style_.size * style_.lineHeight : content + font.lineGap;
        layout_->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, spacing, font.ascent + (spacing - content) * 0.5f);
    }
    return layout_.Get();
}

SizeF TextLayout::Measure(float maxWidth)
{
    IDWriteTextLayout *layout = Get(maxWidth);
    if (!layout)
        return {};
    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);
    float width = metrics.widthIncludingTrailingWhitespace + style_.stroke;
    if (style_.wrap || style_.align != DWRITE_TEXT_ALIGNMENT_LEADING)
        width = std::min(width, std::max(maxWidth, 0.0f));
    float height = metrics.height;
    if (text_.empty())
        height = LineHeight(style_);
    return {std::ceil(width), height};
}

void TextLayout::Draw(msimeui::DeviceResources &dr, PointF origin, const D2D1_COLOR_F &color, float maxWidth)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    IDWriteTextLayout *layout = Get(maxWidth);
    ID2D1SolidColorBrush *brush = target ? dr.GetSolidColorBrush(color) : nullptr;
    if (!layout || !brush || color.a <= 0.0f)
        return;
    const D2D1_DRAW_TEXT_OPTIONS options = D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT;
    target->DrawTextLayout(D2D1::Point2F(origin.x, origin.y), layout, brush, options);
    if (style_.stroke > 0.0f)
        target->DrawTextLayout(D2D1::Point2F(origin.x + style_.stroke, origin.y), layout, brush, options);
}

float MeasureTextWidth(const std::wstring &text, const TextStyle &style)
{
    TextLayout layout;
    TextStyle single = style;
    single.wrap = false;
    single.align = DWRITE_TEXT_ALIGNMENT_LEADING;
    layout.Set(text, single);
    return layout.Measure(kUnbounded).width;
}

float LineHeight(const TextStyle &style)
{
    if (style.lineHeight > 0.0f)
        return style.size * style.lineHeight;
    if (const BlinkFontMetrics font = RoundedFontMetrics(FamilyOf(style), style.size, style.weight); font.valid)
        return font.ascent + font.descent + font.lineGap;
    struct Entry
    {
        std::wstring family;
        float size;
        DWRITE_FONT_WEIGHT weight;
        float height;
    };
    static std::vector<Entry> cache;
    const std::wstring &family = FamilyOf(style);
    for (const auto &entry : cache)
    {
        if (entry.size == style.size && entry.weight == style.weight && entry.family == family)
            return entry.height;
    }
    TextLayout probe;
    TextStyle single = style;
    single.wrap = false;
    probe.Set(L"水Ag", single);
    float height = style.size * 1.32f;
    if (IDWriteTextLayout *layout = probe.Get(kUnbounded))
    {
        DWRITE_TEXT_METRICS metrics{};
        layout->GetMetrics(&metrics);
        height = metrics.height;
    }
    cache.push_back({family, style.size, style.weight, height});
    return height;
}

void DrawTextInRect(msimeui::DeviceResources &dr, const std::wstring &text, const TextStyle &style, const RectF &rect,
                    const D2D1_COLOR_F &color, bool center)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    if (!target || text.empty())
        return;
    TextLayout layout;
    TextStyle single = style;
    single.wrap = false;
    single.align = DWRITE_TEXT_ALIGNMENT_LEADING;
    layout.Set(text, single);
    const SizeF size = layout.Measure(kUnbounded);
    const float x = center ? rect.x + (rect.width - size.width) * 0.5f : rect.x;
    const float y = rect.y + (rect.height - size.height) * 0.5f;
    target->PushAxisAlignedClip(ToD2D(rect), D2D1_ANTIALIAS_MODE_ALIASED);
    layout.Draw(dr, {x, y}, color, kUnbounded);
    target->PopAxisAlignedClip();
}

ColorTransition::ColorTransition(double durationMs, msimeui::Easing easing) : durationMs_(durationMs), easing_(easing)
{
}

void ColorTransition::SetTarget(const D2D1_COLOR_F &target, msimeui::Window *window)
{
    if (!initialized_)
    {
        from_ = to_ = target;
        initialized_ = true;
        return;
    }
    if (target.r == to_.r && target.g == to_.g && target.b == to_.b && target.a == to_.a)
        return;
    const double now = window ? window->GetFrameTime() : msimeui::NowMs();
    from_ = msimeui::LerpColor(from_, to_, progress_.Value(now));
    to_ = target;
    progress_.Start(0.0f, 1.0f, durationMs_, easing_, now);
    if (window)
        window->RequestAnimationFrame();
}

D2D1_COLOR_F ColorTransition::Value(msimeui::Window *window)
{
    const double now = window ? window->GetFrameTime() : msimeui::NowMs();
    if (progress_.IsRunning(now) && window)
        window->RequestAnimationFrame();
    return msimeui::LerpColor(from_, to_, progress_.Value(now));
}

D2D1_COLOR_F RoleColor(TextRole role)
{
    const Palette &p = CurrentPalette();
    switch (role)
    {
    case TextRole::Secondary:
        return p.textSecondary;
    case TextRole::Muted:
        return p.textMuted;
    case TextRole::Subtle:
        return p.textSubtle;
    case TextRole::Sidebar:
        return p.sidebarItem;
    case TextRole::Accent:
        return p.accent;
    case TextRole::Danger:
        return p.dangerText;
    case TextRole::Primary:
    case TextRole::Custom:
    default:
        return p.text;
    }
}

Label::Label(std::wstring text, TextStyle style, TextRole role) : role_(role)
{
    layout_.Set(std::move(text), std::move(style));
}

void Label::SetText(std::wstring text)
{
    if (text == layout_.Text())
        return;
    layout_.SetText(std::move(text));
    InvalidateMeasure();
    InvalidateVisual();
}

const std::wstring &Label::GetText() const
{
    return layout_.Text();
}

void Label::SetRole(TextRole role)
{
    if (role_ == role)
    {
        return;
    }
    role_ = role;
    InvalidateVisual();
}

void Label::SetColor(D2D1_COLOR_F color)
{
    role_ = TextRole::Custom;
    color_ = color;
    InvalidateVisual();
}

void Label::SetStyle(TextStyle style)
{
    layout_.Set(layout_.Text(), std::move(style));
    InvalidateMeasure();
}

void Label::SetOpacity(float opacity)
{
    opacity_ = opacity;
    InvalidateVisual();
}

void Label::SetOnClick(std::function<void()> handler)
{
    onClick_ = std::move(handler);
}

void Label::SetHoverColor(D2D1_COLOR_F color)
{
    hoverColor_ = color;
}

SizeF Label::Measure(const SizeF &availableSize)
{
    const SizeF size = layout_.Measure(availableSize.width);
    return {std::min(size.width, availableSize.width), size.height};
}

void Label::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void Label::Render(msimeui::DeviceResources &dr)
{
    D2D1_COLOR_F color = role_ == TextRole::Custom ? color_ : RoleColor(role_);
    if (hovered_ && hoverColor_.a > 0.0f)
        color = hoverColor_;
    if (InDisabledSubtree())
        color = CurrentPalette().fgDisabled;
    color.a *= opacity_;
    layout_.Draw(dr, {bounds_.x, bounds_.y}, color, bounds_.width);
}

bool Label::OnMouseDown(const POINT &point, WPARAM)
{
    pressed_ = onClick_ && HitSelf(window_, *this, point);
    return pressed_;
}

bool Label::OnMouseUp(const POINT &point, WPARAM)
{
    if (!pressed_)
        return false;
    pressed_ = false;
    if (HitSelf(window_, *this, point) && onClick_)
    {
        const auto handler = onClick_;
        handler();
    }
    return true;
}

void Label::OnMouseEnter()
{
    hovered_ = true;
    if (hoverColor_.a > 0.0f)
        InvalidateVisual();
}

void Label::OnMouseLeave()
{
    hovered_ = false;
    pressed_ = false;
    if (hoverColor_.a > 0.0f)
        InvalidateVisual();
}

HCURSOR Label::GetCursor() const
{
    return LoadCursor(nullptr, onClick_ ? IDC_HAND : IDC_ARROW);
}

TextStyle PageTitleStyle()
{
    // <Text variant="featured-5" weight="bold">
    TextStyle style;
    style.size = kFontPageTitle;
    style.lineHeight = kLineHeightPageTitle;
    style.weight = kWeightBold;
    return style;
}

TextStyle SectionTitleStyle()
{
    // <Text variant="body-1" weight="bold">
    TextStyle style;
    style.size = kFontSectionTitle;
    style.lineHeight = kLineHeightSectionTitle;
    style.weight = kWeightBold;
    return style;
}

TextStyle SubItemTitleStyle()
{
    // <Text variant="body-2" weight="bold">
    TextStyle style;
    style.size = kFontBody;
    style.lineHeight = kLineHeightBody;
    style.weight = kWeightBold;
    return style;
}

TextStyle BodyStyle()
{
    // <Text variant="body-2">
    TextStyle style;
    style.size = kFontBody;
    style.lineHeight = kLineHeightBody;
    return style;
}

TextStyle ControlStyle()
{
    // Text inside fields, selects and buttons: --rs-*-font-size 12px, line-height 18px.
    TextStyle style;
    style.size = 12.0f;
    style.lineHeight = 18.0f / 12.0f;
    return style;
}

TextStyle CaptionStyle()
{
    // <Text variant="caption-1" color="neutral-faded">
    TextStyle style;
    style.size = kFontCaption;
    style.lineHeight = kLineHeightCaption;
    style.wrap = true;
    return style;
}

std::shared_ptr<Label> MakeTitle(std::wstring text, std::wstring searchDescription)
{
    auto label = std::make_shared<Label>(text, SectionTitleStyle());
    IndexSettingTitle(label, std::move(text), std::move(searchDescription));
    return label;
}

std::shared_ptr<Label> MakeSubTitle(std::wstring text, std::wstring searchDescription)
{
    auto label = std::make_shared<Label>(text, SubItemTitleStyle());
    IndexSettingTitle(label, std::move(text), std::move(searchDescription));
    return label;
}

std::shared_ptr<Label> MakeDescription(std::wstring text)
{
    auto label = std::make_shared<Label>(std::move(text), CaptionStyle(), TextRole::Muted);
    // <View gap={1}> between the title and its description.
    label->SetMargin({0.0f, 4.0f, 0.0f, 0.0f});
    return label;
}

std::shared_ptr<Label> MakeFadedCaption(std::wstring text)
{
    return std::make_shared<Label>(std::move(text), CaptionStyle(), TextRole::Muted);
}

// ---------------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------------
Column::Column(float gap) : msimeui::StackPanel(gap), gap_(gap)
{
}

namespace
{
// A hidden Hideable is `display: none`: no box, so no gap either.
bool IsCollapsed(const msimeui::Visual &child)
{
    const auto *hideable = dynamic_cast<const Hideable *>(&child);
    return hideable && !hideable->IsVisible();
}
} // namespace

void Column::SetHorizontalContentAlignment(msimeui::HorizontalAlignment alignment)
{
    alignment_ = alignment;
    InvalidateMeasure();
}

SizeF Column::Measure(const SizeF &availableSize)
{
    const Thickness padding = GetPadding();
    const SizeF inner = {std::max(0.0f, availableSize.width - padding.left - padding.right),
                         std::max(0.0f, availableSize.height - padding.top - padding.bottom)};
    sizes_.clear();
    float width = 0.0f;
    float height = 0.0f;
    bool any = false;
    for (const auto &child : children_)
    {
        const SizeF size = child->MeasureInLayout(inner);
        sizes_.push_back(size);
        width = std::max(width, size.width);
        if (IsCollapsed(*child))
            continue;
        height += size.height + (any ? gap_ : 0.0f);
        any = true;
    }
    return {std::min(width + padding.left + padding.right, availableSize.width), height + padding.top + padding.bottom};
}

void Column::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    const Thickness padding = GetPadding();
    const float x = finalRect.x + padding.left;
    const float width = std::max(0.0f, finalRect.width - padding.left - padding.right);
    float y = finalRect.y + padding.top;
    bool any = false;
    for (size_t i = 0; i < children_.size() && i < sizes_.size(); ++i)
    {
        const float height = sizes_[i].height;
        const bool collapsed = IsCollapsed(*children_[i]);
        if (!collapsed && any)
            y += gap_;
        float childX = x;
        float childWidth = width;
        if (alignment_ != msimeui::HorizontalAlignment::Stretch)
        {
            childWidth = std::min(sizes_[i].width, width);
            if (alignment_ == msimeui::HorizontalAlignment::Trailing)
                childX = x + width - childWidth;
            else if (alignment_ == msimeui::HorizontalAlignment::Center)
                childX = x + (width - childWidth) * 0.5f;
        }
        children_[i]->ArrangeInLayout({childX, y, childWidth, height});
        if (!collapsed)
        {
            y += height;
            any = true;
        }
    }
}

Column &Column::Add(VisualPtr child)
{
    AddChild(std::move(child));
    return *this;
}

Row::Row(float gap) : gap_(gap)
{
}

Row &Row::Add(VisualPtr child, float grow)
{
    grow_.push_back(grow);
    AddChild(std::move(child));
    return *this;
}

void Row::SetAlign(Align align)
{
    align_ = align;
    InvalidateArrange();
}

void Row::SetJustify(Justify justify)
{
    justify_ = justify;
    InvalidateArrange();
}

void Row::SetWrap(bool wrap, float rowGap)
{
    wrap_ = wrap;
    rowGap_ = rowGap;
    InvalidateMeasure();
}

SizeF Row::Measure(const SizeF &availableSize)
{
    const SizeF inner = {std::max(availableSize.width - padding_.left - padding_.right, 0.0f),
                         std::max(availableSize.height - padding_.top - padding_.bottom, 0.0f)};
    sizes_.assign(children_.size(), SizeF{});
    lines_.clear();

    // Fixed children first, at their natural width; growing ones then share the rest.
    float fixedWidth = 0.0f;
    float totalGrow = 0.0f;
    size_t visibleCount = 0;
    for (size_t i = 0; i < children_.size(); ++i)
    {
        const float grow = i < grow_.size() ? grow_[i] : 0.0f;
        if (grow > 0.0f && !wrap_)
        {
            totalGrow += grow;
            continue;
        }
        sizes_[i] = children_[i]->MeasureInLayout(
            {wrap_ ? inner.width : std::max(inner.width - fixedWidth, 0.0f), inner.height});
        fixedWidth += sizes_[i].width;
        if (sizes_[i].width > 0.0f || sizes_[i].height > 0.0f)
            ++visibleCount;
    }
    if (!wrap_)
    {
        size_t growCount = 0;
        for (float g : grow_)
            growCount += g > 0.0f ? 1 : 0;
        const size_t gaps = visibleCount + growCount > 0 ? visibleCount + growCount - 1 : 0;
        const float remaining = std::max(inner.width - fixedWidth - gap_ * static_cast<float>(gaps), 0.0f);
        for (size_t i = 0; i < children_.size(); ++i)
        {
            const float grow = i < grow_.size() ? grow_[i] : 0.0f;
            if (grow <= 0.0f)
                continue;
            const SizeF measured = children_[i]->MeasureInLayout({remaining * grow / totalGrow, inner.height});
            sizes_[i] = {remaining * grow / totalGrow, measured.height};
        }
    }

    // Break into lines (a single line unless wrapping).
    Line line;
    for (size_t i = 0; i < children_.size(); ++i)
    {
        const SizeF &size = sizes_[i];
        const bool empty = size.width <= 0.0f && size.height <= 0.0f;
        const float add = empty ? 0.0f : size.width + (line.end > line.begin && line.width > 0.0f ? gap_ : 0.0f);
        if (wrap_ && line.end > line.begin && line.width + add > inner.width + 0.5f)
        {
            lines_.push_back(line);
            line = Line{i, i, 0.0f, 0.0f};
        }
        line.width += empty ? 0.0f : size.width + (line.width > 0.0f ? gap_ : 0.0f);
        line.height = std::max(line.height, size.height);
        line.end = i + 1;
    }
    lines_.push_back(line);

    float width = 0.0f;
    float height = 0.0f;
    for (size_t i = 0; i < lines_.size(); ++i)
    {
        width = std::max(width, lines_[i].width);
        height += lines_[i].height + (i > 0 ? rowGap_ : 0.0f);
    }
    if (totalGrow > 0.0f && !wrap_)
        width = inner.width;
    return {width + padding_.left + padding_.right, height + padding_.top + padding_.bottom};
}

void Row::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    const RectF inner = Deflate(finalRect, padding_);
    float y = inner.y;
    if (lines_.size() == 1 && align_ != Align::Start)
    {
        // A single line uses the whole cross size, so `align-items` applies to it.
        lines_[0].height = std::max(lines_[0].height, inner.height);
    }
    for (const Line &line : lines_)
    {
        size_t visible = 0;
        for (size_t i = line.begin; i < line.end; ++i)
            visible += (sizes_[i].width > 0.0f || sizes_[i].height > 0.0f) ? 1 : 0;
        float x = inner.x;
        float gap = gap_;
        const float free = std::max(inner.width - line.width, 0.0f);
        if (justify_ == Justify::Center)
            x += free * 0.5f;
        else if (justify_ == Justify::End)
            x += free;
        else if (justify_ == Justify::SpaceBetween && visible > 1)
            gap += free / static_cast<float>(visible - 1);
        bool first = true;
        for (size_t i = line.begin; i < line.end; ++i)
        {
            const SizeF size = sizes_[i];
            const bool empty = size.width <= 0.0f && size.height <= 0.0f;
            if (!empty && !first)
                x += gap;
            float childY = y;
            float childHeight = size.height;
            switch (align_)
            {
            case Align::Center:
                childY = y + (line.height - size.height) * 0.5f;
                break;
            case Align::End:
                childY = y + line.height - size.height;
                break;
            case Align::Stretch:
                childHeight = line.height;
                break;
            case Align::Start:
            default:
                break;
            }
            children_[i]->ArrangeInLayout({x, childY, size.width, childHeight});
            if (!empty)
            {
                x += size.width;
                first = false;
            }
        }
        y += line.height + rowGap_;
    }
}

void Row::Render(msimeui::DeviceResources &dr)
{
    for (const auto &child : children_)
    {
        const RectF &b = child->GetBounds();
        if (dr.IsVisible(Inflate(b, 24.0f)))
            child->Render(dr);
    }
}

CenteredColumn::CenteredColumn(VisualPtr child, float maxWidth)
    : msimeui::Container(std::move(child)), maxWidth_(maxWidth)
{
}

SizeF CenteredColumn::Measure(const SizeF &availableSize)
{
    const float innerWidth = std::max(0.0f, std::min(availableSize.width - padding_.left - padding_.right, maxWidth_));
    const float innerHeight = std::max(0.0f, availableSize.height - padding_.top - padding_.bottom);
    const SizeF childSize = child_ ? child_->MeasureInLayout({innerWidth, innerHeight}) : SizeF{};
    return {availableSize.width, childSize.height + padding_.top + padding_.bottom};
}

void CenteredColumn::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    if (!child_)
        return;
    const float available = std::max(0.0f, finalRect.width - padding_.left - padding_.right);
    const float width = std::min(available, maxWidth_);
    const float x = finalRect.x + padding_.left + (available - width) * 0.5f;
    child_->ArrangeInLayout(
        {x, finalRect.y + padding_.top, width, std::max(0.0f, finalRect.height - padding_.top - padding_.bottom)});
}

Hideable::Hideable(VisualPtr child, bool visible) : msimeui::Container(std::move(child)), visible_(visible)
{
}

void Hideable::SetVisible(bool visible)
{
    if (visible_ == visible)
        return;
    visible_ = visible;
    InvalidateMeasure();
    InvalidateVisual();
}

void Hideable::SetOnReveal(std::function<void()> handler)
{
    onReveal_ = std::move(handler);
}

void Hideable::Reveal()
{
    if (visible_ || !onReveal_)
        return;
    const auto handler = onReveal_;
    handler();
}

bool RevealInAncestors(msimeui::Visual &visual)
{
    bool shown = true;
    for (msimeui::Visual *ancestor = visual.GetParentVisual(); ancestor; ancestor = ancestor->GetParentVisual())
    {
        if (auto *hideable = dynamic_cast<Hideable *>(ancestor))
        {
            hideable->Reveal();
            shown = shown && hideable->IsVisible();
        }
    }
    return shown;
}

SizeF Hideable::Measure(const SizeF &availableSize)
{
    // MeasureInLayout already took a margin set since the last pass off `availableSize`
    // and adds margin_ to the result after this returns: move it into spacing_ now.
    SizeF available = availableSize;
    if (margin_.left != 0.0f || margin_.top != 0.0f || margin_.right != 0.0f || margin_.bottom != 0.0f)
    {
        available.width += margin_.left + margin_.right;
        available.height += margin_.top + margin_.bottom;
        spacing_ = {spacing_.left + margin_.left, spacing_.top + margin_.top, spacing_.right + margin_.right,
                    spacing_.bottom + margin_.bottom};
        margin_ = {};
    }
    if (!visible_ || !child_)
        return {};
    const Thickness inset = {padding_.left + spacing_.left, padding_.top + spacing_.top,
                             padding_.right + spacing_.right, padding_.bottom + spacing_.bottom};
    const SizeF childSize = child_->MeasureInLayout({std::max(available.width - inset.left - inset.right, 0.0f),
                                                     std::max(available.height - inset.top - inset.bottom, 0.0f)});
    return {childSize.width + inset.left + inset.right, childSize.height + inset.top + inset.bottom};
}

void Hideable::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    // A hidden child was never measured; arranging it would read measurements it does not have.
    if (child_ && visible_)
        child_->ArrangeInLayout(
            Deflate(finalRect, {padding_.left + spacing_.left, padding_.top + spacing_.top,
                                padding_.right + spacing_.right, padding_.bottom + spacing_.bottom}));
}

void Hideable::Render(msimeui::DeviceResources &dr)
{
    if (visible_)
        msimeui::Container::Render(dr);
}

msimeui::Visual *Hideable::FindVisualAt(const PointF &point)
{
    return visible_ ? msimeui::Container::FindVisualAt(point) : nullptr;
}

msimeui::Visual *Hideable::FindFocusableAt(const PointF &point)
{
    return visible_ ? msimeui::Container::FindFocusableAt(point) : nullptr;
}

msimeui::Visual *Hideable::FindFirstFocusableDescendant()
{
    return visible_ ? msimeui::Container::FindFirstFocusableDescendant() : nullptr;
}

namespace
{
int g_disabledSubtree = 0;
}

bool InDisabledSubtree()
{
    return g_disabledSubtree > 0;
}

Dimmable::Dimmable(VisualPtr child, float opacity) : msimeui::Container(std::move(child)), opacity_(opacity)
{
}

void Dimmable::SetDisabled(bool disabled)
{
    if (disabled_ == disabled)
        return;
    disabled_ = disabled;
    InvalidateVisual();
}

void Dimmable::Render(msimeui::DeviceResources &dr)
{
    if (!disabled_)
    {
        msimeui::Container::Render(dr);
        return;
    }
    if (opacity_ > 0.0f)
    {
        PushOpacity(dr, opacity_);
        msimeui::Container::Render(dr);
        PopOpacity(dr);
        return;
    }
    ++g_disabledSubtree;
    msimeui::Container::Render(dr);
    --g_disabledSubtree;
}

msimeui::Visual *Dimmable::FindVisualAt(const PointF &point)
{
    if (!disabled_)
        return msimeui::Container::FindVisualAt(point);
    return HitTest(point) ? this : nullptr;
}

msimeui::Visual *Dimmable::FindFocusableAt(const PointF &point)
{
    return disabled_ ? nullptr : msimeui::Container::FindFocusableAt(point);
}

Spacer::Spacer(float width, float height) : width_(width), height_(height)
{
}

SizeF Spacer::Measure(const SizeF &availableSize)
{
    return {std::min(width_, availableSize.width), height_};
}

void Spacer::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void Spacer::Render(msimeui::DeviceResources &)
{
}

// ---------------------------------------------------------------------------------
// Page structure
// ---------------------------------------------------------------------------------
Section::Section(VisualPtr child, float padding) : msimeui::Container(std::move(child)), inset_(padding)
{
}

SizeF Section::Measure(const SizeF &availableSize)
{
    // <Card padding={4}>: 16px inside the box (unless the card names another); the border
    // is an overlay (::before) and takes no room.
    padding_ = {inset_, inset_, inset_, inset_};
    return msimeui::Container::Measure(availableSize);
}

void Section::Arrange(const RectF &finalRect)
{
    msimeui::Container::Arrange(finalRect);
}

void Section::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    // --rs-radius-large
    constexpr float kRadius = 10.0f;
    const RectF box = Snap(dr, bounds_);
    shadow_.Render(dr, box, kRadius, p.shadowOutline, std::size(p.shadowOutline));
    FillRounded(dr, box, kRadius, p.bgElevationBase);
    StrokeRounded(dr, box, kRadius, p.borderNeutralFaded, 1.0f);
    msimeui::Container::Render(dr);
}

RuledBox::RuledBox(VisualPtr child, float paddingTop) : msimeui::Container(std::move(child)), paddingTop_(paddingTop)
{
}

SizeF RuledBox::Measure(const SizeF &availableSize)
{
    padding_ = {0.0f, paddingTop_, 0.0f, 0.0f};
    return msimeui::Container::Measure(availableSize);
}

void RuledBox::Render(msimeui::DeviceResources &dr)
{
    // The border is the ::before overlay: it paints over the top pixel and takes no room.
    const float scale = DpiOf(dr) / 96.0f;
    const float top = std::round(bounds_.y * scale) / scale;
    FillRect(dr, {bounds_.x, top, bounds_.width, CssBorder()}, CurrentPalette().borderNeutralFaded);
    msimeui::Container::Render(dr);
}
Divider::Divider(Kind kind) : kind_(kind)
{
    if (kind_ == Kind::Section)
        SetMargin({0.0f, 8.0f, 0.0f, 16.0f});
}

SizeF Divider::Measure(const SizeF &availableSize)
{
    // Reshaped's divided lists (<View divided>) draw the separator over the last pixel of the
    // row above it, so option rows keep their 30px pitch; only the card divider takes room.
    if (kind_ == Kind::Option)
        return {availableSize.width, 0.0f};
    return {availableSize.width, CssBorder(1.0f)};
}

void Divider::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void Divider::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const float pixel = CssBorder(1.0f);
    const float scale = DpiOf(dr) / 96.0f;
    const float y = kind_ == Kind::Option ? bounds_.y - pixel : bounds_.y;
    const float top = std::round(y * scale) / scale;
    const D2D1_COLOR_F color = kind_ == Kind::Section ? p.borderNeutralFaded : p.borderDivider;
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    if (ID2D1SolidColorBrush *brush = target ? dr.GetSolidColorBrush(color) : nullptr)
        target->FillRectangle(D2D1::RectF(bounds_.x, top, bounds_.x + bounds_.width, top + pixel), brush);
}

SettingRow::SettingRow(VisualPtr left, VisualPtr control) : left_(std::move(left)), control_(std::move(control))
{
    if (left_)
        AddChild(left_);
    if (control_)
        AddChild(control_);
}

SizeF SettingRow::Measure(const SizeF &availableSize)
{
    // <View direction="row" gap={4}>: 16px between the text and the control.
    constexpr float kGap = 16.0f;
    controlSize_ = control_ ? control_->MeasureInLayout(availableSize) : SizeF{};
    const bool hasControl = control_ && (controlSize_.width > 0.0f || controlSize_.height > 0.0f);
    const float leftWidth = std::max(0.0f, availableSize.width - (hasControl ? controlSize_.width + kGap : 0.0f));
    leftSize_ = left_ ? left_->MeasureInLayout({leftWidth, availableSize.height}) : SizeF{};
    return {availableSize.width, std::max(leftSize_.height, controlSize_.height)};
}

void SettingRow::Arrange(const RectF &finalRect)
{
    // <View direction="row" gap={4}>: 16px between the text and the control.
    constexpr float kGap = 16.0f;
    bounds_ = finalRect;
    const bool hasControl = control_ && (controlSize_.width > 0.0f || controlSize_.height > 0.0f);
    if (control_)
    {
        control_->ArrangeInLayout({finalRect.x + finalRect.width - controlSize_.width,
                                   finalRect.y + (finalRect.height - controlSize_.height) * 0.5f, controlSize_.width,
                                   controlSize_.height});
    }
    if (left_)
    {
        const float leftWidth = std::max(0.0f, finalRect.width - (hasControl ? controlSize_.width + kGap : 0.0f));
        left_->ArrangeInLayout(
            {finalRect.x, finalRect.y + (finalRect.height - leftSize_.height) * 0.5f, leftWidth, leftSize_.height});
    }
}

void SettingRow::Render(msimeui::DeviceResources &dr)
{
    for (const auto &child : children_)
        child->Render(dr);
}

VisualPtr MakeTitleBlock(std::wstring title, std::wstring description, bool subItem)
{
    // The design's row text (<View gap={1}>): title, then the faded caption 4px below.
    auto column = std::make_shared<Column>(0.0f);
    column->Add(subItem ? MakeSubTitle(std::move(title), description) : MakeTitle(std::move(title), description));
    if (!description.empty())
    {
        // <View gap={1}>: 4px under the title, sub item or not.
        column->Add(MakeDescription(std::move(description)));
    }
    return column;
}

namespace
{
// Innermost SettingsIndexScope, or empty when no page is being indexed.
struct RowCollectorState
{
    std::string pageId;
    std::function<void(const SettingsIndexScope::Row &)> collector;
};

thread_local std::vector<RowCollectorState> g_rowCollectorStack;
} // namespace

void IndexSettingTitle(const std::shared_ptr<msimeui::Visual> &title, std::wstring text, std::wstring description)
{
    if (!title || text.empty() || g_rowCollectorStack.empty() || !g_rowCollectorStack.back().collector)
        return;
    g_rowCollectorStack.back().collector({std::move(text), std::move(description), title});
}

std::shared_ptr<SettingRow> MakeRow(std::wstring title, std::wstring description, VisualPtr control, bool subItem)
{
    return std::make_shared<SettingRow>(MakeTitleBlock(std::move(title), std::move(description), subItem),
                                        std::move(control));
}
SettingsIndexScope::SettingsIndexScope(std::string pageId, std::function<void(const Row &)> collector)
{
    g_rowCollectorStack.push_back({std::move(pageId), std::move(collector)});
}

SettingsIndexScope::~SettingsIndexScope()
{
    if (!g_rowCollectorStack.empty())
        g_rowCollectorStack.pop_back();
}

PageBuilder::PageBuilder(std::wstring title) : column_(std::make_shared<Column>(0.0f))
{
    // The page is a <View gap={3}>: the title (inset 4px) and then the cards, 12px apart.
    // The window pads the column itself (`.content`).
    header_ = std::make_shared<Label>(std::move(title), PageTitleStyle());
    header_->SetMargin({4.0f, 0.0f, 4.0f, kPageGap});
    column_->Add(header_);
}

void PageBuilder::SetTitleRole(TextRole role)
{
    header_->SetRole(role);
}

std::shared_ptr<Section> PageBuilder::AddSection(VisualPtr content)
{
    auto section = std::make_shared<Section>(std::move(content));
    section->SetMargin({0.0f, 0.0f, 0.0f, kPageGap});
    column_->Add(section);
    return section;
}

void PageBuilder::AddRaw(VisualPtr visual, float marginBottom)
{
    visual->SetMargin({0.0f, 0.0f, 0.0f, marginBottom});
    column_->Add(std::move(visual));
}

VisualPtr PageBuilder::Build()
{
    return column_;
}

std::shared_ptr<Column> MakeRows(const std::vector<VisualPtr> &rows)
{
    // <View divided> of rows with paddingBlock={2}: each row 8px above and below its rule. A
    // lone row is the card's only child and keeps the card's own 16px inset.
    auto column = std::make_shared<Column>(0.0f);
    const bool divided = rows.size() > 1;
    for (size_t i = 0; i < rows.size(); ++i)
    {
        if (i > 0)
        {
            auto divider = std::make_shared<Divider>();
            divider->SetMargin({});
            column->Add(divider);
        }
        if (divided)
            rows[i]->SetMargin({0.0f, 8.0f, 0.0f, 8.0f});
        column->Add(rows[i]);
    }
    return column;
}

// ---------------------------------------------------------------------------------
// ToggleSwitch
// ---------------------------------------------------------------------------------
ToggleSwitch::ToggleSwitch(bool on) : on_(on), knob_(on ? 1.0f : 0.0f)
{
}

void ToggleSwitch::SetOnChanged(ChangeHandler handler)
{
    onChanged_ = std::move(handler);
}

void ToggleSwitch::SetChecked(bool on)
{
    if (on_ == on)
        return;
    on_ = on;
    knob_.AnimateTo(on ? 1.0f : 0.0f, 200.0, msimeui::Easing::Ease(), msimeui::NowMs());
    if (window_)
        window_->RequestAnimationFrame();
    InvalidateVisual();
}

bool ToggleSwitch::IsChecked() const
{
    return on_;
}

void ToggleSwitch::SetDisabled(bool disabled)
{
    if (disabled_ == disabled)
        return;
    disabled_ = disabled;
    InvalidateVisual();
}

SizeF ToggleSwitch::Measure(const SizeF &)
{
    return {kWidth, kHeight};
}

void ToggleSwitch::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void ToggleSwitch::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const double now = window_ ? window_->GetFrameTime() : msimeui::NowMs();
    const float t = knob_.Value(now);
    if (knob_.IsRunning(now) && window_)
        window_->RequestAnimationFrame();

    // Reshaped Switch, size medium: a 30x16 pill, neutral off and primary on (disabled grey
    // either way), with a 12px white thumb 2px in that carries the raised shadow.
    const RectF track = {bounds_.x, bounds_.y + (bounds_.height - kHeight) * 0.5f, kWidth, kHeight};
    const bool disabled = disabled_ || InDisabledSubtree();
    const D2D1_COLOR_F fill = disabled ? p.bgDisabled : msimeui::LerpColor(p.bgNeutral, p.bgPrimary, t);
    FillRounded(dr, track, kHeight * 0.5f, fill);

    constexpr float kThumb = 12.0f;
    const float inset = (kHeight - kThumb) * 0.5f;
    const RectF thumb = {track.x + inset + (kWidth - kThumb - inset * 2.0f) * t, track.y + inset, kThumb, kThumb};
    const float opacity = disabled ? 0.8f : 1.0f;
    shadow_.Render(dr, thumb, kThumb * 0.5f, p.shadowRaised, 2, opacity);
    FillRounded(dr, thumb, kThumb * 0.5f, WithAlpha(D2D1::ColorF(1.0f, 1.0f, 1.0f), opacity));
}

bool ToggleSwitch::IsFocusable() const
{
    return !disabled_;
}

bool ToggleSwitch::OnMouseDown(const POINT &point, WPARAM)
{
    pressed_ = !disabled_ && HitSelf(window_, *this, point);
    return pressed_;
}

bool ToggleSwitch::OnMouseUp(const POINT &point, WPARAM)
{
    if (!pressed_)
        return false;
    pressed_ = false;
    if (HitSelf(window_, *this, point))
        Toggle();
    return true;
}

bool ToggleSwitch::OnKeyDown(WPARAM key, LPARAM)
{
    if (!disabled_ && (key == VK_SPACE || key == VK_RETURN))
    {
        Toggle();
        return true;
    }
    return false;
}

HCURSOR ToggleSwitch::GetCursor() const
{
    return LoadCursor(nullptr, IDC_ARROW);
}

void ToggleSwitch::Toggle()
{
    SetChecked(!on_);
    if (onChanged_)
    {
        const auto handler = onChanged_;
        handler(on_);
    }
}

// ---------------------------------------------------------------------------------
// CompactMenuScrollbar
// ---------------------------------------------------------------------------------
namespace
{
constexpr float kMenuThumbWidth = 4.0f;
constexpr float kMenuThumbRightGap = 2.0f;
constexpr float kMenuThumbEndGap = 4.0f;
constexpr float kMenuThumbMinLength = 24.0f;
constexpr float kMenuScrollbarHitWidth = 8.0f;
// A wheel notch at the system's default of 3 lines scrolls two compact rows (28 + 2).
constexpr float kMenuWheelStep = 2.0f * (28.0f + 2.0f);
} // namespace

void CompactMenuScrollbar::Layout(float contentHeight, float viewport, const RectF &bounds)
{
    contentHeight_ = contentHeight;
    viewport_ = viewport;
    bounds_ = bounds;
    offset_ = msimeui::ClampScrollOffset(offset_, Extent());
}

void CompactMenuScrollbar::Reset()
{
    offset_ = 0.0f;
    hovered_ = false;
    dragging_ = false;
}

bool CompactMenuScrollbar::CanScroll() const
{
    return msimeui::CanScroll(Extent());
}

float CompactMenuScrollbar::GetOffset() const
{
    return offset_;
}

float CompactMenuScrollbar::GetPlacedOffset(float dpi) const
{
    const float scale = dpi / 96.0f;
    return scale > 0.0f ? std::round(offset_ * scale) / scale : offset_;
}

bool CompactMenuScrollbar::SetOffset(float offset)
{
    const float clamped = msimeui::ClampScrollOffset(offset, Extent());
    if (clamped == offset_)
        return false;
    offset_ = clamped;
    return true;
}

bool CompactMenuScrollbar::Reveal(float start, float length)
{
    return SetOffset(msimeui::OffsetToReveal(Extent(), offset_, start, length));
}

bool CompactMenuScrollbar::Wheel(short delta)
{
    const float notch = msimeui::WheelNotchDistance(msimeui::SystemWheelScrollLines(), kMenuWheelStep, viewport_);
    return SetOffset(offset_ + msimeui::WheelScrollDelta(delta, notch));
}

bool CompactMenuScrollbar::IsOnScrollbar(const PointF &point) const
{
    return CanScroll() && Contains(bounds_, point) && point.x >= bounds_.x + bounds_.width - kMenuScrollbarHitWidth;
}

bool CompactMenuScrollbar::IsDragging() const
{
    return dragging_;
}

bool CompactMenuScrollbar::IsHot() const
{
    return hovered_ || dragging_;
}

bool CompactMenuScrollbar::Press(const PointF &point)
{
    const msimeui::ThumbGrab grab = msimeui::PressScrollbar(Extent(), Track(), offset_, point.y);
    dragging_ = true;
    grip_ = grab.grip;
    SetOffset(grab.offset);
    return true;
}

bool CompactMenuScrollbar::Move(const PointF &point, WPARAM keyState)
{
    if (dragging_)
        return (keyState & MK_LBUTTON) && SetOffset(msimeui::DragThumb(Extent(), Track(), grip_, point.y));
    const bool hovered = IsOnScrollbar(point);
    if (hovered == hovered_)
        return false;
    hovered_ = hovered;
    return true;
}

bool CompactMenuScrollbar::Release(const PointF &point)
{
    dragging_ = false;
    hovered_ = IsOnScrollbar(point);
    return true;
}

bool CompactMenuScrollbar::Leave()
{
    if (!hovered_)
        return false;
    hovered_ = false;
    return !dragging_;
}

void CompactMenuScrollbar::Render(msimeui::DeviceResources &dr, const D2D1_COLOR_F &color,
                                  const D2D1_COLOR_F &hotColor) const
{
    if (!CanScroll())
        return;
    const msimeui::ThumbSpan thumb = msimeui::ThumbAt(Extent(), Track(), offset_);
    FillRounded(
        dr,
        {bounds_.x + bounds_.width - kMenuThumbRightGap - kMenuThumbWidth, thumb.start, kMenuThumbWidth, thumb.length},
        kMenuThumbWidth * 0.5f, IsHot() ? hotColor : color);
}

msimeui::ScrollExtent CompactMenuScrollbar::Extent() const
{
    return {contentHeight_, viewport_};
}

msimeui::ScrollTrack CompactMenuScrollbar::Track() const
{
    return {bounds_.y, bounds_.height, kMenuThumbEndGap, kMenuThumbMinLength};
}

// ---------------------------------------------------------------------------------
// Dropdown
// ---------------------------------------------------------------------------------
namespace
{
// Reshaped Select (size medium): 26px tall, sized to its longest option, radius 4px; label 10px in, the 12px
// arrows 8px from the end and 8px after the label.
constexpr float kSelectHeight = 26.0f;
constexpr float kSelectMinWidth = 128.0f;
constexpr float kSelectRadius = 4.0f;
constexpr float kSelectPaddingLeft = 10.0f;
constexpr float kSelectPaddingRight = 8.0f;
constexpr float kSelectArrow = 12.0f;
constexpr float kSelectArrowGap = 8.0f;

// Its menu: 4px inset, rows of 12px/18px text with 3px 5px padding, radius 4px, 1px apart.
float MenuItemHeight(bool compact)
{
    return compact ? 28.0f : 18.0f + 6.0f;
}
constexpr float kMenuItemGap = 1.0f;
constexpr float kMenuInset = 4.0f;
constexpr float kMenuItemPaddingX = 5.0f;
constexpr size_t kMaxMenuRows = 6;
// .compact-scroll-menu max-height for 6 rows, border box.
constexpr float kCompactMenuHeight = 6.0f * 28.0f + 5.0f * 2.0f + 2.0f * 2.0f;

const std::string &ArrowSvg()
{
    static const std::string markup = LoadAssetSvg(L"arrow.svg");
    return markup;
}

// The embedded toggle: 13 DIP label, 4 DIP gap, an 8 DIP chevron box. Its menu rows use
// the same text size.
constexpr float kEmbeddedFontSize = 13.0f;
constexpr float kEmbeddedChevronGap = 4.0f;
constexpr float kEmbeddedChevronBox = 8.0f;
constexpr double kChevronTurnMs = 180.0;
// Room after a menu label for the check mark of checkSelected: 12 DIP mark, 12 DIP gap.
constexpr float kCheckColumn = 24.0f;

ComPtr<ID2D1StrokeStyle> RoundStroke(ID2D1RenderTarget *target)
{
    ComPtr<ID2D1Factory> factory;
    target->GetFactory(factory.GetAddressOf());
    ComPtr<ID2D1StrokeStyle> style;
    if (factory)
        factory->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                               D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND),
                                   nullptr, 0, style.GetAddressOf());
    return style;
}

// A `∨` with round caps and join, `width` wide, turned `turn` (0..1) of a half circle
// about `center`: 0 points down, 1 points up.
void DrawRoundChevron(msimeui::DeviceResources &dr, PointF center, float width, float turn, const D2D1_COLOR_F &color)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    ID2D1SolidColorBrush *brush = target ? dr.GetSolidColorBrush(color) : nullptr;
    if (!brush)
        return;
    ComPtr<ID2D1StrokeStyle> round = RoundStroke(target);
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    target->SetTransform(D2D1::Matrix3x2F::Rotation(180.0f * turn) * D2D1::Matrix3x2F::Translation(center.x, center.y) *
                         previous);
    const float half = width * 0.5f;
    const float rise = width * 0.25f;
    const D2D1_POINT_2F left = D2D1::Point2F(-half, -rise);
    const D2D1_POINT_2F tip = D2D1::Point2F(0.0f, rise);
    const D2D1_POINT_2F right = D2D1::Point2F(half, -rise);
    target->DrawLine(left, tip, brush, 1.5f, round.Get());
    target->DrawLine(tip, right, brush, 1.5f, round.Get());
    target->SetTransform(previous);
}

// A check mark with round caps, `size` wide, centered on `center`.
void DrawRoundCheck(msimeui::DeviceResources &dr, PointF center, float size, const D2D1_COLOR_F &color)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    ID2D1SolidColorBrush *brush = target ? dr.GetSolidColorBrush(color) : nullptr;
    if (!brush)
        return;
    ComPtr<ID2D1StrokeStyle> round = RoundStroke(target);
    const float s = size;
    const D2D1_POINT_2F start = D2D1::Point2F(center.x - s * 0.42f, center.y + s * 0.02f);
    const D2D1_POINT_2F knee = D2D1::Point2F(center.x - s * 0.12f, center.y + s * 0.30f);
    const D2D1_POINT_2F end = D2D1::Point2F(center.x + s * 0.44f, center.y - s * 0.30f);
    target->DrawLine(start, knee, brush, 1.6f, round.Get());
    target->DrawLine(knee, end, brush, 1.6f, round.Get());
}
} // namespace

class DropdownMenu : public msimeui::Visual
{
  public:
    explicit DropdownMenu(Dropdown *owner) : owner_(owner)
    {
    }

    const HoverToolTip *ShownToolTip() const
    {
        return shownToolTip_.empty() ? nullptr : toolTip_.get();
    }

    void HideToolTip()
    {
        if (shownToolTip_.empty())
            return;
        shownToolTip_.clear();
        if (msimeui::Scene *scene = window_ ? window_->GetScene() : nullptr)
            scene->RemovePopup(toolTip_.get(), false);
    }

    void Prepare()
    {
        HideToolTip();
        filtered_.clear();
        for (size_t i = 0; i < owner_->options_.size(); ++i)
        {
            if (query_.empty() || Lower(owner_->options_[i].label).find(query_) != std::wstring::npos)
                filtered_.push_back(i);
        }
        hovered_ = kNone;
        pressed_ = kNone;
        focused_ = kNone;
        arranged_ = false;
        pendingReveal_ = kNone;
        scrollbar_.Reset();
        LayoutScrollbar();
        layouts_.clear();
        for (size_t row = 0; row < filtered_.size(); ++row)
        {
            if (filtered_[row] == owner_->selected_)
                ScrollIntoView(row);
        }
        InvalidateMeasure();
    }

    void SetQuery(const std::wstring &query)
    {
        query_ = Lower(query);
        Prepare();
    }

    bool IsEmpty() const
    {
        return filtered_.empty();
    }

    float PreferredWidth()
    {
        float widest = 0.0f;
        for (size_t index : filtered_)
            widest = std::max(widest, MeasureTextWidth(owner_->options_[index].label, ItemStyle(index)));
        // item padding, menu inset, menu border 1 + 1, and the check column
        const float checkSpace = owner_->settings_.checkSelected ? kCheckColumn : 0.0f;
        return widest + kMenuItemPaddingX * 2.0f + checkSpace + kMenuInset * 2.0f + 2.0f;
    }

    // Every menu shows at most kMaxMenuRows rows and scrolls the rest.
    float PreferredHeight() const
    {
        const float content = ContentHeight();
        if (owner_->settings_.compact)
            return std::min(content, kCompactMenuHeight);
        const float item = MenuItemHeight(false);
        const float rows = static_cast<float>(kMaxMenuRows);
        return std::min(content, 2.0f + kMenuInset * 2.0f + rows * item + (rows - 1.0f) * kMenuItemGap);
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        return {availableSize.width, PreferredHeight() - 2.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        arranged_ = true;
        LayoutScrollbar();
        ScrollIntoView(std::exchange(pendingReveal_, kNone));
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        ID2D1RenderTarget *target = dr.GetRenderTarget();
        if (!target)
            return;
        const Palette &p = CurrentPalette();
        target->PushAxisAlignedClip(ToD2D(bounds_), D2D1_ANTIALIAS_MODE_ALIASED);
        const size_t marked = hovered_ != kNone ? hovered_ : focused_;
        for (size_t row = 0; row < filtered_.size(); ++row)
        {
            const RectF item = ItemRect(row);
            if (item.y + item.height < bounds_.y || item.y > bounds_.y + bounds_.height)
                continue;
            const DropdownOption &option = owner_->options_[filtered_[row]];
            const bool hot = row == marked && !option.disabled;
            // The selected row is neutral-faded and medium weight; hover marks the same way.
            const bool selected = filtered_[row] == owner_->selected_;
            if (hot || selected)
                FillRounded(dr, item, 4.0f, p.bgNeutralFaded);
            const bool checked = owner_->settings_.checkSelected && selected;
            D2D1_COLOR_F color = p.fgNeutral;
            if (option.disabled)
                color = p.fgDisabled;
            const float checkSpace = owner_->settings_.checkSelected ? kCheckColumn : 0.0f;
            TextStyle style = ItemStyle(filtered_[row]);
            if (selected && style.weight == DWRITE_FONT_WEIGHT_NORMAL)
                style.weight = DWRITE_FONT_WEIGHT_MEDIUM;
            DrawTextInRect(
                dr, option.label, style,
                {item.x + kMenuItemPaddingX, item.y, item.width - kMenuItemPaddingX * 2.0f - checkSpace, item.height},
                color);
            if (checked)
                DrawRoundCheck(dr, {item.x + item.width - kMenuItemPaddingX - 6.0f, item.y + item.height * 0.5f}, 11.0f,
                               p.fgNeutral);
        }
        target->PopAxisAlignedClip();

        scrollbar_.Render(dr, p.scrollbarThumb, p.scrollbarThumbHover);
    }

    // The search box of a searchable dropdown keeps the keyboard while the menu is used
    // with the mouse; otherwise the menu takes it to move between rows.
    bool IsFocusable() const override
    {
        return !owner_->search_;
    }

    // Window sends a press to whatever this returns, focusable or not, so the menu claims
    // its whole box: a press must not reach a control the menu covers.
    msimeui::Visual *FindFocusableAt(const PointF &point) override
    {
        return HitTest(point) ? this : nullptr;
    }

    bool OnMouseMove(const POINT &point, WPARAM keyState) override
    {
        if (!window_)
            return false;
        const PointF dip = window_->ClientPixelsToDips(point);
        bool changed = scrollbar_.Move(dip, keyState);
        if (!scrollbar_.IsDragging())
        {
            const size_t row = scrollbar_.IsOnScrollbar(dip) ? kNone : HitTestRow(dip);
            changed = changed || row != hovered_;
            hovered_ = row;
            ShowToolTip(row);
        }
        if (changed)
            InvalidateVisual();
        return true;
    }

    void OnMouseLeave() override
    {
        const bool changed = scrollbar_.Leave() || hovered_ != kNone;
        hovered_ = kNone;
        HideToolTip();
        if (changed)
            InvalidateVisual();
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = kNone;
        if (!window_)
            return true;
        const PointF dip = window_->ClientPixelsToDips(point);
        if (scrollbar_.IsOnScrollbar(dip))
        {
            scrollbar_.Press(dip);
            hovered_ = kNone;
            InvalidateVisual();
            return true;
        }
        pressed_ = HitTestRow(dip);
        return true;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (scrollbar_.IsDragging())
        {
            // The press belonged to the scrollbar, so releasing over a row picks nothing.
            scrollbar_.Release(window_ ? window_->ClientPixelsToDips(point) : PointF{});
            pressed_ = kNone;
            InvalidateVisual();
            return true;
        }
        const size_t row = window_ ? HitTestRow(window_->ClientPixelsToDips(point)) : kNone;
        const bool clicked = row != kNone && row == pressed_;
        pressed_ = kNone;
        if (clicked && !owner_->options_[filtered_[row]].disabled)
            owner_->Commit(filtered_[row]);
        return true;
    }

    bool OnMouseWheel(const POINT &, short delta, WPARAM) override
    {
        if (scrollbar_.Wheel(delta))
        {
            HideToolTip();
            InvalidateVisual();
        }
        return true;
    }

    bool OnKeyDown(WPARAM key, LPARAM) override
    {
        const size_t count = filtered_.size();
        if (count == 0)
        {
            if (key == VK_ESCAPE)
            {
                owner_->Close();
                return true;
            }
            return false;
        }
        size_t next = focused_ < count ? focused_ : kNone;
        switch (key)
        {
        case VK_UP:
            next = next == kNone || next == 0 ? count - 1 : next - 1;
            break;
        case VK_DOWN:
            next = next == kNone ? 0 : (next + 1) % count;
            break;
        case VK_HOME:
            next = 0;
            break;
        case VK_END:
            next = count - 1;
            break;
        case VK_RETURN:
        case VK_SPACE:
            if (focused_ < count && !owner_->options_[filtered_[focused_]].disabled)
                owner_->Commit(filtered_[focused_]);
            return true;
        case VK_ESCAPE:
            owner_->Close();
            return true;
        default:
            return false;
        }
        focused_ = next;
        hovered_ = kNone;
        ScrollIntoView(next);
        ShowToolTip(next);
        InvalidateVisual();
        return true;
    }

    void FocusEdge(bool first)
    {
        if (filtered_.empty())
            return;
        focused_ = first ? 0 : filtered_.size() - 1;
        ScrollIntoView(focused_);
        if (msimeui::Scene *scene = window_ ? window_->GetScene() : nullptr)
            scene->RelayoutPopups();
        ShowToolTip(focused_);
        InvalidateVisual();
    }

  private:
    void ShowToolTip(size_t row)
    {
        msimeui::Scene *scene = window_ ? window_->GetScene() : nullptr;
        const std::wstring text = row < filtered_.size() ? owner_->options_[filtered_[row]].toolTip : std::wstring();
        if (!scene || !owner_->open_ || text.empty())
        {
            HideToolTip();
            return;
        }
        if (text == shownToolTip_)
            return;
        HideToolTip();
        shownToolTip_ = text;
        toolTip_->Show(text, ItemRect(row));
        scene->AddPopup(toolTip_);
        scene->RelayoutPopups();
    }

    TextStyle ItemStyle(size_t index) const
    {
        TextStyle style = ControlStyle();
        if (owner_->settings_.embedded)
            style.size = kEmbeddedFontSize;
        style.weight = owner_->settings_.weight;
        if (index < owner_->options_.size() && !owner_->options_[index].previewFamily.empty())
            style.family = owner_->options_[index].previewFamily;
        return style;
    }

    float ContentHeight() const
    {
        const size_t rows = filtered_.size();
        const float item = MenuItemHeight(owner_->settings_.compact);
        if (rows == 0)
            return kMenuInset * 2.0f + 2.0f;
        return 2.0f + kMenuInset * 2.0f + static_cast<float>(rows) * item + static_cast<float>(rows - 1) * kMenuItemGap;
    }

    // The rows inside the 1 DIP border (ContentHeight counts the border) against the
    // height the menu shows. Until the rows just prepared are arranged, that height is
    // not known yet and the one the menu asks for stands in.
    void LayoutScrollbar()
    {
        const float visible = arranged_ ? bounds_.height : PreferredHeight() - 2.0f;
        scrollbar_.Layout(ContentHeight() - 2.0f, visible, bounds_);
    }

    float PlacedScroll() const
    {
        return scrollbar_.GetPlacedOffset(window_ ? window_->GetDpi() : 96.0f);
    }

    RectF ItemRect(size_t row) const
    {
        const float item = MenuItemHeight(owner_->settings_.compact);
        return {bounds_.x + kMenuInset,
                bounds_.y + kMenuInset + static_cast<float>(row) * (item + kMenuItemGap) - PlacedScroll(),
                bounds_.width - kMenuInset * 2.0f, item};
    }

    size_t HitTestRow(const PointF &point) const
    {
        if (!Contains(bounds_, point))
            return kNone;
        for (size_t row = 0; row < filtered_.size(); ++row)
        {
            if (Contains(ItemRect(row), point))
                return row;
        }
        return kNone;
    }

    // Brings the row and the inset around it into view. Before the rows are arranged
    // the window may still cut the menu shorter than it asks, so the reveal waits for the
    // height the menu gets.
    void ScrollIntoView(size_t row)
    {
        if (row >= filtered_.size())
            return;
        if (!arranged_)
        {
            pendingReveal_ = row;
            return;
        }
        const float item = MenuItemHeight(owner_->settings_.compact);
        scrollbar_.Reveal(static_cast<float>(row) * (item + kMenuItemGap), item + kMenuInset * 2.0f);
    }

    Dropdown *owner_ = nullptr;
    std::vector<size_t> filtered_;
    std::wstring query_;
    std::vector<ComPtr<IDWriteTextLayout>> layouts_;
    size_t hovered_ = kNone;
    size_t pressed_ = kNone;
    size_t focused_ = kNone;
    // Whether bounds_ holds the box of the rows Prepare last filtered.
    bool arranged_ = false;
    // The row to reveal at the next arrange.
    size_t pendingReveal_ = kNone;
    CompactMenuScrollbar scrollbar_;
    std::shared_ptr<HoverToolTip> toolTip_ = std::make_shared<HoverToolTip>();
    std::wstring shownToolTip_;
};

class DropdownPopup : public msimeui::Popup
{
  public:
    explicit DropdownPopup(const std::shared_ptr<DropdownMenu> &menu) : msimeui::Popup(menu), menu_(menu.get())
    {
        SetPadding(1.0f);
        SetPlacement(msimeui::PopupPlacement::BelowLeading);
        SetCornerRadius(6.0f);
        SetShadowEnabled(true);
        SetConstrainToViewport(true);
        SetMatchAnchorWidth(false);
    }

    void SetWidth(float width)
    {
        width_ = width;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        // An open menu is a composited layer of its own in the browser: grayscale text.
        ScopedTextAntialias grayscale(dr, D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        msimeui::Popup::Render(dr);
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        const SizeF size = msimeui::Popup::Measure(availableSize);
        return {width_ > 0.0f ? width_ : size.width, size.height};
    }

    bool OnMouseWheel(const POINT &point, short delta, WPARAM keyState) override
    {
        if (!window_ || !HitTest(window_->ClientPixelsToDips(point)))
            return false;
        menu_->OnMouseWheel(point, delta, keyState);
        return true;
    }

  private:
    DropdownMenu *menu_ = nullptr;
    float width_ = 0.0f;
};

Dropdown::Dropdown(std::vector<DropdownOption> options, Options settings)
    : options_(std::move(options)), settings_(settings)
{
    menu_ = std::make_shared<DropdownMenu>(this);
    popup_ = std::make_shared<DropdownPopup>(menu_);
    if (settings_.searchable)
    {
        search_ = std::make_shared<msimeui::TextBox>(20.0f, settings_.placeholder);
        search_->SetChromeVisible(false);
        search_->SetFontSize(kFontBody);
        search_->SetPlaceholderFontSize(kFontBody);
        msimeui::TextBox::Appearance appearance;
        appearance.borderWidth = 0.0f;
        appearance.paddingX = 0.0f;
        appearance.paddingY = 0.0f;
        appearance.fontFamily = UiFontFamily();
        search_->SetAppearance(appearance);
        search_->SetOnTextChanged([this](const std::wstring &text) { ApplySearch(text); });
        search_->SetOnFocusChanged([this](bool focused) {
            if (focused && !open_)
                Open();
            if (!focused)
                search_->SetText(CurrentLabel());
        });
        search_->SetOnSubmit([this]() {
            if (open_ && !menu_->IsEmpty())
                menu_->OnKeyDown(VK_RETURN, 0);
        });
        AdoptChild(search_);
    }
}

Dropdown::Dropdown(std::vector<DropdownOption> options) : Dropdown(std::move(options), Options{})
{
}

void Dropdown::SetOnChanged(ChangeHandler handler)
{
    onChanged_ = std::move(handler);
}

void Dropdown::SetOptions(std::vector<DropdownOption> options)
{
    const std::string value = GetValue();
    options_ = std::move(options);
    maxTextWidth_ = -1.0f;
    selected_ = kNone;
    SetValue(value);
    InvalidateMeasure();
    InvalidateVisual();
}

const std::vector<DropdownOption> &Dropdown::GetOptions() const
{
    return options_;
}

void Dropdown::SetValue(const std::string &value)
{
    for (size_t i = 0; i < options_.size(); ++i)
    {
        if (options_[i].value == value)
        {
            SetSelectedIndex(i);
            return;
        }
    }
    if (value.empty())
        return;
    selected_ = kNone;
    unknownLabel_ = string_to_wstring(value);
    if (search_ && !search_->IsFocused())
        search_->SetText(CurrentLabel());
    InvalidateMeasure();
    InvalidateVisual();
}

std::string Dropdown::GetValue() const
{
    return selected_ < options_.size() ? options_[selected_].value : std::string();
}

void Dropdown::SetSelectedIndex(size_t index)
{
    if (index >= options_.size())
        return;
    const bool changed = index != selected_;
    selected_ = index;
    unknownLabel_.clear();
    if (search_ && !search_->IsFocused())
        search_->SetText(CurrentLabel());
    if (changed)
    {
        InvalidateMeasure();
        InvalidateVisual();
    }
}

size_t Dropdown::GetSelectedIndex() const
{
    return selected_;
}

void Dropdown::SetLabelOverride(std::wstring label)
{
    labelOverride_ = std::move(label);
    InvalidateMeasure();
    InvalidateVisual();
}

const HoverToolTip *Dropdown::ShownToolTip() const
{
    return menu_->ShownToolTip();
}

void Dropdown::SetDisabled(bool disabled)
{
    if (disabled_ == disabled)
        return;
    disabled_ = disabled;
    if (disabled_)
        Close();
    InvalidateVisual();
}

std::wstring Dropdown::CurrentLabel() const
{
    if (!labelOverride_.empty())
        return labelOverride_;
    if (selected_ < options_.size())
        return options_[selected_].label;
    return unknownLabel_;
}

TextStyle Dropdown::LabelStyle() const
{
    // The embedded toggle is part of the box it sits in, so it takes the page font.
    TextStyle style = settings_.embedded ? BodyStyle() : ControlStyle();
    if (settings_.embedded)
        style.size = kEmbeddedFontSize;
    style.weight = settings_.weight;
    return style;
}

float Dropdown::AutoWidth()
{
    if (maxTextWidth_ < 0.0f)
    {
        const TextStyle style = ControlStyle();
        float longest = 0.0f;
        for (const DropdownOption &option : options_)
            longest = std::max(longest, MeasureTextWidth(option.label, style));
        maxTextWidth_ = longest;
    }
    // A value outside the options (applyDropdownValue) or an override shows its own label.
    float longest = maxTextWidth_;
    if (!unknownLabel_.empty() || !labelOverride_.empty())
        longest = std::max(longest, MeasureTextWidth(CurrentLabel(), ControlStyle()));
    // Options that arrive later (the font list, dictionary sources) start from the old default.
    if (longest <= 0.0f)
        return kSelectMinWidth;
    // Four 12px characters (48px) cover the toggle's own chrome — paddings 10 + 8, the 12px arrows
    // 8px after the label and the 1px borders, 40px in all — and the menu's check column (44px),
    // since the menu is exactly as wide as the toggle.
    return std::ceil(longest + ControlStyle().size * 4.0f);
}

SizeF Dropdown::Measure(const SizeF &availableSize)
{
    if (settings_.embedded)
    {
        // No border: padding, label, gap, chevron, padding. 4 DIPs above and below the line.
        const float width = settings_.paddingLeft + MeasureTextWidth(CurrentLabel(), LabelStyle()) +
                            kEmbeddedChevronGap + kEmbeddedChevronBox + settings_.paddingRight;
        return {std::min(std::max(width, settings_.minWidth), availableSize.width), LineHeight(LabelStyle()) + 8.0f};
    }
    // Reshaped Select, size medium: 26px tall, the 12px label 10px in and the 12px arrows 8px
    // from the end, 8px apart. The design sizes every select to its longest option plus four
    // characters (designSelectWidth: text width + 4 × 12px) unless the page names a width.
    // A negative fixed width is `width="100%"`: the select fills its container.
    float width = settings_.fixedWidth > 0.0f   ? settings_.fixedWidth
                  : settings_.fixedWidth < 0.0f ? availableSize.width
                                                : AutoWidth();
    if (search_)
        search_->MeasureInLayout({132.0f, LineHeight(ControlStyle())});
    return {std::min(width, availableSize.width), kSelectHeight};
}

void Dropdown::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    popup_->SetAnchorRect(bounds_);
    if (search_)
    {
        const float lineHeight = LineHeight(ControlStyle());
        search_->ArrangeInLayout(
            {bounds_.x + kSelectPaddingLeft, bounds_.y + (bounds_.height - lineHeight) * 0.5f,
             std::max(0.0f, bounds_.width - kSelectPaddingLeft - kSelectArrowGap - kSelectArrow - kSelectPaddingRight),
             lineHeight});
    }
}

void Dropdown::RenderEmbedded(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const bool raised = (hovered_ || open_) && !disabled_;
    background_.SetTarget(raised ? p.dropdownItemHover : WithAlpha(p.dropdownItemHover, 0.0f), window_);
    labelColor_.SetTarget(raised ? p.text : p.textMuted, window_);
    if (disabled_)
        PushOpacity(dr, 0.45f);
    FillRounded(dr, bounds_, 5.0f, background_.Value(window_));
    const D2D1_COLOR_F color = labelColor_.Value(window_);
    const float chevronX = bounds_.x + bounds_.width - settings_.paddingRight - kEmbeddedChevronBox;
    DrawTextInRect(dr, CurrentLabel(), LabelStyle(),
                   {bounds_.x + settings_.paddingLeft, bounds_.y,
                    std::max(0.0f, chevronX - kEmbeddedChevronGap - bounds_.x - settings_.paddingLeft), bounds_.height},
                   color);
    const double now = window_ ? window_->GetFrameTime() : msimeui::NowMs();
    if (window_ && chevron_.IsRunning(now))
        window_->RequestAnimationFrame();
    DrawRoundChevron(dr, {chevronX + kEmbeddedChevronBox * 0.5f, bounds_.y + bounds_.height * 0.5f},
                     kEmbeddedChevronBox, chevron_.Value(now), color);
    if (disabled_)
        PopOpacity(dr);
}

void Dropdown::TurnChevron(bool open)
{
    if (!settings_.embedded)
        return;
    const double now = window_ ? window_->GetFrameTime() : msimeui::NowMs();
    chevron_.AnimateTo(open ? 1.0f : 0.0f, kChevronTurnMs, msimeui::Easing::Ease(), now);
    if (window_)
        window_->RequestAnimationFrame();
}

void Dropdown::Render(msimeui::DeviceResources &dr)
{
    if (settings_.embedded)
    {
        RenderEmbedded(dr);
        return;
    }
    const Palette &p = CurrentPalette();
    const bool disabled = disabled_ || InDisabledSubtree();
    // elevation-base fill, neutral border (also while open), radius 4px; disabled greys out.
    const D2D1_COLOR_F fill = disabled ? p.bgDisabledFaded : p.bgElevationBase;
    const D2D1_COLOR_F border = disabled ? p.borderDisabled : p.borderNeutral;
    FillRounded(dr, bounds_, kSelectRadius, fill);
    StrokeRounded(dr, bounds_, kSelectRadius, border, CssBorder());

    const float arrowX = bounds_.x + bounds_.width - kSelectPaddingRight - kSelectArrow;
    if (search_)
    {
        // The box defaults to msimeui's own theme; give it the page colors.
        if (searchThemedLight_ != (p.light ? 1 : 0))
        {
            searchThemedLight_ = p.light ? 1 : 0;
            msimeui::TextBox::Appearance appearance;
            appearance.borderWidth = 0.0f;
            appearance.paddingX = 0.0f;
            appearance.paddingY = 0.0f;
            appearance.fontFamily = UiFontFamily();
            appearance.text = p.fgNeutral;
            appearance.placeholder = p.fgNeutralFaded;
            appearance.selection = WithAlpha(p.bgPrimary, 0.3f);
            search_->SetAppearance(appearance);
        }
        search_->Render(dr);
    }
    else
    {
        DrawTextInRect(dr, CurrentLabel(), LabelStyle(),
                       {bounds_.x + kSelectPaddingLeft, bounds_.y,
                        std::max(0.0f, arrowX - kSelectArrowGap - bounds_.x - kSelectPaddingLeft), bounds_.height},
                       disabled ? p.fgDisabled : p.fgNeutral);
    }
    DrawIcon(dr, icons::kSelectArrows,
             {arrowX, bounds_.y + (bounds_.height - kSelectArrow) * 0.5f, kSelectArrow, kSelectArrow},
             disabled ? p.fgDisabled : p.fgNeutralFaded);
}

void Dropdown::Attach(msimeui::Window *window)
{
    msimeui::Visual::Attach(window);
    popup_->Attach(window);
    if (search_)
        search_->Attach(window);
}

bool Dropdown::IsFocusable() const
{
    return !disabled_;
}

msimeui::Visual *Dropdown::FindVisualAt(const PointF &point)
{
    if (!HitTest(point))
        return nullptr;
    if (search_ && !disabled_ && search_->HitTest(point))
        return search_.get();
    return this;
}

msimeui::Visual *Dropdown::FindFocusableAt(const PointF &point)
{
    if (!HitTest(point) || disabled_)
        return nullptr;
    if (search_ && search_->HitTest(point))
        return search_.get();
    return this;
}

bool Dropdown::OnMouseDown(const POINT &point, WPARAM)
{
    pressed_ = !disabled_ && HitSelf(window_, *this, point);
    InvalidateVisual();
    return pressed_;
}

bool Dropdown::OnMouseUp(const POINT &point, WPARAM)
{
    if (!pressed_)
        return false;
    pressed_ = false;
    if (HitSelf(window_, *this, point))
    {
        if (open_)
            Close();
        else
            Open();
    }
    InvalidateVisual();
    return true;
}

void Dropdown::OnMouseEnter()
{
    hovered_ = true;
    InvalidateVisual();
}

void Dropdown::OnMouseLeave()
{
    hovered_ = false;
    InvalidateVisual();
}

bool Dropdown::OnKeyDown(WPARAM key, LPARAM)
{
    if (disabled_)
        return false;
    if (key == VK_DOWN || key == VK_UP)
    {
        Open();
        menu_->FocusEdge(key == VK_DOWN);
        return true;
    }
    if (key == VK_SPACE || key == VK_RETURN)
    {
        open_ ? Close() : Open();
        return true;
    }
    return false;
}

bool Dropdown::KeepsPopupsOpenOnClick() const
{
    return true;
}

HCURSOR Dropdown::GetCursor() const
{
    return LoadCursor(nullptr, IDC_ARROW);
}

void Dropdown::Open()
{
    msimeui::Scene *scene = window_ ? window_->GetScene() : nullptr;
    if (open_ || !scene || disabled_)
        return;
    menu_->SetQuery(L"");
    // An empty menu (e.g. a model list not fetched yet) does not pop up an empty box.
    if (menu_->IsEmpty() && !settings_.searchable)
        return;
    // Only one menu is open at a time.
    scene->ClearPopups(true);
    const Palette &p = CurrentPalette();
    popup_->SetBackgroundFill(p.dropdownMenuBg);
    popup_->SetBorderColor(p.dropdownMenuBorder);
    popup_->SetTopHighlight(p.dropdownMenuHighlight);
    popup_->SetShadowPasses({{p.menuShadow[0].sigma, p.menuShadow[0].alpha, 0.0f, p.menuShadow[0].offsetY},
                             {p.menuShadow[1].sigma, p.menuShadow[1].alpha, 0.0f, p.menuShadow[1].offsetY}});
    menu_->Prepare();

    // Reshaped Select 的浮层：与触发框同宽、左对齐；触发框下方 6px。触发框已按最长选项定宽，
    // 留出的 4 个字符也容得下勾选列；只有嵌在别的框里的触发框才按选项向右撑开。
    float width = settings_.matchToggleWidth || !settings_.embedded ? bounds_.width
                                                                    : std::max(menu_->PreferredWidth(), bounds_.width);
    if (settings_.menuMinWidth > 0.0f)
        width = std::max(width, settings_.menuMinWidth);
    if (settings_.menuMaxWidth > 0.0f)
        width = std::min(width, settings_.menuMaxWidth);
    popup_->SetWidth(width);
    popup_->SetAnchorRect(bounds_);
    popup_->SetOffset(settings_.menuAlignLeft || width >= bounds_.width ? 0.0f : bounds_.width - width, 6.0f);
    scene->AddPopup(popup_, [this]() {
        open_ = false;
        menu_->HideToolTip();
        TurnChevron(false);
        InvalidateVisual();
    });
    popup_->BeginAppearAnimation(140.0, -3.0f, 0.985f);
    open_ = true;
    TurnChevron(true);
    if (!search_)
        window_->FocusVisual(menu_.get());
    window_->Invalidate();
}

void Dropdown::Close()
{
    if (!open_)
        return;
    menu_->HideToolTip();
    if (msimeui::Scene *scene = window_ ? window_->GetScene() : nullptr)
        scene->RemovePopup(popup_.get(), false);
    open_ = false;
    TurnChevron(false);
    if (window_)
    {
        if (!search_)
            window_->FocusVisual(this);
        window_->Invalidate();
    }
}

void Dropdown::ApplySearch(const std::wstring &query)
{
    if (!open_)
        Open();
    menu_->SetQuery(query);
    if (window_)
    {
        if (msimeui::Scene *scene = window_->GetScene())
            scene->RelayoutPopups();
    }
    InvalidateVisual();
}

void Dropdown::Commit(size_t index)
{
    Close();
    if (index >= options_.size())
        return;
    const bool changed = index != selected_;
    selected_ = index;
    unknownLabel_.clear();
    if (search_)
    {
        search_->SetText(CurrentLabel());
        if (window_)
            window_->FocusVisual(this);
    }
    InvalidateMeasure();
    InvalidateVisual();
    if (changed && onChanged_)
    {
        const auto handler = onChanged_;
        handler(index, options_[index]);
    }
}

// ---------------------------------------------------------------------------------
// CheckOption
// ---------------------------------------------------------------------------------
CheckOption::CheckOption(std::wstring text, bool checked) : checked_(checked)
{
    text_.Set(std::move(text), BodyStyle());
}

void CheckOption::SetOnChanged(ChangeHandler handler)
{
    onChanged_ = std::move(handler);
}

void CheckOption::SetChecked(bool checked)
{
    if (checked_ == checked)
        return;
    checked_ = checked;
    InvalidateVisual();
}

bool CheckOption::IsChecked() const
{
    return checked_;
}

void CheckOption::SetDisabled(bool disabled)
{
    if (disabled_ == disabled)
        return;
    disabled_ = disabled;
    InvalidateVisual();
}

void CheckOption::SetText(std::wstring text)
{
    text_.SetText(std::move(text));
    InvalidateMeasure();
}

SizeF CheckOption::Measure(const SizeF &availableSize)
{
    // Reshaped Checkbox in an option row: the 16px box, 8px gap, body-2 label, 6px above and
    // below the 18px line (rows are 30px tall).
    const SizeF label = text_.Measure(std::max(availableSize.width - kBox - kGap, 0.0f));
    const float height = std::max(kBox, label.height) + kRowPadding * 2.0f;
    return {std::min(kBox + kGap + label.width, availableSize.width), height};
}

void CheckOption::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void CheckOption::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const bool disabled = disabled_ || InDisabledSubtree();
    const RectF box = {bounds_.x, bounds_.y + (bounds_.height - kBox) * 0.5f, kBox, kBox};
    constexpr float kRadius = 4.0f;
    if (checked_)
    {
        FillRounded(dr, box, kRadius, disabled ? p.bgDisabled : p.bgPrimary);
        DrawIcon(dr, icons::kCheck, box, disabled ? p.fgDisabled : p.onPrimary);
    }
    else
    {
        FillRounded(dr, box, kRadius, disabled ? p.bgDisabledFaded : p.bgElevationBase);
        StrokeRounded(dr, box, kRadius, disabled ? p.borderDisabled : p.borderNeutral, CssBorder());
    }
    const float textX = box.x + kBox + kGap;
    const float width = std::max(bounds_.x + bounds_.width - textX, 0.0f);
    const SizeF label = text_.Measure(width);
    text_.Draw(dr, {textX, bounds_.y + (bounds_.height - label.height) * 0.5f}, disabled ? p.fgDisabled : p.fgNeutral,
               width);
}
bool CheckOption::IsFocusable() const
{
    return !disabled_;
}

bool CheckOption::OnMouseDown(const POINT &point, WPARAM)
{
    pressed_ = !disabled_ && HitSelf(window_, *this, point);
    return pressed_;
}

bool CheckOption::OnMouseUp(const POINT &point, WPARAM)
{
    if (!pressed_)
        return false;
    pressed_ = false;
    if (HitSelf(window_, *this, point))
    {
        checked_ = !checked_;
        InvalidateVisual();
        if (onChanged_)
        {
            const auto handler = onChanged_;
            handler(checked_);
        }
    }
    return true;
}

void CheckOption::OnMouseEnter()
{
    hovered_ = true;
    InvalidateVisual();
}

void CheckOption::OnMouseLeave()
{
    hovered_ = false;
    InvalidateVisual();
}

bool CheckOption::OnKeyDown(WPARAM key, LPARAM)
{
    if (disabled_ || key != VK_SPACE)
        return false;
    checked_ = !checked_;
    InvalidateVisual();
    if (onChanged_)
    {
        const auto handler = onChanged_;
        handler(checked_);
    }
    return true;
}

// ---------------------------------------------------------------------------------
// RadioOption
// ---------------------------------------------------------------------------------
RadioOption::RadioOption(std::wstring text, bool checked) : checked_(checked)
{
    text_.Set(std::move(text), BodyStyle());
}

void RadioOption::SetOnSelected(std::function<void()> handler)
{
    onSelected_ = std::move(handler);
}

void RadioOption::SetChecked(bool checked)
{
    if (checked_ == checked)
        return;
    checked_ = checked;
    InvalidateVisual();
}

bool RadioOption::IsChecked() const
{
    return checked_;
}

void RadioOption::SetDisabled(bool disabled)
{
    if (disabled_ == disabled)
        return;
    disabled_ = disabled;
    InvalidateVisual();
}

void RadioOption::SetInnerPadding(Thickness padding)
{
    inner_ = padding;
    InvalidateMeasure();
}

SizeF RadioOption::Measure(const SizeF &availableSize)
{
    // Reshaped Radio: the 14px circle, 8px gap, body-2 label on an 18px line.
    const float inner = std::max(availableSize.width - inner_.left - inner_.right - kDot - kGap, 0.0f);
    const SizeF label = text_.Measure(inner);
    const float height = std::max(kDot, label.height) + inner_.top + inner_.bottom;
    return {std::min(inner_.left + kDot + kGap + label.width + inner_.right, availableSize.width), height};
}

void RadioOption::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void RadioOption::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const bool disabled = disabled_ || InDisabledSubtree();
    const RectF inner = Deflate(bounds_, inner_);
    const RectF dot = {inner.x, inner.y + (inner.height - kDot) * 0.5f, kDot, kDot};
    if (checked_)
    {
        // A white center inside a 4px (device-snapped) primary ring.
        FillRounded(dr, dot, kDot * 0.5f, D2D1::ColorF(1.0f, 1.0f, 1.0f));
        StrokeRounded(dr, dot, kDot * 0.5f, disabled ? p.bgDisabled : p.bgPrimary, CssBorder(4.0f));
    }
    else
    {
        FillRounded(dr, dot, kDot * 0.5f, disabled ? p.bgDisabledFaded : p.bgElevationBase);
        StrokeRounded(dr, dot, kDot * 0.5f, disabled ? p.borderDisabled : p.radioBorder, CssBorder(2.0f));
    }
    const float textX = dot.x + kDot + kGap;
    const float width = std::max(inner.x + inner.width - textX, 0.0f);
    const SizeF label = text_.Measure(width);
    text_.Draw(dr, {textX, inner.y + (inner.height - label.height) * 0.5f}, disabled ? p.fgDisabled : p.fgNeutral,
               width);
}
bool RadioOption::IsFocusable() const
{
    return !disabled_;
}

bool RadioOption::OnMouseDown(const POINT &point, WPARAM)
{
    pressed_ = !disabled_ && HitSelf(window_, *this, point);
    return pressed_;
}

bool RadioOption::OnMouseUp(const POINT &point, WPARAM)
{
    if (!pressed_)
        return false;
    pressed_ = false;
    if (HitSelf(window_, *this, point) && !checked_)
    {
        checked_ = true;
        InvalidateVisual();
        if (onSelected_)
        {
            const auto handler = onSelected_;
            handler();
        }
    }
    return true;
}

std::shared_ptr<RadioOption> RadioGroup::Add(std::wstring text, std::string value)
{
    auto option = std::make_shared<RadioOption>(std::move(text), value == value_);
    option->SetOnSelected([this, value]() {
        SetValue(value);
        if (onChanged_)
        {
            const auto handler = onChanged_;
            handler(value);
        }
    });
    options_.emplace_back(std::move(value), option);
    return option;
}

void RadioGroup::SetValue(const std::string &value)
{
    value_ = value;
    for (auto &[optionValue, option] : options_)
        option->SetChecked(optionValue == value);
}

const std::string &RadioGroup::GetValue() const
{
    return value_;
}

void RadioGroup::SetOnChanged(ChangeHandler handler)
{
    onChanged_ = std::move(handler);
}

void RadioGroup::SetDisabled(bool disabled)
{
    for (auto &entry : options_)
        entry.second->SetDisabled(disabled);
}

// ---------------------------------------------------------------------------------
// Button
// ---------------------------------------------------------------------------------
Button::Button(std::wstring text, ButtonKind kind) : text_(std::move(text)), kind_(kind)
{
}

void Button::SetOnClick(std::function<void()> handler)
{
    onClick_ = std::move(handler);
}

void Button::SetText(std::wstring text)
{
    if (text == text_)
        return;
    text_ = std::move(text);
    InvalidateMeasure();
    InvalidateVisual();
}

void Button::SetDisabled(bool disabled)
{
    if (disabled_ == disabled)
        return;
    disabled_ = disabled;
    InvalidateVisual();
}

void Button::SetActive(bool active)
{
    if (active_ == active)
        return;
    active_ = active;
    InvalidateVisual();
}

void Button::SetMinWidth(float width)
{
    minWidth_ = width;
    InvalidateMeasure();
}

void Button::SetHeight(float height)
{
    height_ = height;
    InvalidateMeasure();
}

void Button::SetFontSize(float size)
{
    fontSize_ = size;
    InvalidateMeasure();
}

void Button::SetIcon(std::string svgMarkup, float size, float gap)
{
    icon_ = std::move(svgMarkup);
    iconSize_ = size;
    iconGap_ = gap;
    InvalidateMeasure();
}

void Button::SetTooltip(std::wstring)
{
}

namespace
{
// Reshaped Button, size medium: 12px/18px medium-weight label, 5px 12px padding (28px tall),
// radius 4px. Soft is the small size (4px 8px).
TextStyle ButtonTextStyle(ButtonKind kind, float fontSize)
{
    TextStyle style = ControlStyle();
    style.weight = kind == ButtonKind::Link ? DWRITE_FONT_WEIGHT_NORMAL : DWRITE_FONT_WEIGHT_MEDIUM;
    if (fontSize > 0.0f)
        style.size = fontSize;
    return style;
}
} // namespace

SizeF Button::Measure(const SizeF &availableSize)
{
    const TextStyle style = ButtonTextStyle(kind_, fontSize_);
    float paddingX = 12.0f;
    float height = 18.0f + 10.0f;
    switch (kind_)
    {
    case ButtonKind::Soft:
        paddingX = 8.0f;
        height = 18.0f + 8.0f;
        break;
    case ButtonKind::Link:
        paddingX = 0.0f;
        height = 18.0f;
        break;
    default:
        break;
    }
    if (height_ > 0.0f)
        height = height_;
    const float minWidth = std::max(minWidth_, 0.0f);
    float width = MeasureTextWidth(text_, style) + paddingX * 2.0f;
    if (!icon_.empty())
        width += iconSize_ + (text_.empty() ? 0.0f : iconGap_);
    return {std::min(std::max(width, minWidth), availableSize.width), height};
}

void Button::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

D2D1_COLOR_F Button::FillColor() const
{
    const Palette &p = CurrentPalette();
    const bool hot = (hovered_ || pressed_) && !(disabled_ || InDisabledSubtree());
    switch (kind_)
    {
    case ButtonKind::Primary:
        // variant solid, color primary.
        if ((disabled_ || InDisabledSubtree()))
            return p.bgDisabled;
        return hot ? p.bgPrimaryHighlighted : p.bgPrimary;
    case ButtonKind::Link:
        return D2D1::ColorF(0, 0.0f);
    case ButtonKind::Soft:
        if (active_)
            return p.bgPrimaryFaded;
        [[fallthrough]];
    default:
        // variant outline: elevation-base, with neutral-faded laid over it under the pointer.
        if ((disabled_ || InDisabledSubtree()))
            return p.bgDisabledFaded;
        return hot ? msimeui::LerpColor(p.bgElevationBase, WithAlpha(p.bgNeutralFaded, 1.0f), p.bgNeutralFaded.a)
                   : p.bgElevationBase;
    }
}

D2D1_COLOR_F Button::BorderColor() const
{
    const Palette &p = CurrentPalette();
    switch (kind_)
    {
    case ButtonKind::Primary:
    case ButtonKind::Link:
        return D2D1::ColorF(0, 0.0f);
    case ButtonKind::Danger:
        return (disabled_ || InDisabledSubtree()) ? p.borderDisabled : p.borderCriticalFaded;
    case ButtonKind::Soft:
        if (active_)
            return p.borderPrimaryFaded;
        [[fallthrough]];
    default:
        return (disabled_ || InDisabledSubtree()) ? p.borderDisabled : p.borderNeutral;
    }
}

D2D1_COLOR_F Button::TextColor() const
{
    const Palette &p = CurrentPalette();
    if ((disabled_ || InDisabledSubtree()))
        return p.fgDisabled;
    switch (kind_)
    {
    case ButtonKind::Primary:
        return p.onPrimary;
    case ButtonKind::Danger:
        return p.fgCritical;
    case ButtonKind::Soft:
        return active_ ? p.fgPrimary : p.fgNeutral;
    case ButtonKind::Link:
        return p.fgPrimary;
    default:
        return p.fgNeutral;
    }
}

void Button::Render(msimeui::DeviceResources &dr)
{
    constexpr float kRadius = 4.0f;
    FillRounded(dr, bounds_, kRadius, FillColor());
    const D2D1_COLOR_F border = BorderColor();
    if (border.a > 0.0f)
        StrokeRounded(dr, bounds_, kRadius, border, CssBorder());

    const TextStyle style = ButtonTextStyle(kind_, fontSize_);
    D2D1_COLOR_F color = TextColor();
    if (kind_ == ButtonKind::Link && hovered_ && !disabled_)
        color = WithAlpha(color, 0.8f);
    const float textWidth = text_.empty() ? 0.0f : MeasureTextWidth(text_, style);
    const float contentWidth = textWidth + (icon_.empty() ? 0.0f : iconSize_ + (text_.empty() ? 0.0f : iconGap_));
    float x = bounds_.x + (bounds_.width - contentWidth) * 0.5f;
    if (!icon_.empty())
    {
        const float y = bounds_.y + (bounds_.height - iconSize_) * 0.5f;
        DrawSvg(dr, TintSvg(icon_, color), {x, y, iconSize_, iconSize_});
        x += iconSize_ + iconGap_;
    }
    if (!text_.empty())
        DrawTextInRect(dr, text_, style, {x, bounds_.y, textWidth + 1.0f, bounds_.height}, color);
}
bool Button::IsFocusable() const
{
    return !disabled_;
}

bool Button::OnMouseDown(const POINT &point, WPARAM)
{
    pressed_ = !disabled_ && HitSelf(window_, *this, point);
    InvalidateVisual();
    return pressed_;
}

bool Button::OnMouseUp(const POINT &point, WPARAM)
{
    if (!pressed_)
        return false;
    pressed_ = false;
    InvalidateVisual();
    if (HitSelf(window_, *this, point) && onClick_)
    {
        const auto handler = onClick_;
        handler();
    }
    return true;
}

void Button::OnMouseEnter()
{
    hovered_ = true;
    InvalidateVisual();
}

void Button::OnMouseLeave()
{
    hovered_ = false;
    pressed_ = false;
    InvalidateVisual();
}

bool Button::OnKeyDown(WPARAM key, LPARAM)
{
    if (!disabled_ && (key == VK_RETURN || key == VK_SPACE) && onClick_)
    {
        const auto handler = onClick_;
        handler();
        return true;
    }
    return false;
}

HCURSOR Button::GetCursor() const
{
    return LoadCursor(nullptr, disabled_ ? IDC_ARROW : IDC_HAND);
}

// ---------------------------------------------------------------------------------
// TextField
// ---------------------------------------------------------------------------------
class TextField::RevealButton : public msimeui::Visual
{
  public:
    explicit RevealButton(TextField *owner) : owner_(owner)
    {
    }
    SizeF Measure(const SizeF &) override
    {
        return {28.0f, 28.0f};
    }
    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }
    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        const D2D1_COLOR_F color = hovered_ ? p.text : p.textMuted;
        ID2D1RenderTarget *target = dr.GetRenderTarget();
        ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(color);
        if (!target || !brush)
            return;
        // Eye outline, crossed out while the secret is hidden.
        const float cx = bounds_.x + bounds_.width * 0.5f;
        const float cy = bounds_.y + bounds_.height * 0.5f;
        ComPtr<ID2D1Factory> factory;
        target->GetFactory(factory.GetAddressOf());
        ComPtr<ID2D1PathGeometry> eye;
        if (factory && SUCCEEDED(factory->CreatePathGeometry(eye.GetAddressOf())))
        {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(eye->Open(sink.GetAddressOf())))
            {
                sink->BeginFigure(D2D1::Point2F(cx - 7.0f, cy), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddQuadraticBezier(
                    D2D1::QuadraticBezierSegment(D2D1::Point2F(cx, cy - 7.0f), D2D1::Point2F(cx + 7.0f, cy)));
                sink->AddQuadraticBezier(
                    D2D1::QuadraticBezierSegment(D2D1::Point2F(cx, cy + 7.0f), D2D1::Point2F(cx - 7.0f, cy)));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                target->DrawGeometry(eye.Get(), brush, 1.3f);
            }
        }
        target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 2.2f, 2.2f), brush, 1.3f);
        if (!owner_->revealed_)
            target->DrawLine(D2D1::Point2F(cx - 6.0f, cy + 6.0f), D2D1::Point2F(cx + 6.0f, cy - 6.0f), brush, 1.3f);
    }
    bool OnMouseDown(const POINT &, WPARAM) override
    {
        return true;
    }
    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (HitSelf(window_, *this, point))
        {
            owner_->revealed_ = !owner_->revealed_;
            owner_->box_->SetPasswordMode(!owner_->revealed_);
            InvalidateVisual();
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
        InvalidateVisual();
    }
    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, IDC_HAND);
    }

  private:
    TextField *owner_ = nullptr;
    bool hovered_ = false;
};

TextField::TextField(Options options) : options_(std::move(options))
{
    box_ = std::make_shared<msimeui::TextBox>(options_.height, options_.placeholder);
    box_->SetMultiline(options_.multiline);
    box_->SetPasswordMode(options_.password);
    box_->SetFontSize(options_.fontSize);
    box_->SetPlaceholderFontSize(options_.fontSize);
    box_->SetOnTextChanged([this](const std::wstring &text) {
        if (onChanged_)
        {
            const auto handler = onChanged_;
            handler(text);
        }
    });
    box_->SetOnFocusChanged([this](bool focused) {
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
    if (options_.password && options_.revealButton)
    {
        reveal_ = std::make_shared<RevealButton>(this);
        AdoptChild(reveal_);
    }
    ApplyAppearance();
}

void TextField::ApplyAppearance()
{
    const Palette &p = CurrentPalette();
    appliedLight_ = p.light;
    msimeui::TextBox::Appearance appearance;
    appearance.cornerRadius = options_.radius;
    appearance.borderWidth = CssBorder();
    appearance.paddingX = options_.paddingX;
    appearance.paddingY = options_.paddingY;
    // Reshaped TextField: elevation-base, neutral border, primary while focused.
    appearance.fill = p.bgElevationBase;
    appearance.border = p.borderNeutral;
    appearance.focusBorder = p.borderPrimary;
    appearance.text = p.fgNeutral;
    appearance.selection = WithAlpha(p.bgPrimary, 0.3f);
    appearance.placeholder = p.fgNeutralFaded;
    appearance.fontFamily = options_.monospace ? std::wstring(L"Consolas") : UiFontFamily();
    box_->SetAppearance(appearance);
}

void TextField::SetText(const std::wstring &text)
{
    if (box_->IsFocused())
        return;
    committed_ = text;
    box_->SetText(text);
}

std::wstring TextField::GetText() const
{
    return box_->GetText();
}

void TextField::SetOnChanged(std::function<void(const std::wstring &)> handler)
{
    onChanged_ = std::move(handler);
}

void TextField::SetOnCommit(std::function<void(const std::wstring &)> handler)
{
    onCommit_ = std::move(handler);
}

void TextField::SetDisabled(bool disabled)
{
    box_->SetEnabled(!disabled);
}

void TextField::SetPlaceholder(std::wstring placeholder)
{
    box_->SetPlaceholderText(std::move(placeholder));
}

SizeF TextField::Measure(const SizeF &availableSize)
{
    box_->MeasureInLayout(availableSize);
    if (reveal_)
        reveal_->MeasureInLayout(availableSize);
    return {availableSize.width, options_.height};
}

void TextField::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    box_->ArrangeInLayout(finalRect);
    if (reveal_)
        reveal_->ArrangeInLayout(RevealRect());
}

RectF TextField::RevealRect() const
{
    return {bounds_.x + bounds_.width - 30.0f, bounds_.y + (bounds_.height - 28.0f) * 0.5f, 28.0f, 28.0f};
}

void TextField::Render(msimeui::DeviceResources &dr)
{
    // Colors follow the theme without rebuilding the field.
    if (appliedLight_ != CurrentPalette().light)
        ApplyAppearance();
    box_->Render(dr);
    if (reveal_)
        reveal_->Render(dr);
}

msimeui::Visual *TextField::FindVisualAt(const PointF &point)
{
    if (reveal_ && reveal_->HitTest(point))
        return reveal_.get();
    return msimeui::Container::FindVisualAt(point);
}

msimeui::Visual *TextField::FindFocusableAt(const PointF &point)
{
    if (reveal_ && reveal_->HitTest(point))
        return nullptr;
    return msimeui::Container::FindFocusableAt(point);
}

// ---------------------------------------------------------------------------------
// NumberStepper
// ---------------------------------------------------------------------------------
NumberStepper::NumberStepper(int minimum, int maximum, int step)
    : minimum_(minimum), maximum_(maximum), step_(std::max(step, 1)), value_(minimum)
{
}

void NumberStepper::SetValue(int value)
{
    value = std::clamp(value, minimum_, maximum_);
    if (value_ == value)
        return;
    value_ = value;
    InvalidateVisual();
}

int NumberStepper::GetValue() const
{
    return value_;
}

void NumberStepper::SetOnChanged(std::function<void(int)> handler)
{
    onChanged_ = std::move(handler);
}

void NumberStepper::SetSuffix(std::wstring suffix)
{
    suffix_ = std::move(suffix);
    InvalidateVisual();
}

void NumberStepper::SetDisabled(bool disabled)
{
    disabled_ = disabled;
    InvalidateVisual();
}

SizeF NumberStepper::Measure(const SizeF &)
{
    return {kWidth, kHeight};
}

void NumberStepper::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

int NumberStepper::HitPart(const PointF &point) const
{
    if (!Contains(bounds_, point))
        return 2;
    if (point.x < bounds_.x + bounds_.width - kButton)
        return 0;
    return point.y < bounds_.y + bounds_.height * 0.5f ? 1 : -1;
}

void NumberStepper::Render(msimeui::DeviceResources &dr)
{
    // TextField look: elevation-base fill, neutral border, 4px radius. The end slot holds the
    // increase (top) and decrease (bottom) halves behind a rule; a half takes neutral-faded
    // under the pointer.
    const Palette &p = CurrentPalette();
    constexpr float kRadius = 4.0f;
    constexpr float kIcon = 12.0f;
    const float border = CssBorder();
    FillRounded(dr, bounds_, kRadius, disabled_ ? p.bgDisabledFaded : p.bgElevationBase);
    const float slotX = bounds_.x + bounds_.width - kButton;
    const float half = bounds_.height * 0.5f;
    const RectF plus = {slotX, bounds_.y, kButton, half};
    const RectF minus = {slotX, bounds_.y + half, kButton, half};
    const bool canMinus = value_ > minimum_ && !disabled_;
    const bool canPlus = value_ < maximum_ && !disabled_;
    if (hovered_ == 1 && canPlus)
        FillRect(dr, Inflate(plus, -border), p.bgNeutralFaded);
    if (hovered_ == -1 && canMinus)
        FillRect(dr, Inflate(minus, -border), p.bgNeutralFaded);
    const auto iconBox = [kIcon](const RectF &part) {
        return RectF{part.x + (part.width - kIcon) * 0.5f, part.y + (part.height - kIcon) * 0.5f, kIcon, kIcon};
    };
    DrawIcon(dr, icons::kChevronUp, iconBox(plus), canPlus ? p.fgNeutral : p.fgDisabled);
    DrawIcon(dr, icons::kChevronDown, iconBox(minus), canMinus ? p.fgNeutral : p.fgDisabled);
    const D2D1_COLOR_F line = disabled_ ? p.borderDisabled : p.borderNeutral;
    FillRect(dr, {slotX, bounds_.y, border, bounds_.height}, line);
    FillRect(dr, {slotX, bounds_.y + half - border * 0.5f, kButton, border}, line);
    TextStyle value = ControlStyle();
    value.weight = kWeightRegular;
    DrawTextInRect(dr, std::to_wstring(value_) + suffix_, value,
                   {bounds_.x + 10.0f, bounds_.y, std::max(slotX - bounds_.x - 10.0f, 0.0f), bounds_.height},
                   disabled_ ? p.fgDisabled : p.fgNeutral, false);
    StrokeRounded(dr, bounds_, kRadius, line, border);
}
void NumberStepper::Change(int value)
{
    value = std::clamp(value, minimum_, maximum_);
    if (value == value_)
        return;
    value_ = value;
    InvalidateVisual();
    if (onChanged_)
    {
        const auto handler = onChanged_;
        handler(value_);
    }
}

bool NumberStepper::OnMouseDown(const POINT &point, WPARAM)
{
    if (disabled_ || !window_)
        return false;
    pressed_ = HitPart(window_->ClientPixelsToDips(point));
    return pressed_ != 2;
}

bool NumberStepper::OnMouseUp(const POINT &point, WPARAM)
{
    if (pressed_ == 2 || !window_)
        return false;
    const int part = HitPart(window_->ClientPixelsToDips(point));
    if (part == pressed_ && part != 0)
        Change(value_ + part * step_);
    pressed_ = 2;
    return true;
}

bool NumberStepper::OnMouseMove(const POINT &point, WPARAM)
{
    if (!window_)
        return false;
    const int part = HitPart(window_->ClientPixelsToDips(point));
    if (part != hovered_)
    {
        hovered_ = part;
        InvalidateVisual();
    }
    return true;
}

void NumberStepper::OnMouseLeave()
{
    hovered_ = 2;
    InvalidateVisual();
}

bool NumberStepper::OnMouseWheel(const POINT &, short, WPARAM)
{
    // A page that scrolls under the pointer should keep scrolling; the browser only
    // spins a focused number input.
    return false;
}

bool NumberStepper::IsFocusable() const
{
    return !disabled_;
}

bool NumberStepper::OnKeyDown(WPARAM key, LPARAM)
{
    if (disabled_)
        return false;
    if (key == VK_UP || key == VK_RIGHT)
    {
        Change(value_ + step_);
        return true;
    }
    if (key == VK_DOWN || key == VK_LEFT)
    {
        Change(value_ - step_);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------------
// Expander
// ---------------------------------------------------------------------------------
Expander::Expander(std::wstring title, bool subItem)
{
    // variant "title": body-1 bold; variant "sub": body-2 medium with a 14px chevron.
    TextStyle style = subItem ? BodyStyle() : SectionTitleStyle();
    if (subItem)
        style.weight = kWeightMedium;
    title_.Set(std::move(title), style);
    chevron_ = subItem ? 14.0f : 16.0f;
}

Expander::Expander(std::wstring title, const TextStyle &style)
{
    title_.Set(std::move(title), style);
    chevron_ = style.size < kFontSectionTitle ? 14.0f : 16.0f;
}

void Expander::SetOnToggled(std::function<void(bool expanded)> handler)
{
    onToggled_ = std::move(handler);
}

void Expander::SetExpanded(bool expanded)
{
    if (expanded_ == expanded)
        return;
    expanded_ = expanded;
    rotation_.AnimateTo(expanded ? 1.0f : 0.0f, 160.0, msimeui::Easing::Ease(), msimeui::NowMs());
    if (window_)
        window_->RequestAnimationFrame();
    InvalidateVisual();
}

bool Expander::IsExpanded() const
{
    return expanded_;
}

SizeF Expander::Measure(const SizeF &availableSize)
{
    // .expander: the chevron, 8px gap, the title; 2px above and below.
    const float inset = chevron_ + 8.0f;
    const SizeF title = title_.Measure(std::max(availableSize.width - inset, 0.0f));
    return {std::min(inset + title.width, availableSize.width), std::max(title.height, chevron_) + 4.0f};
}

void Expander::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void Expander::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const float inset = chevron_ + 8.0f;
    const float textWidth = std::max(bounds_.width - inset, 0.0f);
    const SizeF title = title_.Measure(textWidth);
    title_.Draw(dr, {bounds_.x + inset, bounds_.y + (bounds_.height - title.height) * 0.5f}, p.fgNeutral, textWidth);
    const double now = window_ ? window_->GetFrameTime() : msimeui::NowMs();
    const float t = rotation_.Value(now);
    if (rotation_.IsRunning(now) && window_)
        window_->RequestAnimationFrame();
    // lucide chevron-right, turned 90deg while open.
    const RectF chevron = {bounds_.x, bounds_.y + (bounds_.height - chevron_) * 0.5f, chevron_, chevron_};
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    D2D1_MATRIX_3X2_F previous;
    target->GetTransform(&previous);
    if (t > 0.0f)
        target->SetTransform(D2D1::Matrix3x2F::Rotation(
                                 90.0f * t, D2D1::Point2F(chevron.x + chevron_ * 0.5f, chevron.y + chevron_ * 0.5f)) *
                             previous);
    DrawIcon(dr, icons::kChevronRight, chevron, p.fgNeutral);
    target->SetTransform(previous);
}

bool Expander::OnMouseDown(const POINT &point, WPARAM)
{
    pressed_ = HitSelf(window_, *this, point);
    return pressed_;
}

bool Expander::OnMouseUp(const POINT &point, WPARAM)
{
    if (!pressed_)
        return false;
    pressed_ = false;
    if (HitSelf(window_, *this, point))
    {
        SetExpanded(!expanded_);
        if (onToggled_)
        {
            const auto handler = onToggled_;
            handler(expanded_);
        }
    }
    return true;
}

HCURSOR Expander::GetCursor() const
{
    return LoadCursor(nullptr, IDC_HAND);
}

std::shared_ptr<Expander> MakeExpander(std::wstring title, bool subItem)
{
    auto expander = std::make_shared<Expander>(title, subItem);
    IndexSettingTitle(expander, std::move(title));
    return expander;
}

std::shared_ptr<Expander> MakeExpander(std::wstring title, const TextStyle &style)
{
    auto expander = std::make_shared<Expander>(title, style);
    IndexSettingTitle(expander, std::move(title));
    return expander;
}

void BindExpander(const std::shared_ptr<Expander> &expander, const std::shared_ptr<Hideable> &details)
{
    // Weak both ways: each handler lives on the other visual, and strong captures would keep
    // the pair alive after the page drops them.
    std::weak_ptr<Hideable> weakDetails = details;
    std::weak_ptr<Expander> weakExpander = expander;
    expander->SetOnToggled([weakDetails](bool expanded) {
        if (auto box = weakDetails.lock())
            box->SetVisible(expanded);
    });
    details->SetOnReveal([weakExpander, weakDetails]() {
        if (auto header = weakExpander.lock())
            header->SetExpanded(true);
        if (auto box = weakDetails.lock())
            box->SetVisible(true);
    });
}

// ---------------------------------------------------------------------------------
// KeyCaps
// ---------------------------------------------------------------------------------
namespace
{
TextStyle KbdStyle()
{
    TextStyle style;
    style.size = 12.0f;
    style.family = L"Segoe UI";
    return style;
}
} // namespace

KeyCaps::KeyCaps(std::vector<std::wstring> keys) : keys_(std::move(keys))
{
}

void KeyCaps::SetKeys(std::vector<std::wstring> keys)
{
    keys_ = std::move(keys);
    InvalidateMeasure();
    InvalidateVisual();
}

SizeF KeyCaps::Measure(const SizeF &availableSize)
{
    widths_.clear();
    TextStyle plus = BodyStyle();
    plus.size = 11.0f;
    plusWidth_ = MeasureTextWidth(L"+", plus);
    float width = 0.0f;
    for (size_t i = 0; i < keys_.size(); ++i)
    {
        // padding 2px 7px, 1px border, min-width 24px
        const float cap = std::max(24.0f, MeasureTextWidth(keys_[i], KbdStyle()) + 14.0f + 2.0f);
        widths_.push_back(cap);
        width += cap + (i + 1 < keys_.size() ? plusWidth_ + 8.0f : 0.0f);
    }
    return {std::min(width, availableSize.width), 24.0f};
}

void KeyCaps::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void KeyCaps::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    float x = bounds_.x;
    const float height = 22.0f;
    const float y = bounds_.y + (bounds_.height - height) * 0.5f;
    TextStyle plus = BodyStyle();
    plus.size = 11.0f;
    for (size_t i = 0; i < keys_.size() && i < widths_.size(); ++i)
    {
        const RectF cap = {x, y, widths_[i], height};
        FillRounded(dr, {cap.x, cap.y + 1.0f, cap.width, cap.height}, 4.0f, p.kbdShadow);
        FillRounded(dr, cap, 4.0f, p.kbdBorderBottom);
        FillRounded(dr, {cap.x, cap.y, cap.width, cap.height - 1.0f}, 4.0f, p.kbdBorder);
        FillRounded(dr, {cap.x + 1.0f, cap.y + 1.0f, cap.width - 2.0f, cap.height - 3.0f}, 3.0f, p.kbdBg);
        DrawTextInRect(dr, keys_[i], KbdStyle(), {cap.x, cap.y, cap.width, cap.height - 1.0f}, p.kbdText, true);
        x += cap.width;
        if (i + 1 < keys_.size())
        {
            DrawTextInRect(dr, L"+", plus, {x + 4.0f, y, plusWidth_, height}, p.textMuted, true);
            x += plusWidth_ + 8.0f;
        }
    }
}

// ---------------------------------------------------------------------------------
// Images
// ---------------------------------------------------------------------------------
SvgImage::SvgImage(std::string markup, float width, float height)
    : markup_(std::move(markup)), width_(width), height_(height)
{
}

void SvgImage::SetMarkup(std::string markup)
{
    markup_ = std::move(markup);
    tinted_.clear();
    InvalidateVisual();
}

void SvgImage::SetTint(std::function<D2D1_COLOR_F()> tint)
{
    tint_ = std::move(tint);
    tinted_.clear();
    InvalidateVisual();
}

void SvgImage::SetOpacity(float opacity)
{
    opacity_ = opacity;
    InvalidateVisual();
}

SizeF SvgImage::Measure(const SizeF &)
{
    return {width_, height_};
}

void SvgImage::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void SvgImage::Render(msimeui::DeviceResources &dr)
{
    if (markup_.empty())
        return;
    const std::string *markup = &markup_;
    if (tint_)
    {
        const D2D1_COLOR_F color = tint_();
        if (color.a > 0.0f)
        {
            if (tinted_.empty() || color.r != tintedFor_.r || color.g != tintedFor_.g || color.b != tintedFor_.b ||
                color.a != tintedFor_.a)
            {
                tinted_ = TintSvg(markup_, color);
                tintedFor_ = color;
            }
            markup = &tinted_;
        }
    }
    const float x = bounds_.x + (bounds_.width - width_) * 0.5f;
    const float y = bounds_.y + (bounds_.height - height_) * 0.5f;
    DrawSvg(dr, *markup, {x, y, width_, height_}, opacity_);
}

BitmapImage::BitmapImage(std::wstring path, float width, float height, float radius)
    : path_(std::move(path)), width_(width), height_(height), radius_(radius)
{
}

void BitmapImage::SetPath(std::wstring path)
{
    path_ = std::move(path);
    InvalidateVisual();
}

SizeF BitmapImage::Measure(const SizeF &)
{
    return {width_, height_};
}

void BitmapImage::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void BitmapImage::Render(msimeui::DeviceResources &dr)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    ID2D1Bitmap *bitmap = target ? dr.GetBitmapFromFile(path_) : nullptr;
    if (!bitmap)
        return;
    const float x = bounds_.x + (bounds_.width - width_) * 0.5f;
    const float y = bounds_.y + (bounds_.height - height_) * 0.5f;
    const D2D1_RECT_F destination = D2D1::RectF(x, y, x + width_, y + height_);
    ComPtr<ID2D1Layer> layer;
    ComPtr<ID2D1RoundedRectangleGeometry> clip;
    if (radius_ > 0.0f)
    {
        ComPtr<ID2D1Factory> factory;
        target->GetFactory(factory.GetAddressOf());
        if (factory &&
            SUCCEEDED(factory->CreateRoundedRectangleGeometry(D2D1::RoundedRect(destination, radius_, radius_),
                                                              clip.GetAddressOf())) &&
            SUCCEEDED(target->CreateLayer(nullptr, layer.GetAddressOf())))
            target->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clip.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                    D2D1::IdentityMatrix(), 1.0f, nullptr,
                                                    D2D1_LAYER_OPTIONS_INITIALIZE_FOR_CLEARTYPE),
                              layer.Get());
    }
    ComPtr<ID2D1DeviceContext> context;
    if (SUCCEEDED(target->QueryInterface(IID_PPV_ARGS(context.GetAddressOf()))))
        context->DrawBitmap(bitmap, destination, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
    else
        target->DrawBitmap(bitmap, destination);
    if (layer)
        target->PopLayer();
}

std::wstring AssetPath(const std::wstring &relativePath)
{
    static const std::filesystem::path root =
        std::filesystem::path(CommonUtils::get_ime_data_path_w()) / L"assets/settings";
    return (root / relativePath).wstring();
}

std::string LoadAssetSvg(const std::wstring &relativePath)
{
    std::ifstream file(std::filesystem::path(AssetPath(relativePath)), std::ios::binary);
    if (!file)
        return {};
    std::ostringstream content;
    content << file.rdbuf();
    return content.str();
}

namespace
{
std::string ReplaceColors(const std::string &markup, const std::function<std::string(const D2D1_COLOR_F &)> &map)
{
    // Hex literals and the two named colors the page's icons use.
    static const std::regex pattern(R"((#[0-9a-fA-F]{6}\b|#[0-9a-fA-F]{3}\b|"white"|"black"|'white'|'black'))");
    std::string result;
    auto begin = std::sregex_iterator(markup.begin(), markup.end(), pattern);
    size_t last = 0;
    for (auto it = begin; it != std::sregex_iterator(); ++it)
    {
        const std::smatch &match = *it;
        result.append(markup, last, static_cast<size_t>(match.position()) - last);
        std::string token = match.str();
        D2D1_COLOR_F color{};
        bool quoted = false;
        if (token == "\"white\"" || token == "'white'")
        {
            color = {1.0f, 1.0f, 1.0f, 1.0f};
            quoted = true;
        }
        else if (token == "\"black\"" || token == "'black'")
        {
            color = {0.0f, 0.0f, 0.0f, 1.0f};
            quoted = true;
        }
        else
        {
            ParseCssColor(token, color);
        }
        const std::string mapped = map(color);
        result += quoted ? "\"" + mapped + "\"" : mapped;
        last = static_cast<size_t>(match.position() + match.length());
    }
    result.append(markup, last, std::string::npos);
    return result;
}
} // namespace

std::string InvertSvgColors(const std::string &markup, float brightness)
{
    return ReplaceColors(markup, [brightness](const D2D1_COLOR_F &c) {
        return ToCssHex({(1.0f - c.r) * brightness, (1.0f - c.g) * brightness, (1.0f - c.b) * brightness, 1.0f});
    });
}

std::string TintSvg(const std::string &markup, const D2D1_COLOR_F &color)
{
    const std::string hex = ToCssHex(color);
    std::string tinted = ReplaceColors(markup, [&hex](const D2D1_COLOR_F &) { return hex; });
    for (size_t pos = 0; (pos = tinted.find("currentColor", pos)) != std::string::npos;)
    {
        tinted.replace(pos, 12, hex);
        pos += hex.size();
    }
    if (color.a < 1.0f)
    {
        char opacity[32] = {};
        std::snprintf(opacity, sizeof(opacity), " opacity=\"%.3f\"", color.a);
        const size_t svg = tinted.find("<svg");
        if (svg != std::string::npos)
            tinted.insert(svg + 4, opacity);
    }
    return tinted;
}

namespace
{
constexpr float kToolTipPaddingX = 8.0f;
constexpr float kToolTipPaddingY = 5.0f;
constexpr float kToolTipGap = 4.0f;
constexpr float kToolTipMargin = 8.0f;
} // namespace

HoverToolTip::HoverToolTip(float maxWidth) : maxWidth_(maxWidth)
{
}

void HoverToolTip::Show(const std::wstring &text, const RectF &anchor)
{
    TextStyle style;
    style.size = kFontCaption;
    style.wrap = true;
    text_.Set(text, style);
    anchor_ = anchor;
    fade_.Start(0.0f, 1.0f, 120.0, msimeui::Easing::Ease(), msimeui::NowMs());
    InvalidateMeasure();
    if (window_)
        window_->RequestAnimationFrame();
}

SizeF HoverToolTip::Measure(const SizeF &availableSize)
{
    textWidth_ = std::max(0.0f, std::min(maxWidth_, availableSize.width) - kToolTipPaddingX * 2.0f);
    const SizeF text = text_.Measure(textWidth_);
    textWidth_ = std::min(textWidth_, std::ceil(text.width));
    return {textWidth_ + kToolTipPaddingX * 2.0f, text.height + kToolTipPaddingY * 2.0f};
}

void HoverToolTip::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void HoverToolTip::LayoutOverlay(const SizeF &viewportSize)
{
    const SizeF size =
        MeasureInLayout({std::max(0.0f, viewportSize.width - kToolTipMargin * 2.0f), viewportSize.height});
    const float x = std::clamp(anchor_.x, kToolTipMargin,
                               std::max(kToolTipMargin, viewportSize.width - size.width - kToolTipMargin));
    const float bottom = viewportSize.height - kToolTipMargin;
    float y = anchor_.y + anchor_.height + kToolTipGap;
    if (y + size.height > bottom)
    {
        // Above the anchor when it fits there; a tip taller than either side keeps as much of
        // itself on screen as it can.
        const float above = anchor_.y - size.height - kToolTipGap;
        y = above >= kToolTipMargin ? above : bottom - size.height;
    }
    ArrangeInLayout({x, std::max(kToolTipMargin, y), size.width, size.height});
}

void HoverToolTip::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const double now = window_ ? window_->GetFrameTime() : msimeui::NowMs();
    const float opacity = fade_.Value(now);
    if (fade_.IsRunning(now) && window_)
        window_->RequestAnimationFrame();
    PushOpacity(dr, opacity);
    FillRounded(dr, bounds_, 4.0f, p.tooltipBg);
    StrokeRounded(dr, bounds_, 4.0f, p.tooltipBorder, CssBorder());
    text_.Draw(dr, {bounds_.x + kToolTipPaddingX, bounds_.y + kToolTipPaddingY}, p.tooltipText, textWidth_);
    PopOpacity(dr);
}

bool HoverToolTip::HitTest(const PointF &) const
{
    return false;
}

msimeui::Visual *HoverToolTip::FindVisualAt(const PointF &)
{
    return nullptr;
}

msimeui::Visual *HoverToolTip::FindFocusableAt(const PointF &)
{
    return nullptr;
}
} // namespace native_settings
