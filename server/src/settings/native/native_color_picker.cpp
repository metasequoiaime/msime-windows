#include "settings/native/native_color_picker.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Scene.h"
#include "msimeui/Window.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

// 对照 msime-design 参考稿 `windows/src/main.js` 的取色组件（colorParse、colorRgbToHsv、
// colorHsvToRgb 与浮层结构）和 `windows/src/overrides.css` 的 `.color-*` 规则。
// 与参考稿不同的一处：拖动中只更新色块和浮层，松手才写配置——每写一次配置服务端都要
// 重写 config.toml 并重绘候选窗，跟着指针每一帧写太重。输入框同理，回车或失焦时才写。
namespace native_settings
{
namespace
{
using Microsoft::WRL::ComPtr;

constexpr float kAlphaRowHeight = 14.0f;
constexpr float kAlphaValueWidth = 30.0f;
constexpr float kFootGap = 6.0f;
constexpr float kFormatPad = 2.0f;
constexpr float kFormatButtonHeight = 22.0f;
constexpr float kFormatButtonPadX = 5.0f;
constexpr float kPlaneThumb = 12.0f;
constexpr float kBarThumb = 14.0f;
constexpr float kPopupGap = 6.0f;
constexpr float kSwatchWidth = 36.0f;
constexpr float kSwatchHeight = 28.0f;

std::string Trim(std::string_view text)
{
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])))
        ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])))
        --end;
    return std::string(text.substr(begin, end - begin));
}

int HexValue(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

int ClampChannel(double value)
{
    return static_cast<int>(std::clamp(std::lround(value), 0L, 255L));
}

// 一个非负的十进制数，`[0-9.]+`。
bool ReadNumber(const std::string &text, size_t &pos, double &value)
{
    const size_t start = pos;
    bool dot = false;
    while (pos < text.size() && (std::isdigit(static_cast<unsigned char>(text[pos])) || text[pos] == '.'))
    {
        if (text[pos] == '.')
        {
            if (dot)
                return false;
            dot = true;
        }
        ++pos;
    }
    if (pos == start || (pos == start + 1 && dot))
        return false;
    value = std::strtod(text.substr(start, pos - start).c_str(), nullptr);
    return true;
}

void SkipSpaces(const std::string &text, size_t &pos)
{
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos])))
        ++pos;
}

// /^rgba?\(\s*n\s*[,\s]\s*n\s*[,\s]\s*n(?:\s*[,/]\s*n%?)?\s*\)$/i
bool ParseRgbFunction(const std::string &text, ColorRgba &color)
{
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    size_t pos = 0;
    if (lower.rfind("rgba(", 0) == 0)
        pos = 5;
    else if (lower.rfind("rgb(", 0) == 0)
        pos = 4;
    else
        return false;
    double channels[3] = {};
    for (int i = 0; i < 3; ++i)
    {
        SkipSpaces(lower, pos);
        if (i > 0)
        {
            if (pos < lower.size() && lower[pos] == ',')
            {
                ++pos;
                SkipSpaces(lower, pos);
            }
            else if (pos == 0 || !std::isspace(static_cast<unsigned char>(lower[pos - 1])))
            {
                return false;
            }
        }
        if (!ReadNumber(lower, pos, channels[i]))
            return false;
    }
    double alpha = 1.0;
    SkipSpaces(lower, pos);
    if (pos < lower.size() && (lower[pos] == ',' || lower[pos] == '/'))
    {
        ++pos;
        SkipSpaces(lower, pos);
        if (!ReadNumber(lower, pos, alpha))
            return false;
        if (pos < lower.size() && lower[pos] == '%')
        {
            alpha /= 100.0;
            ++pos;
        }
        SkipSpaces(lower, pos);
    }
    if (pos + 1 != lower.size() || lower[pos] != ')')
        return false;
    color = {ClampChannel(channels[0]), ClampChannel(channels[1]), ClampChannel(channels[2]),
             static_cast<float>(std::clamp(alpha, 0.0, 1.0))};
    return true;
}

bool ParseHex(std::string text, ColorRgba &color)
{
    if (!text.empty() && text[0] == '#')
        text.erase(text.begin());
    for (char c : text)
    {
        if (HexValue(c) < 0)
            return false;
    }
    if (text.size() == 3 || text.size() == 4)
    {
        std::string expanded;
        for (char c : text)
            expanded.append(2, c);
        text = expanded;
    }
    if (text.size() != 6 && text.size() != 8)
        return false;
    auto pair = [&](size_t i) { return HexValue(text[i]) * 16 + HexValue(text[i + 1]); };
    color = {pair(0), pair(2), pair(4), text.size() == 8 ? static_cast<float>(pair(6)) / 255.0f : 1.0f};
    return true;
}

