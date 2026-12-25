// 输入方案与输入行为配置：方案、中日文模式、简繁、中英切换键、双拼与五笔方案、上屏样式、辅助码、全拼纠错、模糊音和调频。
#include "config/ime_config_internal.h"
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>
#include "global/globals.h"
#include "defines/defines.h"
#include "engine/common/helpcode_utils.h"
#include "engine/contracts/candidate_select_keys.h"
#include "engine/contracts/direct_helpcode.h"
#include "engine/contracts/input_state_shortcuts.h"
#include "engine/contracts/mid_sentence_helpcode.h"
#include "engine/contracts/paging_helpcode.h"
#include "engine/core/data_path.h"
#include "engine/core/wubi_profile.h"
#include "engine/zhuyin/zhuyin_dictionary.h"
#include "engine/shuangpin/shuangpin_profile.h"
#include <filesystem>

using namespace ime_config_detail;

SchemeType GetConfiguredInputScheme()
{
    return g_input_scheme;
}

SchemeType GetConfiguredActiveInputScheme()
{
    return GetActiveInputMode() == "japanese" ? SchemeType::JapaneseRomaji : g_input_scheme;
}

std::string GetConfiguredInputSchemeName()
{
    switch (g_input_scheme)
    {
    case SchemeType::Quanpin:
        return "quanpin";
    case SchemeType::Shuangpin:
        return "shuangpin";
    case SchemeType::Wubi:
        return "wubi";
    case SchemeType::Zhuyin:
        return "zhuyin";
    default:
        return "shuangpin";
    }
}

bool SetConfiguredInputScheme(const std::string &scheme)
{
    if (scheme != "quanpin" && scheme != "shuangpin" && scheme != "wubi" && scheme != "zhuyin")
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "schema", EscapeTomlBasicString(scheme)))
    {
        return false;
    }
    g_input_scheme = ParseScheme(scheme);
    RefreshEffectiveTsfPreeditStyle();
    NotifyImeServerInputSchemeChanged();
    return true;
}

bool IsZhuyinDictionaryAvailable()
{
    std::error_code ec;
    return std::filesystem::is_regular_file(metasequoia::data_file_path(metasequoia::zhuyin::kDefaultFilename), ec);
}

const std::string &GetConfiguredCharacterSet()
{
    return g_character_set;
}

bool SetConfiguredCharacterSet(const std::string &character_set)
{
    if (character_set != "simplified" && character_set != "traditional")
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "character_set", EscapeTomlBasicString(character_set)))
    {
        return false;
    }
    g_character_set = character_set;
    // Marshal toolbar refreshes to their owner thread. Settings
    // in a separate process reaches the same refresh through ConfigChanged.
    NotifyImeServer(WM_REFRESH_CHARACTER_SET, L"ConfigChanged");
    return true;
}

bool GetConfiguredJapaneseShortcutEnabled()
{
    return g_japanese_shortcut_enabled.load();
}
bool SetConfiguredJapaneseShortcutEnabled(bool enabled)
{
    if (!WriteConfiguredValue("keybindings", "toggle_japanese_ctrl_shift_r", enabled ? "true" : "false"))
        return false;
    // Without the shortcut or a Chinese-Japanese target nothing can switch back, so drop the runtime language.
    if (g_japanese_shortcut_enabled.exchange(enabled) && !enabled &&
        GetConfiguredLanguageSwitchTarget() == FanyImeMultilingualInput::Target::Follow)
    {
        g_active_input_mode.store(ActiveInputMode::Configured, std::memory_order_relaxed);
        RefreshEffectiveTsfPreeditStyle();
    }
    return true;
}

bool GetConfiguredCharacterSetShortcutEnabled()
{
    return g_character_set_shortcut_enabled;
}

bool SetConfiguredCharacterSetShortcutEnabled(bool enabled)
{
    if (!WriteConfiguredValue("keybindings", "toggle_character_set_ctrl_shift_f", enabled ? "true" : "false"))
        return false;
    g_character_set_shortcut_enabled = enabled;
    return true;
}

bool GetConfiguredPinyinCommitShortcutEnabled()
{
    return g_commit_pinyin_shift_enter_enabled;
}

bool SetConfiguredPinyinCommitShortcutEnabled(bool enabled)
{
    if (!WriteConfiguredValue("keybindings", "commit_pinyin_shift_enter", enabled ? "true" : "false"))
        return false;
    g_commit_pinyin_shift_enter_enabled = enabled;
    return true;
}

const std::string &GetConfiguredDefaultImeMode()
{
    return g_default_ime_mode;
}

bool SetConfiguredDefaultImeMode(const std::string &mode)
{
    if (mode != "chinese" && mode != "english")
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "default_ime_mode", EscapeTomlBasicString(mode)))
    {
        return false;
    }
    g_default_ime_mode = mode;
    return true;
}

const std::string &GetConfiguredImeModeScope()
{
    return g_ime_mode_scope;
}

bool SetConfiguredImeModeScope(const std::string &scope)
{
    if (scope != "app" && scope != "global")
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "ime_mode_scope", EscapeTomlBasicString(scope)))
    {
        return false;
    }
    g_ime_mode_scope = scope;
    return true;
}

bool IsConfiguredImeModeScopeGlobal()
{
    return g_ime_mode_scope == "global";
}

bool GetConfiguredSwitchLanguageShiftEnabled()
{
    return g_switch_language_shift_enabled;
}

bool SetConfiguredSwitchLanguageShiftEnabled(bool enabled)
{
    if (!WriteConfiguredValue("keybindings", "switch_language_shift", enabled ? "true" : "false"))
    {
        return false;
    }
    g_switch_language_shift_enabled = enabled;
    return true;
}

bool GetConfiguredSwitchLanguageCtrlEnabled()
{
    return g_switch_language_ctrl_enabled;
}

bool SetConfiguredSwitchLanguageCtrlEnabled(bool enabled)
{
    if (!WriteConfiguredValue("keybindings", "switch_language_ctrl", enabled ? "true" : "false"))
    {
        return false;
    }
    g_switch_language_ctrl_enabled = enabled;
    return true;
}

bool GetConfiguredSwitchLanguageCtrlAltSpaceEnabled()
{
    return g_switch_language_ctrl_alt_space_enabled;
}

bool SetConfiguredSwitchLanguageCtrlAltSpaceEnabled(bool enabled)
{
    if (!WriteConfiguredValue("keybindings", "switch_language_ctrl_alt_space", enabled ? "true" : "false"))
    {
        return false;
    }
    g_switch_language_ctrl_alt_space_enabled = enabled;
    return true;
}

const InputStateShortcutValues &GetConfiguredInputStateShortcuts()
{
    return g_input_state_shortcuts;
}

