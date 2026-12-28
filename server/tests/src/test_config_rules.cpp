#include "tests/includes/test_config_fixture.h"
#include "tests/includes/test_framework.h"

#include "config/ime_config.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace
{
using test::Check;

struct Expectation
{
    std::function<std::string()> read;
    std::string value;
};

struct RuleCase
{
    const char *name;
    const char *file;
    std::function<bool()> write;
    bool accepted;
    std::vector<Expectation> expected;
};

std::string Show(bool value)
{
    return value ? "true" : "false";
}

Expectation Is(bool (*getter)(), bool value)
{
    return {[getter]() { return Show(getter()); }, Show(value)};
}

Expectation Is(std::function<std::string()> read, std::string value)
{
    return {std::move(read), std::move(value)};
}

void Verify(const test::IsolatedConfig &config, const RuleCase &rule, const std::string &stage)
{
    for (std::size_t i = 0; i < rule.expected.size(); ++i)
    {
        const std::string actual = rule.expected[i].read();
        Check(actual == rule.expected[i].value, std::string(rule.name) + " " + stage + ": value " + std::to_string(i) +
                                                    " is " + actual + ", expected " + rule.expected[i].value);
    }
}

void Run(const wchar_t *name, const std::vector<RuleCase> &rules)
{
    test::IsolatedConfig config(name);
    for (const auto &rule : rules)
    {
        config.Load(rule.file);
        if (rule.write)
            Check(rule.write() == rule.accepted, std::string(rule.name) + ": setter result");
        Verify(config, rule, "in memory");
        if (!rule.write || !rule.accepted)
            Check(config.Text() == rule.file, std::string(rule.name) + ": the file was rewritten");
        config.Reload();
        Verify(config, rule, "after reload");
    }
}

const auto DirectOn = &GetConfiguredShuangpinDirectHelpcodeEnabled;
const auto MidOn = &GetConfiguredShuangpinMidSentenceHelpcodeEnabled;
const auto WordOn = &GetConfiguredWordToCharacterEnabled;
const auto Brackets = &GetConfiguredPagingBracketsEnabled;
const auto MinusEqual = &GetConfiguredPagingMinusEqualEnabled;
const auto EndBacktick = &GetConfiguredShuangpinHelpcodeTriggerBacktick;
const auto MidBacktick = &GetConfiguredShuangpinMidSentenceHelpcodeBacktick;
const auto Slash = &GetConfiguredShuangpinDirectHelpcodeSlash;
const auto Uppercase = &GetConfiguredShuangpinDirectHelpcodeUppercase;
} // namespace

TEST_CASE(config_rules_mutually_exclusive_settings)
{
    Run(L"rules-exclusive",
        {
            {"enabling direct helpcode turns mid-sentence off",
             "[helpcode]\nshuangpin_mid_sentence_helpcode = true\nshuangpin_direct_helpcode = false\n",
             [] { return SetConfiguredShuangpinDirectHelpcodeEnabled(true); },
             true,
             {Is(DirectOn, true), Is(MidOn, false)}},
            {"enabling mid-sentence helpcode turns direct off",
             "[helpcode]\nshuangpin_mid_sentence_helpcode = false\nshuangpin_direct_helpcode = true\n",
             [] { return SetConfiguredShuangpinMidSentenceHelpcodeEnabled(true); },
             true,
             {Is(DirectOn, false), Is(MidOn, true)}},
            {"a file with both helpcode modes reads mid-sentence off",
             "[helpcode]\nshuangpin_mid_sentence_helpcode = true\nshuangpin_direct_helpcode = true\n",
             nullptr,
             true,
             {Is(DirectOn, true), Is(MidOn, false)}},
            {"bracket paging takes the brackets from word selection",
             "[input]\nword_to_character = true\nword_to_character_keys = \"brackets\"\n[general]\n"
             "paging_brackets = false\n",
             [] { return SetConfiguredPagingBracketsEnabled(true); },
             true,
             {Is(WordOn, false), Is(Brackets, true)}},
            {"minus-equal paging takes its keys from word selection",
             "[input]\nword_to_character = true\nword_to_character_keys = \"minus_equal\"\n[general]\n"
             "paging_minus_equal = false\n",
             [] { return SetConfiguredPagingMinusEqualEnabled(true); },
             true,
             {Is(WordOn, false), Is(MinusEqual, true)}},
            {"word selection takes the brackets from paging",
             "[input]\nword_to_character = false\nword_to_character_keys = \"brackets\"\n[general]\n"
             "paging_brackets = true\npaging_minus_equal = true\n",
             [] { return SetConfiguredWordToCharacterEnabled(true); },
             true,
             {Is(WordOn, true), Is(Brackets, false), Is(MinusEqual, true)}},
            {"changing word selection keys releases the new pair",
             "[input]\nword_to_character = true\nword_to_character_keys = \"brackets\"\n[general]\n"
             "paging_brackets = false\npaging_minus_equal = true\n",
             [] { return SetConfiguredWordToCharacterKeys("minus_equal"); },
             true,
             {Is(WordOn, true), Is(MinusEqual, false)}},
            {"a file with word selection on a paging pair reads word selection off",
             "[input]\nword_to_character = true\nword_to_character_keys = \"brackets\"\n[general]\n"
             "paging_brackets = true\n",
             nullptr,
             true,
             {Is(WordOn, false), Is(Brackets, true)}},
            {"an end trigger takes the key from mid-sentence",
             "[helpcode]\nshuangpin_helpcode_trigger_backtick = false\n"
             "shuangpin_mid_sentence_helpcode_backtick = true\n",
             [] { return SetConfiguredShuangpinHelpcodeTriggerBacktick(true); },
             true,
             {Is(EndBacktick, true), Is(MidBacktick, false)}},
            {"a mid-sentence trigger takes even the last end key",
             "[helpcode]\nshuangpin_helpcode_trigger_backtick = true\n"
             "shuangpin_helpcode_trigger_semicolon = false\nshuangpin_mid_sentence_helpcode_backtick = false\n",
             [] { return SetConfiguredShuangpinMidSentenceHelpcodeBacktick(true); },
             true,
             {Is(EndBacktick, false), Is(MidBacktick, true)}},
        });
}

