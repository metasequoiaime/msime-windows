#include "settings/native/native_settings_theme.h"

#include <windows.h>

#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace native_settings
{
namespace
{
// The fields the older code reads, pointed at the design tokens.
void DeriveLegacy(Palette &p)
{
    p.accent = p.bgPrimary;
    p.accentStrong = p.bgPrimaryHighlighted;
    p.accentSoft = p.bgPrimaryFaded;
    p.accentSoftBorder = p.borderPrimaryFaded;
    p.chromeBg = p.bgPageFaded;
    p.sidebarHover = p.bgNeutralFaded;
    p.itemActiveHover = p.bgNeutral;
    p.text = p.fgNeutral;
    p.textSecondary = p.fgNeutral;
    p.textMuted = p.fgNeutralFaded;
    p.textSubtle = p.fgNeutralFaded;
    p.sidebarItem = p.fgNeutral;
    p.border = p.borderNeutralFaded;
    p.borderStrong = p.borderNeutral;
    p.cardBg = p.bgElevationBase;
    p.cardBgSolid = p.bgElevationBase;
    p.surfaceRaised = p.bgElevationRaised;
    p.surfaceSunken = p.bgNeutralFaded;
    p.surfaceSubtle = p.bgNeutralFaded;
    p.dropdownBg = p.bgElevationBase;
    p.dropdownMenuBg = p.bgElevationOverlay;
    p.dropdownMenuBorder = p.borderNeutralFaded;
    p.dropdownMenuHighlight = {0.0f, 0.0f, 0.0f, 0.0f};
    p.dropdownItem = p.fgNeutral;
    p.dropdownItemHover = p.bgNeutralFaded;
    p.controlBg = p.bgElevationBase;
    p.controlBorder = p.borderNeutral;
    p.buttonSecondaryBg = p.bgElevationBase;
    p.buttonSecondaryHover = Over(p.bgNeutralFaded, p.bgElevationBase);
    p.buttonSecondaryText = p.fgNeutral;
    p.tableHeaderBg = p.bgNeutralFaded;
    p.tableBorder = p.borderNeutralFaded;
    p.dangerText = p.fgCritical;
    p.dangerHover = p.bgCriticalHighlighted;
    p.divider = p.borderDivider;
    p.titlebarBtnHover = p.bgNeutralFaded;
    p.titlebarBtnActive = p.bgNeutral;
    p.tooltipBg = p.bgElevationOverlay;
    p.tooltipBorder = p.borderNeutralFaded;
    p.tooltipText = p.fgNeutral;
    p.toggleOff = p.bgNeutral;
    p.toggleOn = p.bgPrimary;
    p.skinPreviewStageBg = p.bgNeutralFaded;
    p.toastBg = p.bgElevationOverlay;
    p.toastBorder = p.borderNeutralFaded;
    p.toastText = p.fgNeutral;
    // The overlay scrollbar thumb: foreground-neutral at 40%, 55% under the pointer.
    p.scrollbarThumb = WithAlpha(p.fgNeutral, 0.4f);
    p.scrollbarThumbHover = WithAlpha(p.fgNeutral, 0.55f);
    p.checkboxBorder = p.borderNeutral;
    p.checkboxBorderHover = p.borderNeutral;
    p.checkboxChecked = p.bgPrimary;
    p.radioBorder = p.borderNeutral;
    // Card shadow as the older gaussian passes, for the few places that still use them.
    p.cardShadow[0] = {1.0f, p.shadowOutline[0].color.a, p.shadowOutline[0].y};
    p.cardShadow[1] = {1.5f, p.shadowOutline[1].color.a, p.shadowOutline[1].y};
    p.cardShadowCount = p.light ? 2 : 0;
    p.menuShadow[0] = {p.shadowOverlay[0].blur * 0.5f, p.shadowOverlay[0].color.a, p.shadowOverlay[0].y};
    p.menuShadow[1] = {p.shadowOverlay[1].blur * 0.5f, p.shadowOverlay[1].color.a, p.shadowOverlay[1].y};
}

Palette MakeDesignDark()
{
    Palette p;
    p.light = false;
    p.fgNeutral = Hex(0xF2F2F2);
    p.fgNeutralFaded = Hex(0xABABAB);
    p.fgDisabled = Hex(0x555555);
    p.fgPrimary = Hex(0x65A7FF);
    p.fgCritical = Hex(0xFF7A7E);
    p.fgPositive = Hex(0x76C28B);
    p.fgWarning = Hex(0xEA9C00);
    p.bgPage = Hex(0x1F1F1F);
    p.bgPageFaded = Hex(0x202020);
    p.bgElevationBase = Hex(0x2B2B2B);
    p.bgElevationRaised = Hex(0x2F2F2F);
    p.bgElevationOverlay = Hex(0x333333);
    p.bgNeutral = Hex(0x3A3A3A);
    p.bgNeutralFaded = Rgba(255, 255, 255, 0.039f);
    p.bgNeutralHighlighted = Hex(0x424242);
    p.bgDisabled = Hex(0x333333);
    p.bgDisabledFaded = Hex(0x282828);
    p.bgPrimary = Hex(0x2F68DF);
    p.bgPrimaryFaded = Hex(0x1A1F29);
    p.bgPrimaryHighlighted = Hex(0x3C76EF);
    p.bgCritical = Hex(0xCA4951);
    p.bgCriticalFaded = Hex(0x271C1C);
    p.bgCriticalHighlighted = Hex(0xD9565D);
    p.bgPositive = Hex(0x357C4C);
    p.bgPositiveFaded = Hex(0x1C211D);
    p.bgWarning = Hex(0xFCB200);
    p.bgWarningFaded = Hex(0x241E16);
    p.borderNeutral = Rgba(255, 255, 255, 0.122f);
    p.borderNeutralFaded = Rgba(255, 255, 255, 0.078f);
    p.borderDivider = Rgba(255, 255, 255, 0.043f);
    p.borderDisabled = Rgba(255, 255, 255, 0.059f);
    p.borderPrimary = Hex(0x4C88FF);
    p.borderPrimaryFaded = Hex(0x292E38);
    p.borderCritical = Hex(0xED696E);
    p.borderCriticalFaded = Hex(0x362B2A);
    p.borderPositiveFaded = Hex(0x2A2F2B);
    p.borderWarningFaded = Hex(0x332D24);
    p.onPrimary = Hex(0xFFFFFF);
    // 0 -1px 2px -.5px #ffffff0f, 0 -1px 3px -1px #ffffff0d
    p.shadowOutline[0] = {0.0f, -1.0f, 2.0f, -0.5f, Rgba(255, 255, 255, 0.059f)};
    p.shadowOutline[1] = {0.0f, -1.0f, 3.0f, -1.0f, Rgba(255, 255, 255, 0.051f)};
    // 0 8px 12px -4px #00000014, 0 -1.5px 2px -1px #ffffff1a
    p.shadowRaised[0] = {0.0f, 8.0f, 12.0f, -4.0f, Rgba(0, 0, 0, 0.078f)};
    p.shadowRaised[1] = {0.0f, -1.5f, 2.0f, -1.0f, Rgba(255, 255, 255, 0.102f)};
    // 0 16px 24px -4px, 0 8px 12px -4px, 0 8px 6px -4px, all #0000000f
    p.shadowOverlay[0] = {0.0f, 16.0f, 24.0f, -4.0f, Rgba(0, 0, 0, 0.059f)};
    p.shadowOverlay[1] = {0.0f, 8.0f, 12.0f, -4.0f, Rgba(0, 0, 0, 0.059f)};
    p.shadowOverlay[2] = {0.0f, 8.0f, 6.0f, -4.0f, Rgba(0, 0, 0, 0.059f)};
    return p;
}

Palette MakeDesignLight()
{
    Palette p;
    p.light = true;
    p.fgNeutral = Hex(0x1F1F1F);
    p.fgNeutralFaded = Hex(0x6E6F6F);
    p.fgDisabled = Hex(0x8F8F8F);
    p.fgPrimary = Hex(0x0C55EF);
    p.fgCritical = Hex(0xC30A32);
    p.fgPositive = Hex(0x147D41);
    p.fgWarning = Hex(0xA74E00);
    p.bgPage = Hex(0xFFFFFF);
    p.bgPageFaded = Hex(0xF8F8F8);
    p.bgElevationBase = Hex(0xFFFFFF);
    p.bgElevationRaised = Hex(0xFFFFFF);
    p.bgElevationOverlay = Hex(0xFFFFFF);
    p.bgNeutral = Hex(0xEBEBEB);
    p.bgNeutralFaded = Rgba(0, 0, 0, 0.031f);
    p.bgNeutralHighlighted = Hex(0xE2E2E2);
    p.bgDisabled = Hex(0xEEEEEE);
    p.bgDisabledFaded = Hex(0xF8F8F8);
    p.bgPrimary = Hex(0x1860FA);
    p.bgPrimaryFaded = Hex(0xF1F9FF);
    p.bgPrimaryHighlighted = Hex(0x014CE7);
    p.bgCritical = Hex(0xDC3246);
    p.bgCriticalFaded = Hex(0xFFF4F3);
    p.bgCriticalHighlighted = Hex(0xC71335);
    p.bgPositive = Hex(0x238649);
    p.bgPositiveFaded = Hex(0xEFFDF2);
    p.bgWarning = Hex(0xFFAE00);
    p.bgWarningFaded = Hex(0xFFF6DB);
    p.borderNeutral = Rgba(0, 0, 0, 0.122f);
    p.borderNeutralFaded = Rgba(0, 0, 0, 0.078f);
    p.borderDivider = Rgba(0, 0, 0, 0.043f);
    p.borderDisabled = Rgba(0, 0, 0, 0.059f);
    p.borderPrimary = Hex(0x0752EC);
    p.borderPrimaryFaded = Hex(0xE4ECF9);
    p.borderCritical = Hex(0xCE1F3B);
    p.borderCriticalFaded = Hex(0xF8E6E6);
    p.borderPositiveFaded = Hex(0xE2EFE5);
    p.borderWarningFaded = Hex(0xFAE9CE);
    p.onPrimary = Hex(0xFFFFFF);
    // 0 1px 2px -.5px #0000000f, 0 2px 3px -1px #0000000f
    p.shadowOutline[0] = {0.0f, 1.0f, 2.0f, -0.5f, Rgba(0, 0, 0, 0.059f)};
    p.shadowOutline[1] = {0.0f, 2.0f, 3.0f, -1.0f, Rgba(0, 0, 0, 0.059f)};
    // 0 8px 12px -4px #00000014, 0 1px 2px 0 #0000001a
    p.shadowRaised[0] = {0.0f, 8.0f, 12.0f, -4.0f, Rgba(0, 0, 0, 0.078f)};
    p.shadowRaised[1] = {0.0f, 1.0f, 2.0f, 0.0f, Rgba(0, 0, 0, 0.102f)};
    // 0 16px 24px -4px, 0 8px 12px -4px, 0 4px 6px -2px, all #0000000f
    p.shadowOverlay[0] = {0.0f, 16.0f, 24.0f, -4.0f, Rgba(0, 0, 0, 0.059f)};
    p.shadowOverlay[1] = {0.0f, 8.0f, 12.0f, -4.0f, Rgba(0, 0, 0, 0.059f)};
    p.shadowOverlay[2] = {0.0f, 4.0f, 6.0f, -2.0f, Rgba(0, 0, 0, 0.059f)};
    return p;
}

Palette MakeDark()
{
    Palette p = MakeDesignDark();
    // Not in the design: kept from the former page.
    p.kbdBg = Hex(0x303030);
    p.kbdBorder = Hex(0x505050);
    p.kbdBorderBottom = Hex(0x656565);
    p.kbdText = Hex(0xE6E6E6);
    p.kbdShadow = Rgba(255, 255, 255, 0.08f);
    p.overlayBg = Rgba(0, 0, 0, 0.55f);
    p.candBg = Hex(0x202020);
    p.candBorder = Hex(0x9B9B9B, static_cast<float>(0x2E) / 255.0f);
    p.candText = Hex(0xE9E8E8);
    p.candNum = Hex(0xE9E8E8, static_cast<float>(0x9D) / 255.0f);
    p.candHover = Hex(0x414141);
    p.candSelected = Hex(0x3E3E3E, static_cast<float>(0xB9) / 255.0f);
    p.closeHover = Hex(0xC42B1C);
    p.closeActive = Hex(0xA72216);
    DeriveLegacy(p);
    // 未选中单选框的圆圈：设计稿的 border-neutral（12% 白）在深色底上几乎看不见，单独加深。
    p.radioBorder = Rgba(255, 255, 255, 0.36f);
    return p;
}

Palette MakeLight()
{
    Palette p = MakeDesignLight();
    p.kbdBg = Hex(0xF5F5F5);
    p.kbdBorder = Hex(0xD1D1D1);
    p.kbdBorderBottom = Hex(0xBDBDBD);
    p.kbdText = Hex(0x242424);
    p.kbdShadow = Rgba(0, 0, 0, 0.06f);
    p.overlayBg = Rgba(0, 0, 0, 0.35f);
    p.candBg = Hex(0xFFFFFF);
    p.candBorder = Rgba(0, 0, 0, 0.12f);
    p.candText = Hex(0x1A1A1A);
    p.candNum = Rgba(26, 26, 26, 0.55f);
    p.candHover = Hex(0xECECEC);
    p.candSelected = Hex(0xE8E8E8);
    p.closeHover = Hex(0xC42B1C);
    p.closeActive = Hex(0xA72216);
    DeriveLegacy(p);
    return p;
}

bool g_light = false;

int HexDigit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}
} // namespace

