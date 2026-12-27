#pragma once

#include <cmath>

namespace FanyImeUi
{
constexpr int kFloatingToolbarMandatoryWidthDip = 59;
constexpr int kFloatingToolbarOptionalButtonWidthDip = 30;
constexpr double kFloatingToolbarHeightDip = 35.0;
constexpr double kFloatingToolbarDesignFontSize = 24.0;

inline int FloatingToolbarDesignDip(double design_dip, double user_scale, int font_size)
{
    return static_cast<int>(std::lround(design_dip * user_scale * (font_size / kFloatingToolbarDesignFontSize)));
}

inline int FloatingToolbarDesignWidthDip(int optional_buttons, double user_scale, int font_size)
{
    const int width = kFloatingToolbarMandatoryWidthDip + optional_buttons * kFloatingToolbarOptionalButtonWidthDip;
    return FloatingToolbarDesignDip(width, user_scale, font_size);
}

inline int FloatingToolbarDesignHeightDip(double user_scale, int font_size)
{
    return FloatingToolbarDesignDip(kFloatingToolbarHeightDip, user_scale, font_size);
}
} // namespace FanyImeUi