TEST_CASE(config_rules_keep_at_least_one_key)
{
    Run(L"rules-keep-one",
        {
            {"the last direct helpcode slash cannot be turned off",
             "[helpcode]\nshuangpin_direct_helpcode_slash = true\nshuangpin_direct_helpcode_uppercase = false\n",
             [] { return SetConfiguredShuangpinDirectHelpcodeSlash(false); },
             false,
             {Is(Slash, true)}},
            {"the last direct helpcode uppercase cannot be turned off",
             "[helpcode]\nshuangpin_direct_helpcode_slash = false\nshuangpin_direct_helpcode_uppercase = true\n",
             [] { return SetConfiguredShuangpinDirectHelpcodeUppercase(false); },
             false,
             {Is(Uppercase, true)}},
            {"both direct helpcode keys off read as slash",
             "[helpcode]\nshuangpin_direct_helpcode_slash = false\nshuangpin_direct_helpcode_uppercase = false\n",
             nullptr,
             true,
             {Is(Slash, true), Is(Uppercase, false)}},
            {"the last end trigger cannot be turned off",
             "[helpcode]\nshuangpin_helpcode_trigger_backtick = true\nshuangpin_helpcode_trigger_semicolon = false\n"
             "shuangpin_helpcode_trigger_uppercase = false\n",
             [] { return SetConfiguredShuangpinHelpcodeTriggerBacktick(false); },
             false,
             {Is(EndBacktick, true)}},
            {"the last enumeration comma key cannot be turned off",
             "[input]\nenumeration_comma_backslash = false\nenumeration_comma_slash = true\n",
             [] { return SetConfiguredEnumerationCommaSlashEnabled(false); },
             false,
             {Is(&GetConfiguredEnumerationCommaSlashEnabled, true)}},
            {"both enumeration comma keys off read as both on",
             "[input]\nenumeration_comma_backslash = false\nenumeration_comma_slash = false\n",
             nullptr,
             true,
             {Is(&GetConfiguredEnumerationCommaBackslashEnabled, true),
              Is(&GetConfiguredEnumerationCommaSlashEnabled, true)}},
        });
}