bool SetConfiguredInputStateShortcut(std::size_t index, const std::string &binding)
{
    using namespace FanyImeInputStateShortcuts;
    if (index >= Definitions.size())
        return false;
    if (!Validate(index, binding, InputStateShortcutViews(g_input_state_shortcuts)).empty() ||
        !WriteConfiguredValue("keybindings", std::string(Definitions[index].key), EscapeTomlBasicString(binding)))
        return false;
    g_input_state_shortcuts[index] = binding;
    return true;
}

const std::string &GetConfiguredShuangpinSchema()
{
    return g_shuangpin_schema;
}

bool IsConfiguredShuangpinSemicolonFinal()
{
    return ShuangpinProfileUsesSemicolonFinal(GetShuangpinProfile(g_shuangpin_schema));
}

bool SetConfiguredShuangpinSchema(const std::string &schema)
{
    if (!LoadShuangpinSchema(schema))
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "shuangpin_schema", EscapeTomlBasicString(schema)))
    {
        return false;
    }
    g_shuangpin_schema = schema;
    return true;
}

const std::string &GetConfiguredWubiSchema()
{
    return g_wubi_schema;
}

bool SetConfiguredWubiSchema(const std::string &schema)
{
    if (!metasequoia::wubi_profile_from_name(schema))
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "wubi_schema", EscapeTomlBasicString(schema)))
    {
        return false;
    }
    g_wubi_schema = schema;
    return true;
}

const std::string &GetConfiguredWubiZMode()
{
    return g_wubi_z_mode;
}

bool SetConfiguredWubiZMode(const std::string &mode)
{
    if (mode != "off" && mode != "wildcard")
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "wubi_z_mode", EscapeTomlBasicString(mode)))
    {
        return false;
    }
    g_wubi_z_mode = mode;
    return true;
}

bool GetConfiguredWubiMixedPinyin()
{
    return g_wubi_mixed_pinyin;
}

bool SetConfiguredWubiMixedPinyin(bool enabled)
{
    if (!WriteConfiguredValue("input", "wubi_mixed_pinyin", enabled ? "true" : "false"))
    {
        return false;
    }
    g_wubi_mixed_pinyin = enabled;
    return true;
}

bool GetConfiguredWubiCodeHint()
{
    return g_wubi_code_hint;
}

bool SetConfiguredWubiCodeHint(bool enabled)
{
    if (!WriteConfiguredValue("input", "wubi_code_hint", enabled ? "true" : "false"))
    {
        return false;
    }
    g_wubi_code_hint = enabled;
    return true;
}

bool GetConfiguredWubiFourCodeAutoCommit()
{
    return g_wubi_four_code_auto_commit;
}

bool SetConfiguredWubiFourCodeAutoCommit(bool enabled)
{
    if (!WriteConfiguredValue("input", "wubi_four_code_auto_commit", enabled ? "true" : "false"))
    {
        return false;
    }
    g_wubi_four_code_auto_commit = enabled;
    return true;
}

bool GetConfiguredWubiFifthCodeTopCommit()
{
    return g_wubi_fifth_code_top_commit;
}

bool SetConfiguredWubiFifthCodeTopCommit(bool enabled)
{
    if (!WriteConfiguredValue("input", "wubi_fifth_code_top_commit", enabled ? "true" : "false"))
    {
        return false;
    }
    g_wubi_fifth_code_top_commit = enabled;
    return true;
}

bool GetConfiguredEscapeKeepsSelectedWord()
{
    return g_escape_keeps_selected_word;
}

bool SetConfiguredEscapeKeepsSelectedWord(bool enabled)
{
    if (!WriteConfiguredValue("input", "escape_keeps_selected_word", enabled ? "true" : "false"))
    {
        return false;
    }
    g_escape_keeps_selected_word = enabled;
    return true;
}

bool GetConfiguredEnterLearnsEnglishWord()
{
    return g_enter_learns_english_word;
}

bool SetConfiguredEnterLearnsEnglishWord(bool enabled)
{
    if (!WriteConfiguredValue("input", "enter_learns_english_word", enabled ? "true" : "false"))
    {
        return false;
    }
    g_enter_learns_english_word = enabled;
    return true;
}

bool GetConfiguredEnglishCommitWithSpace()
{
    return g_english_commit_with_space;
}

bool SetConfiguredEnglishCommitWithSpace(bool enabled)
{
    if (!WriteConfiguredValue("input", "english_commit_with_space", enabled ? "true" : "false"))
    {
        return false;
    }
    g_english_commit_with_space = enabled;
    return true;
}

bool GetConfiguredChineseAsciiSpacing()
{
    return g_chinese_ascii_spacing;
}

bool SetConfiguredChineseAsciiSpacing(bool enabled)
{
    if (!WriteConfiguredValue("input", "chinese_ascii_spacing", enabled ? "true" : "false"))
    {
        return false;
    }
    g_chinese_ascii_spacing = enabled;
    return true;
}

bool GetConfiguredChineseAsciiSpacingWithinWord()
{
    return g_chinese_ascii_spacing_within_word;
}

bool SetConfiguredChineseAsciiSpacingWithinWord(bool enabled)
{
    if (!WriteConfiguredValue("input", "chinese_ascii_spacing_within_word", enabled ? "true" : "false"))
    {
        return false;
    }
    g_chinese_ascii_spacing_within_word = enabled;
    return true;
}

std::wstring FormatChineseAsciiSpacingWorkerPayload()
{
    return g_chinese_ascii_spacing ? L"1" : L"0";
}

namespace
{
// 末尾引导键此刻有没有用：末尾辅助码是引导键式（开着、不是紧跟式、没被直接辅助码盖住），或直接辅助码下开了
// 用引导键进入末尾辅助码。与设置页 EndTriggerKeysInUse 同一个判断。
bool EndHelpcodeLeaderKeysInUse()
{
    return (g_shuangpin_helpcode_enabled && !g_shuangpin_helpcode_direct && !g_shuangpin_direct_helpcode_enabled) ||
           (g_shuangpin_direct_helpcode_enabled && g_shuangpin_direct_helpcode_end_trigger);
}

bool MidHelpcodeLeaderKeysInUse()
{
    return g_shuangpin_mid_sentence_helpcode_enabled && !g_shuangpin_direct_helpcode_enabled;
}
} // namespace

bool IsConfiguredSemicolonHelpcodeLeaderInUse()
{
    return (EndHelpcodeLeaderKeysInUse() && g_shuangpin_helpcode_trigger_semicolon) ||
           (MidHelpcodeLeaderKeysInUse() && g_shuangpin_mid_sentence_helpcode_semicolon);
}

