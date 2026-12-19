#pragma once

#include <d2d1.h>
#include <dwrite.h>
#include <string>

// Colors and type scale of the Direct2D settings window, taken from the design reference
// metasequoiaime/msime-design windows/settings-design-reference.html (Reshaped "slate" theme
// with the overrides at the end of that file). The `--rs-*` fields are the design's tokens
// resolved to sRGB; the older fields kept their names for the pages that read them and now
// point at those tokens.
namespace native_settings
{
constexpr D2D1_COLOR_F Hex(unsigned rgb, float alpha = 1.0f)
{
    return {static_cast<float>((rgb >> 16) & 0xFF) / 255.0f, static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
            static_cast<float>(rgb & 0xFF) / 255.0f, alpha};
}

constexpr D2D1_COLOR_F Rgba(int r, int g, int b, float alpha = 1.0f)
{
    return {static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f, static_cast<float>(b) / 255.0f, alpha};
}

D2D1_COLOR_F WithAlpha(D2D1_COLOR_F color, float alpha);
// `top` composited over an opaque `bottom`, i.e. what the page shows for a translucent
// color sitting on the window background.
D2D1_COLOR_F Over(const D2D1_COLOR_F &top, const D2D1_COLOR_F &bottom);
// CSS `#rrggbb` / `#rgb` / `#rrggbbaa`; false when the text is not a hex color.
bool ParseCssColor(const std::string &text, D2D1_COLOR_F &color);
std::string ToCssHex(const D2D1_COLOR_F &color);

// One CSS `box-shadow` layer: offsets, blur and spread in DIPs, then its color.
struct CssShadow
{
    float x;
    float y;
    float blur;
    float spread;
    D2D1_COLOR_F color;
};

struct Palette
{
    bool light = false;

    // Design tokens (--rs-color-*).
    D2D1_COLOR_F fgNeutral;            // foreground-neutral
    D2D1_COLOR_F fgNeutralFaded;       // foreground-neutral-faded
    D2D1_COLOR_F fgDisabled;           // foreground-disabled
    D2D1_COLOR_F fgPrimary;            // foreground-primary
    D2D1_COLOR_F fgCritical;           // foreground-critical
    D2D1_COLOR_F fgPositive;           // foreground-positive
    D2D1_COLOR_F fgWarning;            // foreground-warning
    D2D1_COLOR_F bgPage;               // background-page
    D2D1_COLOR_F bgPageFaded;          // background-page-faded, the window
    D2D1_COLOR_F bgElevationBase;      // background-elevation-base, cards and fields
    D2D1_COLOR_F bgElevationRaised;    // background-elevation-raised
    D2D1_COLOR_F bgElevationOverlay;   // background-elevation-overlay, menus and tooltips
    D2D1_COLOR_F bgNeutral;            // background-neutral
    D2D1_COLOR_F bgNeutralFaded;       // background-neutral-faded
    D2D1_COLOR_F bgNeutralHighlighted; // background-neutral-highlighted
    D2D1_COLOR_F bgDisabled;           // background-disabled
    D2D1_COLOR_F bgDisabledFaded;      // background-disabled-faded
    D2D1_COLOR_F bgPrimary;            // background-primary
    D2D1_COLOR_F bgPrimaryFaded;       // background-primary-faded
    D2D1_COLOR_F bgPrimaryHighlighted; // background-primary-highlighted
    D2D1_COLOR_F bgCritical;           // background-critical
    D2D1_COLOR_F bgCriticalFaded;      // background-critical-faded
    D2D1_COLOR_F bgCriticalHighlighted;
    D2D1_COLOR_F bgPositive;
    D2D1_COLOR_F bgPositiveFaded;
    D2D1_COLOR_F bgWarning;
    D2D1_COLOR_F bgWarningFaded;
    D2D1_COLOR_F borderNeutral;       // border-neutral
    D2D1_COLOR_F borderNeutralFaded;  // border-neutral-faded
    D2D1_COLOR_F borderDivider;       // border-neutral-faded at 55%, the dividers
    D2D1_COLOR_F borderDisabled;      // border-disabled
    D2D1_COLOR_F borderPrimary;       // border-primary
    D2D1_COLOR_F borderPrimaryFaded;  // border-primary-faded
    D2D1_COLOR_F borderCritical;      // border-critical
    D2D1_COLOR_F borderCriticalFaded; // border-critical-faded
    D2D1_COLOR_F borderPositiveFaded; // border-positive-faded
    D2D1_COLOR_F borderWarningFaded;  // border-warning-faded
    D2D1_COLOR_F onPrimary;           // on-background-primary

