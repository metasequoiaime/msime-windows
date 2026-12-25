from structure_checks import settings_bridge
from structure_checks.sandbox import SandboxTest

APP = "server/src/settings/settings_config_bridge.cpp"
PAGE = "server/src/settings/native/native_page_input.cpp"
SETTERS = "server/src/config/ime_config_services.cpp"
BOOL_TABLE = "server/src/config/bool_config_items.h"
VALUE_TABLES = "server/src/config/value_config_items.h"
VALUE_SAMPLE = """inline constexpr std::array<ChoiceConfigItem, 1> kChoiceConfigItems = {{
    {ChoiceConfig::Theme, "%s", "%s", kSurfaceTheme},
}};
"""
WITHOUT_DISPATCH = "settings-snapshot-without-dispatch"
WITHOUT_SNAPSHOT = "settings-dispatch-without-snapshot"
TABLE_KEY_BY_HAND = "settings-table-key-handwritten"


class SettingsBridge(SandboxTest):
    check = settings_bridge
    sample = {
        APP: """#include "settings.h"

std::wstring BuildConfigMessage()
{
    nlohmann::json payload = {
        {"type", "configSnapshot"},
        {"data",
         {{"input", {{"mode", GetMode()}, {"schema", GetSchema()}}},
          {"voice_input", {{"language", voice.language}, {"commit_mode", voice.commit_mode}}},
          {"language_bar", {{"enabled", GetEnabled()}}}}}};
    payload["data"]["input"]["custom"] = Custom();
    for (const BoolConfigItem &item : kBoolConfigItems)
        payload["data"][std::string(item.section)][std::string(item.key)] = GetConfiguredBool(item.id);
    return payload.dump();
}

bool ApplyConfigUpdate(const json::object &data)
{
    const std::string path = json::value_to<std::string>(data.at("path"));
    if (const BoolConfigItem *item = FindBoolConfigItem(path))
        return SetConfiguredBool(item->id, json::value_to<bool>(data.at("value")));
    if (path == "input.mode")
        return SetConfiguredInputMode(data.at("value"));
    if (path == "input.schema")
        return SetConfiguredInputScheme(data.at("value"));
    if (path == "input.custom")
        return SetConfiguredCustom(data.at("value"));
    if (path == "language_bar.enabled")
        return SetConfiguredLanguageBarEnabled(data.at("value"));
    if (path.rfind("voice_input.", 0) == 0)
    {
        return SetConfiguredVoiceInputString(path.substr(12), data.at("value"));
    }
    return false;
}
""",
        SETTERS: """bool SetConfiguredVoiceInputString(const std::string &key, const std::string &value)
{
    return key == "language" || key == "commit_mode";
}
""",
        PAGE: """void Build(PageContext &context)
{
    BindToggle(context, "input.mode");
    BindDropdown(context, "voice_input.language");
}
""",
        "server/src/config/ime_config_internal.h": """constexpr Rule kFuzzyPinyinRuleKeys[] = {
    {"fuzzy_z_zh", Z_ZH},
};
""",
        BOOL_TABLE: """inline constexpr std::array<BoolConfigItem, 1> kBoolConfigItems = {{
    {BoolConfig::Emoji, "utility", "emoji_mode", false},
}};
""",
        VALUE_TABLES: VALUE_SAMPLE % ("input", "schema"),
        "engine/contracts/host_settings.h": """#define FANY_IME_HOST_SWITCHES(X) \\
    X(Toolbar, toolbar, "toolbar", "general", "floating_toolbar", true, Flag)

""",
        "engine/contracts/input_state_shortcuts.h": """inline constexpr std::array<Definition, 1> Definitions = {
    {{Action::FullWidth, "toggle_full_width", "label"}}};
""",
    }

    def test_snapshot_field_without_dispatch(self):
        for old, new, path in (
            ('{{"mode",', '{{"probe", 1}, {"mode",', "input.probe"),
            ('{{"language",', '{{"probe", 1}, {"language",', "voice_input.probe"),
        ):
            with self.subTest(path), self.edited(APP, old, new):
                self.assert_red(WITHOUT_DISPATCH, APP, '"probe"', fix=(APP, "ApplyConfigUpdate"), message=(path,))

    def test_table_rows_need_both_the_snapshot_loop_and_the_lookup(self):
        lookup = (
            "if (const BoolConfigItem *item = FindBoolConfigItem(path))\n"
            '        return SetConfiguredBool(item->id, json::value_to<bool>(data.at("value")));\n    '
        )
        with self.edited(APP, lookup, ""):
            self.assert_red(
                WITHOUT_DISPATCH, APP, "for (const BoolConfigItem", fix=("_TABLE_DISPATCH",), message=("utility.emoji_mode",)
            )
        with self.edited(APP, "= GetConfiguredBool(item.id);", "= false;"):
            self.assertIn("认不全快照", self.assert_green())
        loop = (
            "for (const BoolConfigItem &item : kBoolConfigItems)\n"
            '        payload["data"][std::string(item.section)][std::string(item.key)] = GetConfiguredBool(item.id);\n'
        )
        with self.edited(APP, loop, ""):
            self.assert_red(
                WITHOUT_SNAPSHOT, APP, "FindBoolConfigItem(path)", fix=("_TABLE_SNAPSHOT",), message=("utility.emoji_mode",)
            )

    def test_table_key_handled_by_hand_as_well(self):
        branch = 'if (path == "utility.emoji_mode")\n        return Apply(data.at("value"));\n    if (path == "input.mode")'
        with self.edited(APP, 'if (path == "input.mode")', branch):
            self.assert_red(TABLE_KEY_BY_HAND, APP, '"utility.emoji_mode"', message=("utility.emoji_mode", "分发"))
        field = '{"utility", {{"emoji_mode", GetEmoji()}}},\n          {"language_bar",'
        with self.edited(APP, '{"language_bar",', field):
            self.assert_red(TABLE_KEY_BY_HAND, APP, '{"emoji_mode",', message=("utility.emoji_mode", "快照"))

    def test_assigned_snapshot_field_without_dispatch(self):
        with self.edited(APP, '["input"]["custom"] =', '["input"]["probe"] ='):
            self.assert_red(WITHOUT_DISPATCH, APP, '["probe"]', message=("input.probe",))

    def test_dispatch_without_snapshot_field(self):
        with self.edited(APP, ', {"schema", GetSchema()}', ""):
            self.assert_red(
                WITHOUT_SNAPSHOT, APP, '== "input.schema"', fix=(APP, "BuildConfigMessage"), message=("input.schema",)
            )

    def test_page_path_in_neither_side_is_only_a_hint(self):
        with self.edited(PAGE, '"input.mode"', '"input.probe"'):
            self.assertIn(f"{PAGE}:3: 页面里的 input.probe 在快照和分发里都没找到", self.assert_green())
        with self.appended(PAGE, 'auto a = "voice_input.prompt_" + id; auto b = "readme.txt";\n'):
            self.assertNotIn("都没找到", self.assert_green())

    def passed_over(self, edits, hint):
        contexts = [self.edited(APP, old, new) for old, new in edits]
        for context in contexts:
            context.__enter__()
        output = self.assert_green()
        for fragment in (hint,) if isinstance(hint, str) else hint:
            self.assertIn(fragment, output)
        for context in reversed(contexts):
            context.__exit__(None, None, None)

    def test_dispatch_handed_to_something_unrecognised_only_hints(self):
        language_bar = 'if (path == "language_bar.enabled")\n        return SetConfiguredLanguageBarEnabled(data.at("value"));'
        for handed in (
            'if (const auto handled = ApplyTableUpdate(path, data))\n        return *handled;',
            'if (Tables::Apply(path, data))\n        return true;',
            'if (table.Apply(path))\n        return true;',
            'return ApplyA(path, data) || ApplyB(path, data);',
            'auto &alias = data;',
            'if (handlers.contains(path))\n        return true;',
            'if (path != "x")\n        return false;',
            'const auto name = data.at("path");',
        ):
            with self.subTest(handed):
                self.passed_over([(language_bar, handed)], ("认不全分发", "快照下发了 language_bar.enabled", "认不全，只提示"))

    def test_snapshot_handed_to_something_unrecognised_only_hints(self):
        for handed in (
            'AppendTableSnapshot(payload["data"]);',
            'auto &all = payload["data"];',
            "Append(payload);",
        ):
            with self.subTest(handed):
                self.passed_over(
                    [(', {"schema", GetSchema()}', ""), ("return payload.dump();", handed + "\n    return payload.dump();")],
                    ("认不全快照", "处理了 input.schema"),
                )

    def test_snapshot_section_returned_by_a_function_only_hints(self):
        self.passed_over(
            [('{"language_bar", {{"enabled", GetEnabled()}}}', "LanguageBarSection()")],
            ("认不全快照", "处理了 language_bar.enabled"),
        )

    def test_recognised_forwarding_is_followed_and_still_checked(self):
        forms = (
            "if (ApplyLanguageBar(path, data))\n        return true;",
            "if (const auto handled = ApplyLanguageBar(path, data))\n        return *handled;",
            "return ApplyNothing(path, data) || ApplyLanguageBar(path, data);",
        )
        helpers = (
            "bool ApplyNothing(const std::string &path, const json::object &data)\n{\n    return false;\n}\n\n"
            "bool ApplyLanguageBar(const std::string &path, const json::object &data)\n{\n"
            '    return path == "language_bar.enabled";\n}\n\nbool ApplyConfigUpdate'
        )
        language_bar = 'if (path == "language_bar.enabled")\n        return SetConfiguredLanguageBarEnabled(data.at("value"));'
        for form in forms:
            with self.subTest(form), self.edited(APP, language_bar, form):
                with self.edited(APP, "bool ApplyConfigUpdate", helpers):
                    self.assertNotIn("认不全", self.assert_green())
                    with self.edited(APP, '{"language_bar", {{"enabled", GetEnabled()}}}', '{"language_bar", {}}'):
                        self.assert_red(WITHOUT_SNAPSHOT, APP, '== "language_bar.enabled"', message=("language_bar.enabled",))
                    with self.edited(APP, '{"enabled",', '{"probe", 1}, {"enabled",'):
                        self.assert_red(
                            WITHOUT_DISPATCH, APP, '"probe"', fix=("放在所有 path.rfind 前缀判断之前",), message=("language_bar.probe",)
                        )

    def test_section_filled_through_a_reference(self):
        self.passed_over(
            [
                ('{"language_bar", {{"enabled", GetEnabled()}}}', '{"language_bar", {}}'),
                ("return payload.dump();", 'Fill(payload["data"]["language_bar"]);\n    return payload.dump();'),
            ],
            "language_bar 分节",
        )

    def test_template_comma_in_a_value_passes_the_section_over(self):
        self.passed_over([("GetSchema()}", "Lookup<std::string, int>(table)}")], "input 分节")

    def test_path_compared_reversed_through_a_constant_or_built_from_a_key_table(self):
        declaration = 'constexpr std::string_view kModePath = "input.mode";\n\nbool ApplyConfigUpdate'
        for old, new in (('path == "input.mode"', '"input.mode" == path'), ('path == "input.mode"', "path == kModePath")):
            with self.subTest(new), self.edited(APP, old, new), self.edited(APP, "bool ApplyConfigUpdate", declaration):
                self.assertNotIn("认不全", self.assert_green())
        with self.edited(APP, "return false;", 'return path == "keybindings." + Definitions[0].key;'):
            self.assertNotIn("认不全", self.assert_green())

    def test_unreadable_snapshot_or_dispatch_fails(self):
        for old, new in (("nlohmann::json payload", "auto payload"), ("bool ApplyConfigUpdate", "bool Other")):
            with self.subTest(old), self.edited(APP, old, new):
                self.assert_cannot_run(APP)

