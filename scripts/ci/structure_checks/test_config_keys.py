from structure_checks import config_keys
from structure_checks.runner import BASELINE
from structure_checks.sandbox import SandboxTest

TEMPLATE = "installer/default_config/config.default.toml"
DEVELOPMENT = "server/assets/config/config.toml"
SOURCE = "server/src/config/ime_config.cpp"
HOST = "windows/src/Utils/FanyUtils.cpp"
FUZZY = "server/src/config/ime_config_internal.h"
SHORTCUTS = "engine/contracts/input_state_shortcuts.h"
BOOL_TABLE = "server/src/config/bool_config_items.h"
HOST_SWITCHES = "engine/contracts/host_settings.h"
VALUE_TABLES = "server/src/config/value_config_items.h"
VALUE_SAMPLE = """inline constexpr std::array<ChoiceConfigItem, 1> kChoiceConfigItems = {{
    {ChoiceConfig::FloatingToolbar, "%s", "%s", kSurfaceTheme},
}};
"""

KEYS = """[general]
floating_toolbar = true

[input]
default_ime_mode = "chinese"
fuzzy_z_zh = false

[keybindings]
toggle_full_width = "Ctrl+Shift+Space"

[ai_assistant]
prompt = ""
"""


class ConfigKeys(SandboxTest):
    check = config_keys
    sample = {
        TEMPLATE: KEYS,
        DEVELOPMENT: KEYS.replace("[general]\n", "[general]\nstock_key = true\n"),
        SOURCE: """#include "config/ime_config.h"
void Load()
{
    g_toolbar = tbl["general"]["floating_toolbar"].value_or(true);
    g_prompt = tbl["ai_assistant"]["prompt"].value_or("");
}
""",
        HOST: """int ReadMode()
{
    bool inInput = (line == "[input]");
    if (key != "default_ime_mode")
        return 0;
}

int ReadColor()
{
    return 1;
}
""",
        HOST_SWITCHES: """#define FANY_IME_HOST_SWITCHES(X) \\
    X(Toolbar, toolbar, "toolbar", "general", "floating_toolbar", true, Flag)

""",
        FUZZY: """constexpr Rule kFuzzyPinyinRuleKeys[] = {
    {"fuzzy_z_zh", Z_ZH},
};
""",
        BOOL_TABLE: """inline constexpr std::array<BoolConfigItem, 1> kBoolConfigItems = {{
    {BoolConfig::FloatingToolbar, "general", "floating_toolbar", true},
}};
""",
        VALUE_TABLES: VALUE_SAMPLE % ("general", "floating_toolbar"),
        SHORTCUTS: """inline constexpr std::array<Definition, 1> Definitions = {
    {{Action::FullWidth, "toggle_full_width", "label"}}};
""",
    }

    def assert_missing(self, relative, probe, name):
        self.assert_red(
            "config-key-not-in-template",
            relative,
            probe,
            fix=(TEMPLATE, DEVELOPMENT, "server/src/config/ime_config_template.cpp", "inherit(", "LEGACY_KEYS"),
            message=(name,),
        )

    def test_unknown_key_read_or_written(self):
        for addition in (
            'bool probe = tbl["general"]["probe_key"].value_or(false);\n',
            'bool probe = WriteConfiguredValue("general", "probe_key", "true");\n',
            'bool probe = WriteConfiguredValues({{"general", "probe_key", "true"}});\n',
            'void Add() { updates.push_back({"general", "probe_key", "true"}); }\n',
        ):
            with self.subTest(addition), self.appended(SOURCE, addition):
                self.assert_missing(SOURCE, "probe_key", "[general].probe_key")

    def test_key_passed_through_a_helper(self):
        for helper, call in (
            (
                "void More()\n{\n    const auto format = [&tbl](const char *key) {\n"
                '        return tbl["general"][key].value_or(std::string());\n    };\n',
                'format("%s");\n}\n',
            ),
            (
                "bool WriteFormat(const char *key, const std::string &value)\n{\n"
                '    return WriteConfiguredValue("general", key, value);\n}\n',
                'bool Set() { return WriteFormat("%s", "a"); }\n',
            ),
        ):
            with self.subTest(helper), self.appended(SOURCE, helper + call % "probe_key"):
                self.assert_missing(SOURCE, "probe_key", "[general].probe_key")
            with self.subTest(helper), self.appended(SOURCE, helper + call % "floating_toolbar"):
                self.assert_green()

    def test_hand_parsed_key_must_be_in_its_own_section(self):
        with self.edited(HOST, '"default_ime_mode"', '"floating_toolbar"'):
            self.assert_missing(HOST, "floating_toolbar", "[input].floating_toolbar")

    def test_comparison_in_a_function_without_a_section_is_ignored(self):
        with self.edited(HOST, "return 1;", 'return key == "accent_color";'):
            self.assert_green()

    def test_table_enum_name_follows_the_key(self):
        rows = (
            '    {BoolConfig::FloatingToolbar, "general", "floating_toolbar", true},\n'
            '    {BoolConfig::DefaultImeMode, "input", "default_ime_mode", true},\n'
        )
        swapped = (
            '    {BoolConfig::FloatingToolbar, "input", "default_ime_mode", true},\n'
            '    {BoolConfig::DefaultImeMode, "general", "floating_toolbar", true},\n'
        )
        one = '    {BoolConfig::FloatingToolbar, "general", "floating_toolbar", true},\n'
        with self.edited(BOOL_TABLE, one, rows):
            self.assert_green()
        with self.edited(BOOL_TABLE, one, swapped):
            self.assert_red("config-table-enum-name", BOOL_TABLE, '"default_ime_mode"', message=("DefaultImeMode",))

    def test_shared_key_takes_the_section_in_its_enum_name(self):
        shared = "[language_bar]\nfloating_toolbar = true\n\n[general]\n"
        with self.edited(TEMPLATE, "[general]\n", shared), self.edited(DEVELOPMENT, "[general]\n", shared):
            self.assert_red(
                "config-table-enum-name", BOOL_TABLE, "BoolConfig::FloatingToolbar", message=("GeneralFloatingToolbar",)
            )

    def test_new_key_table_entry(self):
        with self.edited(FUZZY, "};", '    {"fuzzy_probe", Z_ZH},\n};'):
            self.assert_missing(FUZZY, "fuzzy_probe", "[input].fuzzy_probe")
        with self.edited(SHORTCUTS, "}}};", '},\n     {Action::Probe, "toggle_probe", "label"}}};'):
            self.assert_missing(SHORTCUTS, "toggle_probe", "[keybindings].toggle_probe")
        row = 'Flag) \\\n    X(Probe, probe, "probe", "general", "probe_switch", false, Flag)'
        with self.edited(HOST_SWITCHES, "Flag)", row):
            self.assert_missing(HOST_SWITCHES, "probe_switch", "[general].probe_switch")

    def test_comments_raw_strings_dynamic_keys_and_tests_are_ignored(self):
        addition = (
            '// tbl["general"]["probe_comment"]\n'
            '/* WriteConfiguredValue("general", "probe_block", "true") */\n'
            'const char *probe = R"x(tbl["general"]["probe_raw"])x";\n'
            'bool dynamic = WriteConfiguredValue("general", "probe_" + name, "true");\n'
        )
        with self.appended(SOURCE, addition):
            self.assert_green()
        self.write("server/src/tests/probe.cpp", 'bool probe = tbl["general"]["probe_test"];\n')
        self.assert_green()

    def test_renamed_key_is_accepted_once_registered_as_legacy(self):
        with self.appended(SOURCE, 'auto old = tbl["general"]["paging_mode"];\n'):
            self.assert_green()

    def test_key_in_only_one_of_the_two_files(self):
        for relative, other in ((TEMPLATE, DEVELOPMENT), (DEVELOPMENT, TEMPLATE)):
            with self.subTest(relative), self.edited(relative, "[input]\n", "[input]\nprobe_key = false\n"):
                self.assert_red(
                    "config-template-dev-drift", relative, "probe_key", fix=(other,), message=("[input].probe_key",)
                )

    def test_template_key_nobody_reads_is_only_a_hint(self):
        with self.edited(TEMPLATE, "[input]\n", "[input]\nunread_key = 1\n"):
            with self.edited(DEVELOPMENT, "[input]\n", "[input]\nunread_key = 1\n"):
                self.assertIn("[input].unread_key 在源码里找不到读它的地方", self.assert_green())

    def test_only_violations_outside_the_baseline_are_listed(self):
        with self.edited(DEVELOPMENT, "[input]\n", "[input]\nprobe_key = false\n"):
            found = self.assert_red("config-template-dev-drift", DEVELOPMENT, "probe_key")
            self.assertEqual([(item.origin, item.message.split()[0]) for item in found], [("新增", "[input].probe_key")])
            self.assertIn("其余 1 处与基线一字不差", self.run_checks()[1])

    def test_fixing_stock_stays_green_and_tightens_the_baseline(self):
        with self.edited(DEVELOPMENT, "stock_key = true\n", ""):
            self.assertIn("--update-baseline", self.assert_green())
            self.run_checks("--update-baseline")
            self.assertNotIn(DEVELOPMENT, self.read(BASELINE))

    def test_update_never_raises_the_baseline(self):
        with self.edited(DEVELOPMENT, "[input]\n", "[input]\nprobe_key = false\n"):
            self.run_checks("--update-baseline")
            self.assert_red("config-template-dev-drift", DEVELOPMENT, "probe_key")

    def test_broken_toml_names_the_file(self):
        for relative in (TEMPLATE, DEVELOPMENT):
            with self.subTest(relative), self.appended(relative, "broken = \n"):
                self.assert_cannot_run(relative)

    def test_moved_source_names_the_constant(self):
        (self.root / TEMPLATE).unlink()
        self.assert_cannot_run(TEMPLATE, "config_keys.py", "TEMPLATE")

    def test_moved_key_table_names_the_constant(self):
        (self.root / SHORTCUTS).rename(self.root / "engine/contracts/moved.h")
        self.assert_cannot_run(SHORTCUTS, "KEY_TABLES")