    // --rs-shadow-outline (cards, fields), --rs-shadow-raised (switch thumb),
    // --rs-shadow-overlay (menus, the window).
    CssShadow shadowOutline[2] = {};
    CssShadow shadowRaised[2] = {};
    CssShadow shadowOverlay[3] = {};

    D2D1_COLOR_F accent;                // --accent-color
    D2D1_COLOR_F accentStrong;          // --accent-strong
    D2D1_COLOR_F accentSoft;            // --accent-soft
    D2D1_COLOR_F accentSoftBorder;      // --accent-soft-border
    D2D1_COLOR_F chromeBg;              // --chrome-bg, the window background
    D2D1_COLOR_F sidebarHover;          // --sidebar-hover
    D2D1_COLOR_F itemActiveHover;       // --item-active-hover
    D2D1_COLOR_F text;                  // --text-color
    D2D1_COLOR_F textSecondary;         // --text-secondary
    D2D1_COLOR_F textMuted;             // --text-muted
    D2D1_COLOR_F textSubtle;            // --text-subtle
    D2D1_COLOR_F sidebarItem;           // --sidebar-item-color
    D2D1_COLOR_F border;                // --border-color
    D2D1_COLOR_F borderStrong;          // --border-strong
    D2D1_COLOR_F cardBg;                // --card-bg (translucent in the dark theme)
    D2D1_COLOR_F cardBgSolid;           // --card-bg-solid
    D2D1_COLOR_F surfaceRaised;         // --surface-raised
    D2D1_COLOR_F surfaceSunken;         // --surface-sunken
    D2D1_COLOR_F surfaceSubtle;         // --surface-subtle
    D2D1_COLOR_F dropdownBg;            // --dropdown-bg
    D2D1_COLOR_F dropdownMenuBg;        // --dropdown-menu-bg
    D2D1_COLOR_F dropdownMenuBorder;    // --dropdown-menu-border
    D2D1_COLOR_F dropdownMenuHighlight; // inset 1px of --dropdown-menu-shadow
    D2D1_COLOR_F dropdownItem;          // --dropdown-item-color
    D2D1_COLOR_F dropdownItemHover;     // --dropdown-item-hover-bg
    D2D1_COLOR_F controlBg;             // --control-bg
    D2D1_COLOR_F controlBorder;         // --control-border
    D2D1_COLOR_F buttonSecondaryBg;     // --button-secondary-bg
    D2D1_COLOR_F buttonSecondaryHover;  // --button-secondary-hover
    D2D1_COLOR_F buttonSecondaryText;   // --button-secondary-text
    D2D1_COLOR_F kbdBg;                 // --kbd-bg
    D2D1_COLOR_F kbdBorder;             // --kbd-border
    D2D1_COLOR_F kbdBorderBottom;       // --kbd-border-bottom
    D2D1_COLOR_F kbdText;               // --kbd-text
    D2D1_COLOR_F kbdShadow;             // --kbd-shadow
    D2D1_COLOR_F tableHeaderBg;         // --table-header-bg
    D2D1_COLOR_F tableBorder;           // --table-border
    D2D1_COLOR_F dangerText;            // --danger-text
    D2D1_COLOR_F dangerHover;           // --danger-hover
    D2D1_COLOR_F divider;               // --divider-color
    D2D1_COLOR_F titlebarBtnHover;      // --titlebar-btn-hover
    D2D1_COLOR_F titlebarBtnActive;     // --titlebar-btn-active
    D2D1_COLOR_F tooltipBg;             // --tooltip-bg
    D2D1_COLOR_F tooltipBorder;         // --tooltip-border
    D2D1_COLOR_F tooltipText;           // --tooltip-color
    D2D1_COLOR_F toggleOff;             // --toggle-off-bg
    D2D1_COLOR_F toggleOn;              // .ftb-toggle-btn.active
    D2D1_COLOR_F skinPreviewStageBg;    // --skin-preview-stage-bg
    D2D1_COLOR_F overlayBg;             // --overlay-bg
    D2D1_COLOR_F toastBg;               // --toast-bg
    D2D1_COLOR_F toastBorder;           // --toast-border
    D2D1_COLOR_F toastText;             // --toast-text
    D2D1_COLOR_F candBg;                // --cand-bg
    D2D1_COLOR_F candBorder;            // --cand-border
    D2D1_COLOR_F candText;              // --cand-text
    D2D1_COLOR_F candNum;               // --cand-num
    D2D1_COLOR_F candHover;             // --cand-hover
    D2D1_COLOR_F candSelected;          // --cand-selected
    D2D1_COLOR_F scrollbarThumb;        // --scrollbar-thumb
    D2D1_COLOR_F scrollbarThumbHover;   // --scrollbar-thumb-hover
    D2D1_COLOR_F checkboxBorder;        // .check-option input border
    D2D1_COLOR_F checkboxBorderHover;   // .check-option input:hover border
    D2D1_COLOR_F checkboxChecked;       // .check-option input:checked
    D2D1_COLOR_F radioBorder;           // .radio-option input border
    D2D1_COLOR_F closeHover;            // .window-button.close:hover
    D2D1_COLOR_F closeActive;           // .window-button.close:active

