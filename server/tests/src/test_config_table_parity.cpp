#include "config/bool_config_items.h"
#include "config/value_config_items.h"
#include "tests/includes/test_config_fixture.h"
#include "tests/includes/test_framework.h"

#include <toml++/toml.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>

namespace
{
const std::set<std::string> kShippedDiffersFromFallback = {
    "appearance.candidate_window_layout", "general.cn_en_mixed_input",
    "general.symbol_mixed_input",         "helpcode.show_qp_helpcode_in_candidate_window",
    "utility.date_time_candidates",       "utility.date_time_menu",
    "utility.quick_phrase_candidates",
};

toml::table ParseFile(const std::filesystem::path &path)
{
    std::ifstream input(path, std::ios::binary);
    test::Check(static_cast<bool>(input), "cannot open " + path.u8string());
    return toml::parse(std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>()));
}

std::string Literal(bool value)
{
    return value ? "true" : "false";
}

std::string Literal(std::string_view value)
{
    return "\"" + std::string(value) + "\"";
}

bool Holds(const toml::node_view<const toml::node> &node, bool)
{
    return node.is_boolean();
}

bool Holds(const toml::node_view<const toml::node> &node, std::string_view)
{
    return node.is_string();
}

bool Equals(const toml::node_view<const toml::node> &node, bool fallback)
{
    return node.value_or(fallback) == fallback;
}

bool Equals(const toml::node_view<const toml::node> &node, std::string_view fallback)
{
    return node.value_or(std::string_view{}) == fallback;
}

bool Fallback(const BoolConfigItem &item)
{
    return item.fallback;
}

std::string_view Fallback(const ChoiceConfigItem &item)
{
    return item.choices.fallback;
}

struct Comparison
{
    const toml::table &shipped;
    const toml::table &development;
    std::string problems;
    std::set<std::string> rows;

    template <typename Items> void Check(const Items &items, const std::string &header)
    {
        for (const auto &item : items)
        {
            const std::string section(item.section);
            const std::string key(item.key);
            const std::string path = section + "." + key;
            if (!rows.insert(path).second)
                problems += "\n  " + path + " is declared by two definition tables";
            const std::string add = "add `" + key + " = " + Literal(Fallback(item)) + "` under [" + section + "] in ";
            if (!Holds(development[section][key], Fallback(item)))
                problems += "\n  " + add + "server/assets/config/config.toml";
            if (!Holds(shipped[section][key], Fallback(item)))
            {
                problems += "\n  " + add + "installer/default_config/config.default.toml";
                continue;
            }
            const bool differs = !Equals(shipped[section][key], Fallback(item));
            const bool recorded = kShippedDiffersFromFallback.count(path) != 0;
            if (differs && !recorded)
                problems += "\n  " + path + ": installer/default_config/config.default.toml and the row in " + header +
                            " disagree; make them equal, or list the key in kShippedDiffersFromFallback in this test "
                            "if the shipped default is meant to differ";
            if (!differs && recorded)
                problems += "\n  " + path + ": remove it from kShippedDiffersFromFallback in this test";
        }
    }
};
} // namespace

TEST_CASE(every_config_table_item_is_in_both_config_templates)
{
    const std::filesystem::path shipped_path = std::filesystem::u8path(MSIME_DEFAULT_CONFIG_PATH);
    const toml::table shipped = ParseFile(shipped_path);
    const toml::table development = ParseFile(shipped_path.parent_path().parent_path().parent_path() / "server" /
                                              "assets" / "config" / "config.toml");

    Comparison comparison{shipped, development, {}, {}};
    comparison.Check(kBoolConfigItems, "server/src/config/bool_config_items.h");
    comparison.Check(kChoiceConfigItems, "server/src/config/value_config_items.h");
    for (const std::string &path : kShippedDiffersFromFallback)
    {
        if (comparison.rows.count(path) == 0)
            comparison.problems +=
                "\n  " + path + ": no such row; remove it from kShippedDiffersFromFallback in this test";
    }
    test::Check(comparison.problems.empty(), comparison.problems);
}
