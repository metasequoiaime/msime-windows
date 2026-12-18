#include "settings/native/native_settings_pill.h"

#include "settings/native/native_settings_theme.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Layout.h"

#include <algorithm>

namespace native_settings
{
namespace
{
// Reshaped Badge, rounded, variant faded, size medium: 25px tall, 8px padding, the
// caption-1 medium label, a 1px inset ring in the faded border color.
constexpr float kPaddingX = 8.0f;
constexpr float kHeight = 25.0f;

struct BadgeColors
{
    D2D1_COLOR_F fill;
    D2D1_COLOR_F ring;
    D2D1_COLOR_F text;
};

// 与 StatusText 的三档语义一致：成功是 positive，失败是 critical，其余（待保存、未启用）是 warning。
BadgeColors ColorsFor(const std::string &kind, const Palette &p)
{
    if (kind == "success")
        return {p.bgPositiveFaded, p.borderPositiveFaded, p.fgPositive};
    if (kind == "error")
        return {p.bgCriticalFaded, p.borderCriticalFaded, p.fgCritical};
    return {p.bgWarningFaded, p.borderWarningFaded, p.fgWarning};
}
} // namespace

StatusPill::StatusPill(std::wstring text, std::string kind) : text_(std::move(text)), kind_(std::move(kind))
{
    TextStyle style;
    style.size = kFontCaption;
    style.lineHeight = kLineHeightCaption;
    style.weight = kWeightMedium;
    layout_.Set(text_, style);
}

void StatusPill::Set(std::wstring text, std::string kind)
{
    text_ = std::move(text);
    kind_ = std::move(kind);
    layout_.SetText(text_);
    InvalidateMeasure();
    InvalidateVisual();
}

void StatusPill::Clear()
{
    Set({}, "pending");
}

SizeF StatusPill::Measure(const SizeF &availableSize)
{
    if (text_.empty())
    {
        measuredWidth_ = 0.0f;
        return {0.0f, 0.0f};
    }
    const SizeF text = layout_.Measure(availableSize.width);
    measuredWidth_ = std::min(kPaddingX * 2.0f + text.width, availableSize.width);
    return {measuredWidth_, kHeight};
}

void StatusPill::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void StatusPill::Render(msimeui::DeviceResources &dr)
{
    if (text_.empty() || bounds_.width <= 0.0f)
        return;
    const BadgeColors colors = ColorsFor(kind_, CurrentPalette());
    const float radius = bounds_.height * 0.5f;
    FillRounded(dr, bounds_, radius, colors.fill);
    StrokeRounded(dr, bounds_, radius, colors.ring, 1.0f);
    const float textLeft = bounds_.x + kPaddingX;
    const float width = std::max(bounds_.x + bounds_.width - kPaddingX - textLeft, 0.0f);
    layout_.Draw(dr, {textLeft, bounds_.y + (bounds_.height - LineHeight(layout_.Style())) * 0.5f}, colors.text, width);
}
} // namespace native_settings