TEST_CASE(config_rules_legacy_keys_still_read)
{
    const auto MinusTab = [](bool minus, bool comma, bool tab) {
        return std::vector<Expectation>{Is(&GetConfiguredPagingMinusEqualEnabled, minus),
                                        Is(&GetConfiguredPagingCommaPeriodEnabled, comma),
                                        Is(&GetConfiguredPagingTabEnabled, tab)};
    };
    const auto Switches = [](bool shift, bool ctrl_alt_space) {
        return std::vector<Expectation>{Is(&GetConfiguredSwitchLanguageShiftEnabled, shift),
                                        Is(&GetConfiguredSwitchLanguageCtrlAltSpaceEnabled, ctrl_alt_space)};
    };
    const auto preedit_size = [] { return std::to_string(GetConfiguredCandidateWindowPreeditFontSize()); };
    const auto theme = [] { return GetConfiguredThemeMode(); };
    const auto tsf = [] { return GetConfiguredTsfPreeditStyle(); };
    const auto prompt_id = [] { return GetConfiguredVoiceInput().polish_prompt_id; };
    const auto custom_prompt = [] { return GetConfiguredVoiceInput().polish_prompt_custom_1; };
    const auto sounds = [] {
        const VoiceInputConfig voice = GetConfiguredVoiceInput();
        return Show(voice.start_sound) + " " + Show(voice.end_sound);
    };
    Run(L"rules-legacy",
        {
            {"paging_mode -/=", "[general]\npaging_mode = \"-/=\"\n", nullptr, true, MinusTab(true, false, false)},
            {"paging_mode ,/.", "[general]\npaging_mode = \",/.\"\n", nullptr, true, MinusTab(false, true, false)},
            {"paging_mode Shift+Tab/Tab", "[general]\npaging_mode = \"Shift+Tab/Tab\"\n", nullptr, true,
             MinusTab(false, false, true)},
            {"new paging keys win over paging_mode",
             "[general]\npaging_mode = \",/.\"\npaging_minus_equal = true\npaging_comma_period = false\n", nullptr,
             true, MinusTab(true, false, false)},
            {"switch_language Shift only", "[keybindings]\nswitch_language = [\"Shift\"]\n", nullptr, true,
             Switches(true, false)},
            {"switch_language Ctrl+Space", "[keybindings]\nswitch_language = [\"Ctrl+Space\"]\n", nullptr, true,
             Switches(false, true)},
            {"switch_language Ctrl+Alt+Space", "[keybindings]\nswitch_language = [\"Ctrl+Alt+Space\"]\n", nullptr, true,
             Switches(false, true)},
            {"switch_language empty", "[keybindings]\nswitch_language = []\n", nullptr, true, Switches(false, false)},
            {"new switch keys win over switch_language",
             "[keybindings]\nswitch_language = []\nswitch_language_shift = true\n", nullptr, true,
             Switches(true, false)},
            {"candidate_window_diagnostic_log",
             "[general]\ncandidate_window_diagnostic_log = true\n",
             nullptr,
             true,
             {Is(&GetConfiguredDiagnosticLogEnabled, true)}},
            {"diagnostic_log wins",
             "[general]\ndiagnostic_log = false\ncandidate_window_diagnostic_log = true\n",
             nullptr,
             true,
             {Is(&GetConfiguredDiagnosticLogEnabled, false)}},
            {"unicode_mode",
             "[utility]\nunicode_mode = false\n",
             nullptr,
             true,
             {Is(&GetConfiguredRadicalModeEnabled, false)}},
            {"radical_mode wins",
             "[utility]\nradical_mode = true\nunicode_mode = false\n",
             nullptr,
             true,
             {Is(&GetConfiguredRadicalModeEnabled, true)}},
            {"input.tsf_preedit_style", "[input]\ntsf_preedit_style = \"empty\"\n", nullptr, true, {Is(tsf, "empty")}},
            {"appearance.tsf_preedit_style wins",
             "[input]\ntsf_preedit_style = \"empty\"\n[appearance]\ntsf_preedit_style = \"pinyin\"\n",
             nullptr,
             true,
             {Is(tsf, "pinyin")}},
            {"english_candidate_detail",
             "[input]\nenglish_candidate_detail = true\n",
             nullptr,
             true,
             {Is(&GetConfiguredEnglishCandidatePhonetics, true)}},
            {"english translation settings follow the Chinese ones",
             "[general]\ncandidate_translations = true\ncandidate_translation_show_pos = false\n"
             "candidate_translation_single_sense = true\n",
             nullptr,
             true,
             {Is(&GetConfiguredEnglishCandidateTranslationsEnabled, true),
              Is(&GetConfiguredEnglishCandidateTranslationShowPos, false),
              Is(&GetConfiguredEnglishCandidateTranslationSingleSense, true)}},
            {"english translation settings of their own win",
             "[general]\ncandidate_translations = true\nenglish_candidate_translations = false\n"
             "candidate_translation_show_pos = false\nenglish_candidate_translation_show_pos = true\n"
             "candidate_translation_single_sense = true\nenglish_candidate_translation_single_sense = false\n",
             nullptr,
             true,
             {Is(&GetConfiguredEnglishCandidateTranslationsEnabled, false),
              Is(&GetConfiguredEnglishCandidateTranslationShowPos, true),
              Is(&GetConfiguredEnglishCandidateTranslationSingleSense, false)}},
            {"preedit font size follows font_size",
             "[appearance]\nfont_size = 30\n",
             nullptr,
             true,
             {Is(preedit_size, "30")}},
            {"out-of-range preedit font size follows font_size",
             "[appearance]\nfont_size = 30\ncandidate_window_preedit_font_size = 200\n",
             nullptr,
             true,
             {Is(preedit_size, "30")}},
            {"theme_mode auto", "[appearance]\ntheme_mode = \"auto\"\n", nullptr, true, {Is(theme, "system")}},
            {"notification_sound",
             "[voice_input]\nnotification_sound = false\n",
             nullptr,
             true,
             {Is(sounds, "false false")}},
            {"start_sound wins over notification_sound",
             "[voice_input]\nnotification_sound = false\nstart_sound = true\n",
             nullptr,
             true,
             {Is(sounds, "true false")}},
            {"polish_prompt becomes the first custom prompt",
             "[voice_input]\npolish_prompt = \"mine\"\n",
             nullptr,
             true,
             {Is(custom_prompt, "mine")}},
            {"polish_prompt_id custom",
             "[voice_input]\npolish_prompt_id = \"custom\"\n",
             nullptr,
             true,
             {Is(prompt_id, "custom_1")}},
        });
}