ComPtr<ID2D1LinearGradientBrush> LinearBrush(ID2D1RenderTarget *target, PointF from, PointF to,
                                             const std::vector<D2D1_GRADIENT_STOP> &stops)
{
    ComPtr<ID2D1GradientStopCollection> collection;
    if (FAILED(target->CreateGradientStopCollection(stops.data(), static_cast<UINT32>(stops.size()),
                                                    collection.GetAddressOf())))
        return nullptr;
    ComPtr<ID2D1LinearGradientBrush> brush;
    target->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(from.x, from.y), D2D1::Point2F(to.x, to.y)), collection.Get(),
        brush.GetAddressOf());
    return brush;
}

D2D1_ROUNDED_RECT Rounded(const RectF &rect, float radius)
{
    return D2D1::RoundedRect(ToD2D(rect), radius, radius);
}

void FillRoundedWith(ID2D1RenderTarget *target, const RectF &rect, float radius, ID2D1Brush *brush)
{
    if (brush)
        target->FillRoundedRectangle(Rounded(rect, radius), brush);
}

// `box-shadow: inset 0 0 0 1px rgba(0,0,0,.06)`.
void InsetHairline(msimeui::DeviceResources &dr, const RectF &rect, float radius, float alpha)
{
    StrokeRounded(dr, rect, radius, D2D1::ColorF(0, 0, 0, alpha), 1.0f);
}

// 圆形滑块：2px 白边、外面一圈 1px 的暗环和一点向下的阴影，`fill` 为空时中间透明。
void DrawThumb(msimeui::DeviceResources &dr, PointF center, float diameter, const D2D1_COLOR_F *fill, float ringAlpha,
               float shadowAlpha)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    const float r = diameter * 0.5f;
    auto ellipse = [&](float radius, float dy = 0.0f) {
        return D2D1::Ellipse(D2D1::Point2F(center.x, center.y + dy), radius, radius);
    };
    if (ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(D2D1::ColorF(0, 0, 0, shadowAlpha)))
        target->DrawEllipse(ellipse(r + 0.5f, 1.0f), brush, 1.5f);
    if (ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(D2D1::ColorF(0, 0, 0, ringAlpha)))
        target->DrawEllipse(ellipse(r + 0.5f), brush, 1.0f);
    if (fill)
    {
        if (ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(*fill))
            target->FillEllipse(ellipse(r - 1.0f), brush);
    }
    if (ID2D1SolidColorBrush *brush = dr.GetSolidColorBrush(D2D1::ColorF(1, 1, 1, 1)))
        target->DrawEllipse(ellipse(r - 1.0f), brush, 2.0f);
}

D2D1_COLOR_F HueColor(float hue)
{
    return ColorToD2D(ColorFromHsv({hue, 1.0f, 1.0f}, 1.0f));
}

TextStyle SmallStyle(float size, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL)
{
    TextStyle style;
    style.size = size;
    style.weight = weight;
    return style;
}

const wchar_t *FormatLabel(ColorPickerPanel::Format format)
{
    return format == ColorPickerPanel::Format::Hex ? L"HEX" : L"RGBA";
}
} // namespace

// ---------------------------------------------------------------------------------
// 颜色换算
// ---------------------------------------------------------------------------------
bool ParseColorText(std::string_view text, ColorRgba &color)
{
    const std::string value = Trim(text);
    if (value.empty())
        return false;
    if (ParseRgbFunction(value, color))
        return true;
    return ParseHex(value, color);
}

std::string FormatColorHex(const ColorRgba &color)
{
    char buffer[8] = {};
    std::snprintf(buffer, sizeof(buffer), "#%02x%02x%02x", std::clamp(color.r, 0, 255), std::clamp(color.g, 0, 255),
                  std::clamp(color.b, 0, 255));
    return buffer;
}

std::string FormatColorRgba(const ColorRgba &color)
{
    // JS 的 String(Math.round(a * 100) / 100)：0、1、0.5、0.25。
    const long hundredths = std::lround(std::clamp(color.a, 0.0f, 1.0f) * 100.0f);
    char alpha[8] = {};
    if (hundredths % 100 == 0)
        std::snprintf(alpha, sizeof(alpha), "%ld", hundredths / 100);
    else if (hundredths % 10 == 0)
        std::snprintf(alpha, sizeof(alpha), "0.%ld", hundredths / 10);
    else
        std::snprintf(alpha, sizeof(alpha), "0.%02ld", hundredths);
    char buffer[48] = {};
    std::snprintf(buffer, sizeof(buffer), "rgba(%d,%d,%d,%s)", std::clamp(color.r, 0, 255), std::clamp(color.g, 0, 255),
                  std::clamp(color.b, 0, 255), alpha);
    return buffer;
}

