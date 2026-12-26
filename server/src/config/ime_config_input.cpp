// 输入方案与输入行为配置：方案、中日文模式、简繁、中英切换键、双拼与五笔方案、上屏样式、辅助码、全拼纠错、模糊音和调频。
#include "config/bool_config_items.h"
#include "config/config_rules.h"
#include "config/ime_config_internal.h"
#include "config/value_config_items.h"
#include <optional>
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
    return CurrentImeSettings()->input_scheme;
}

SchemeType GetConfiguredActiveInputScheme()
{
    return ActiveInputScheme(*CurrentImeSettings());
}

std::string GetConfiguredInputSchemeName()
{
    switch (CurrentImeSettings()->input_scheme)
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
    if (!StoreSetting("input", "schema", EscapeTomlBasicString(scheme), &ImeSettings::input_scheme,
                      ParseScheme(scheme)))
    {
        return false;
    }
    RefreshEffectiveTsfPreeditStyle();
    NotifyImeServerInputSchemeChanged();
    return true;
}

bool IsZhuyinDictionaryAvailable()
{
    std::error_code ec;
    return std::filesystem::is_regular_file(metasequoia::data_file_path(metasequoia::zhuyin::kDefaultFilename), ec);
}

std::string GetConfiguredCharacterSet()
{
    return CurrentImeSettings()->character_set;
}

bool SetConfiguredCharacterSet(const std::string &character_set)
{
    if (character_set != "simplified" && character_set != "traditional")
    {
        return false;
    }
    if (!StoreSetting("input", "character_set", EscapeTomlBasicString(character_set), &ImeSettings::character_set,
                      character_set))
    {
        return false;
    }
    // Marshal toolbar refreshes to their owner thread. Settings
    // in a separate process reaches the same refresh through ConfigChanged.
    NotifyImeServer(WM_REFRESH_CHARACTER_SET, L"ConfigChanged");
    return true;
}

bool GetConfiguredJapaneseShortcutEnabled()
{
    return CurrentImeSettings()->japanese_shortcut_enabled;
}
bool SetConfiguredJapaneseShortcutEnabled(bool enabled)
{
    bool was_enabled = false;
    const bool stored = EditImeSettings([&](ImeSettings &settings) {
        if (!WriteConfiguredValue("keybindings", "toggle_japanese_ctrl_shift_r", enabled ? "true" : "false"))
            return false;
        was_enabled = settings.japanese_shortcut_enabled;
        settings.japanese_shortcut_enabled = enabled;
        return true;
    });
    if (!stored)
        return false;
    // Without the shortcut or a Chinese-Japanese target nothing can switch back, so drop the runtime language.
    if (was_enabled && !enabled && GetConfiguredLanguageSwitchTarget() == FanyImeMultilingualInput::Target::Follow)
    {
        g_active_input_mode.store(ActiveInputMode::Configured, std::memory_order_relaxed);
        RefreshEffectiveTsfPreeditStyle();
    }
    return true;
}

bool GetConfiguredCharacterSetShortcutEnabled()
{
    return CurrentImeSettings()->character_set_shortcut_enabled;
}

bool SetConfiguredCharacterSetShortcutEnabled(bool enabled)
{
    return StoreSetting("keybindings", "toggle_character_set_ctrl_shift_f", enabled ? "true" : "false",
                        &ImeSettings::character_set_shortcut_enabled, enabled);
}

bool GetConfiguredPinyinCommitShortcutEnabled()
{
    return CurrentImeSettings()->commit_pinyin_shift_enter_enabled;
}

bool SetConfiguredPinyinCommitShortcutEnabled(bool enabled)
{
    return StoreSetting("keybindings", "commit_pinyin_shift_enter", enabled ? "true" : "false",
                        &ImeSettings::commit_pinyin_shift_enter_enabled, enabled);
}

std::string GetConfiguredDefaultImeMode()
{
    return CurrentImeSettings()->default_ime_mode;
}

bool SetConfiguredDefaultImeMode(const std::string &mode)
{
    if (mode != "chinese" && mode != "english")
    {
        return false;
    }
    return StoreSetting("input", "default_ime_mode", EscapeTomlBasicString(mode), &ImeSettings::default_ime_mode, mode);
}

bool IsConfiguredImeModeScopeGlobal()
{
    return GetConfiguredChoice(ChoiceConfig::ImeModeScope) == "global";
}

bool GetConfiguredSwitchLanguageShiftEnabled()
{
    return CurrentImeSettings()->switch_language_shift_enabled;
}

bool SetConfiguredSwitchLanguageShiftEnabled(bool enabled)
{
    return StoreSetting("keybindings", "switch_language_shift", enabled ? "true" : "false",
                        &ImeSettings::switch_language_shift_enabled, enabled);
}

bool GetConfiguredSwitchLanguageCtrlEnabled()
{
    return CurrentImeSettings()->switch_language_ctrl_enabled;
}

bool SetConfiguredSwitchLanguageCtrlEnabled(bool enabled)
{
    return StoreSetting("keybindings", "switch_language_ctrl", enabled ? "true" : "false",
                        &ImeSettings::switch_language_ctrl_enabled, enabled);
}

bool GetConfiguredSwitchLanguageCtrlAltSpaceEnabled()
{
    return CurrentImeSettings()->switch_language_ctrl_alt_space_enabled;
}