TEST_CASE(config_rules_failed_write_keeps_the_value_in_memory)
{
    const std::string file = "[general]\nfloating_toolbar = true\nfloating_toolbar_scale = 1.0\n"
                             "paging_brackets = false\npaging_minus_equal = false\n[input]\nword_to_character = true\n"
                             "word_to_character_keys = \"minus_equal\"\nfuzzy_pinyin = false\n"
                             "[appearance]\nfont_size = 16\nfont = \"Noto Sans SC\"\n[sync]\nkeep_snapshots = 5\n"
                             "[voice_input]\ncommit_mode = \"tsf\"\n";
    struct Setter
    {
        const char *name;
        std::function<bool()> write;
        std::function<bool()> unchanged;
    };
    const std::vector<Setter> setters = {
        {"bool", [] { return SetConfiguredFloatingToolbarEnabled(false); },
         [] { return GetConfiguredFloatingToolbarEnabled(); }},
        {"int", [] { return SetConfiguredCandidateFontSize(20); },
         [] { return GetConfiguredCandidateFontSize() == 16; }},
        {"double", [] { return SetConfiguredFloatingToolbarScale(1.5); },
         [] { return GetConfiguredFloatingToolbarScale() == 1.0; }},
        {"string", [] { return SetConfiguredCandidateFont("Other"); },
         [] { return GetConfiguredCandidateFont() == "Noto Sans SC"; }},
        {"sync member", [] { return SetConfiguredSyncInt("keep_snapshots", 9); },
         [] { return GetConfiguredSync().keep_snapshots == 5; }},
        {"voice member", [] { return SetConfiguredVoiceInputString("commit_mode", "ctrl_v"); },
         [] { return GetConfiguredVoiceInput().commit_mode == "tsf"; }},
        {"linked keys", [] { return SetConfiguredPagingBracketsEnabled(true); },
         [] { return !GetConfiguredPagingBracketsEnabled() && GetConfiguredWordToCharacterEnabled(); }},
        {"fuzzy seeding", [] { return SetConfiguredFuzzyPinyinEnabled(true); },
         [] { return !GetConfiguredFuzzyPinyinEnabled() && GetConfiguredFuzzyPinyinRuleStates().rules == 0; }},
    };
    test::IsolatedConfig config(L"rules-unwritable");
    for (const auto &setter : setters)
    {
        config.Load(file);
        {
            const test::UnwritableFile locked(config.File());
            Check(!setter.write(), std::string(setter.name) + ": reported success");
        }
        Check(setter.unchanged(), std::string(setter.name) + ": memory changed");
        Check(config.Text() == file, std::string(setter.name) + ": file changed");
    }
}