std::string FormatColorCss(const ColorRgba &color)
{
    return color.a >= 0.999f ? FormatColorHex(color) : FormatColorRgba(color);
}

ColorHsv ColorToHsv(const ColorRgba &color)
{
    const float r = color.r / 255.0f;
    const float g = color.g / 255.0f;
    const float b = color.b / 255.0f;
    const float max = std::max({r, g, b});
    const float min = std::min({r, g, b});
    const float d = max - min;
    float h = 0.0f;
    if (d != 0.0f)
    {
        if (max == r)
            h = std::fmod((g - b) / d, 6.0f);
        else if (max == g)
            h = (b - r) / d + 2.0f;
        else
            h = (r - g) / d + 4.0f;
        h *= 60.0f;
        if (h < 0.0f)
            h += 360.0f;
    }
    return {h, max == 0.0f ? 0.0f : d / max, max};
}

ColorRgba ColorFromHsv(const ColorHsv &hsv, float alpha)
{
    const float h = std::fmod(std::fmod(hsv.h, 360.0f) + 360.0f, 360.0f);
    const float s = std::clamp(hsv.s, 0.0f, 1.0f);
    const float v = std::clamp(hsv.v, 0.0f, 1.0f);
    const float c = v * s;
    const float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    const float m = v - c;
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    if (h < 60.0f)
        r = c, g = x;
    else if (h < 120.0f)
        r = x, g = c;
    else if (h < 180.0f)
        g = c, b = x;
    else if (h < 240.0f)
        g = x, b = c;
    else if (h < 300.0f)
        r = x, b = c;
    else
        r = c, b = x;
    return {ClampChannel((r + m) * 255.0), ClampChannel((g + m) * 255.0), ClampChannel((b + m) * 255.0),
            std::clamp(alpha, 0.0f, 1.0f)};
}

ColorRgba ColorFromD2D(const D2D1_COLOR_F &color)
{
    return {ClampChannel(color.r * 255.0), ClampChannel(color.g * 255.0), ClampChannel(color.b * 255.0),
            std::clamp(color.a, 0.0f, 1.0f)};
}

D2D1_COLOR_F ColorToD2D(const ColorRgba &color)
{
    return {color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a};
}

// ---------------------------------------------------------------------------------
// ColorPickerPanel
// ---------------------------------------------------------------------------------
ColorPickerPanel::ColorPickerPanel(ColorField *owner) : owner_(owner)
{
    // `.color-code`：26px 高、5px 圆角、等宽 10.5px。
    TextField::Options options;
    options.height = kFootHeight;
    options.fontSize = 10.5f;
    options.paddingX = 6.0f;
    options.paddingY = 5.0f;
    options.radius = 5.0f;
    options.monospace = true;
    code_ = std::make_shared<TextField>(options);
    code_->SetOnChanged([this](const std::wstring &text) {
        // SetText 也会走到这里；只有用户在框里输入时才跟着预览。
        if (code_->Box()->IsFocused())
            ApplyText(text, false);
    });
    code_->SetOnCommit([this](const std::wstring &text) { ApplyText(text, true); });
    AdoptChild(code_);
    SyncCodeText();
}

void ColorPickerPanel::SetColor(const ColorRgba &color)
{
    const ColorHsv next = ColorToHsv(color);
    hsv_ = {next.s == 0.0f || next.v == 0.0f ? hsv_.h : next.h, next.s, next.v};
    alpha_ = color.a;
    SyncCodeText();
    InvalidateVisual();
}

ColorRgba ColorPickerPanel::Current() const
{
    return ColorFromHsv(hsv_, alpha_);
}