    // --card-shadow as gaussian passes (sigma = blur / 2).
    struct Shadow
    {
        float sigma;
        float alpha;
        float offsetY;
    };
    Shadow cardShadow[2] = {};
    int cardShadowCount = 0;
    Shadow menuShadow[2] = {}; // --dropdown-menu-shadow (outer parts)
};

const Palette &DarkPalette();
const Palette &LightPalette();
const Palette &CurrentPalette();
void SetCurrentPalette(bool light);

// Body text family: the first installed of the design's `font-family` stack
// ("Noto Sans SC", "PingFang SC", "Microsoft YaHei UI", "Microsoft YaHei", "Segoe UI Variable", "Segoe UI").
const std::wstring &UiFontFamily();
// `system-ui`: what form controls (<button>, <input>, <select>) render in unless the page
// sets `font: inherit`; the system message font ("Microsoft YaHei UI" on Chinese Windows).
const std::wstring &SystemFontFamily();
// Windows caption glyphs (Segoe Fluent Icons, or Segoe MDL2 Assets on Windows 10).
const std::wstring &IconFontFamily();
bool IsFontInstalled(const std::wstring &family);

// Device pixels per DIP of the window being laid out. The browser rounds border widths
// to whole device pixels before layout (1px at 150% becomes 1 device pixel), so boxes
// with borders come out slightly smaller than their CSS size; CssBorder reproduces that.
void SetLayoutScale(float scale);
float LayoutScale();
float CssBorder(float cssPixels = 1.0f);

// The design renders its page at `zoom: 1.1` (everything but the title bar). The window gets
// the same effect by laying out at 1.1x its monitor's DPI, so every size below is the
// design's CSS value; the title bar divides its own sizes by this to stay unzoomed.
constexpr float kPageZoom = 1.1f;

// Type scale ([data-rs-theme] overrides of the design reference).
constexpr float kFontPageTitle = 17.0f;    // featured-5, line-height 24px
constexpr float kFontSectionTitle = 13.0f; // body-1 bold, line-height 19px
constexpr float kFontBody = 12.5f;         // body-2, line-height 18px
constexpr float kFontCaption = 11.5f;      // caption-1, line-height 17px
constexpr float kFontDefault = 13.0f;      // body-1
constexpr float kLineHeightPageTitle = 24.0f / 17.0f;
constexpr float kLineHeightSectionTitle = 19.0f / 13.0f;
constexpr float kLineHeightBody = 18.0f / 12.5f;
constexpr float kLineHeightCaption = 17.0f / 11.5f;

// --rs-font-weight-* of the design (Noto Sans SC is a variable font, so these are exact).
constexpr DWRITE_FONT_WEIGHT kWeightRegular = static_cast<DWRITE_FONT_WEIGHT>(350);
constexpr DWRITE_FONT_WEIGHT kWeightMedium = static_cast<DWRITE_FONT_WEIGHT>(450);
constexpr DWRITE_FONT_WEIGHT kWeightBold = static_cast<DWRITE_FONT_WEIGHT>(550);
// A literal CSS `font-weight: 500` (the sidebar title and group headings), which the
// design does not remap; DesignWeight() leaves any non-standard weight alone.
constexpr DWRITE_FONT_WEIGHT kWeightCss500 = static_cast<DWRITE_FONT_WEIGHT>(501);
// Standard DirectWrite weights as the design renders them (400 -> 350, 500 -> 450, 600/700 -> 550).
DWRITE_FONT_WEIGHT DesignWeight(DWRITE_FONT_WEIGHT weight);
} // namespace native_settings