namespace ime_config_detail
{
void ReleaseSecondThirdSemicolonForHelpcode()
{
    // 辅助码的设置刚写成功；这一步失败时两边都开着，运行时引导键优先（见 FormatCandidateSelectKeysWorkerPayload）。
    if (g_second_third_semicolon_quote && IsConfiguredSemicolonHelpcodeLeaderInUse() &&
        WriteConfiguredValue("input", "second_third_semicolon_quote", "false"))
    {
        g_second_third_semicolon_quote = false;
    }
}
} // namespace ime_config_detail

bool GetConfiguredSecondThirdSemicolonQuote()
{
    return g_second_third_semicolon_quote;
}

bool SetConfiguredSecondThirdSemicolonQuote(bool enabled)
{
    // 与分号引导键互斥：勾上时把此刻生效的分号引导键（末尾、句中哪边占着就撤哪边）一起取消，一次写入。末尾
    // 一侧哪怕因此一个引导键都不剩也照撤，同句中引导键抢走末尾最后一个键的规则（SetHelpcodeTrigger）。
    const bool release_end = enabled && EndHelpcodeLeaderKeysInUse() && g_shuangpin_helpcode_trigger_semicolon;
    const bool release_mid = enabled && MidHelpcodeLeaderKeysInUse() && g_shuangpin_mid_sentence_helpcode_semicolon;
    std::vector<ConfigValueUpdate> updates;
    updates.push_back({"input", "second_third_semicolon_quote", enabled ? "true" : "false"});
    if (release_end)
        updates.push_back({"helpcode", "shuangpin_helpcode_trigger_semicolon", "false"});
    if (release_mid)
        updates.push_back({"helpcode", "shuangpin_mid_sentence_helpcode_semicolon", "false"});
    if (!WriteConfiguredValues(updates))
    {
        return false;
    }
    g_second_third_semicolon_quote = enabled;
    if (release_end)
        g_shuangpin_helpcode_trigger_semicolon = false;
    if (release_mid)
        g_shuangpin_mid_sentence_helpcode_semicolon = false;
    return true;
}

bool GetConfiguredSecondThirdShift()
{
    return g_second_third_shift;
}

bool SetConfiguredSecondThirdShift(bool enabled)
{
    if (!WriteConfiguredValue("input", "second_third_shift", enabled ? "true" : "false"))
    {
        return false;
    }
    g_second_third_shift = enabled;
    return true;
}

bool GetConfiguredSecondThirdCtrl()
{
    return g_second_third_ctrl;
}

bool SetConfiguredSecondThirdCtrl(bool enabled)
{
    if (!WriteConfiguredValue("input", "second_third_ctrl", enabled ? "true" : "false"))
    {
        return false;
    }
    g_second_third_ctrl = enabled;
    return true;
}

bool GetConfiguredQuanpinQuoteSelectsThird()
{
    return g_quanpin_quote_selects_third;
}

bool SetConfiguredQuanpinQuoteSelectsThird(bool enabled)
{
    if (!WriteConfiguredValue("input", "quanpin_quote_selects_third", enabled ? "true" : "false"))
    {
        return false;
    }
    g_quanpin_quote_selects_third = enabled;
    return true;
}

std::wstring FormatCandidateSelectKeysWorkerPayload()
{
    // 日语模式的候选键、注音的选字表各有自己的一套，二三候选键不进去。
    const SchemeType scheme = GetConfiguredActiveInputScheme();
    FanyImeCandidateSelectKeys::Selection selection;
    if (scheme != SchemeType::JapaneseRomaji && scheme != SchemeType::Zhuyin)
    {
        selection = {g_second_third_semicolon_quote, g_second_third_shift, g_second_third_ctrl};
    }
    // 全拼的单引号是隔音符（xi'an），另开了开关才让给第三候选。
    const bool quote_allowed = scheme != SchemeType::Quanpin || g_quanpin_quote_selects_third;
    unsigned flags = FanyImeCandidateSelectKeys::FlagsFor(selection, quote_allowed);
    // 设置里两者互斥；手改配置两边都开着时，双拼下分号归辅助码引导键，单引号照旧选第三候选。
    if (scheme == SchemeType::Shuangpin && IsConfiguredSemicolonHelpcodeLeaderInUse())
        flags &= ~FanyImeCandidateSelectKeys::kSemicolon;
    return std::wstring(1, FanyImeCandidateSelectKeys::PayloadFor<wchar_t>(flags));
}

const std::string &GetConfiguredShuangpinPreeditMode()
{
    return g_shuangpin_preedit_mode;
}

const std::string &GetConfiguredTsfPreeditStyle()
{
    return g_tsf_preedit_style;
}

bool SetConfiguredTsfPreeditStyle(const std::string &style)
{
    if (!GlobalSettings::isKnownTsfPreeditStyle(style))
    {
        return false;
    }
    if (!WriteConfiguredValue("appearance", "tsf_preedit_style", EscapeTomlBasicString(style)))
    {
        return false;
    }
    g_tsf_preedit_style = style;
    RefreshEffectiveTsfPreeditStyle();
    return true;
}

bool GetConfiguredTsfPreeditShuangpinQuanpin()
{
    return g_tsf_preedit_shuangpin_quanpin;
}

bool SetConfiguredTsfPreeditShuangpinQuanpin(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "tsf_preedit_shuangpin_quanpin", enabled ? "true" : "false"))
    {
        return false;
    }
    g_tsf_preedit_shuangpin_quanpin = enabled;
    RefreshEffectiveTsfPreeditStyle();
    return true;
}

namespace ime_config_detail
{
void RefreshEffectiveTsfPreeditStyle()
{
    // 原始按键样式下 TSF 自己显示按键缓冲，从不等 Server 的预编辑；双拼要显示转换后的全拼、
    // 或注音要显示转换后的繁体中文与未完注音符号（如「你好ㄇㄚ」而非原始 ASCII「su3cl3」）时，
    // 强制让 TSF 按分词样式等 Server 回包（见 BuildTsfPreedit）。
    const SchemeType active_scheme = GetConfiguredActiveInputScheme();
    const bool shuangpin_quanpin =
        g_tsf_preedit_shuangpin_quanpin && g_tsf_preedit_style == "raw" && active_scheme == SchemeType::Shuangpin;
    const bool zhuyin_server_preedit = active_scheme == SchemeType::Zhuyin;
    GlobalSettings::setTsfPreeditStyle((shuangpin_quanpin || zhuyin_server_preedit)
                                           ? std::string(GlobalSettings::TsfPreeditStyle::Pinyin)
                                           : g_tsf_preedit_style);
}
} // namespace ime_config_detail

bool GetConfiguredShuangpinHelpcodeEnabled()
{
    return g_shuangpin_helpcode_enabled;
}

bool SetConfiguredShuangpinHelpcodeEnabled(bool enabled)
{
    if (!WriteConfiguredValue("helpcode", "shuangpin_helpcode", enabled ? "true" : "false"))
    {
        return false;
    }
    g_shuangpin_helpcode_enabled = enabled;
    ime_config_detail::ReleaseSecondThirdSemicolonForHelpcode();
    return true;
}

