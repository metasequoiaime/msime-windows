#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

struct ChoiceSet
{
    std::string_view fallback;
    std::array<std::string_view, 6> others{};

    constexpr std::optional<std::size_t> SlotOf(std::string_view value) const
    {
        if (value == fallback)
            return 0;
        for (std::size_t i = 0; i < others.size(); ++i)
        {
            if (!others[i].empty() && value == others[i])
                return i + 1;
        }
        return std::nullopt;
    }
};

struct ChoiceFallback
{
    std::string_view fallback;

    template <std::size_t... Lengths> constexpr ChoiceSet Or(const char (&...values)[Lengths]) const
    {
        static_assert(((Lengths > 1) && ...), "an empty string cannot be a choice");
        return ChoiceSet{fallback, {std::string_view(values)...}};
    }

    constexpr operator ChoiceSet() const
    {
        return ChoiceSet{fallback};
    }
};

constexpr ChoiceFallback DefaultsTo(std::string_view fallback)
{
    return ChoiceFallback{fallback};
}

inline constexpr ChoiceSet kSurfaceTheme = DefaultsTo("follow").Or("light", "dark");

enum class ChoiceConfig : std::size_t
{
    CandidateWindowLayout,
    CandidateWindowPreeditStyle,
    SettingsWindowLinger,
    ThemeSettings,
    ThemeCand,
    ThemeFtb,
    ThemeMenu,
    ThemeEmoji,
    ThemeScreenKeyboard,
    ThemeHandwriting,
    ThemeVoice,
    ImeModeScope,
    WubiZMode,
    HandwritingSelectAction,
    Count
};

struct ChoiceConfigItem
{
    ChoiceConfig id;
    std::string_view section;
    std::string_view key;
    ChoiceSet choices;
};

inline constexpr std::array<ChoiceConfigItem, static_cast<std::size_t>(ChoiceConfig::Count)> kChoiceConfigItems = {{
    {ChoiceConfig::CandidateWindowLayout, "appearance", "candidate_window_layout",
     DefaultsTo("vertical").Or("horizontal")},
    {ChoiceConfig::CandidateWindowPreeditStyle, "appearance", "candidate_window_preedit_style",
     DefaultsTo("pinyin").Or("empty")},
    {ChoiceConfig::SettingsWindowLinger, "appearance", "settings_window_linger",
     DefaultsTo("off").Or("1m", "5m", "10m", "30m", "60m", "forever")},
    {ChoiceConfig::ThemeSettings, "appearance", "theme_settings", kSurfaceTheme},
    {ChoiceConfig::ThemeCand, "appearance", "theme_cand", kSurfaceTheme},
    {ChoiceConfig::ThemeFtb, "appearance", "theme_ftb", kSurfaceTheme},
    {ChoiceConfig::ThemeMenu, "appearance", "theme_menu", kSurfaceTheme},
    {ChoiceConfig::ThemeEmoji, "appearance", "theme_emoji", kSurfaceTheme},
    {ChoiceConfig::ThemeScreenKeyboard, "appearance", "theme_screen_keyboard", kSurfaceTheme},
    {ChoiceConfig::ThemeHandwriting, "appearance", "theme_handwriting", kSurfaceTheme},
    {ChoiceConfig::ThemeVoice, "appearance", "theme_voice", kSurfaceTheme},
    {ChoiceConfig::ImeModeScope, "input", "ime_mode_scope", DefaultsTo("app").Or("global")},
    {ChoiceConfig::WubiZMode, "input", "wubi_z_mode", DefaultsTo("off").Or("wildcard")},
    {ChoiceConfig::HandwritingSelectAction, "handwriting", "select_action", DefaultsTo("commit").Or("copy")},
}};

namespace value_config_detail
{
constexpr bool RowsAreInOrderAndUnique()
{
    for (std::size_t i = 0; i < kChoiceConfigItems.size(); ++i)
    {
        if (static_cast<std::size_t>(kChoiceConfigItems[i].id) != i)
            return false;
        for (std::size_t j = i + 1; j < kChoiceConfigItems.size(); ++j)
        {
            if (kChoiceConfigItems[i].section == kChoiceConfigItems[j].section &&
                kChoiceConfigItems[i].key == kChoiceConfigItems[j].key)
                return false;
        }
    }
    return true;
}
} // namespace value_config_detail

static_assert(
    value_config_detail::RowsAreInOrderAndUnique(),
    "value_config_items.h: kChoiceConfigItems rows must follow ChoiceConfig and have distinct section and key");

const std::string &GetConfiguredChoice(ChoiceConfig id);
bool SetConfiguredChoice(ChoiceConfig id, const std::string &value);
const ChoiceConfigItem *FindChoiceConfigItem(std::string_view path);