bool SetConfiguredSwitchLanguageCtrlAltSpaceEnabled(bool enabled)
{
    return StoreSetting("keybindings", "switch_language_ctrl_alt_space", enabled ? "true" : "false",
                        &ImeSettings::switch_language_ctrl_alt_space_enabled, enabled);
}

InputStateShortcutValues GetConfiguredInputStateShortcuts()
{
    return CurrentImeSettings()->input_state_shortcuts;
}

bool SetConfiguredInputStateShortcut(std::size_t index, const std::string &binding)
{
    using namespace FanyImeInputStateShortcuts;
    if (index >= Definitions.size())
        return false;
    return EditImeSettings([&](ImeSettings &settings) {
        if (!Validate(index, binding, InputStateShortcutViews(settings.input_state_shortcuts)).empty() ||
            !WriteConfiguredValue("keybindings", std::string(Definitions[index].key), EscapeTomlBasicString(binding)))
            return false;
        settings.input_state_shortcuts[index] = binding;
        return true;
    });
}

std::string GetConfiguredShuangpinSchema()
{
    return CurrentImeSettings()->shuangpin_schema;
}

bool IsConfiguredShuangpinSemicolonFinal()
{
    return ShuangpinProfileUsesSemicolonFinal(GetShuangpinProfile(CurrentImeSettings()->shuangpin_schema));
}

bool SetConfiguredShuangpinSchema(const std::string &schema)
{
    if (!LoadShuangpinSchema(schema))
    {
        return false;
    }
    return StoreSetting("input", "shuangpin_schema", EscapeTomlBasicString(schema), &ImeSettings::shuangpin_schema,
                        schema);
}

std::string GetConfiguredWubiSchema()
{
    return CurrentImeSettings()->wubi_schema;
}

bool SetConfiguredWubiSchema(const std::string &schema)
{
    if (!metasequoia::wubi_profile_from_name(schema))
    {
        return false;
    }
    return StoreSetting("input", "wubi_schema", EscapeTomlBasicString(schema), &ImeSettings::wubi_schema, schema);
}

const std::string &GetConfiguredWubiZMode()
{
    return GetConfiguredChoice(ChoiceConfig::WubiZMode);
}

bool GetConfiguredWubiMixedPinyin()
{
    return GetConfiguredBool(BoolConfig::WubiMixedPinyin);
}

bool GetConfiguredWubiCodeHint()
{
    return GetConfiguredBool(BoolConfig::WubiCodeHint);
}

bool GetConfiguredWubiFourCodeAutoCommit()
{
    return GetConfiguredBool(BoolConfig::WubiFourCodeAutoCommit);
}

bool GetConfiguredWubiFifthCodeTopCommit()
{
    return GetConfiguredBool(BoolConfig::WubiFifthCodeTopCommit);
}

bool GetConfiguredEscapeKeepsSelectedWord()
{
    return GetConfiguredBool(BoolConfig::EscapeKeepsSelectedWord);
}

bool GetConfiguredEnterLearnsEnglishWord()
{
    return GetConfiguredBool(BoolConfig::EnterLearnsEnglishWord);
}

bool GetConfiguredEnglishCommitWithSpace()
{
    return GetConfiguredBool(BoolConfig::EnglishCommitWithSpace);
}

bool GetConfiguredChineseAsciiSpacing()
{
    return GetConfiguredBool(BoolConfig::ChineseAsciiSpacing);
}

bool GetConfiguredChineseAsciiSpacingWithinWord()
{
    return GetConfiguredBool(BoolConfig::ChineseAsciiSpacingWithinWord);
}

std::wstring FormatChineseAsciiSpacingWorkerPayload()
{
    return GetConfiguredBool(BoolConfig::ChineseAsciiSpacing) ? L"1" : L"0";
}

namespace
{
// 末尾引导键此刻有没有用：末尾辅助码是引导键式（开着、不是紧跟式、没被直接辅助码盖住），或直接辅助码下开了
// 用引导键进入末尾辅助码。与设置页 EndTriggerKeysInUse 同一个判断。
bool EndHelpcodeLeaderKeysInUse(const ImeSettings &settings)
{
    return (settings.shuangpin_helpcode_enabled && !settings.shuangpin_helpcode_direct &&
            !settings.shuangpin_direct_helpcode_enabled) ||
           (settings.shuangpin_direct_helpcode_enabled && settings.shuangpin_direct_helpcode_end_trigger);
}

bool MidHelpcodeLeaderKeysInUse(const ImeSettings &settings)
{
    return settings.shuangpin_mid_sentence_helpcode_enabled && !settings.shuangpin_direct_helpcode_enabled;
}

bool SemicolonHelpcodeLeaderInUse(const ImeSettings &settings)
{
    return (EndHelpcodeLeaderKeysInUse(settings) && settings.shuangpin_helpcode_trigger_semicolon) ||
           (MidHelpcodeLeaderKeysInUse(settings) && settings.shuangpin_mid_sentence_helpcode_semicolon);
}
} // namespace

bool IsConfiguredSemicolonHelpcodeLeaderInUse()
{
    return SemicolonHelpcodeLeaderInUse(*CurrentImeSettings());
}