bool GetConfiguredShuangpinHelpcodeDirect()
{
    return g_shuangpin_helpcode_direct;
}

bool SetConfiguredShuangpinHelpcodeDirect(bool enabled)
{
    if (!WriteConfiguredValue("helpcode", "shuangpin_helpcode_direct", enabled ? "true" : "false"))
    {
        return false;
    }
    g_shuangpin_helpcode_direct = enabled;
    ime_config_detail::ReleaseSecondThirdSemicolonForHelpcode();
    return true;
}

namespace
{
// 末尾辅助码（间接）与句中辅助码的同一个触发键。
struct HelpcodeTriggerPair
{
    const char *end_key;
    bool *end_value;
    const char *mid_key;
    bool *mid_value;
};

HelpcodeTriggerPair HelpcodeTriggerKeys(char trigger)
{
    switch (trigger)
    {
    case '`':
        return {"shuangpin_helpcode_trigger_backtick", &g_shuangpin_helpcode_trigger_backtick,
                "shuangpin_mid_sentence_helpcode_backtick", &g_shuangpin_mid_sentence_helpcode_backtick};
    case ';':
        return {"shuangpin_helpcode_trigger_semicolon", &g_shuangpin_helpcode_trigger_semicolon,
                "shuangpin_mid_sentence_helpcode_semicolon", &g_shuangpin_mid_sentence_helpcode_semicolon};
    default:
        return {"shuangpin_helpcode_trigger_uppercase", &g_shuangpin_helpcode_trigger_uppercase,
                "shuangpin_mid_sentence_helpcode_uppercase", &g_shuangpin_mid_sentence_helpcode_uppercase};
    }
}

int CountEndHelpcodeTriggers()
{
    return int(g_shuangpin_helpcode_trigger_backtick) + int(g_shuangpin_helpcode_trigger_semicolon) +
           int(g_shuangpin_helpcode_trigger_uppercase);
}

// 勾选或取消一个触发键（end 为 true 是末尾辅助码一侧）。两侧互斥：勾上时另一侧有同一个键就一并取消，哪怕
// 那是另一侧最后一个键——另一侧这时一个键都不剩，引导键不生效，等用户重新勾一个；末尾一侧自己取消不掉最后
// 一个。一次写入，失败时内存不动。
bool SetHelpcodeTrigger(char trigger, bool end, bool enabled)
{
    const HelpcodeTriggerPair keys = HelpcodeTriggerKeys(trigger);
    const char *key = end ? keys.end_key : keys.mid_key;
    bool *value = end ? keys.end_value : keys.mid_value;
    const char *other_key = end ? keys.mid_key : keys.end_key;
    bool *other_value = end ? keys.mid_value : keys.end_value;
    if (!enabled && end && *value && CountEndHelpcodeTriggers() == 1)
    {
        return false;
    }
    std::vector<ConfigValueUpdate> updates;
    updates.push_back({"helpcode", key, enabled ? "true" : "false"});
    const bool release_other = enabled && *other_value;
    if (release_other)
    {
        updates.push_back({"helpcode", other_key, "false"});
    }
    if (!WriteConfiguredValues(updates))
    {
        return false;
    }
    *value = enabled;
    if (release_other)
    {
        *other_value = false;
    }
    ime_config_detail::ReleaseSecondThirdSemicolonForHelpcode();
    return true;
}

bool EndHelpcodeIndirectActive()
{
    return g_shuangpin_helpcode_enabled && !g_shuangpin_helpcode_direct && !g_shuangpin_direct_helpcode_enabled;
}

bool MidSentenceHelpcodeIndirectActive()
{
    return g_shuangpin_mid_sentence_helpcode_enabled && !g_shuangpin_direct_helpcode_enabled;
}
} // namespace

bool GetConfiguredShuangpinHelpcodeTriggerBacktick()
{
    return g_shuangpin_helpcode_trigger_backtick;
}

bool SetConfiguredShuangpinHelpcodeTriggerBacktick(bool enabled)
{
    return SetHelpcodeTrigger('`', true, enabled);
}

bool GetConfiguredShuangpinHelpcodeTriggerSemicolon()
{
    return g_shuangpin_helpcode_trigger_semicolon;
}

bool SetConfiguredShuangpinHelpcodeTriggerSemicolon(bool enabled)
{
    return SetHelpcodeTrigger(';', true, enabled);
}

bool GetConfiguredShuangpinHelpcodeTriggerUppercase()
{
    return g_shuangpin_helpcode_trigger_uppercase;
}

bool SetConfiguredShuangpinHelpcodeTriggerUppercase(bool enabled)
{
    return SetHelpcodeTrigger('A', true, enabled);
}

bool IsConfiguredEndHelpcodeTrigger(wchar_t ch)
{
    if (!EndHelpcodeIndirectActive() || (ch != L'`' && ch != L';'))
    {
        return false;
    }
    const HelpcodeTriggerPair keys = HelpcodeTriggerKeys(static_cast<char>(ch));
    return *keys.end_value && !(MidSentenceHelpcodeIndirectActive() && *keys.mid_value);
}

bool IsConfiguredEndHelpcodeUppercaseTrigger()
{
    return EndHelpcodeIndirectActive() && g_shuangpin_helpcode_trigger_uppercase &&
           !IsConfiguredMidSentenceHelpcodeUppercaseTrigger();
}

std::wstring FormatEndHelpcodeTriggersWorkerPayload()
{
    const bool shuangpin = GetConfiguredActiveInputScheme() == SchemeType::Shuangpin;
    return std::wstring(
        1, FanyImeEndHelpcode::PayloadFor<wchar_t>(shuangpin && IsConfiguredEndHelpcodeTrigger(L'`'),
                                                   shuangpin && IsConfiguredEndHelpcodeTrigger(L';'),
                                                   shuangpin && IsConfiguredEndHelpcodeUppercaseTrigger()));
}

bool GetConfiguredShuangpinMidSentenceHelpcodeEnabled()
{
    return g_shuangpin_mid_sentence_helpcode_enabled;
}

bool SetConfiguredShuangpinMidSentenceHelpcodeEnabled(bool enabled)
{
    // 句中辅助码与直接辅助码互斥：开这个就先关掉那个，设置页随回推的配置快照一起更新。先关后开，
    // 写到一半失败时最多两个都关着，不会出现两个都开着。
    if (enabled && g_shuangpin_direct_helpcode_enabled)
    {
        if (!WriteConfiguredValue("helpcode", "shuangpin_direct_helpcode", "false"))
        {
            return false;
        }
        g_shuangpin_direct_helpcode_enabled = false;
    }
    if (!WriteConfiguredValue("helpcode", "shuangpin_mid_sentence_helpcode", enabled ? "true" : "false"))
    {
        return false;
    }
    g_shuangpin_mid_sentence_helpcode_enabled = enabled;
    ime_config_detail::ReleaseSecondThirdSemicolonForHelpcode();
    return true;
}

