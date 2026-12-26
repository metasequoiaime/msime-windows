// 按键行为配置：翻页键、方向键选词（含横排左右键）、以词定字、智能标点、配对标点、顿号键与标点锁定，
// 以及发给 TSF 的对应载荷。
#include "config/bool_config_items.h"
#include "config/config_rules.h"
#include "config/ime_config_internal.h"
#include "config/value_config_items.h"
#include <string>
#include "engine/contracts/enumeration_comma.h"
#include "utils/common_utils.h"
#include "global/globals.h"

using namespace ime_config_detail;

bool GetConfiguredPagingMinusEqualEnabled()
{
    return g_paging_minus_equal_enabled;
}

bool SetConfiguredPagingMinusEqualEnabled(bool enabled)
{
    const bool word_enabled = config_rules::WordToCharacterBesidePaging(
        g_word_to_character_enabled, g_word_to_character_keys, enabled, "minus_equal");
    if (!WriteConfiguredValues({{"general", "paging_minus_equal", enabled ? "true" : "false"},
                                {"input", "word_to_character", word_enabled ? "true" : "false"}}))
    {
        return false;
    }
    g_paging_minus_equal_enabled = enabled;
    g_word_to_character_enabled = word_enabled;
    return true;
}

bool GetConfiguredPagingTabEnabled()
{
    return g_paging_tab_enabled;
}

bool SetConfiguredPagingTabEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "paging_tab", enabled ? "true" : "false"))
    {
        return false;
    }
    g_paging_tab_enabled = enabled;
    return true;
}

bool GetConfiguredPagingCommaPeriodEnabled()
{
    return g_paging_comma_period_enabled;
}

bool SetConfiguredPagingCommaPeriodEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "paging_comma_period", enabled ? "true" : "false"))
    {
        return false;
    }
    g_paging_comma_period_enabled = enabled;
    return true;
}

bool GetConfiguredPagingBracketsEnabled()
{
    return g_paging_brackets_enabled;
}

bool SetConfiguredPagingBracketsEnabled(bool enabled)
{
    const bool word_enabled = config_rules::WordToCharacterBesidePaging(g_word_to_character_enabled,
                                                                        g_word_to_character_keys, enabled, "brackets");
    if (!WriteConfiguredValues({{"general", "paging_brackets", enabled ? "true" : "false"},
                                {"input", "word_to_character", word_enabled ? "true" : "false"}}))
    {
        return false;
    }
    g_paging_brackets_enabled = enabled;
    g_word_to_character_enabled = word_enabled;
    return true;
}

std::wstring FormatPagingCommaPeriodWorkerPayload()
{
    // data[0] = paging flag for legacy clients; "|style" is ignored by old TSF.
    // The style is the effective one: raw turns into pinyin while shuangpin shows its quanpin.
    return (g_paging_comma_period_enabled ? L"1|" : L"0|") + string_to_wstring(GlobalSettings::getTsfPreeditStyle());
}

bool GetConfiguredPagingPageUpDownEnabled()
{
    return GetConfiguredBool(BoolConfig::PagingPageUpDown);
}

bool GetConfiguredPagingMouseWheelEnabled()
{
    return GetConfiguredBool(BoolConfig::PagingMouseWheel);
}

bool GetConfiguredCandidateArrowNavigationEnabled()
{
    return GetConfiguredBool(BoolConfig::CandidateArrowNavigation);
}

std::wstring FormatHorizontalArrowSelectionWorkerPayload()
{
    return GetConfiguredBool(BoolConfig::CandidateHorizontalArrowNavigation) &&
                   GetConfiguredChoice(ChoiceConfig::CandidateWindowLayout) == "horizontal"
               ? L"1"
               : L"0";
}

bool GetConfiguredWordToCharacterEnabled()
{
    return g_word_to_character_enabled;
}

std::string GetConfiguredWordToCharacterKeys()
{
    return g_word_to_character_keys;
}

static bool SetWordToCharacterConfig(bool enabled, const std::string &keys)
{
    if (keys != "brackets" && keys != "minus_equal")
        return false;
    const bool brackets =
        config_rules::PagingBesideWordToCharacter(g_paging_brackets_enabled, "brackets", enabled, keys);
    const bool minus_equal =
        config_rules::PagingBesideWordToCharacter(g_paging_minus_equal_enabled, "minus_equal", enabled, keys);
    if (!WriteConfiguredValues({{"input", "word_to_character", enabled ? "true" : "false"},
                                {"input", "word_to_character_keys", EscapeTomlBasicString(keys)},
                                {"general", "paging_brackets", brackets ? "true" : "false"},
                                {"general", "paging_minus_equal", minus_equal ? "true" : "false"}}))
    {
        return false;
    }
    g_word_to_character_enabled = enabled;
    g_word_to_character_keys = keys;
    g_paging_brackets_enabled = brackets;
    g_paging_minus_equal_enabled = minus_equal;
    return true;
}