namespace ime_config_detail
{
void ReleaseSecondThirdSemicolonForHelpcode(ImeSettings &settings)
{
    // 辅助码的设置刚写成功；这一步失败时两边都开着，运行时引导键优先（见 FormatCandidateSelectKeysWorkerPayload）。
    if (settings.second_third_semicolon_quote && SemicolonHelpcodeLeaderInUse(settings) &&
        WriteConfiguredValue("input", "second_third_semicolon_quote", "false"))
    {
        settings.second_third_semicolon_quote = false;
    }
}
} // namespace ime_config_detail

namespace
{
bool StoreHelpcodeSwitch(const char *key, bool ImeSettings::*field, bool enabled)
{
    return EditImeSettings([&](ImeSettings &settings) {
        if (!WriteConfiguredValue("helpcode", key, enabled ? "true" : "false"))
            return false;
        settings.*field = enabled;
        ReleaseSecondThirdSemicolonForHelpcode(settings);
        return true;
    });
}
} // namespace

bool GetConfiguredSecondThirdSemicolonQuote()
{
    return CurrentImeSettings()->second_third_semicolon_quote;
}

bool SetConfiguredSecondThirdSemicolonQuote(bool enabled)
{
    return EditImeSettings([enabled](ImeSettings &settings) {
        // 与分号引导键互斥：勾上时把此刻生效的分号引导键（末尾、句中哪边占着就撤哪边）一起取消，一次写入。末尾
        // 一侧哪怕因此一个引导键都不剩也照撤，同句中引导键抢走末尾最后一个键的规则（SetHelpcodeTrigger）。
        const bool release_end =
            enabled && EndHelpcodeLeaderKeysInUse(settings) && settings.shuangpin_helpcode_trigger_semicolon;
        const bool release_mid =
            enabled && MidHelpcodeLeaderKeysInUse(settings) && settings.shuangpin_mid_sentence_helpcode_semicolon;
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
        settings.second_third_semicolon_quote = enabled;
        if (release_end)
            settings.shuangpin_helpcode_trigger_semicolon = false;
        if (release_mid)
            settings.shuangpin_mid_sentence_helpcode_semicolon = false;
        return true;
    });
}

std::wstring FormatCandidateSelectKeysWorkerPayload()
{
    // 日语模式的候选键、注音的选字表各有自己的一套，二三候选键不进去。
    const auto settings = CurrentImeSettings();
    const SchemeType scheme = ActiveInputScheme(*settings);
    FanyImeCandidateSelectKeys::Selection selection;
    if (scheme != SchemeType::JapaneseRomaji && scheme != SchemeType::Zhuyin)
    {
        selection = {settings->second_third_semicolon_quote, GetConfiguredBool(BoolConfig::SecondThirdShift),
                     GetConfiguredBool(BoolConfig::SecondThirdCtrl)};
    }
    // 全拼的单引号是隔音符（xi'an），另开了开关才让给第三候选。
    const bool quote_allowed = scheme != SchemeType::Quanpin || GetConfiguredBool(BoolConfig::QuanpinQuoteSelectsThird);
    unsigned flags = FanyImeCandidateSelectKeys::FlagsFor(selection, quote_allowed);
    // 设置里两者互斥；手改配置两边都开着时，双拼下分号归辅助码引导键，单引号照旧选第三候选。
    if (scheme == SchemeType::Shuangpin && SemicolonHelpcodeLeaderInUse(*settings))
        flags &= ~FanyImeCandidateSelectKeys::kSemicolon;
    return std::wstring(1, FanyImeCandidateSelectKeys::PayloadFor<wchar_t>(flags));
}

std::string GetConfiguredShuangpinPreeditMode()
{
    return CurrentImeSettings()->shuangpin_preedit_mode;
}

std::string GetConfiguredTsfPreeditStyle()
{
    return CurrentImeSettings()->tsf_preedit_style;
}

bool SetConfiguredTsfPreeditStyle(const std::string &style)
{
    if (!GlobalSettings::isKnownTsfPreeditStyle(style))
    {
        return false;
    }
    if (!StoreSetting("appearance", "tsf_preedit_style", EscapeTomlBasicString(style), &ImeSettings::tsf_preedit_style,
                      style))
    {
        return false;
    }
    RefreshEffectiveTsfPreeditStyle();
    return true;
}

bool GetConfiguredTsfPreeditShuangpinQuanpin()
{
    return CurrentImeSettings()->tsf_preedit_shuangpin_quanpin;
}

bool SetConfiguredTsfPreeditShuangpinQuanpin(bool enabled)
{
    if (!StoreSetting("appearance", "tsf_preedit_shuangpin_quanpin", enabled ? "true" : "false",
                      &ImeSettings::tsf_preedit_shuangpin_quanpin, enabled))
    {
        return false;
    }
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
    const auto settings = CurrentImeSettings();
    const SchemeType active_scheme = ActiveInputScheme(*settings);
    const bool shuangpin_quanpin = settings->tsf_preedit_shuangpin_quanpin && settings->tsf_preedit_style == "raw" &&
                                   active_scheme == SchemeType::Shuangpin;
    const bool zhuyin_server_preedit = active_scheme == SchemeType::Zhuyin;
    GlobalSettings::setTsfPreeditStyle((shuangpin_quanpin || zhuyin_server_preedit)
                                           ? std::string(GlobalSettings::TsfPreeditStyle::Pinyin)
                                           : settings->tsf_preedit_style);
}
} // namespace ime_config_detail

bool GetConfiguredShuangpinHelpcodeEnabled()
{
    return CurrentImeSettings()->shuangpin_helpcode_enabled;
}