bool GetConfiguredShuangpinMidSentenceHelpcodeBacktick()
{
    return g_shuangpin_mid_sentence_helpcode_backtick;
}

bool SetConfiguredShuangpinMidSentenceHelpcodeBacktick(bool enabled)
{
    return SetHelpcodeTrigger('`', false, enabled);
}

bool GetConfiguredShuangpinMidSentenceHelpcodeSemicolon()
{
    return g_shuangpin_mid_sentence_helpcode_semicolon;
}

bool SetConfiguredShuangpinMidSentenceHelpcodeSemicolon(bool enabled)
{
    return SetHelpcodeTrigger(';', false, enabled);
}

bool GetConfiguredShuangpinMidSentenceHelpcodeUppercase()
{
    return g_shuangpin_mid_sentence_helpcode_uppercase;
}

bool SetConfiguredShuangpinMidSentenceHelpcodeUppercase(bool enabled)
{
    return SetHelpcodeTrigger('A', false, enabled);
}

bool IsConfiguredMidSentenceHelpcodeUppercaseTrigger()
{
    // 与反引号、分号同一套门控：直接辅助码接管辅码时句中辅助码的触发键都不生效。
    return g_shuangpin_mid_sentence_helpcode_enabled && g_shuangpin_mid_sentence_helpcode_uppercase &&
           !g_shuangpin_direct_helpcode_enabled;
}

std::wstring FormatMidSentenceHelpcodeUppercaseWorkerPayload()
{
    return IsConfiguredMidSentenceHelpcodeUppercaseTrigger() &&
                   GetConfiguredActiveInputScheme() == SchemeType::Shuangpin
               ? L"1"
               : L"0";
}

bool GetConfiguredShuangpinDirectHelpcodeEnabled()
{
    return g_shuangpin_direct_helpcode_enabled;
}

bool SetConfiguredShuangpinDirectHelpcodeEnabled(bool enabled)
{
    // 与句中辅助码互斥，规则同 SetConfiguredShuangpinMidSentenceHelpcodeEnabled。
    if (enabled && g_shuangpin_mid_sentence_helpcode_enabled)
    {
        if (!WriteConfiguredValue("helpcode", "shuangpin_mid_sentence_helpcode", "false"))
        {
            return false;
        }
        g_shuangpin_mid_sentence_helpcode_enabled = false;
    }
    if (!WriteConfiguredValue("helpcode", "shuangpin_direct_helpcode", enabled ? "true" : "false"))
    {
        return false;
    }
    g_shuangpin_direct_helpcode_enabled = enabled;
    ime_config_detail::ReleaseSecondThirdSemicolonForHelpcode();
    return true;
}

bool GetConfiguredShuangpinDirectHelpcodeSlash()
{
    return g_shuangpin_direct_helpcode_slash;
}

bool SetConfiguredShuangpinDirectHelpcodeSlash(bool enabled)
{
    // 至少留一个：设置页取消不掉最后一个，这里同样不收。
    if (!enabled && !g_shuangpin_direct_helpcode_uppercase)
    {
        return false;
    }
    if (!WriteConfiguredValue("helpcode", "shuangpin_direct_helpcode_slash", enabled ? "true" : "false"))
    {
        return false;
    }
    g_shuangpin_direct_helpcode_slash = enabled;
    return true;
}

bool GetConfiguredShuangpinDirectHelpcodeUppercase()
{
    return g_shuangpin_direct_helpcode_uppercase;
}

bool SetConfiguredShuangpinDirectHelpcodeUppercase(bool enabled)
{
    if (!enabled && !g_shuangpin_direct_helpcode_slash)
    {
        return false;
    }
    if (!WriteConfiguredValue("helpcode", "shuangpin_direct_helpcode_uppercase", enabled ? "true" : "false"))
    {
        return false;
    }
    g_shuangpin_direct_helpcode_uppercase = enabled;
    return true;
}

bool GetConfiguredShuangpinDirectHelpcodeEndTrigger()
{
    return g_shuangpin_direct_helpcode_end_trigger;
}

bool SetConfiguredShuangpinDirectHelpcodeEndTrigger(bool enabled)
{
    if (!WriteConfiguredValue("helpcode", "shuangpin_direct_helpcode_end_trigger", enabled ? "true" : "false"))
    {
        return false;
    }
    g_shuangpin_direct_helpcode_end_trigger = enabled;
    ime_config_detail::ReleaseSecondThirdSemicolonForHelpcode();
    return true;
}

bool IsConfiguredDirectHelpcodeEndTriggerActive()
{
    return g_shuangpin_direct_helpcode_enabled && g_shuangpin_direct_helpcode_end_trigger &&
           GetConfiguredActiveInputScheme() == SchemeType::Shuangpin;
}

bool IsConfiguredDirectHelpcodeEndTriggerKey(wchar_t ch)
{
    if (!IsConfiguredDirectHelpcodeEndTriggerActive())
    {
        return false;
    }
    return ch == L'`' ? g_shuangpin_helpcode_trigger_backtick : ch == L';' && g_shuangpin_helpcode_trigger_semicolon;
}

std::wstring FormatDirectHelpcodeEndTriggerWorkerPayload()
{
    return std::wstring(1,
                        FanyImeEndHelpcode::PayloadFor<wchar_t>(IsConfiguredDirectHelpcodeEndTriggerKey(L'`'),
                                                                IsConfiguredDirectHelpcodeEndTriggerKey(L';'), false));
}

std::wstring FormatDirectHelpcodeWorkerPayload()
{
    const bool enabled =
        g_shuangpin_direct_helpcode_enabled && GetConfiguredActiveInputScheme() == SchemeType::Shuangpin;
    return std::wstring(1, FanyImeDirectHelpcode::PayloadFor(enabled, g_shuangpin_direct_helpcode_slash));
}

bool IsConfiguredMidSentenceHelpcodeTrigger(wchar_t ch)
{
    // 直接辅助码开着时引擎不收反引号段（两套辅码会把同一个音节约束两遍），触发键跟着失效。
    if (!g_shuangpin_mid_sentence_helpcode_enabled || g_shuangpin_direct_helpcode_enabled)
    {
        return false;
    }
    return (ch == L'`' && g_shuangpin_mid_sentence_helpcode_backtick) ||
           (ch == L';' && g_shuangpin_mid_sentence_helpcode_semicolon);
}

