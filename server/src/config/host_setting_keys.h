#pragma once

#include "engine/contracts/host_settings.h"

#include <cstdint>
#include <string_view>

namespace HostSettingKeys
{
namespace Field = FanyImeHostSettings::Field;

enum class Spelling
{
    Flag,
    FlagThatSendsTextOut,
    Word,
};

struct ConfigKey
{
    std::uint32_t field;
    std::string_view section;
    std::string_view key;
    Spelling spelling;
};

inline constexpr ConfigKey ConfigKeys[] = {{Field::DefaultEnglish, "input", "default_ime_mode", Spelling::Word},
                                           {Field::PunctuationLock, "input", "punctuation_lock", Spelling::Word},
#define FANY_IME_CONFIG_KEY(Name, member, wire, section, key, factory, spelling)                                       \
    {Field::Name, section, key, Spelling::spelling},
                                           FANY_IME_HOST_SWITCHES(FANY_IME_CONFIG_KEY)
#undef FANY_IME_CONFIG_KEY
};

constexpr std::uint32_t ConfigKeyFields()
{
    std::uint32_t fields = 0;
    for (const ConfigKey &entry : ConfigKeys)
        fields |= entry.field;
    return fields;
}

static_assert(ConfigKeyFields() == (Field::All & ~(Field::JapaneseMode | Field::Chord0 | Field::Chord1 | Field::Chord2 |
                                                   Field::VimModeApps)),
              "every switch and word field that accepts old spellings names its configuration key");
} // namespace HostSettingKeys