std::wstring ColorPickerPanel::DraftText() const
{
    const ColorRgba color = Current();
    std::string text;
    if (format_ == Format::Hex)
    {
        text = FormatColorHex(color);
        std::transform(text.begin(), text.end(), text.begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    }
    else
    {
        text = FormatColorRgba(color);
    }
    return std::wstring(text.begin(), text.end());
}

void ColorPickerPanel::SyncCodeText()
{
    code_->SetText(DraftText());
}

void ColorPickerPanel::ApplyHsv(const ColorHsv &hsv, float alpha, bool commit)
{
    hsv_ = {hsv.h, std::clamp(hsv.s, 0.0f, 1.0f), std::clamp(hsv.v, 0.0f, 1.0f)};
    alpha_ = std::round(std::clamp(alpha, 0.0f, 1.0f) * 100.0f) / 100.0f;
    SyncCodeText();
    InvalidateVisual();
    owner_->OnPanelChanged(Current(), commit);
}

void ColorPickerPanel::ApplyText(const std::wstring &text, bool commit)
{
    std::string narrow;
    for (wchar_t c : text)
        narrow.push_back(c < 0x80 ? static_cast<char>(c) : '?');
    ColorRgba parsed;
    if (!ParseColorText(narrow, parsed))
    {
        // 写不成颜色：预览不动，定稿时把框里的字还原成当前颜色。
        if (commit)
            SyncCodeText();
        return;
    }
    const ColorHsv next = ColorToHsv(parsed);
    hsv_ = {next.s == 0.0f || next.v == 0.0f ? hsv_.h : next.h, next.s, next.v};
    alpha_ = parsed.a;
    std::string lower = Trim(narrow);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    format_ = lower.rfind("rgb", 0) == 0 ? Format::Rgba : Format::Hex;
    if (commit)
        SyncCodeText();
    InvalidateVisual();
    owner_->OnPanelChanged(Current(), commit);
}

float ColorPickerPanel::FormatButtonWidth(Format format) const
{
    return std::ceil(MeasureTextWidth(FormatLabel(format), SmallStyle(10.0f, DWRITE_FONT_WEIGHT_MEDIUM))) +
           kFormatButtonPadX * 2.0f;
}

RectF ColorPickerPanel::PlaneRect() const
{
    return {bounds_.x + kPadding, bounds_.y + kPadding, bounds_.width - kPadding * 2.0f, kPlaneHeight};
}

RectF ColorPickerPanel::HueRect() const
{
    const RectF plane = PlaneRect();
    return {plane.x, plane.y + plane.height + kGap, plane.width, kBarHeight};
}

RectF ColorPickerPanel::AlphaRect() const
{
    const RectF hue = HueRect();
    const float rowY = hue.y + hue.height + kGap;
    return {hue.x, rowY + (kAlphaRowHeight - kBarHeight) * 0.5f, hue.width - kAlphaValueWidth - kGap, kBarHeight};
}

RectF ColorPickerPanel::FormatButtonRect(Format format) const
{
    const RectF hue = HueRect();
    const float footY = hue.y + hue.height + kGap + kAlphaRowHeight + kGap;
    float x = hue.x + kFormatPad;
    if (format == Format::Rgba)
        x += FormatButtonWidth(Format::Hex) + kFormatPad;
    return {x, footY + kFormatPad, FormatButtonWidth(format), kFormatButtonHeight};
}

RectF ColorPickerPanel::CodeRect() const
{
    const RectF rgba = FormatButtonRect(Format::Rgba);
    const float x = rgba.x + rgba.width + kFormatPad + kFootGap;
    const float right = bounds_.x + bounds_.width - kPadding;
    return {x, rgba.y - kFormatPad, std::max(0.0f, right - x), kFootHeight};
}

SizeF ColorPickerPanel::Measure(const SizeF &)
{
    code_->MeasureInLayout({kWidth, kFootHeight});
    return {kWidth, kPadding * 2.0f + kPlaneHeight + kGap + kBarHeight + kGap + kAlphaRowHeight + kGap + kFootHeight};
}

void ColorPickerPanel::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    code_->ArrangeInLayout(CodeRect());
}

void ColorPickerPanel::Attach(msimeui::Window *window)
{
    msimeui::Visual::Attach(window);
    code_->Attach(window);
}

void ColorPickerPanel::RenderPlane(msimeui::DeviceResources &dr, const RectF &rect)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    constexpr float kRadius = 6.0f;
    // linear-gradient(to top, #000, transparent), linear-gradient(to right, #fff, transparent), hsl(h 100% 50%)
    FillRounded(dr, rect, kRadius, HueColor(hsv_.h));
    const float right = rect.x + rect.width;
    const float bottom = rect.y + rect.height;
    auto white = LinearBrush(target, {rect.x, rect.y}, {right, rect.y},
                             {{0.0f, D2D1::ColorF(1, 1, 1, 1)}, {1.0f, D2D1::ColorF(1, 1, 1, 0)}});
    FillRoundedWith(target, rect, kRadius, white.Get());
    auto black = LinearBrush(target, {rect.x, bottom}, {rect.x, rect.y},
                             {{0.0f, D2D1::ColorF(0, 0, 0, 1)}, {1.0f, D2D1::ColorF(0, 0, 0, 0)}});
    FillRoundedWith(target, rect, kRadius, black.Get());
    InsetHairline(dr, rect, kRadius, 0.06f);
    DrawThumb(dr, {rect.x + hsv_.s * rect.width, rect.y + (1.0f - hsv_.v) * rect.height}, kPlaneThumb, nullptr, 0.24f,
              0.12f);
}