std::wstring FormatMidSentenceHelpcodeWorkerPayload()
{
    // TSF 只需要知道反引号此刻有没有可能是编码键：开关开着、勾了反引号且正在用双拼。
    return IsConfiguredMidSentenceHelpcodeTrigger(L'`') && GetConfiguredActiveInputScheme() == SchemeType::Shuangpin
               ? L"1"
               : L"0";
}

std::wstring FormatMidSentenceHelpcodeSemicolonWorkerPayload()
{
    return IsConfiguredMidSentenceHelpcodeTrigger(L';') && GetConfiguredActiveInputScheme() == SchemeType::Shuangpin
               ? L"1"
               : L"0";
}

const std::string &GetConfiguredShuangpinHelpcodeSchema()
{
    return g_shuangpin_helpcode_schema;
}

bool SetConfiguredShuangpinHelpcodeSchema(const std::string &schema)
{
    if (!IsHelpcodeSchemaAvailable(schema))
        return false;
    if (!WriteConfiguredValue("helpcode", "shuangpin_helpcode_schema", EscapeTomlBasicString(schema)))
        return false;
    g_shuangpin_helpcode_schema = schema;
    return true;
}

bool GetConfiguredQuanpinHelpcodeEnabled()
{
    return g_quanpin_helpcode_enabled;
}

bool SetConfiguredQuanpinHelpcodeEnabled(bool enabled)
{
    if (!WriteConfiguredValue("helpcode", "quanpin_helpcode", enabled ? "true" : "false"))
    {
        return false;
    }
    g_quanpin_helpcode_enabled = enabled;
    return true;
}

namespace
{
struct PagingHelpcodeGroupKey
{
    const char *key = nullptr;
    bool *value = nullptr;
};

PagingHelpcodeGroupKey PagingHelpcodeKeyFor(unsigned group)
{
    switch (group)
    {
    case FanyImePagingHelpcode::kMinusEqual:
        return {"paging_helpcode_minus_equal", &g_paging_helpcode_minus_equal};
    case FanyImePagingHelpcode::kCommaPeriod:
        return {"paging_helpcode_comma_period", &g_paging_helpcode_comma_period};
    case FanyImePagingHelpcode::kBrackets:
        return {"paging_helpcode_brackets", &g_paging_helpcode_brackets};
    case FanyImePagingHelpcode::kTab:
        return {"paging_helpcode_tab", &g_paging_helpcode_tab};
    case FanyImePagingHelpcode::kPageUpDown:
        return {"paging_helpcode_page_up_down", &g_paging_helpcode_page_up_down};
    default:
        return {};
    }
}

// 这一组翻页键本身开着没有（general.paging_*）。翻页关掉的组，翻页触发辅助码也就无从谈起。
bool PagingGroupEnabled(unsigned group)
{
    switch (group)
    {
    case FanyImePagingHelpcode::kMinusEqual:
        return g_paging_minus_equal_enabled;
    case FanyImePagingHelpcode::kCommaPeriod:
        return g_paging_comma_period_enabled;
    case FanyImePagingHelpcode::kBrackets:
        return g_paging_brackets_enabled;
    case FanyImePagingHelpcode::kTab:
        return g_paging_tab_enabled;
    case FanyImePagingHelpcode::kPageUpDown:
        return g_paging_page_up_down_enabled;
    default:
        return false;
    }
}
} // namespace

bool GetConfiguredPagingHelpcodeGroup(unsigned group)
{
    const PagingHelpcodeGroupKey key = PagingHelpcodeKeyFor(group);
    return key.value != nullptr && *key.value;
}

bool SetConfiguredPagingHelpcodeGroup(unsigned group, bool enabled)
{
    const PagingHelpcodeGroupKey key = PagingHelpcodeKeyFor(group);
    if (key.value == nullptr || !WriteConfiguredValue("helpcode", key.key, enabled ? "true" : "false"))
    {
        return false;
    }
    *key.value = enabled;
    return true;
}

unsigned GetConfiguredPagingHelpcodeActiveGroups()
{
    // 双拼要有辅码可筛：双拼辅助码（末尾、句中触发方式都不影响）或万象式直接辅助码开着；全拼要开着全拼辅助码。
    // 与末尾、句中辅助码的触发键各自独立，不参与它们的互斥分配。
    const SchemeType scheme = GetConfiguredActiveInputScheme();
    const bool helpcode_available = scheme == SchemeType::Shuangpin
                                        ? g_shuangpin_helpcode_enabled || g_shuangpin_direct_helpcode_enabled
                                    : scheme == SchemeType::Quanpin ? g_quanpin_helpcode_enabled
                                                                    : false;
    if (!helpcode_available)
    {
        return 0u;
    }
    unsigned groups = 0u;
    for (const unsigned group :
         {FanyImePagingHelpcode::kMinusEqual, FanyImePagingHelpcode::kCommaPeriod, FanyImePagingHelpcode::kBrackets,
          FanyImePagingHelpcode::kTab, FanyImePagingHelpcode::kPageUpDown})
    {
        if (GetConfiguredPagingHelpcodeGroup(group) && PagingGroupEnabled(group))
        {
            groups |= group;
        }
    }
    return groups;
}

bool IsConfiguredPagingHelpcodeKey(unsigned virtual_key)
{
    const unsigned group = FanyImePagingHelpcode::GroupForKey(virtual_key);
    return group != 0u && (GetConfiguredPagingHelpcodeActiveGroups() & group) != 0u;
}

std::wstring FormatPagingHelpcodeWorkerPayload()
{
    return std::wstring(1, FanyImePagingHelpcode::PayloadFor<wchar_t>(GetConfiguredPagingHelpcodeActiveGroups()));
}

bool GetConfiguredQuanpinAutocorrectTransposition()
{
    return g_quanpin_autocorrect_transposition;
}

bool SetConfiguredQuanpinAutocorrectTransposition(bool enabled)
{
    if (!WriteConfiguredValue("quanpin", "autocorrect_transposition", enabled ? "true" : "false"))
    {
        return false;
    }
    g_quanpin_autocorrect_transposition = enabled;
    return true;
}

bool GetConfiguredQuanpinAutocorrectNeighbor()
{
    return g_quanpin_autocorrect_neighbor;
}

bool SetConfiguredQuanpinAutocorrectNeighbor(bool enabled)
{
    if (!WriteConfiguredValue("quanpin", "autocorrect_neighbor", enabled ? "true" : "false"))
    {
        return false;
    }
    g_quanpin_autocorrect_neighbor = enabled;
    return true;
}

bool GetConfiguredQuanpinAutocorrectDeletion()
{
    return g_quanpin_autocorrect_deletion;
}

bool SetConfiguredQuanpinAutocorrectDeletion(bool enabled)
{
    if (!WriteConfiguredValue("quanpin", "autocorrect_deletion", enabled ? "true" : "false"))
    {
        return false;
    }
    g_quanpin_autocorrect_deletion = enabled;
    return true;
}