bool SetConfiguredShuangpinHelpcodeEnabled(bool enabled)
{
    return StoreHelpcodeSwitch("shuangpin_helpcode", &ImeSettings::shuangpin_helpcode_enabled, enabled);
}

bool GetConfiguredShuangpinHelpcodeDirect()
{
    return CurrentImeSettings()->shuangpin_helpcode_direct;
}

bool SetConfiguredShuangpinHelpcodeDirect(bool enabled)
{
    return StoreHelpcodeSwitch("shuangpin_helpcode_direct", &ImeSettings::shuangpin_helpcode_direct, enabled);
}

namespace
{
// 末尾辅助码（间接）与句中辅助码的同一个触发键。
struct HelpcodeTriggerPair
{
    const char *end_key;
    bool ImeSettings::*end_value;
    const char *mid_key;
    bool ImeSettings::*mid_value;
};

HelpcodeTriggerPair HelpcodeTriggerKeys(char trigger)
{
    switch (trigger)
    {
    case '`':
        return {"shuangpin_helpcode_trigger_backtick", &ImeSettings::shuangpin_helpcode_trigger_backtick,
                "shuangpin_mid_sentence_helpcode_backtick", &ImeSettings::shuangpin_mid_sentence_helpcode_backtick};
    case ';':
        return {"shuangpin_helpcode_trigger_semicolon", &ImeSettings::shuangpin_helpcode_trigger_semicolon,
                "shuangpin_mid_sentence_helpcode_semicolon", &ImeSettings::shuangpin_mid_sentence_helpcode_semicolon};
    default:
        return {"shuangpin_helpcode_trigger_uppercase", &ImeSettings::shuangpin_helpcode_trigger_uppercase,
                "shuangpin_mid_sentence_helpcode_uppercase", &ImeSettings::shuangpin_mid_sentence_helpcode_uppercase};
    }
}

int CountEndHelpcodeTriggers(const ImeSettings &settings)
{
    return int(settings.shuangpin_helpcode_trigger_backtick) + int(settings.shuangpin_helpcode_trigger_semicolon) +
           int(settings.shuangpin_helpcode_trigger_uppercase);
}

// 勾选或取消一个触发键（end 为 true 是末尾辅助码一侧）。两侧互斥：勾上时另一侧有同一个键就一并取消，哪怕
// 那是另一侧最后一个键——另一侧这时一个键都不剩，引导键不生效，等用户重新勾一个；末尾一侧自己取消不掉最后
// 一个。一次写入，失败时内存不动。
bool SetHelpcodeTrigger(char trigger, bool end, bool enabled)
{
    return EditImeSettings([&](ImeSettings &settings) {
        const HelpcodeTriggerPair keys = HelpcodeTriggerKeys(trigger);
        const char *key = end ? keys.end_key : keys.mid_key;
        bool &value = settings.*(end ? keys.end_value : keys.mid_value);
        const char *other_key = end ? keys.mid_key : keys.end_key;
        bool &other_value = settings.*(end ? keys.mid_value : keys.end_value);
        config_rules::HelpcodeTriggerRequest request;
        request.end_side = end;
        request.enabled = enabled;
        request.current = value;
        request.other = other_value;
        request.end_trigger_count = CountEndHelpcodeTriggers(settings);
        const std::optional<config_rules::HelpcodeTriggerChange> change =
            config_rules::PlanHelpcodeTriggerChange(request);
        if (!change)
        {
            return false;
        }
        std::vector<ConfigValueUpdate> updates;
        updates.push_back({"helpcode", key, enabled ? "true" : "false"});
        if (change->release_other)
        {
            updates.push_back({"helpcode", other_key, "false"});
        }
        if (!WriteConfiguredValues(updates))
        {
            return false;
        }
        value = enabled;
        if (change->release_other)
        {
            other_value = false;
        }
        ReleaseSecondThirdSemicolonForHelpcode(settings);
        return true;
    });
}

bool EndHelpcodeIndirectActive(const ImeSettings &settings)
{
    return settings.shuangpin_helpcode_enabled && !settings.shuangpin_helpcode_direct &&
           !settings.shuangpin_direct_helpcode_enabled;
}

bool MidSentenceHelpcodeIndirectActive(const ImeSettings &settings)
{
    return settings.shuangpin_mid_sentence_helpcode_enabled && !settings.shuangpin_direct_helpcode_enabled;
}

bool MidSentenceHelpcodeUppercaseActive(const ImeSettings &settings)
{
    // 与反引号、分号同一套门控：直接辅助码接管辅码时句中辅助码的触发键都不生效。
    return MidSentenceHelpcodeIndirectActive(settings) && settings.shuangpin_mid_sentence_helpcode_uppercase;
}
} // namespace

bool GetConfiguredShuangpinHelpcodeTriggerBacktick()
{
    return CurrentImeSettings()->shuangpin_helpcode_trigger_backtick;
}

bool SetConfiguredShuangpinHelpcodeTriggerBacktick(bool enabled)
{
    return SetHelpcodeTrigger('`', true, enabled);
}

bool GetConfiguredShuangpinHelpcodeTriggerSemicolon()
{
    return CurrentImeSettings()->shuangpin_helpcode_trigger_semicolon;
}