void ColorPickerPanel::RenderHue(msimeui::DeviceResources &dr, const RectF &rect)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    const float radius = rect.height * 0.5f;
    auto brush = LinearBrush(target, {rect.x, rect.y}, {rect.x + rect.width, rect.y},
                             {{0.0f, D2D1::ColorF(0xFF0000)},
                              {0.17f, D2D1::ColorF(0xFFFF00)},
                              {0.33f, D2D1::ColorF(0x00FF00)},
                              {0.5f, D2D1::ColorF(0x00FFFF)},
                              {0.67f, D2D1::ColorF(0x0000FF)},
                              {0.83f, D2D1::ColorF(0xFF00FF)},
                              {1.0f, D2D1::ColorF(0xFF0000)}});
    FillRoundedWith(target, rect, radius, brush.Get());
    InsetHairline(dr, rect, radius, 0.06f);
    const D2D1_COLOR_F fill = HueColor(hsv_.h);
    DrawThumb(dr, {rect.x + hsv_.h / 360.0f * rect.width, rect.y + rect.height * 0.5f}, kBarThumb, &fill, 0.2f, 0.1f);
}

void ColorPickerPanel::RenderAlpha(msimeui::DeviceResources &dr, const RectF &rect)
{
    ID2D1RenderTarget *target = dr.GetRenderTarget();
    const float radius = rect.height * 0.5f;
    // 棋盘格（8px 一格、4px 一块，rgba(127,127,127,.25)）裁进圆角条里。
    ComPtr<ID2D1Factory> factory;
    target->GetFactory(factory.GetAddressOf());
    ComPtr<ID2D1RoundedRectangleGeometry> clip;
    ComPtr<ID2D1Layer> layer;
    if (factory && SUCCEEDED(factory->CreateRoundedRectangleGeometry(Rounded(rect, radius), clip.GetAddressOf())) &&
        SUCCEEDED(target->CreateLayer(nullptr, layer.GetAddressOf())))
    {
        target->PushLayer(D2D1::LayerParameters(ToD2D(rect), clip.Get()), layer.Get());
        if (ID2D1SolidColorBrush *checker =
                dr.GetSolidColorBrush(D2D1::ColorF(127 / 255.0f, 127 / 255.0f, 127 / 255.0f, 0.25f)))
        {
            constexpr float kCell = 4.0f;
            // background-position 50% 50%：格子以条的中心对齐。
            const float originX = rect.x + rect.width * 0.5f - kCell * 2.0f * std::ceil(rect.width / (kCell * 4.0f));
            const float originY = rect.y + rect.height * 0.5f - kCell * 2.0f;
            for (float y = originY; y < rect.y + rect.height; y += kCell)
            {
                const int row = static_cast<int>(std::lround((y - originY) / kCell));
                for (float x = originX; x < rect.x + rect.width; x += kCell)
                {
                    const int column = static_cast<int>(std::lround((x - originX) / kCell));
                    // conic 0–25% 填右上、50–75% 填左下。
                    if ((row + column) % 2 == 1)
                        target->FillRectangle(D2D1::RectF(x, y, x + kCell, y + kCell), checker);
                }
            }
        }
        const ColorRgba color = Current();
        auto brush = LinearBrush(target, {rect.x, rect.y}, {rect.x + rect.width, rect.y},
                                 {{0.0f, ColorToD2D({color.r, color.g, color.b, 0.0f})},
                                  {1.0f, ColorToD2D({color.r, color.g, color.b, 1.0f})}});
        if (brush)
            target->FillRectangle(ToD2D(rect), brush.Get());
        target->PopLayer();
    }
    InsetHairline(dr, rect, radius, 0.06f);
    const ColorRgba color = Current();
    const D2D1_COLOR_F opaque = ColorToD2D({color.r, color.g, color.b, 1.0f});
    DrawThumb(dr, {rect.x + alpha_ * rect.width, rect.y + rect.height * 0.5f}, kBarThumb, &opaque, 0.2f, 0.1f);

    // `.color-alpha-value`：30px 宽、右对齐、10.5px、neutral-faded。
    const Palette &p = CurrentPalette();
    const std::wstring value = std::to_wstring(static_cast<int>(std::lround(alpha_ * 100.0f))) + L"%";
    const TextStyle style = SmallStyle(10.5f);
    const float width = MeasureTextWidth(value, style);
    const float right = bounds_.x + bounds_.width - kPadding;
    const RectF row = {right - kAlphaValueWidth, rect.y + rect.height * 0.5f - kAlphaRowHeight * 0.5f, kAlphaValueWidth,
                       kAlphaRowHeight};
    DrawTextInRect(dr, value, style, {right - width, row.y, width, row.height}, p.fgNeutralFaded);
}

