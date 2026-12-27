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
    return CurrentImeSettings()->paging_minus_equal_enabled;
}

bool SetConfiguredPagingMinusEqualEnabled(bool enabled)
{
    return EditImeSettings([enabled](ImeSettings &settings) {
        const bool word_enabled = config_rules::WordToCharacterBesidePaging(
            settings.word_to_character_enabled, settings.word_to_character_keys, enabled, "minus_equal");
        if (!WriteConfiguredValues({{"general", "paging_minus_equal", enabled ? "true" : "false"},
                                    {"input", "word_to_character", word_enabled ? "true" : "false"}}))
            return false;
        settings.paging_minus_equal_enabled = enabled;
        settings.word_to_character_enabled = word_enabled;
        return true;
    });
}

bool GetConfiguredPagingTabEnabled()
{
    return CurrentImeSettings()->paging_tab_enabled;
}

bool SetConfiguredPagingTabEnabled(bool enabled)
{
    return StoreSetting("general", "paging_tab", enabled ? "true" : "false", &ImeSettings::paging_tab_enabled, enabled);
}

bool GetConfiguredPagingCommaPeriodEnabled()
{
    return CurrentImeSettings()->paging_comma_period_enabled;
}

bool SetConfiguredPagingCommaPeriodEnabled(bool enabled)
{
    return StoreSetting("general", "paging_comma_period", enabled ? "true" : "false",
                        &ImeSettings::paging_comma_period_enabled, enabled);
}

bool GetConfiguredPagingBracketsEnabled()
{
    return CurrentImeSettings()->paging_brackets_enabled;
}

bool SetConfiguredPagingBracketsEnabled(bool enabled)
{
    return EditImeSettings([enabled](ImeSettings &settings) {
        const bool word_enabled = config_rules::WordToCharacterBesidePaging(
            settings.word_to_character_enabled, settings.word_to_character_keys, enabled, "brackets");
        if (!WriteConfiguredValues({{"general", "paging_brackets", enabled ? "true" : "false"},
                                    {"input", "word_to_character", word_enabled ? "true" : "false"}}))
            return false;
        settings.paging_brackets_enabled = enabled;
        settings.word_to_character_enabled = word_enabled;
        return true;
    });
}

std::wstring FormatPagingCommaPeriodWorkerPayload()
{
    // data[0] = paging flag for legacy clients; "|style" is ignored by old TSF.
    // The style is the effective one: raw turns into pinyin while shuangpin shows its quanpin.
    return (CurrentImeSettings()->paging_comma_period_enabled ? L"1|" : L"0|") +
           string_to_wstring(GlobalSettings::getTsfPreeditStyle());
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
    return CurrentImeSettings()->word_to_character_enabled;
}

std::string GetConfiguredWordToCharacterKeys()
{
    return CurrentImeSettings()->word_to_character_keys;
}

static bool ApplyWordToCharacterConfig(ImeSettings &settings, bool enabled, const std::string &keys)
{
    if (keys != "brackets" && keys != "minus_equal")
        return false;
    const bool brackets =
        config_rules::PagingBesideWordToCharacter(settings.paging_brackets_enabled, "brackets", enabled, keys);
    const bool minus_equal =
        config_rules::PagingBesideWordToCharacter(settings.paging_minus_equal_enabled, "minus_equal", enabled, keys);
    if (!WriteConfiguredValues({{"input", "word_to_character", enabled ? "true" : "false"},
                                {"input", "word_to_character_keys", EscapeTomlBasicString(keys)},
                                {"general", "paging_brackets", brackets ? "true" : "false"},
                                {"general", "paging_minus_equal", minus_equal ? "true" : "false"}}))
    {
        return false;
    }
    settings.word_to_character_enabled = enabled;
    settings.word_to_character_keys = keys;
    settings.paging_brackets_enabled = brackets;
    settings.paging_minus_equal_enabled = minus_equal;
    return true;
}

bool SetConfiguredWordToCharacterEnabled(bool enabled)
{
    return EditImeSettings([enabled](ImeSettings &settings) {
        return ApplyWordToCharacterConfig(settings, enabled, std::string(settings.word_to_character_keys));
    });
}

bool SetConfiguredWordToCharacterKeys(const std::string &keys)
{
    return EditImeSettings([&keys](ImeSettings &settings) {
        return ApplyWordToCharacterConfig(settings, settings.word_to_character_enabled, keys);
    });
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

bool GetConfiguredNumpadTypesDigitsEnabled()
{
    return GetConfiguredBool(BoolConfig::NumpadTypesDigits);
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
    return CurrentImeSettings()->enumeration_comma_backslash_enabled;
}

bool SetConfiguredEnumerationCommaBackslashEnabled(bool enabled)
{
    return EditImeSettings([enabled](ImeSettings &settings) {
        // 至少留一个：设置页取消不掉最后一个，这里同样不收。
        if (!config_rules::KeepsOneKey(enabled, settings.enumeration_comma_slash_enabled))
            return false;
        if (!WriteConfiguredValue("input", "enumeration_comma_backslash", enabled ? "true" : "false"))
            return false;
        settings.enumeration_comma_backslash_enabled = enabled;
        return true;
    });
}

bool GetConfiguredEnumerationCommaSlashEnabled()
{
    return CurrentImeSettings()->enumeration_comma_slash_enabled;
}

bool SetConfiguredEnumerationCommaSlashEnabled(bool enabled)
{
    return EditImeSettings([enabled](ImeSettings &settings) {
        // 至少留一个：设置页取消不掉最后一个，这里同样不收。
        if (!config_rules::KeepsOneKey(enabled, settings.enumeration_comma_backslash_enabled))
            return false;
        if (!WriteConfiguredValue("input", "enumeration_comma_slash", enabled ? "true" : "false"))
            return false;
        settings.enumeration_comma_slash_enabled = enabled;
        return true;
    });
}

std::wstring FormatEnumerationCommaWorkerPayload()
{
    const auto settings = CurrentImeSettings();
    return std::wstring(1, FanyImeEnumerationComma::PayloadFor(settings->enumeration_comma_backslash_enabled,
                                                               settings->enumeration_comma_slash_enabled));
}

std::string GetConfiguredPunctuationLock()
{
    return CurrentImeSettings()->punctuation_lock;
}

bool SetConfiguredPunctuationLock(const std::string &lock)
{
    if (lock != "follow" && lock != "chinese" && lock != "english")
    {
        return false;
    }
    return StoreSetting("input", "punctuation_lock", EscapeTomlBasicString(lock), &ImeSettings::punctuation_lock, lock);
}

std::wstring FormatPunctuationLockWorkerPayload()
{
    const std::string lock = CurrentImeSettings()->punctuation_lock;
    if (lock == "chinese")
    {
        return L"1";
    }
    if (lock == "english")
    {
        return L"2";
    }
    return L"0";
}