bool SetConfiguredShuangpinHelpcodeTriggerSemicolon(bool enabled)
{
    return SetHelpcodeTrigger(';', true, enabled);
}

bool GetConfiguredShuangpinHelpcodeTriggerUppercase()
{
    return CurrentImeSettings()->shuangpin_helpcode_trigger_uppercase;
}

bool SetConfiguredShuangpinHelpcodeTriggerUppercase(bool enabled)
{
    return SetHelpcodeTrigger('A', true, enabled);
}

bool IsConfiguredEndHelpcodeTrigger(wchar_t ch)
{
    const auto settings = CurrentImeSettings();
    if (!EndHelpcodeIndirectActive(*settings) || (ch != L'`' && ch != L';'))
    {
        return false;
    }
    const HelpcodeTriggerPair keys = HelpcodeTriggerKeys(static_cast<char>(ch));
    return (*settings).*keys.end_value &&
           !(MidSentenceHelpcodeIndirectActive(*settings) && (*settings).*keys.mid_value);
}

bool IsConfiguredEndHelpcodeUppercaseTrigger()
{
    const auto settings = CurrentImeSettings();
    return EndHelpcodeIndirectActive(*settings) && settings->shuangpin_helpcode_trigger_uppercase &&
           !MidSentenceHelpcodeUppercaseActive(*settings);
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
    return CurrentImeSettings()->shuangpin_mid_sentence_helpcode_enabled;
}

bool SetConfiguredShuangpinMidSentenceHelpcodeEnabled(bool enabled)
{
    // 句中辅助码与直接辅助码互斥：开这个就先关掉那个，设置页随回推的配置快照一起更新。先关后开，
    // 写到一半失败时最多两个都关着，不会出现两个都开着。
    return EditImeSettings([enabled](ImeSettings &settings) {
        if (config_rules::HelpcodeModesConflict(enabled, settings.shuangpin_direct_helpcode_enabled))
        {
            if (!WriteConfiguredValue("helpcode", "shuangpin_direct_helpcode", "false"))
            {
                return false;
            }
            settings.shuangpin_direct_helpcode_enabled = false;
        }
        if (!WriteConfiguredValue("helpcode", "shuangpin_mid_sentence_helpcode", enabled ? "true" : "false"))
        {
            return false;
        }
        settings.shuangpin_mid_sentence_helpcode_enabled = enabled;
        ReleaseSecondThirdSemicolonForHelpcode(settings);
        return true;
    });
}

bool GetConfiguredShuangpinMidSentenceHelpcodeBacktick()
{
    return CurrentImeSettings()->shuangpin_mid_sentence_helpcode_backtick;
}

bool SetConfiguredShuangpinMidSentenceHelpcodeBacktick(bool enabled)
{
    return SetHelpcodeTrigger('`', false, enabled);
}

bool GetConfiguredShuangpinMidSentenceHelpcodeSemicolon()
{
    return CurrentImeSettings()->shuangpin_mid_sentence_helpcode_semicolon;
}

bool SetConfiguredShuangpinMidSentenceHelpcodeSemicolon(bool enabled)
{
    return SetHelpcodeTrigger(';', false, enabled);
}

bool GetConfiguredShuangpinMidSentenceHelpcodeUppercase()
{
    return CurrentImeSettings()->shuangpin_mid_sentence_helpcode_uppercase;
}

bool SetConfiguredShuangpinMidSentenceHelpcodeUppercase(bool enabled)
{
    return SetHelpcodeTrigger('A', false, enabled);
}

bool IsConfiguredMidSentenceHelpcodeUppercaseTrigger()
{
    return MidSentenceHelpcodeUppercaseActive(*CurrentImeSettings());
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
    return CurrentImeSettings()->shuangpin_direct_helpcode_enabled;
}

bool SetConfiguredShuangpinDirectHelpcodeEnabled(bool enabled)
{
    // 与句中辅助码互斥，规则同 SetConfiguredShuangpinMidSentenceHelpcodeEnabled。
    return EditImeSettings([enabled](ImeSettings &settings) {
        if (config_rules::HelpcodeModesConflict(settings.shuangpin_mid_sentence_helpcode_enabled, enabled))
        {
            if (!WriteConfiguredValue("helpcode", "shuangpin_mid_sentence_helpcode", "false"))
            {
                return false;
            }
            settings.shuangpin_mid_sentence_helpcode_enabled = false;
        }
        if (!WriteConfiguredValue("helpcode", "shuangpin_direct_helpcode", enabled ? "true" : "false"))
        {
            return false;
        }
        settings.shuangpin_direct_helpcode_enabled = enabled;
        ReleaseSecondThirdSemicolonForHelpcode(settings);
        return true;
    });
}

bool GetConfiguredShuangpinDirectHelpcodeSlash()
{
    return CurrentImeSettings()->shuangpin_direct_helpcode_slash;
}

bool SetConfiguredShuangpinDirectHelpcodeSlash(bool enabled)
{
    return EditImeSettings([enabled](ImeSettings &settings) {
        // 至少留一个：设置页取消不掉最后一个，这里同样不收。
        if (!config_rules::KeepsOneKey(enabled, settings.shuangpin_direct_helpcode_uppercase))
        {
            return false;
        }
        if (!WriteConfiguredValue("helpcode", "shuangpin_direct_helpcode_slash", enabled ? "true" : "false"))
        {
            return false;
        }
        settings.shuangpin_direct_helpcode_slash = enabled;
        return true;
    });
}