D2D1_COLOR_F WithAlpha(D2D1_COLOR_F color, float alpha)
{
    color.a *= alpha;
    return color;
}

D2D1_COLOR_F Over(const D2D1_COLOR_F &top, const D2D1_COLOR_F &bottom)
{
    const float a = top.a;
    return {top.r * a + bottom.r * (1.0f - a), top.g * a + bottom.g * (1.0f - a), top.b * a + bottom.b * (1.0f - a),
            1.0f};
}

bool ParseCssColor(const std::string &text, D2D1_COLOR_F &color)
{
    std::string value = text;
    std::string lower = value;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    lower.erase(lower.begin(),
                std::find_if(lower.begin(), lower.end(), [](unsigned char c) { return !std::isspace(c); }));
    if (lower.rfind("rgb(", 0) == 0 || lower.rfind("rgba(", 0) == 0)
    {
        // rgb(r,g,b) / rgba(r,g,b,a)：外观页取色器写进配置的半透明颜色。
        const size_t open = lower.find('(');
        const size_t close = lower.rfind(')');
        if (close == std::string::npos || close < open)
            return false;
        std::string inner = lower.substr(open + 1, close - open - 1);
        std::replace_if(inner.begin(), inner.end(), [](char c) { return c == ',' || c == '/'; }, ' ');
        std::istringstream stream(inner);
        float r = 0.0f;
        float g = 0.0f;
        float b = 0.0f;
        if (!(stream >> r >> g >> b))
            return false;
        float a = 1.0f;
        std::string alpha;
        if (stream >> alpha)
        {
            const bool percent = !alpha.empty() && alpha.back() == '%';
            if (percent)
                alpha.pop_back();
            char *end = nullptr;
            a = std::strtof(alpha.c_str(), &end);
            if (end == alpha.c_str() || *end != '\0')
                return false;
            if (percent)
                a /= 100.0f;
        }
        auto channel = [](float v) { return std::clamp(v, 0.0f, 255.0f) / 255.0f; };
        color = {channel(r), channel(g), channel(b), std::clamp(a, 0.0f, 1.0f)};
        return true;
    }
    value.erase(std::remove_if(value.begin(), value.end(), [](unsigned char c) { return std::isspace(c) != 0; }),
                value.end());
    if (value.size() < 4 || value[0] != '#')
        return false;
    const std::string digits = value.substr(1);
    for (char c : digits)
    {
        if (HexDigit(c) < 0)
            return false;
    }
    auto pair = [&](size_t i) {
        return static_cast<float>(HexDigit(digits[i]) * 16 + HexDigit(digits[i + 1])) / 255.0f;
    };
    auto single = [&](size_t i) { return static_cast<float>(HexDigit(digits[i]) * 17) / 255.0f; };
    switch (digits.size())
    {
    case 3:
        color = {single(0), single(1), single(2), 1.0f};
        return true;
    case 4:
        color = {single(0), single(1), single(2), single(3)};
        return true;
    case 6:
        color = {pair(0), pair(2), pair(4), 1.0f};
        return true;
    case 8:
        color = {pair(0), pair(2), pair(4), pair(6)};
        return true;
    default:
        return false;
    }
}