bool GetConfiguredQuanpinAutocorrectInsertion()
{
    return g_quanpin_autocorrect_insertion;
}

bool SetConfiguredQuanpinAutocorrectInsertion(bool enabled)
{
    if (!WriteConfiguredValue("quanpin", "autocorrect_insertion", enabled ? "true" : "false"))
    {
        return false;
    }
    g_quanpin_autocorrect_insertion = enabled;
    return true;
}

bool GetConfiguredQuanpinAutocorrectMarker()
{
    return g_quanpin_autocorrect_marker;
}

bool SetConfiguredQuanpinAutocorrectMarker(bool enabled)
{
    if (!WriteConfiguredValue("quanpin", "autocorrect_marker", enabled ? "true" : "false"))
    {
        return false;
    }
    g_quanpin_autocorrect_marker = enabled;
    return true;
}

bool GetConfiguredFuzzyPinyinEnabled()
{
    return g_fuzzy_pinyin_enabled;
}

bool SetConfiguredFuzzyPinyinEnabled(bool enabled)
{
    // 首次启用播种：出厂态第一次开总开关，11 条规则全部置 true 并持久化；之后总开关的
    // 任何翻动只写总开关一个键，用户修剪过的选择在临时停用/恢复间原样保留。不能拿
    // 「规则位全零」当首次信号——用户故意全部取消勾选后位图同样是零，无标记会把每次
    // 开启都误判成首次启用，反复改写用户的空选择。
    if (enabled && !g_fuzzy_seeded)
    {
        std::vector<ConfigValueUpdate> updates;
        updates.reserve(std::size(kFuzzyPinyinRuleKeys) + 2);
        updates.push_back({"input", "fuzzy_pinyin", "true"});
        updates.push_back({"input", "fuzzy_seeded", "true"});
        for (const auto &entry : kFuzzyPinyinRuleKeys)
            updates.push_back({"input", entry.key, "true"});
        // 一次批量写：WriteConfiguredValues 走单文件临时改名，无部分失败态。
        if (!WriteConfiguredValues(updates))
            return false;
        g_fuzzy_pinyin_enabled = true;
        g_fuzzy_seeded = true;
        for (const auto &entry : kFuzzyPinyinRuleKeys)
            g_fuzzy_pinyin_rules |= static_cast<std::uint32_t>(entry.rule);
        return true;
    }
    if (!WriteConfiguredValue("input", "fuzzy_pinyin", enabled ? "true" : "false"))
        return false;
    g_fuzzy_pinyin_enabled = enabled;
    return true;
}

// The master switch is gated here and nowhere else: sessions see all-zero rules while it is
// off, and the cached rule bits survive the toggle so re-enabling restores the prior choice.
metasequoia::FuzzyPinyinOptions GetConfiguredFuzzyPinyinOptions()
{
    metasequoia::FuzzyPinyinOptions options;
    if (g_fuzzy_pinyin_enabled)
        options.rules = g_fuzzy_pinyin_rules;
    return options;
}

metasequoia::FuzzyPinyinOptions GetConfiguredFuzzyPinyinRuleStates()
{
    metasequoia::FuzzyPinyinOptions options;
    options.rules = g_fuzzy_pinyin_rules;
    return options;
}

bool SetConfiguredFuzzyPinyinRule(const std::string &key, bool enabled)
{
    const FuzzyPinyinRuleKey *entry = nullptr;
    for (const auto &candidate : kFuzzyPinyinRuleKeys)
    {
        if (key == candidate.key)
        {
            entry = &candidate;
            break;
        }
    }
    if (!entry)
        return false;
    const auto bit = static_cast<std::uint32_t>(entry->rule);
    if (!WriteConfiguredValue("input", entry->key, enabled ? "true" : "false"))
        return false;
    if (enabled)
        g_fuzzy_pinyin_rules |= bit;
    else
        g_fuzzy_pinyin_rules &= ~bit;
    return true;
}

bool GetConfiguredFuzzyPinyinHint()
{
    return g_fuzzy_pinyin_hint;
}

bool SetConfiguredFuzzyPinyinHint(bool enabled)
{
    if (!WriteConfiguredValue("input", "fuzzy_pinyin_hint", enabled ? "true" : "false"))
    {
        return false;
    }
    g_fuzzy_pinyin_hint = enabled;
    return true;
}

const std::string &GetConfiguredQuanpinHelpcodeSchema()
{
    return g_quanpin_helpcode_schema;
}

bool SetConfiguredQuanpinHelpcodeSchema(const std::string &schema)
{
    if (!IsHelpcodeSchemaAvailable(schema))
        return false;
    if (!WriteConfiguredValue("helpcode", "quanpin_helpcode_schema", EscapeTomlBasicString(schema)))
        return false;
    g_quanpin_helpcode_schema = schema;
    return true;
}

std::vector<CustomHelpcodeSchemaInfo> GetCustomHelpcodeSchemas()
{
    std::vector<CustomHelpcodeSchemaInfo> result;
    for (const auto &schema : HelpcodeUtils::list_custom_helpcode_schemas(metasequoia::data_directory()))
    {
        const std::string &name = schema.name.empty() ? schema.name_en : schema.name;
        const std::string &name_en = schema.name_en.empty() ? schema.name : schema.name_en;
        result.push_back(
            {schema.schema, name.empty() ? schema.file_stem : name, name_en.empty() ? schema.file_stem : name_en});
    }
    return result;
}

std::string GetCustomHelpcodeDirectory()
{
    return metasequoia::path_to_utf8(HelpcodeUtils::custom_helpcode_directory(metasequoia::data_directory()));
}

bool GetConfiguredShowShuangpinHelpcodeInCandidateWindow()
{
    return g_show_shuangpin_helpcode_in_candidate_window;
}

bool SetConfiguredShowShuangpinHelpcodeInCandidateWindow(bool enabled)
{
    if (!WriteConfiguredValue("helpcode", "show_sp_helpcode_in_candidate_window", enabled ? "true" : "false"))
    {
        return false;
    }
    g_show_shuangpin_helpcode_in_candidate_window = enabled;
    return true;
}

bool IsConfiguredShuangpinHelpcodeHintShown()
{
    // shuangpin_helpcode 只管末尾辅助码；只开句中辅助码（引导键或直接）时同样要在候选上看辅码。
    return g_show_shuangpin_helpcode_in_candidate_window &&
           (g_shuangpin_helpcode_enabled || g_shuangpin_mid_sentence_helpcode_enabled ||
            g_shuangpin_direct_helpcode_enabled);
}

bool GetConfiguredShowQuanpinHelpcodeInCandidateWindow()
{
    return g_show_quanpin_helpcode_in_candidate_window;
}