bool GetConfiguredShuangpinDirectHelpcodeUppercase()
{
    return CurrentImeSettings()->shuangpin_direct_helpcode_uppercase;
}

bool SetConfiguredShuangpinDirectHelpcodeUppercase(bool enabled)
{
    return EditImeSettings([enabled](ImeSettings &settings) {
        // 至少留一个：设置页取消不掉最后一个，这里同样不收。
        if (!config_rules::KeepsOneKey(enabled, settings.shuangpin_direct_helpcode_slash))
        {
            return false;
        }
        if (!WriteConfiguredValue("helpcode", "shuangpin_direct_helpcode_uppercase", enabled ? "true" : "false"))
        {
            return false;
        }
        settings.shuangpin_direct_helpcode_uppercase = enabled;
        return true;
    });
}

bool GetConfiguredShuangpinDirectHelpcodeEndTrigger()
{
    return CurrentImeSettings()->shuangpin_direct_helpcode_end_trigger;
}

bool SetConfiguredShuangpinDirectHelpcodeEndTrigger(bool enabled)
{
    return StoreHelpcodeSwitch("shuangpin_direct_helpcode_end_trigger",
                               &ImeSettings::shuangpin_direct_helpcode_end_trigger, enabled);
}

bool IsConfiguredDirectHelpcodeEndTriggerActive()
{
    const auto settings = CurrentImeSettings();
    return settings->shuangpin_direct_helpcode_enabled && settings->shuangpin_direct_helpcode_end_trigger &&
           ActiveInputScheme(*settings) == SchemeType::Shuangpin;
}

bool IsConfiguredDirectHelpcodeEndTriggerKey(wchar_t ch)
{
    if (!IsConfiguredDirectHelpcodeEndTriggerActive())
    {
        return false;
    }
    const auto settings = CurrentImeSettings();
    return ch == L'`' ? settings->shuangpin_helpcode_trigger_backtick
                      : ch == L';' && settings->shuangpin_helpcode_trigger_semicolon;
}

std::wstring FormatDirectHelpcodeEndTriggerWorkerPayload()
{
    return std::wstring(1,
                        FanyImeEndHelpcode::PayloadFor<wchar_t>(IsConfiguredDirectHelpcodeEndTriggerKey(L'`'),
                                                                IsConfiguredDirectHelpcodeEndTriggerKey(L';'), false));
}

std::wstring FormatDirectHelpcodeWorkerPayload()
{
    const auto settings = CurrentImeSettings();
    const bool enabled =
        settings->shuangpin_direct_helpcode_enabled && ActiveInputScheme(*settings) == SchemeType::Shuangpin;
    return std::wstring(1, FanyImeDirectHelpcode::PayloadFor(enabled, settings->shuangpin_direct_helpcode_slash));
}

