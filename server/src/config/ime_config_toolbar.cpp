// 悬浮工具栏与光标状态角标配置：显隐、按钮项、缩放与字号、上次拖到的位置，以及角标的开关、聚焦时显示和位置。
#include "config/bool_config_items.h"
#include "window/caret_state_indicator_policy.h"
#include "config/ime_config_internal.h"
#include <cmath>
#include <string>

using namespace ime_config_detail;

bool GetConfiguredFloatingToolbarEnabled()
{
    return GetConfiguredBool(BoolConfig::FloatingToolbar);
}

bool SetConfiguredFloatingToolbarEnabled(bool enabled)
{
    return SetConfiguredBool(BoolConfig::FloatingToolbar, enabled);
}

bool GetConfiguredCaretStateIndicatorEnabled()
{
    return GetConfiguredBool(BoolConfig::CaretStateIndicator);
}

bool GetConfiguredCaretStateIndicatorOnFocus()
{
    return GetConfiguredBool(BoolConfig::CaretStateIndicatorOnFocus);
}

std::string GetConfiguredCaretStateIndicatorPosition()
{
    return CurrentImeSettings()->caret_state_indicator_position;
}

bool SetConfiguredCaretStateIndicatorPosition(const std::string &position)
{
    if (!FanyImeUi::IsValidCaretStatePosition(position))
        return false;
    return StoreSetting("general", "caret_state_indicator_position", EscapeTomlBasicString(position),
                        &ImeSettings::caret_state_indicator_position, position);
}

FloatingToolbarItemsConfig GetConfiguredFloatingToolbarItems()
{
    return CurrentImeSettings()->floating_toolbar_items;
}

bool SetConfiguredFloatingToolbarItemEnabled(const std::string &item, bool enabled)
{
    bool FloatingToolbarItemsConfig::*target = nullptr;
    if (item == "fullwidth")
        target = &FloatingToolbarItemsConfig::fullwidth;
    else if (item == "punctuation")
        target = &FloatingToolbarItemsConfig::punctuation;
    else if (item == "character_set")
        target = &FloatingToolbarItemsConfig::character_set;
    else if (item == "emoji")
        target = &FloatingToolbarItemsConfig::emoji;
    else if (item == "screen_keyboard")
        target = &FloatingToolbarItemsConfig::screen_keyboard;
    else if (item == "handwriting")
        target = &FloatingToolbarItemsConfig::handwriting;
    else if (item == "settings")
        target = &FloatingToolbarItemsConfig::settings;
    else
        return false;

    return EditImeSettings([&](ImeSettings &settings) {
        if (!WriteConfiguredValue("general", "floating_toolbar_" + item, enabled ? "true" : "false"))
            return false;
        settings.floating_toolbar_items.*target = enabled;
        return true;
    });
}

namespace
{
double SnapFloatingToolbarScale(double scale)
{
    static const double kAllowed[] = {0.75, 1.0, 1.25, 1.5};
    double best = 1.0;
    double bestDelta = std::abs(scale - best);
    for (double candidate : kAllowed)
    {
        const double delta = std::abs(scale - candidate);
        if (delta < bestDelta)
        {
            best = candidate;
            bestDelta = delta;
        }
    }
    return best;
}

std::string FormatFloatingToolbarScale(double scale)
{
    if (std::abs(scale - 0.75) < 0.001)
        return "0.75";
    if (std::abs(scale - 1.25) < 0.001)
        return "1.25";
    if (std::abs(scale - 1.5) < 0.001)
        return "1.5";
    return "1.0";
}
} // namespace

double GetConfiguredFloatingToolbarScale()
{
    return CurrentImeSettings()->floating_toolbar_scale;
}

bool SetConfiguredFloatingToolbarScale(double scale)
{
    if (scale < kFloatingToolbarScaleMin || scale > kFloatingToolbarScaleMax)
        return false;
    scale = SnapFloatingToolbarScale(scale);
    return StoreSetting("general", "floating_toolbar_scale", FormatFloatingToolbarScale(scale),
                        &ImeSettings::floating_toolbar_scale, scale);
}

int GetConfiguredFloatingToolbarFontSize()
{
    return CurrentImeSettings()->floating_toolbar_font_size;
}

bool SetConfiguredFloatingToolbarFontSize(int font_size)
{
    if (font_size < kFloatingToolbarFontSizeMin || font_size > kFloatingToolbarFontSizeMax)
        return false;
    return StoreSetting("general", "floating_toolbar_font_size", std::to_string(font_size),
                        &ImeSettings::floating_toolbar_font_size, font_size);
}

bool GetConfiguredFloatingToolbarAutoHide()
{
    return GetConfiguredBool(BoolConfig::FloatingToolbarAutoHide);
}

bool GetConfiguredFloatingToolbarEdgeHide()
{
    return GetConfiguredBool(BoolConfig::FloatingToolbarEdgeHide);
}

int GetConfiguredFloatingToolbarAutoHideDelay()
{
    return CurrentImeSettings()->floating_toolbar_auto_hide_delay;
}

bool SetConfiguredFloatingToolbarAutoHideDelay(int seconds)
{
    if (seconds < kFloatingToolbarAutoHideDelayMin || seconds > kFloatingToolbarAutoHideDelayMax)
        return false;
    return StoreSetting("general", "floating_toolbar_auto_hide_delay", std::to_string(seconds),
                        &ImeSettings::floating_toolbar_auto_hide_delay, seconds);
}

bool GetConfiguredFloatingToolbarShadow()
{
    return GetConfiguredBool(BoolConfig::FloatingToolbarShadow);
}

bool GetConfiguredFloatingToolbarPosition(int &x, int &y)
{
    const auto settings = CurrentImeSettings();
    if (!settings->floating_toolbar_position_valid)
        return false;
    x = settings->floating_toolbar_position_x;
    y = settings->floating_toolbar_position_y;
    return true;
}

bool SetConfiguredFloatingToolbarPosition(int x, int y)
{
    // A drag that ends where it started (or a click on the handle) needs no write.
    const auto current = CurrentImeSettings();
    if (current->floating_toolbar_position_valid && current->floating_toolbar_position_x == x &&
        current->floating_toolbar_position_y == y)
        return true;
    return EditImeSettings([&](ImeSettings &settings) {
        if (!WriteConfiguredValue("general", "floating_toolbar_position",
                                  "[" + std::to_string(x) + ", " + std::to_string(y) + "]"))
            return false;
        settings.floating_toolbar_position_valid = true;
        settings.floating_toolbar_position_x = x;
        settings.floating_toolbar_position_y = y;
        return true;
    });
}