std::string ToCssHex(const D2D1_COLOR_F &color)
{
    char buffer[8] = {};
    auto channel = [](float v) { return static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    std::snprintf(buffer, sizeof(buffer), "#%02x%02x%02x", channel(color.r), channel(color.g), channel(color.b));
    return buffer;
}

const Palette &DarkPalette()
{
    static const Palette palette = MakeDark();
    return palette;
}

const Palette &LightPalette()
{
    static const Palette palette = MakeLight();
    return palette;
}

const Palette &CurrentPalette()
{
    return g_light ? LightPalette() : DarkPalette();
}

void SetCurrentPalette(bool light)
{
    g_light = light;
}

bool IsFontInstalled(const std::wstring &family)
{
    static Microsoft::WRL::ComPtr<IDWriteFontCollection> collection = [] {
        Microsoft::WRL::ComPtr<IDWriteFactory> factory;
        Microsoft::WRL::ComPtr<IDWriteFontCollection> fonts;
        if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                          reinterpret_cast<IUnknown **>(factory.GetAddressOf()))))
        {
            factory->GetSystemFontCollection(fonts.GetAddressOf(), FALSE);
        }
        return fonts;
    }();
    if (!collection)
        return false;
    UINT32 index = 0;
    BOOL exists = FALSE;
    return SUCCEEDED(collection->FindFamilyName(family.c_str(), &index, &exists)) && exists;
}