bool SetConfiguredShowQuanpinHelpcodeInCandidateWindow(bool enabled)
{
    if (!WriteConfiguredValue("helpcode", "show_qp_helpcode_in_candidate_window", enabled ? "true" : "false"))
    {
        return false;
    }
    g_show_quanpin_helpcode_in_candidate_window = enabled;
    return true;
}

const std::string &GetConfiguredInputMode()
{
    return g_input_mode;
}

bool SetConfiguredInputMode(const std::string &mode)
{
    if (mode != "chinese" && mode != "japanese")
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "mode", EscapeTomlBasicString(mode)))
    {
        return false;
    }
    g_input_mode = mode;
    g_configured_input_mode_japanese.store(mode == "japanese", std::memory_order_relaxed);
    // Choosing a language in settings is where the next language switch starts
    // from; the target setting itself is independent of it.
    g_active_input_mode.store(ActiveInputMode::Configured, std::memory_order_relaxed);
    RefreshEffectiveTsfPreeditStyle();
    NotifyImeServerInputSchemeChanged();
    return true;
}

FanyImeMultilingualInput::Target GetConfiguredLanguageSwitchTarget()
{
    return g_language_switch_target.load(std::memory_order_relaxed);
}

bool SetConfiguredLanguageSwitchTarget(FanyImeMultilingualInput::Target target)
{
    if (!WriteConfiguredValue("keybindings", "language_switch_target",
                              EscapeTomlBasicString(FanyImeMultilingualInput::TargetConfigName(target))))
    {
        return false;
    }
    if (g_language_switch_target.exchange(target, std::memory_order_relaxed) != target)
    {
        g_active_input_mode.store(ActiveInputMode::Configured, std::memory_order_relaxed);
    }
    RefreshEffectiveTsfPreeditStyle();
    return true;
}

const std::string &GetActiveInputMode()
{
    static const std::string chinese = "chinese";
    static const std::string japanese = "japanese";
    switch (g_active_input_mode.load(std::memory_order_relaxed))
    {
    case ActiveInputMode::Chinese:
        return chinese;
    case ActiveInputMode::Japanese:
        return japanese;
    default:
        // Never hand out g_input_mode itself: a config reload on another
        // thread may reassign it while the key thread compares the result.
        return g_configured_input_mode_japanese.load(std::memory_order_relaxed) ? japanese : chinese;
    }
}

bool SetActiveInputMode(const std::string &mode, bool direct_shortcut)
{
    const bool native_switch_allowed =
        direct_shortcut ? GetConfiguredJapaneseShortcutEnabled()
                        : GetConfiguredLanguageSwitchTarget() != FanyImeMultilingualInput::Target::Follow;
    if (!native_switch_allowed || (mode != "chinese" && mode != "japanese"))
    {
        return false;
    }
    g_active_input_mode.store(mode == "japanese" ? ActiveInputMode::Japanese : ActiveInputMode::Chinese,
                              std::memory_order_relaxed);
    RefreshEffectiveTsfPreeditStyle();
    return true;
}

const std::string &GetConfiguredJapaneseSchema()
{
    static const std::string romaji = "romaji", kana = "jis_kana";
    return g_japanese_kana_layout.load() ? kana : romaji;
}

bool GetConfiguredJapaneseEditByKana()
{
    return g_japanese_edit_by_kana.load();
}

bool SetConfiguredJapaneseEditByKana(bool enabled)
{
    if (!WriteConfiguredValue("input", "japanese_edit_by_kana", enabled ? "true" : "false"))
        return false;
    g_japanese_edit_by_kana.store(enabled);
    return true;
}

bool GetConfiguredJapaneseCommaPeriodPaging()
{
    return g_japanese_comma_period_paging.load();
}

bool SetConfiguredJapaneseCommaPeriodPaging(bool enabled)
{
    if (!WriteConfiguredValue("input", "japanese_comma_period_paging", enabled ? "true" : "false"))
        return false;
    g_japanese_comma_period_paging.store(enabled);
    return true;
}

bool JapaneseCommaPeriodPagingActive()
{
    return GetConfiguredJapaneseCommaPeriodPaging() && GetConfiguredPagingCommaPeriodEnabled();
}

bool GetConfiguredJapaneseBracketCandidates()
{
    return g_japanese_bracket_candidates.load();
}

bool SetConfiguredJapaneseBracketCandidates(bool enabled)
{
    if (!WriteConfiguredValue("input", "japanese_bracket_candidates", enabled ? "true" : "false"))
        return false;
    g_japanese_bracket_candidates.store(enabled);
    return true;
}

japanese::PreeditStyle GetConfiguredJapanesePreeditStyle(bool candidate_window)
{
    return (candidate_window ? g_japanese_candidate_style : g_japanese_inline_style).load();
}

bool SetConfiguredJapanesePreeditStyle(bool candidate_window, const std::string &value)
{
    const auto style = japanese::ParsePreeditStyle(value);
    if (japanese::PreeditStyleName(style) != value ||
        !WriteConfiguredValue("input", candidate_window ? "japanese_candidate_style" : "japanese_inline_style",
                              EscapeTomlBasicString(value)))
        return false;
    (candidate_window ? g_japanese_candidate_style : g_japanese_inline_style).store(style);
    return true;
}

bool SetConfiguredJapaneseSchema(const std::string &schema)
{
    if (schema != "romaji" && schema != "jis_kana")
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "japanese_schema", EscapeTomlBasicString(schema)))
    {
        return false;
    }
    g_japanese_kana_layout.store(schema == "jis_kana");
    NotifyImeServerInputSchemeChanged();
    return true;
}

const FrequencyAdjustmentConfig &GetConfiguredFrequencyAdjustment()
{
    return g_frequency_adjustment;
}

bool SetConfiguredFrequencyAdjustmentString(const std::string &key, const std::string &value)
{
    if ((key != "mode" && key != "wubi_mode" && key != "japanese_mode") ||
        (value != "disabled" && value != "pin" && value != "halve" && value != "linear" && value != "promote") ||
        !WriteConfiguredValue("frequency_adjustment", key, EscapeTomlBasicString(value)))
        return false;
    if (key == "japanese_mode")
        g_frequency_adjustment.japanese_mode = value;
    else if (key == "wubi_mode")
        g_frequency_adjustment.wubi_mode = value;
    else
        g_frequency_adjustment.mode = value;
    return true;
}

bool SetConfiguredFrequencyAdjustmentInt(const std::string &key, int value)
{
    if ((key != "trigger_count" && key != "linear_step") || value < 1 || value > 10 ||
        !WriteConfiguredValue("frequency_adjustment", key, std::to_string(value)))
        return false;
    if (key == "trigger_count")
        g_frequency_adjustment.trigger_count = value;
    else
        g_frequency_adjustment.linear_step = value;
    return true;
}