bool IsConfiguredMidSentenceHelpcodeTrigger(wchar_t ch)
{
    // 直接辅助码开着时引擎不收反引号段（两套辅码会把同一个音节约束两遍），触发键跟着失效。
    const auto settings = CurrentImeSettings();
    if (!MidSentenceHelpcodeIndirectActive(*settings))
    {
        return false;
    }
    return (ch == L'`' && settings->shuangpin_mid_sentence_helpcode_backtick) ||
           (ch == L';' && settings->shuangpin_mid_sentence_helpcode_semicolon);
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

std::string GetConfiguredShuangpinHelpcodeSchema()
{
    return CurrentImeSettings()->shuangpin_helpcode_schema;
}

bool SetConfiguredShuangpinHelpcodeSchema(const std::string &schema)
{
    if (!IsHelpcodeSchemaAvailable(schema))
        return false;
    return StoreSetting("helpcode", "shuangpin_helpcode_schema", EscapeTomlBasicString(schema),
                        &ImeSettings::shuangpin_helpcode_schema, schema);
}

bool GetConfiguredQuanpinHelpcodeEnabled()
{
    return CurrentImeSettings()->quanpin_helpcode_enabled;
}

bool SetConfiguredQuanpinHelpcodeEnabled(bool enabled)
{
    return StoreSetting("helpcode", "quanpin_helpcode", enabled ? "true" : "false",
                        &ImeSettings::quanpin_helpcode_enabled, enabled);
}

namespace
{
std::optional<BoolConfig> PagingHelpcodeItemFor(unsigned group)
{
    switch (group)
    {
    case FanyImePagingHelpcode::kMinusEqual:
        return BoolConfig::PagingHelpcodeMinusEqual;
    case FanyImePagingHelpcode::kCommaPeriod:
        return BoolConfig::PagingHelpcodeCommaPeriod;
    case FanyImePagingHelpcode::kBrackets:
        return BoolConfig::PagingHelpcodeBrackets;
    case FanyImePagingHelpcode::kTab:
        return BoolConfig::PagingHelpcodeTab;
    case FanyImePagingHelpcode::kPageUpDown:
        return BoolConfig::PagingHelpcodePageUpDown;
    default:
        return std::nullopt;
    }
}

// 这一组翻页键本身开着没有（general.paging_*）。翻页关掉的组，翻页触发辅助码也就无从谈起。
bool PagingGroupEnabled(const ImeSettings &settings, unsigned group)
{
    switch (group)
    {
    case FanyImePagingHelpcode::kMinusEqual:
        return settings.paging_minus_equal_enabled;
    case FanyImePagingHelpcode::kCommaPeriod:
        return settings.paging_comma_period_enabled;
    case FanyImePagingHelpcode::kBrackets:
        return settings.paging_brackets_enabled;
    case FanyImePagingHelpcode::kTab:
        return settings.paging_tab_enabled;
    case FanyImePagingHelpcode::kPageUpDown:
        return GetConfiguredBool(BoolConfig::PagingPageUpDown);
    default:
        return false;
    }
}
} // namespace

bool GetConfiguredPagingHelpcodeGroup(unsigned group)
{
    const std::optional<BoolConfig> item = PagingHelpcodeItemFor(group);
    return item && GetConfiguredBool(*item);
}

bool SetConfiguredPagingHelpcodeGroup(unsigned group, bool enabled)
{
    const std::optional<BoolConfig> item = PagingHelpcodeItemFor(group);
    return item && SetConfiguredBool(*item, enabled);
}

unsigned GetConfiguredPagingHelpcodeActiveGroups()
{
    // 双拼要有辅码可筛：双拼辅助码（末尾、句中触发方式都不影响）或万象式直接辅助码开着；全拼要开着全拼辅助码。
    // 与末尾、句中辅助码的触发键各自独立，不参与它们的互斥分配。
    const auto settings = CurrentImeSettings();
    const SchemeType scheme = ActiveInputScheme(*settings);
    const bool helpcode_available = scheme == SchemeType::Shuangpin ? settings->shuangpin_helpcode_enabled ||
                                                                          settings->shuangpin_direct_helpcode_enabled
                                    : scheme == SchemeType::Quanpin ? settings->quanpin_helpcode_enabled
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
        if (GetConfiguredPagingHelpcodeGroup(group) && PagingGroupEnabled(*settings, group))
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
    return GetConfiguredBool(BoolConfig::AutocorrectTransposition);
}

bool GetConfiguredQuanpinAutocorrectNeighbor()
{
    return GetConfiguredBool(BoolConfig::AutocorrectNeighbor);
}

bool GetConfiguredQuanpinAutocorrectDeletion()
{
    return GetConfiguredBool(BoolConfig::AutocorrectDeletion);
}

bool GetConfiguredQuanpinAutocorrectInsertion()
{
    return GetConfiguredBool(BoolConfig::AutocorrectInsertion);
}

bool GetConfiguredQuanpinAutocorrectMarker()
{
    return GetConfiguredBool(BoolConfig::AutocorrectMarker);
}

bool GetConfiguredFuzzyPinyinEnabled()
{
    return CurrentImeSettings()->fuzzy_pinyin_enabled;
}

bool SetConfiguredFuzzyPinyinEnabled(bool enabled)
{
    // 首次启用播种：出厂态第一次开总开关，11 条规则全部置 true 并持久化；之后总开关的
    // 任何翻动只写总开关一个键，用户修剪过的选择在临时停用/恢复间原样保留。不能拿
    // 「规则位全零」当首次信号——用户故意全部取消勾选后位图同样是零，无标记会把每次
    // 开启都误判成首次启用，反复改写用户的空选择。
    return EditImeSettings([enabled](ImeSettings &settings) {
        if (enabled && !settings.fuzzy_seeded)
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
            settings.fuzzy_pinyin_enabled = true;
            settings.fuzzy_seeded = true;
            for (const auto &entry : kFuzzyPinyinRuleKeys)
                settings.fuzzy_pinyin_rules |= static_cast<std::uint32_t>(entry.rule);
            return true;
        }
        if (!WriteConfiguredValue("input", "fuzzy_pinyin", enabled ? "true" : "false"))
            return false;
        settings.fuzzy_pinyin_enabled = enabled;
        return true;
    });
}

// The master switch is gated here and nowhere else: sessions see all-zero rules while it is
// off, and the cached rule bits survive the toggle so re-enabling restores the prior choice.
metasequoia::FuzzyPinyinOptions GetConfiguredFuzzyPinyinOptions()
{
    const auto settings = CurrentImeSettings();
    metasequoia::FuzzyPinyinOptions options;
    if (settings->fuzzy_pinyin_enabled)
        options.rules = settings->fuzzy_pinyin_rules;
    return options;
}

metasequoia::FuzzyPinyinOptions GetConfiguredFuzzyPinyinRuleStates()
{
    metasequoia::FuzzyPinyinOptions options;
    options.rules = CurrentImeSettings()->fuzzy_pinyin_rules;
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
    return EditImeSettings([&](ImeSettings &settings) {
        if (!WriteConfiguredValue("input", entry->key, enabled ? "true" : "false"))
            return false;
        if (enabled)
            settings.fuzzy_pinyin_rules |= bit;
        else
            settings.fuzzy_pinyin_rules &= ~bit;
        return true;
    });
}

std::string GetConfiguredQuanpinHelpcodeSchema()
{
    return CurrentImeSettings()->quanpin_helpcode_schema;
}