bool SetConfiguredWordToCharacterEnabled(bool enabled)
{
    return SetWordToCharacterConfig(enabled, g_word_to_character_keys);
}

bool SetConfiguredWordToCharacterKeys(const std::string &keys)
{
    return SetWordToCharacterConfig(g_word_to_character_enabled, keys);
}

bool GetConfiguredSmartPunctuationEnabled()
{
    return GetConfiguredBool(BoolConfig::SmartPunctuation);
}

bool GetConfiguredSmartPunctuationRepeatToChineseEnabled()
{
    return GetConfiguredBool(BoolConfig::SmartPunctuationRepeatToChinese);
}

bool GetConfiguredSmartPunctuationSpaceConvertEnabled()
{
    return GetConfiguredBool(BoolConfig::SmartPunctuationSpaceConvert);
}

bool GetConfiguredSmartPunctuationDirectDigitEnabled()
{
    return GetConfiguredBool(BoolConfig::SmartPunctuationDirectDigit);
}

bool GetConfiguredSmartPunctuationDirectLetterEnabled()
{
    return GetConfiguredBool(BoolConfig::SmartPunctuationDirectLetter);
}

bool GetConfiguredPairedPunctuationEnabled()
{
    return GetConfiguredBool(BoolConfig::PairedPunctuation);
}

bool GetConfiguredTabJumpsOutOfPairEnabled()
{
    return GetConfiguredBool(BoolConfig::TabJumpsOutOfPair);
}

bool GetConfiguredFullwidthFollowsLanguage()
{
    return GetConfiguredBool(BoolConfig::FullwidthFollowsLanguage);
}

bool GetConfiguredChineseFullwidth()
{
    return GetConfiguredBool(BoolConfig::FullwidthChinese);
}

bool SetConfiguredChineseFullwidth(bool enabled)
{
    return SetConfiguredBool(BoolConfig::FullwidthChinese, enabled);
}

bool GetConfiguredJapaneseFullwidth()
{
    return GetConfiguredBool(BoolConfig::FullwidthJapanese);
}

bool SetConfiguredJapaneseFullwidth(bool enabled)
{
    return SetConfiguredBool(BoolConfig::FullwidthJapanese, enabled);
}

std::wstring FormatFullwidthFollowsLanguageWorkerPayload()
{
    std::wstring payload;
    payload.reserve(3);
    payload.push_back(GetConfiguredBool(BoolConfig::FullwidthFollowsLanguage) ? L'1' : L'0');
    payload.push_back(GetConfiguredBool(BoolConfig::FullwidthChinese) ? L'1' : L'0');
    payload.push_back(GetConfiguredBool(BoolConfig::FullwidthJapanese) ? L'1' : L'0');
    return payload;
}

bool GetConfiguredDiscardSpellingOnBlurEnabled()
{
    return GetConfiguredBool(BoolConfig::DiscardSpellingOnBlur);
}

bool GetConfiguredEnumerationCommaBackslashEnabled()
{
    return g_enumeration_comma_backslash_enabled;
}

bool SetConfiguredEnumerationCommaBackslashEnabled(bool enabled)
{
    // 至少留一个：设置页取消不掉最后一个，这里同样不收。
    if (!config_rules::KeepsOneKey(enabled, g_enumeration_comma_slash_enabled))
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "enumeration_comma_backslash", enabled ? "true" : "false"))
    {
        return false;
    }
    g_enumeration_comma_backslash_enabled = enabled;
    return true;
}

bool GetConfiguredEnumerationCommaSlashEnabled()
{
    return g_enumeration_comma_slash_enabled;
}

bool SetConfiguredEnumerationCommaSlashEnabled(bool enabled)
{
    if (!config_rules::KeepsOneKey(enabled, g_enumeration_comma_backslash_enabled))
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "enumeration_comma_slash", enabled ? "true" : "false"))
    {
        return false;
    }
    g_enumeration_comma_slash_enabled = enabled;
    return true;
}

std::wstring FormatEnumerationCommaWorkerPayload()
{
    return std::wstring(1, FanyImeEnumerationComma::PayloadFor(g_enumeration_comma_backslash_enabled,
                                                               g_enumeration_comma_slash_enabled));
}

const std::string &GetConfiguredPunctuationLock()
{
    return g_punctuation_lock;
}

bool SetConfiguredPunctuationLock(const std::string &lock)
{
    if (lock != "follow" && lock != "chinese" && lock != "english")
    {
        return false;
    }
    if (!WriteConfiguredValue("input", "punctuation_lock", EscapeTomlBasicString(lock)))
    {
        return false;
    }
    g_punctuation_lock = lock;
    return true;
}

std::wstring FormatPunctuationLockWorkerPayload()
{
    if (g_punctuation_lock == "chinese")
    {
        return L"1";
    }
    if (g_punctuation_lock == "english")
    {
        return L"2";
    }
    return L"0";
}
