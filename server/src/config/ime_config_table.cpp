#include "config/bool_config_items.h"

#include "config/ime_config_internal.h"
#include "config/value_config_items.h"

#include <string>
#include <tuple>
#include <utility>

namespace
{
constexpr std::size_t kChoiceSlotCount = 1 + std::tuple_size_v<decltype(ChoiceSet::others)>;
using ChoiceTexts = std::array<std::array<std::string, kChoiceSlotCount>, kChoiceConfigItems.size()>;

ChoiceTexts BuildChoiceTexts()
{
    ChoiceTexts texts;
    for (std::size_t row = 0; row < texts.size(); ++row)
    {
        const ChoiceSet &choices = kChoiceConfigItems[row].choices;
        texts[row][0] = choices.fallback;
        for (std::size_t i = 0; i < choices.others.size(); ++i)
            texts[row][i + 1] = choices.others[i];
    }
    return texts;
}

template <typename Items> auto FindRow(const Items &items, std::string_view path) -> const typename Items::value_type *
{
    const std::size_t dot = path.find('.');
    if (dot == std::string_view::npos)
        return nullptr;
    for (const auto &item : items)
    {
        if (item.section == path.substr(0, dot) && item.key == path.substr(dot + 1))
            return &item;
    }
    return nullptr;
}
} // namespace

namespace ime_config_detail
{
void LoadBoolConfigItems(const toml::table &tbl, ImeSettings &settings)
{
    for (const BoolConfigItem &item : kBoolConfigItems)
        settings.bool_values[static_cast<std::size_t>(item.id)] = tbl[item.section][item.key].value_or(item.fallback);
}

void LoadChoiceConfigItems(const toml::table &tbl, ImeSettings &settings)
{
    for (const ChoiceConfigItem &item : kChoiceConfigItems)
    {
        const std::string_view value = tbl[item.section][item.key].value_or(item.choices.fallback);
        settings.choice_slots[static_cast<std::size_t>(item.id)] = item.choices.SlotOf(value).value_or(0);
    }
}
} // namespace ime_config_detail

bool GetConfiguredBool(BoolConfig id)
{
    return ime_config_detail::CurrentImeSettings()->bool_values[static_cast<std::size_t>(id)];
}

bool SetConfiguredBool(BoolConfig id, bool enabled)
{
    const BoolConfigItem &item = kBoolConfigItems[static_cast<std::size_t>(id)];
    return ime_config_detail::EditImeSettings([&](ime_config_detail::ImeSettings &settings) {
        if (!ime_config_detail::WriteConfiguredValue(std::string(item.section), std::string(item.key),
                                                     enabled ? "true" : "false"))
            return false;
        settings.bool_values[static_cast<std::size_t>(id)] = enabled;
        return true;
    });
}

const BoolConfigItem *FindBoolConfigItem(std::string_view path)
{
    return FindRow(kBoolConfigItems, path);
}

const std::string &GetConfiguredChoice(ChoiceConfig id)
{
    static const ChoiceTexts texts = BuildChoiceTexts();
    const std::size_t row = static_cast<std::size_t>(id);
    return texts[row][ime_config_detail::CurrentImeSettings()->choice_slots[row]];
}

bool SetConfiguredChoice(ChoiceConfig id, const std::string &value)
{
    const ChoiceConfigItem &item = kChoiceConfigItems[static_cast<std::size_t>(id)];
    const std::optional<std::size_t> slot = item.choices.SlotOf(value);
    return slot && ime_config_detail::EditImeSettings([&](ime_config_detail::ImeSettings &settings) {
               if (!ime_config_detail::WriteConfiguredValue(std::string(item.section), std::string(item.key),
                                                            ime_config_detail::EscapeTomlBasicString(value)))
                   return false;
               settings.choice_slots[static_cast<std::size_t>(id)] = *slot;
               return true;
           });
}

const ChoiceConfigItem *FindChoiceConfigItem(std::string_view path)
{
    return FindRow(kChoiceConfigItems, path);
}
