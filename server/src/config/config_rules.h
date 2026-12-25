#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace config_rules
{
struct PagingKeys
{
    bool minus_equal;
    bool comma_period;
    bool tab;
};

struct LanguageSwitchKeys
{
    bool shift;
    bool ctrl_alt_space;
};

struct DirectHelpcodeKeys
{
    bool slash;
    bool uppercase;
};

struct EnumerationCommaKeys
{
    bool backslash;
    bool slash;
};

struct HelpcodeTriggerRequest
{
    bool end_side = false;
    bool enabled = false;
    bool current = false;
    bool other = false;
    int end_trigger_count = 0;
};

struct HelpcodeTriggerChange
{
    bool release_other;
};

inline PagingKeys PagingKeysFromOldMode(const std::optional<std::string> &mode)
{
    return {!mode || *mode == "-/=", mode && *mode == ",/.", mode && *mode == "Shift+Tab/Tab"};
}

inline LanguageSwitchKeys SwitchLanguageKeysFromOldList(const std::optional<std::vector<std::string>> &list)
{
    if (!list)
        return {true, true};
    LanguageSwitchKeys keys{false, false};
    for (const std::string &name : *list)
    {
        if (name == "Shift")
            keys.shift = true;
        else if (name == "Ctrl+Alt+Space" || name == "Ctrl+Space")
            keys.ctrl_alt_space = true;
    }
    return keys;
}

inline DirectHelpcodeKeys DirectHelpcodeKeysAsLoaded(DirectHelpcodeKeys keys)
{
    if (!keys.slash && !keys.uppercase)
        keys.slash = true;
    return keys;
}

inline EnumerationCommaKeys EnumerationCommaKeysAsLoaded(EnumerationCommaKeys keys)
{
    if (!keys.backslash && !keys.slash)
        return {true, true};
    return keys;
}

inline bool HelpcodeModesConflict(bool mid_sentence, bool direct)
{
    return mid_sentence && direct;
}

inline bool MidSentenceHelpcodeAsLoaded(bool mid_sentence, bool direct)
{
    return mid_sentence && !HelpcodeModesConflict(mid_sentence, direct);
}

inline bool KeepsOneKey(bool enabled, bool other_enabled)
{
    return enabled || other_enabled;
}

inline bool WordToCharacterBesidePaging(bool word_enabled, std::string_view word_keys, bool paging_enabled,
                                        std::string_view paging_keys)
{
    return word_enabled && !(paging_enabled && word_keys == paging_keys);
}

inline bool PagingBesideWordToCharacter(bool paging_enabled, std::string_view paging_keys, bool word_enabled,
                                        std::string_view word_keys)
{
    return paging_enabled && !(word_enabled && word_keys == paging_keys);
}

inline std::optional<HelpcodeTriggerChange> PlanHelpcodeTriggerChange(const HelpcodeTriggerRequest &request)
{
    if (!request.enabled && request.end_side && request.current && request.end_trigger_count == 1)
        return std::nullopt;
    return HelpcodeTriggerChange{request.enabled && request.other};
}
} // namespace config_rules