void ColorPickerPanel::RenderFoot(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const RectF hex = FormatButtonRect(Format::Hex);
    const RectF rgba = FormatButtonRect(Format::Rgba);
    // `.color-format`：neutral-faded 底、6px 圆角、2px 内边距。
    const RectF group = {hex.x - kFormatPad, hex.y - kFormatPad,
                         rgba.x + rgba.width + kFormatPad - (hex.x - kFormatPad),
                         kFormatButtonHeight + kFormatPad * 2.0f};
    FillRounded(dr, group, 6.0f, p.bgNeutralFaded);
    const TextStyle style = SmallStyle(10.0f, DWRITE_FONT_WEIGHT_MEDIUM);
    for (Format format : {Format::Hex, Format::Rgba})
    {
        const RectF button = format == Format::Hex ? hex : rgba;
        const bool active = format == format_;
        const Part part = format == Format::Hex ? Part::FormatHex : Part::FormatRgba;
        if (active)
        {
            // box-shadow: 0 1px 2px rgba(0,0,0,.08)
            FillRounded(dr, {button.x, button.y + 1.0f, button.width, button.height}, 4.0f,
                        D2D1::ColorF(0, 0, 0, 0.06f));
            FillRounded(dr, button, 4.0f, p.bgElevationBase);
        }
        const D2D1_COLOR_F color = active || hovered_ == part ? p.fgNeutral : p.fgNeutralFaded;
        DrawTextInRect(dr, FormatLabel(format), style, button, color, true);
    }
    code_->Render(dr);
}

void ColorPickerPanel::Render(msimeui::DeviceResources &dr)
{
    RenderPlane(dr, PlaneRect());
    RenderHue(dr, HueRect());
    RenderAlpha(dr, AlphaRect());
    RenderFoot(dr);
}

ColorPickerPanel::Part ColorPickerPanel::HitPart(const PointF &point) const
{
    // 条只有 10px 高，上下各放宽到滑块的大小，和浏览器里按住滑块边缘也能拖一样好按。
    auto widened = [](RectF rect) {
        const float extra = (kBarThumb - rect.height) * 0.5f;
        return RectF{rect.x - kBarThumb * 0.5f, rect.y - extra, rect.width + kBarThumb, rect.height + extra * 2.0f};
    };
    if (Contains(PlaneRect(), point))
        return Part::Plane;
    if (Contains(widened(HueRect()), point))
        return Part::Hue;
    if (Contains(widened(AlphaRect()), point))
        return Part::Alpha;
    if (Contains(FormatButtonRect(Format::Hex), point))
        return Part::FormatHex;
    if (Contains(FormatButtonRect(Format::Rgba), point))
        return Part::FormatRgba;
    return Part::None;
}

void ColorPickerPanel::DragTo(const PointF &point)
{
    auto ratio = [](float value, float start, float length) {
        return length > 0.0f ? std::clamp((value - start) / length, 0.0f, 1.0f) : 0.0f;
    };
    switch (drag_)
    {
    case Part::Plane: {
        const RectF plane = PlaneRect();
        ApplyHsv({hsv_.h, ratio(point.x, plane.x, plane.width), 1.0f - ratio(point.y, plane.y, plane.height)}, alpha_,
                 false);
        break;
    }
    case Part::Hue: {
        const RectF hue = HueRect();
        ApplyHsv({ratio(point.x, hue.x, hue.width) * 360.0f, hsv_.s, hsv_.v}, alpha_, false);
        break;
    }
    case Part::Alpha: {
        const RectF alpha = AlphaRect();
        ApplyHsv(hsv_, ratio(point.x, alpha.x, alpha.width), false);
        break;
    }
    default:
        break;
    }
}

msimeui::Visual *ColorPickerPanel::FindVisualAt(const PointF &point)
{
    if (!HitTest(point))
        return nullptr;
    if (msimeui::Visual *hit = code_->FindVisualAt(point))
        return hit;
    return this;
}

msimeui::Visual *ColorPickerPanel::FindFocusableAt(const PointF &point)
{
    if (!HitTest(point))
        return nullptr;
    if (msimeui::Visual *focusable = code_->FindFocusableAt(point))
        return focusable;
    // 点在面板别处也由面板接住（拿到焦点、Esc 能关），不落到浮层下面的控件上。
    return this;
}

