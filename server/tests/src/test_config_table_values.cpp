#include "config/bool_config_items.h"
#include "config/value_config_items.h"
#include "tests/includes/test_config_fixture.h"
#include "tests/includes/test_framework.h"

#include <string>
#include <string_view>

namespace
{
using test::Check;

std::string Line(std::string_view section, std::string_view key, const std::string &literal)
{
    return "[" + std::string(section) + "]\n" + std::string(key) + " = " + literal + "\n";
}

std::string Name(std::string_view section, std::string_view key)
{
    return std::string(section) + "." + std::string(key);
}

std::string_view OtherChoice(const ChoiceConfigItem &item)
{
    return item.choices.others.front();
}
} // namespace

TEST_CASE(every_table_switch_reads_one_and_zero_as_on_and_off)
{
    const test::IsolatedConfig config(L"table-bool-numbers");
    for (const BoolConfigItem &item : kBoolConfigItems)
    {
        config.Load(Line(item.section, item.key, "1"));
        Check(GetConfiguredBool(item.id), Name(item.section, item.key) + " = 1 reads as off");
        config.Load(Line(item.section, item.key, "0"));
        Check(!GetConfiguredBool(item.id), Name(item.section, item.key) + " = 0 reads as on");
    }
}

TEST_CASE(every_table_choice_falls_back_from_a_value_it_does_not_allow)
{
    const test::IsolatedConfig config(L"table-choice-fallback");
    for (const ChoiceConfigItem &item : kChoiceConfigItems)
    {
        const std::string other(OtherChoice(item));
        config.Load(Line(item.section, item.key, "\"" + other + "\""));
        Check(GetConfiguredChoice(item.id) == other, Name(item.section, item.key) + " does not read " + other);
        config.Load(Line(item.section, item.key, "\"not-a-choice-at-all\""));
        Check(GetConfiguredChoice(item.id) == item.choices.fallback,
              Name(item.section, item.key) + " keeps a value it does not allow");
    }
}