bool SetConfiguredQuanpinHelpcodeSchema(const std::string &schema)
{
    if (!IsHelpcodeSchemaAvailable(schema))
        return false;
    return StoreSetting("helpcode", "quanpin_helpcode_schema", EscapeTomlBasicString(schema),
                        &ImeSettings::quanpin_helpcode_schema, schema);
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

bool IsConfiguredShuangpinHelpcodeHintShown()
{
    // shuangpin_helpcode 只管末尾辅助码；只开句中辅助码（引导键或直接）时同样要在候选上看辅码。
    const auto settings = CurrentImeSettings();
    return GetConfiguredBool(BoolConfig::ShowSpHelpcodeInCandidateWindow) &&
           (settings->shuangpin_helpcode_enabled || settings->shuangpin_mid_sentence_helpcode_enabled ||
            settings->shuangpin_direct_helpcode_enabled);
}

bool GetConfiguredShowQuanpinHelpcodeInCandidateWindow()
{
    return GetConfiguredBool(BoolConfig::ShowQpHelpcodeInCandidateWindow);
}

std::string GetConfiguredInputMode()
{
    return CurrentImeSettings()->input_mode;
}

bool SetConfiguredInputMode(const std::string &mode)
{
    if (mode != "chinese" && mode != "japanese")
    {
        return false;
    }
    if (!StoreSetting("input", "mode", EscapeTomlBasicString(mode), &ImeSettings::input_mode, mode))
    {
        return false;
    }
    // Choosing a language in settings is where the next language switch starts
    // from; the target setting itself is independent of it.
    g_active_input_mode.store(ActiveInputMode::Configured, std::memory_order_relaxed);
    RefreshEffectiveTsfPreeditStyle();
    NotifyImeServerInputSchemeChanged();
    return true;
}

FanyImeMultilingualInput::Target GetConfiguredLanguageSwitchTarget()
{
    return CurrentImeSettings()->language_switch_target;
}

bool SetConfiguredLanguageSwitchTarget(FanyImeMultilingualInput::Target target)
{
    bool changed = false;
    const bool stored = EditImeSettings([&](ImeSettings &settings) {
        if (!WriteConfiguredValue("keybindings", "language_switch_target",
                                  EscapeTomlBasicString(FanyImeMultilingualInput::TargetConfigName(target))))
            return false;
        changed = settings.language_switch_target != target;
        settings.language_switch_target = target;
        return true;
    });
    if (!stored)
    {
        return false;
    }
    if (changed)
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
        return CurrentImeSettings()->input_mode == "japanese" ? japanese : chinese;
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
    return CurrentImeSettings()->japanese_kana_layout ? kana : romaji;
}

bool GetConfiguredJapaneseEditByKana()
{
    return GetConfiguredBool(BoolConfig::JapaneseEditByKana);
}

bool JapaneseCommaPeriodPagingActive()
{
    return GetConfiguredBool(BoolConfig::JapaneseCommaPeriodPaging) && GetConfiguredPagingCommaPeriodEnabled();
}

bool GetConfiguredJapaneseBracketCandidates()
{
    return GetConfiguredBool(BoolConfig::JapaneseBracketCandidates);
}

japanese::PreeditStyle GetConfiguredJapanesePreeditStyle(bool candidate_window)
{
    const auto settings = CurrentImeSettings();
    return candidate_window ? settings->japanese_candidate_style : settings->japanese_inline_style;
}

bool SetConfiguredJapanesePreeditStyle(bool candidate_window, const std::string &value)
{
    const auto style = japanese::ParsePreeditStyle(value);
    return japanese::PreeditStyleName(style) == value &&
           StoreSetting("input", candidate_window ? "japanese_candidate_style" : "japanese_inline_style",
                        EscapeTomlBasicString(value),
                        candidate_window ? &ImeSettings::japanese_candidate_style : &ImeSettings::japanese_inline_style,
                        style);
}

bool SetConfiguredJapaneseSchema(const std::string &schema)
{
    if (schema != "romaji" && schema != "jis_kana")
    {
        return false;
    }
    if (!StoreSetting("input", "japanese_schema", EscapeTomlBasicString(schema), &ImeSettings::japanese_kana_layout,
                      schema == "jis_kana"))
    {
        return false;
    }
    NotifyImeServerInputSchemeChanged();
    return true;
}

FrequencyAdjustmentConfig GetConfiguredFrequencyAdjustment()
{
    return CurrentImeSettings()->frequency_adjustment;
}

bool SetConfiguredFrequencyAdjustmentString(const std::string &key, const std::string &value)
{
    if ((key != "mode" && key != "wubi_mode" && key != "japanese_mode") ||
        (value != "disabled" && value != "pin" && value != "halve" && value != "linear" && value != "promote"))
        return false;
    return EditImeSettings([&](ImeSettings &settings) {
        if (!WriteConfiguredValue("frequency_adjustment", key, EscapeTomlBasicString(value)))
            return false;
        if (key == "japanese_mode")
            settings.frequency_adjustment.japanese_mode = value;
        else if (key == "wubi_mode")
            settings.frequency_adjustment.wubi_mode = value;
        else
            settings.frequency_adjustment.mode = value;
        return true;
    });
}

bool SetConfiguredFrequencyAdjustmentInt(const std::string &key, int value)
{
    if ((key != "trigger_count" && key != "linear_step") || value < 1 || value > 10)
        return false;
    return EditImeSettings([&](ImeSettings &settings) {
        if (!WriteConfiguredValue("frequency_adjustment", key, std::to_string(value)))
            return false;
        if (key == "trigger_count")
            settings.frequency_adjustment.trigger_count = value;
        else
            settings.frequency_adjustment.linear_step = value;
        return true;
    });
}