bool ColorPickerPanel::IsFocusable() const
{
    return true;
}

bool ColorPickerPanel::OnMouseDown(const POINT &point, WPARAM)
{
    if (!window_)
        return true;
    const PointF dip = window_->ClientPixelsToDips(point);
    const Part part = HitPart(dip);
    pressed_ = part;
    if (part == Part::Plane || part == Part::Hue || part == Part::Alpha)
    {
        drag_ = part;
        DragTo(dip);
    }
    return true;
}

bool ColorPickerPanel::OnMouseMove(const POINT &point, WPARAM)
{
    if (!window_)
        return true;
    const PointF dip = window_->ClientPixelsToDips(point);
    if (drag_ != Part::None)
    {
        DragTo(dip);
        return true;
    }
    const Part part = HitPart(dip);
    if (part != hovered_)
    {
        hovered_ = part;
        InvalidateVisual();
    }
    return true;
}

bool ColorPickerPanel::OnMouseUp(const POINT &point, WPARAM)
{
    const Part pressed = pressed_;
    pressed_ = Part::None;
    if (drag_ != Part::None)
    {
        if (window_)
            DragTo(window_->ClientPixelsToDips(point));
        drag_ = Part::None;
        owner_->OnPanelChanged(Current(), true);
        return true;
    }
    if (!window_ || (pressed != Part::FormatHex && pressed != Part::FormatRgba))
        return true;
    if (HitPart(window_->ClientPixelsToDips(point)) != pressed)
        return true;
    const Format format = pressed == Part::FormatHex ? Format::Hex : Format::Rgba;
    if (format != format_)
    {
        format_ = format;
        SyncCodeText();
        InvalidateVisual();
    }
    return true;
}

void ColorPickerPanel::OnMouseLeave()
{
    if (hovered_ != Part::None)
    {
        hovered_ = Part::None;
        InvalidateVisual();
    }
}

bool ColorPickerPanel::OnKeyDown(WPARAM key, LPARAM)
{
    if (key != VK_ESCAPE)
        return false;
    owner_->Close();
    return true;
}

HCURSOR ColorPickerPanel::GetCursor() const
{
    const Part part = drag_ != Part::None ? drag_ : hovered_;
    if (part == Part::Plane)
        return LoadCursor(nullptr, IDC_CROSS);
    if (part != Part::None)
        return LoadCursor(nullptr, IDC_HAND);
    return LoadCursor(nullptr, IDC_ARROW);
}

// ---------------------------------------------------------------------------------
// ColorPickerPopup
// ---------------------------------------------------------------------------------
ColorPickerPopup::ColorPickerPopup(const std::shared_ptr<ColorPickerPanel> &panel) : msimeui::Popup(panel)
{
    SetPadding(1.0f);
    SetPlacement(msimeui::PopupPlacement::BelowLeading);
    SetCornerRadius(8.0f);
    SetShadowEnabled(true);
    SetConstrainToViewport(true);
    SetMatchAnchorWidth(false);
}