const std::wstring &UiFontFamily()
{
    static const std::wstring family = [] {
        // --rs-font-family-body of the design reference.
        for (const wchar_t *candidate : {L"Noto Sans SC", L"PingFang SC", L"Microsoft YaHei UI", L"Microsoft YaHei",
                                         L"Segoe UI Variable", L"Segoe UI"})
        {
            if (IsFontInstalled(candidate))
                return std::wstring(candidate);
        }
        return std::wstring(L"Microsoft YaHei");
    }();
    return family;
}

const std::wstring &SystemFontFamily()
{
    static const std::wstring family = [] {
        NONCLIENTMETRICSW metrics{sizeof(metrics)};
        if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0) &&
            metrics.lfMessageFont.lfFaceName[0] != L'\0')
            return std::wstring(metrics.lfMessageFont.lfFaceName);
        return std::wstring(L"Segoe UI");
    }();
    return family;
}

namespace
{
float g_layoutScale = 1.0f;
} // namespace

void SetLayoutScale(float scale)
{
    g_layoutScale = scale > 0.0f ? scale : 1.0f;
}

float LayoutScale()
{
    return g_layoutScale;
}

float CssBorder(float cssPixels)
{
    if (cssPixels <= 0.0f)
        return 0.0f;
    const float device = cssPixels * g_layoutScale;
    // Widths under one device pixel still paint one; wider ones lose the fraction.
    return (device < 1.0f ? 1.0f : std::floor(device)) / g_layoutScale;
}

const std::wstring &IconFontFamily()
{
    static const std::wstring family =
        IsFontInstalled(L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
    return family;
}
} // namespace native_settings