TEST_CASE(config_rules_missing_keys_leave_what_the_user_must_opt_into_off)
{
    const test::IsolatedConfig config(L"rules-privacy-defaults");
    config.Load("");
    const SyncConfig sync = GetConfiguredSync();
    const VoiceInputConfig voice = GetConfiguredVoiceInput();
    const std::pair<const char *, bool> safe[] = {
        {"utility.clipboard_history", !GetConfiguredClipboardHistoryEnabled()},
        {"ai_assistant.enabled", !GetConfiguredAiAssistant().enabled},
        {"tencent_tmt.enabled", !GetConfiguredTencentTmt().enabled},
        {"aliyun_mt.enabled", !GetConfiguredAliyunMt().enabled},
        {"custom_translation.enabled", !GetConfiguredCustomTranslation().enabled},
        {"niutrans.enabled", !GetConfiguredNiuTrans().enabled},
        {"sync.enabled", !sync.enabled},
        {"sync.backend", sync.backend == "off"},
        {"sync.auto_upload_minutes", sync.auto_upload_minutes == 0},
        {"sync.include_models", !sync.include_models},
        {"voice_input.voice_input", !voice.enabled},
        {"voice_input.polish_text", !voice.polish_text},
        {"voice_input.asr_provider", voice.asr_provider == "local"},
    };
    std::string turned_on;
    for (const auto &[key, stays_off] : safe)
    {
        if (!stays_off)
            turned_on += std::string(" ") + key;
    }
    Check(turned_on.empty(), "a missing key turns on:" + turned_on);
}

TEST_CASE(config_rules_sync_secrets_are_stored_encrypted)
{
    test::IsolatedConfig config(L"rules-secrets");
    for (const std::string key : {"webdav_password", "s3_secret_key"})
    {
        const auto read = [&key]() {
            const SyncConfig sync = GetConfiguredSync();
            return key == "webdav_password" ? sync.webdav_password : sync.s3_secret_key;
        };
        config.Load("[sync]\n");
        Check(read().empty(), key + ": default");
        Check(SetConfiguredSyncString(key, "plain-secret"), key + ": setter");
        Check(read() == "plain-secret", key + ": getter");
        Check(config.Text().find("plain-secret") == std::string::npos, key + ": stored in plain text");
        InitImeConfig();
        Check(read() == "plain-secret", key + ": after reload");
    }
}

TEST_CASE(language_fonts_have_defaults_validate_and_build_fallback_order)
{
    test::IsolatedConfig config(L"rules-language-fonts");
    config.Load("");
    Check(GetConfiguredCandidateFont() == "Noto Sans SC", "Chinese font default");
    Check(GetConfiguredCandidateJapaneseFont() == "Noto Sans JP", "Japanese font default");
    Check(GetConfiguredCandidateFontFallbacksForLanguage("chinese") ==
              std::vector<std::string>{"Noto Sans SC", "Microsoft YaHei"},
          "Chinese fallback chain default");
    Check(GetConfiguredCandidateFontFallbacksForLanguage("japanese") ==
              std::vector<std::string>{"Noto Sans JP", "Noto Sans SC", "Microsoft YaHei"},
          "Japanese fallback chain default");

    config.Load("[appearance]\nfont = \"SimSun\"\njapanese_font = \"Yu Gothic UI\"\n"
                "fallback_fonts = [\"Microsoft YaHei\", \"Yu Gothic UI\"]\n");
    Check(GetConfiguredCandidateFontFallbacksForLanguage("chinese") ==
              std::vector<std::string>{"SimSun", "Microsoft YaHei", "Yu Gothic UI"},
          "Chinese fallback chain keeps order and drops duplicates");
    Check(GetConfiguredCandidateFontFallbacksForLanguage("japanese") ==
              std::vector<std::string>{"Yu Gothic UI", "Microsoft YaHei"},
          "Japanese fallback chain puts the language font first");
    Check(SetConfiguredCandidateJapaneseFont("Meiryo UI"), "Japanese font setter");
    Check(GetConfiguredCandidateJapaneseFont() == "Meiryo UI", "Japanese font setter updates memory");
    Check(config.Text().find("japanese_font = \"Meiryo UI\"") != std::string::npos, "Japanese font setter writes");
    Check(!SetConfiguredCandidateJapaneseFont(""), "Japanese font rejects empty");
    Check(!SetConfiguredCandidateJapaneseFont(std::string(65, 'x')), "Japanese font rejects long names");
    Check(GetConfiguredCandidateJapaneseFont() == "Meiryo UI", "Rejected Japanese font setter keeps value");

    config.Load("[appearance]\njapanese_font = \"\"\n");
    Check(GetConfiguredCandidateJapaneseFont() == "Noto Sans JP", "Empty Japanese font falls back to default");
}