void ColorPickerPopup::Render(msimeui::DeviceResources &dr)
{
    ScopedTextAntialias grayscale(dr, D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    msimeui::Popup::Render(dr);
}

bool ColorPickerPopup::OnMouseWheel(const POINT &point, short, WPARAM)
{
    // 浮层里没有可滚的东西，但滚轮也不该穿过去滚动下面的页面。
    return window_ && HitTest(window_->ClientPixelsToDips(point));
}

// ---------------------------------------------------------------------------------
// ColorField
// ---------------------------------------------------------------------------------
ColorField::ColorField()
{
    panel_ = std::make_shared<ColorPickerPanel>(this);
    popup_ = std::make_shared<ColorPickerPopup>(panel_);
}

ColorField::~ColorField()
{
    if (open_ && window_)
    {
        if (msimeui::Scene *scene = window_->GetScene())
            scene->RemovePopup(popup_.get(), false);
    }
}

void ColorField::SetColor(const D2D1_COLOR_F &color)
{
    const ColorRgba next = ColorFromD2D(color);
    const std::string css = FormatColorCss(next);
    if (css == FormatColorCss(value_))
        return;
    value_ = next;
    InvalidateVisual();
    // 自己刚提交的值回流时面板已经是这个颜色；再设一遍会丢掉灰色上的色相。
    if (css == lastEmitted_ || panel_->IsDragging())
        return;
    panel_->SetColor(value_);
}

void ColorField::SetOnChanged(ChangeHandler handler)
{
    onChanged_ = std::move(handler);
}

void ColorField::OnPanelChanged(const ColorRgba &color, bool commit)
{
    value_ = color;
    InvalidateVisual();
    if (!commit)
        return;
    const std::string css = FormatColorCss(color);
    lastEmitted_ = css;
    if (onChanged_)
    {
        const auto handler = onChanged_;
        handler(css);
    }
}

void ColorField::Open()
{
    msimeui::Scene *scene = window_ ? window_->GetScene() : nullptr;
    if (open_ || !scene)
        return;
    scene->ClearPopups(true);
    panel_->SetColor(value_);
    const Palette &p = CurrentPalette();
    popup_->SetBackgroundFill(p.bgElevationOverlay);
    popup_->SetBorderColor(p.borderNeutralFaded);
    popup_->SetShadowPasses({{p.menuShadow[0].sigma, p.menuShadow[0].alpha, 0.0f, p.menuShadow[0].offsetY},
                             {p.menuShadow[1].sigma, p.menuShadow[1].alpha, 0.0f, p.menuShadow[1].offsetY}});
    popup_->SetAnchorRect(bounds_);
    // 右缘与色块对齐，下方 6px；放不下时 Popup 自己翻到上方。
    popup_->SetOffset(bounds_.width - (ColorPickerPanel::kWidth + 2.0f), kPopupGap);
    scene->AddPopup(popup_, [this]() {
        open_ = false;
        InvalidateVisual();
    });
    popup_->BeginAppearAnimation(140.0, -2.0f, 0.985f);
    open_ = true;
    window_->FocusVisual(panel_.get());
    window_->Invalidate();
}

void ColorField::Close()
{
    if (!open_)
        return;
    open_ = false;
    if (window_)
    {
        // 先让输入框失焦：框里改了一半的值在这一刻定稿。
        window_->FocusVisual(nullptr);
        if (msimeui::Scene *scene = window_->GetScene())
            scene->RemovePopup(popup_.get(), false);
        window_->Invalidate();
    }
    InvalidateVisual();
}

SizeF ColorField::Measure(const SizeF &)
{
    return {kSwatchWidth, kSwatchHeight};
}

void ColorField::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    popup_->SetAnchorRect(bounds_);
}

void ColorField::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    // `.color-swatch`：elevation-base 底、1px 边框（悬停 neutral、展开 primary）、6px 圆角，
    // 四周等宽 2px 内边距里是色片。色片圆角 = 外框圆角 - 边框 - 内边距，和外框同心，
    // 四个角与外框的弧线平行；色片内描一圈 rgba(0,0,0,.12)。
    constexpr float kRadius = 6.0f;
    constexpr float kPadding = 2.0f;
    FillRounded(dr, bounds_, kRadius, p.bgElevationBase);
    const D2D1_COLOR_F border = open_ ? p.borderPrimary : hovered_ ? p.borderNeutral : p.borderNeutralFaded;
    const float b = CssBorder();
    StrokeRounded(dr, bounds_, kRadius, border, b);
    const float inset = b + kPadding;
    const RectF chip = {bounds_.x + inset, bounds_.y + inset, bounds_.width - 2.0f * inset,
                        bounds_.height - 2.0f * inset};
    const float chipRadius = std::max(kRadius - inset, 0.0f);
    FillRounded(dr, chip, chipRadius, ColorToD2D(value_));
    StrokeRounded(dr, chip, chipRadius, D2D1::ColorF(0, 0, 0, 0.12f), 1.0f);
}

void ColorField::Attach(msimeui::Window *window)
{
    msimeui::Visual::Attach(window);
    popup_->Attach(window);
}

bool ColorField::KeepsPopupsOpenOnClick() const
{
    // 色块自己开关浮层；让场景先把它关掉的话，这一下又会把它打开。
    return true;
}

bool ColorField::OnMouseDown(const POINT &point, WPARAM)
{
    pressed_ = window_ && HitTest(window_->ClientPixelsToDips(point));
    return pressed_;
}

bool ColorField::OnMouseUp(const POINT &point, WPARAM)
{
    if (!pressed_ || !window_)
        return false;
    pressed_ = false;
    if (!HitTest(window_->ClientPixelsToDips(point)))
        return true;
    open_ ? Close() : Open();
    return true;
}

void ColorField::OnMouseEnter()
{
    hovered_ = true;
    InvalidateVisual();
}

void ColorField::OnMouseLeave()
{
    hovered_ = false;
    InvalidateVisual();
}

HCURSOR ColorField::GetCursor() const
{
    return LoadCursor(nullptr, IDC_HAND);
}
} // namespace native_settings
