// 通用功能开关：诊断日志、输入统计、中英与表情混输、候选翻译、云候选、整句联想、各工具模式与剪贴板历史。
#include "config/bool_config_items.h"
#include "config/ime_config_internal.h"
#include "engine/local_modes/date_time_format.h"
#include <atomic>
#include <string>
#include "clipboard/clipboard_history.h"
#include "engine/contracts/v_mode_input.h"
#include "statistics/stats_store.h"

using namespace ime_config_detail;

bool GetConfiguredDiagnosticLogEnabled()
{
    return g_diagnostic_log_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredDiagnosticLogEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "diagnostic_log", enabled ? "true" : "false"))
        return false;
    g_diagnostic_log_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredTsfDiagnosticLogEnabled()
{
    return GetConfiguredBool(BoolConfig::TsfDiagnosticLog);
}

bool GetConfiguredStatisticsEnabled()
{
    return GetConfiguredBool(BoolConfig::StatisticsEnabled);
}

const std::string &GetConfiguredStatisticsRetention()
{
    return g_statistics_retention;
}

bool SetConfiguredStatisticsRetention(const std::string &retention)
{
    // 先校验后落盘：非法枚举不写文件也不动内存值，设置页的请求会被静默拒绝。
    MsimeStats::Retention parsed = MsimeStats::Retention::Forever;
    if (!MsimeStats::ParseRetention(retention, parsed))
        return false;
    if (!WriteConfiguredValue("statistics", "retention", EscapeTomlBasicString(retention)))
        return false;
    g_statistics_retention = retention;
    return true;
}

bool GetConfiguredEnglishCandidatesEnabled()
{
    return GetConfiguredBool(BoolConfig::CnEnMixedInput);
}

bool GetConfiguredCandidateTranslationsEnabled()
{
    return g_candidate_translations_enabled;
}

bool SetConfiguredCandidateTranslationsEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "candidate_translations", enabled ? "true" : "false"))
        return false;
    g_candidate_translations_enabled = enabled;
    return true;
}

bool GetConfiguredEnglishCandidateTranslationsEnabled()
{
    return g_english_candidate_translations_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredEnglishCandidateTranslationsEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "english_candidate_translations", enabled ? "true" : "false"))
        return false;
    g_english_candidate_translations_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredCandidateTranslationShowPos()
{
    return GetConfiguredBool(BoolConfig::CandidateTranslationShowPos);
}

bool GetConfiguredCandidateTranslationSingleSense()
{
    return GetConfiguredBool(BoolConfig::CandidateTranslationSingleSense);
}

namespace
{
bool WriteGeneralSwitch(const char *key, std::atomic_bool &target, bool value)
{
    if (!WriteConfiguredValue("general", key, value ? "true" : "false"))
        return false;
    target.store(value, std::memory_order_relaxed);
    return true;
}
} // namespace

bool GetConfiguredEnglishCandidateTranslationShowPos()
{
    return g_english_candidate_translation_show_pos.load(std::memory_order_relaxed);
}

bool SetConfiguredEnglishCandidateTranslationShowPos(bool show)
{
    return WriteGeneralSwitch("english_candidate_translation_show_pos", g_english_candidate_translation_show_pos, show);
}

bool GetConfiguredEnglishCandidateTranslationSingleSense()
{
    return g_english_candidate_translation_single_sense.load(std::memory_order_relaxed);
}

bool SetConfiguredEnglishCandidateTranslationSingleSense(bool single)
{
    return WriteGeneralSwitch("english_candidate_translation_single_sense",
                              g_english_candidate_translation_single_sense, single);
}

bool GetConfiguredCandidateTranslationPhonetics()
{
    return GetConfiguredBool(BoolConfig::CandidateTranslationPhonetics);
}

bool GetConfiguredEnglishCandidatePhonetics()
{
    return g_english_candidate_phonetics.load(std::memory_order_relaxed);
}

bool SetConfiguredEnglishCandidatePhonetics(bool show)
{
    return WriteGeneralSwitch("english_candidate_phonetics", g_english_candidate_phonetics, show);
}

int GetConfiguredEnglishMixedInputMinChars()
{
    return g_english_mixed_input_min_chars;
}

bool SetConfiguredEnglishMixedInputMinChars(int min_chars)
{
    if (min_chars < kEnglishMixedInputMinCharsMin || min_chars > kEnglishMixedInputMinCharsMax)
        return false;
    if (!WriteConfiguredValue("general", "cn_en_mixed_input_min_chars", std::to_string(min_chars)))
        return false;
    g_english_mixed_input_min_chars = min_chars;
    return true;
}

int GetConfiguredEnglishMixedInputFirstPageCount()
{
    return g_english_mixed_input_first_page_count;
}

bool SetConfiguredEnglishMixedInputFirstPageCount(int count)
{
    if (count < kEnglishMixedInputFirstPageCountMin || count > kEnglishMixedInputFirstPageCountMax)
        return false;
    if (!WriteConfiguredValue("general", "cn_en_mixed_input_first_page_count", std::to_string(count)))
        return false;
    g_english_mixed_input_first_page_count = count;
    return true;
}

bool GetConfiguredEmojiMixedInputEnabled()
{
    return GetConfiguredBool(BoolConfig::EmojiMixedInput);
}

bool GetConfiguredKaomojiMixedInputEnabled()
{
    return GetConfiguredBool(BoolConfig::KaomojiMixedInput);
}

bool GetConfiguredSymbolMixedInputEnabled()
{
    return GetConfiguredBool(BoolConfig::SymbolMixedInput);
}

bool GetConfiguredCloudCandidatesEnabled()
{
    return GetConfiguredBool(BoolConfig::CloudCandidates);
}

// 整句候选来源与去重补位开关的 getter / setter。写入 [association] 段，值域为布尔。
bool GetConfiguredAssocSentenceWordLattice()
{
    return GetConfiguredBool(BoolConfig::SentenceWordlattice);
}
bool GetConfiguredAssocSentenceGoogle()
{
    return GetConfiguredBool(BoolConfig::SentenceGoogle);
}
bool GetConfiguredAssocSentenceNeuralDesktop()
{
    return GetConfiguredBool(BoolConfig::SentenceNeuralDesktop);
}
bool GetConfiguredAssocContextCandidateRerank()
{
    return GetConfiguredBool(BoolConfig::ContextCandidateRerank);
}
metasequoia::PrefixCompletionOptions GetConfiguredPrefixCompletionOptions()
{
    metasequoia::PrefixCompletionOptions options;
    options.enabled = GetConfiguredBool(BoolConfig::PrefixCompletion);
    options.minimum_chars = g_assoc_prefix_completion_min_chars;
    return options;
}

bool GetConfiguredAssocSentenceNeuralKeyboard()
{
    return GetConfiguredBool(BoolConfig::SentenceNeuralKeyboard);
}
// octagram 语法模型总开关。开启时解码期叠加字级搭配分，并在 n-best 上重排出整句来源行
// （标签由模型包自带：万象〔万象〕、八股文〔八股〕、白霜〔墨奇〕）。引擎侧加成没有独立
// 开关——它由 collocation_model 非空隐含开启，所以单个键就够。
bool GetConfiguredAssocSentenceCollocationEnabled()
{
    return GetConfiguredBool(BoolConfig::SentenceCollocationEnabled);
}
std::string GetConfiguredAssocSentenceCollocationModel()
{
    return g_assoc_sentence_collocation_model;
}

// 激活某个 octagram 模型包（单选）。空串 = 未选择任何模型（整句加成关闭），设置页单选
// 其他包时写入该包 id。写入经配置三重传导到 Server，下一次击键 ApplyConfiguration 即
// 生效，无需重启。
bool SetConfiguredAssocSentenceCollocationModel(const std::string &model_id)
{
    if (!WriteConfiguredValue("association", "sentence_collocation_model", EscapeTomlBasicString(model_id)))
    {
        return false;
    }
    g_assoc_sentence_collocation_model = model_id;
    return true;
}

double GetConfiguredAssocSentenceCollocationWeight()
{
    return g_assoc_sentence_collocation_weight;
}

int GetConfiguredAssocSentenceCollocationMaxLength()
{
    return g_assoc_sentence_collocation_max_length;
}

int GetConfiguredAssocSentenceCollocationMinLength()
{
    return g_assoc_sentence_collocation_min_length;
}

double GetConfiguredAssocSentenceCollocationPenalty()
{
    return g_assoc_sentence_collocation_penalty;
}

double GetConfiguredAssocSentenceCollocationNonPenalty()
{
    return g_assoc_sentence_collocation_non_penalty;
}

double GetConfiguredAssocSentenceCollocationWeakPenalty()
{
    return g_assoc_sentence_collocation_weak_penalty;
}

double GetConfiguredAssocSentenceCollocationRearPenalty()
{
    return g_assoc_sentence_collocation_rear_penalty;
}

bool GetConfiguredAssocSentenceShowNextOnDuplicate()
{
    return GetConfiguredBool(BoolConfig::SentenceShowNextOnDuplicate);
}
// 只影响候选窗展示，组页时读取，不需要重建引擎会话。
bool GetConfiguredAssocSentenceSourceBadge()
{
    return GetConfiguredBool(BoolConfig::SentenceSourceBadge);
}
bool GetConfiguredRadicalModeEnabled()
{
    return g_radical_mode_enabled;
}

bool SetConfiguredRadicalModeEnabled(bool enabled)
{
    if (!WriteConfiguredValue("utility", "radical_mode", enabled ? "true" : "false"))
    {
        return false;
    }
    g_radical_mode_enabled = enabled;
    return true;
}

bool GetConfiguredQuickPhraseCandidatesEnabled()
{
    return GetConfiguredBool(BoolConfig::QuickPhraseCandidates);
}

bool GetConfiguredQuickPhraseFrequencyEnabled()
{
    return GetConfiguredBool(BoolConfig::QuickPhraseFrequency);
}

bool GetConfiguredMixedCandidatesEnabled()
{
    return GetConfiguredBool(BoolConfig::MixedCandidates);
}

bool GetConfiguredDateTimeCandidatesEnabled()
{
    return GetConfiguredBool(BoolConfig::DateTimeCandidates);
}

bool GetConfiguredDateTimeMenuEnabled()
{
    return GetConfiguredBool(BoolConfig::DateTimeMenu);
}

namespace
{
bool WriteDateTimeFormat(const char *key, const std::string &pattern, std::string &current)
{
    const bool usable = pattern.empty() || metasequoia::local_modes::check_date_time_format(pattern) ==
                                               metasequoia::local_modes::DateTimeFormatError::None;
    if (!usable || !WriteConfiguredValue("utility", key, EscapeTomlBasicString(pattern)))
    {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_date_time_format_mutex);
    current = pattern;
    return true;
}
} // namespace

std::string GetConfiguredDateTimeDateFormat()
{
    std::lock_guard<std::mutex> lock(g_date_time_format_mutex);
    return g_date_time_date_format;
}

bool SetConfiguredDateTimeDateFormat(const std::string &pattern)
{
    return WriteDateTimeFormat("date_time_date_format", pattern, g_date_time_date_format);
}

std::string GetConfiguredDateTimeTimeFormat()
{
    std::lock_guard<std::mutex> lock(g_date_time_format_mutex);
    return g_date_time_time_format;
}

bool SetConfiguredDateTimeTimeFormat(const std::string &pattern)
{
    return WriteDateTimeFormat("date_time_time_format", pattern, g_date_time_time_format);
}

bool GetConfiguredDateTimeModeEnabled()
{
    return GetConfiguredBool(BoolConfig::DateTimeMode);
}

bool GetConfiguredEmojiModeEnabled()
{
    return GetConfiguredBool(BoolConfig::EmojiMode);
}

bool GetConfiguredKaomojiModeEnabled()
{
    return GetConfiguredBool(BoolConfig::KaomojiMode);
}

bool GetConfiguredSymbolModeEnabled()
{
    return GetConfiguredBool(BoolConfig::SymbolMode);
}

bool GetConfiguredJianpinModeEnabled()
{
    return GetConfiguredBool(BoolConfig::JianpinMode);
}

bool GetConfiguredYModeEnabled()
{
    return GetConfiguredBool(BoolConfig::YMode);
}

bool GetConfiguredRModeEnabled()
{
    return GetConfiguredBool(BoolConfig::RMode);
}

std::wstring FormatVModeWorkerPayload()
{
    using FanyImeVModeInput::Trigger;
    // 日语模式下当前方案是 JapaneseRomaji，自然落到 Off。
    // 五笔与双拼同款：只认大写 V。小写 v 是合法码字，v+数字现状是「码 v 选第 N 个候选」，
    // 大小写都认会把它变成 V 模式，破坏选词。
    const SchemeType scheme = GetConfiguredActiveInputScheme();
    const Trigger trigger = !GetConfiguredBool(BoolConfig::VMode) ? Trigger::Off
                            : scheme == SchemeType::Quanpin       ? Trigger::AnyCase
                            : scheme == SchemeType::Shuangpin     ? Trigger::UppercaseOnly
                            : scheme == SchemeType::Wubi          ? Trigger::UppercaseOnly
                                                                  : Trigger::Off;
    return std::wstring(1, FanyImeVModeInput::PayloadFromTrigger(trigger));
}

// 日期时间模式只在全拼、双拼、五笔里开放，和 Shift+T 的触发条件一致；日语模式下方案是 JapaneseRomaji，
// 自然落到关。方案与开关在这里合成一个布尔，TSF 只收这一位，不把方案名传过去。
bool IsDateTimeModeActive()
{
    const SchemeType scheme = GetConfiguredActiveInputScheme();
    return GetConfiguredBool(BoolConfig::DateTimeMode) &&
           (scheme == SchemeType::Quanpin || scheme == SchemeType::Shuangpin || scheme == SchemeType::Wubi);
}

std::wstring FormatDateTimeModeWorkerPayload()
{
    return IsDateTimeModeActive() ? L"1" : L"0";
}

bool GetConfiguredClipboardHistoryEnabled()
{
    return g_clipboard_history_enabled;
}

bool SetConfiguredClipboardHistoryEnabled(bool enabled)
{
    if (!WriteConfiguredValue("utility", "clipboard_history", enabled ? "true" : "false"))
    {
        return false;
    }
    const bool was_enabled = g_clipboard_history_enabled;
    g_clipboard_history_enabled = enabled;
    if (was_enabled && !enabled)
        ClipboardHistory::Clear();
    ClipboardMonitor::Sync(enabled);
    return true;
}

bool GetConfiguredLanguageBarEnabled()
{
    return g_language_bar_enabled;
}

bool SetConfiguredLanguageBarEnabled(bool enabled)
{
    if (!WriteConfiguredValue("language_bar", "enabled", enabled ? "true" : "false"))
    {
        return false;
    }
    g_language_bar_enabled = enabled;
    return true;
}

bool GetConfiguredLanguageBarShowImeMode()
{
    return g_language_bar_show_ime_mode;
}

bool SetConfiguredLanguageBarShowImeMode(bool enabled)
{
    if (!WriteConfiguredValue("language_bar", "show_ime_mode", enabled ? "true" : "false"))
    {
        return false;
    }
    g_language_bar_show_ime_mode = enabled;
    return true;
}

bool GetConfiguredLanguageBarShowDoubleSingleByte()
{
    return g_language_bar_show_double_single_byte;
}

bool SetConfiguredLanguageBarShowDoubleSingleByte(bool enabled)
{
    if (!WriteConfiguredValue("language_bar", "show_double_single_byte", enabled ? "true" : "false"))
    {
        return false;
    }
    g_language_bar_show_double_single_byte = enabled;
    return true;
}

bool GetConfiguredLanguageBarShowPunctuation()
{
    return g_language_bar_show_punctuation;
}

bool SetConfiguredLanguageBarShowPunctuation(bool enabled)
{
    if (!WriteConfiguredValue("language_bar", "show_punctuation", enabled ? "true" : "false"))
    {
        return false;
    }
    g_language_bar_show_punctuation = enabled;
    return true;
}

bool GetConfiguredDrDictEnabled()
{
    return g_dr_dict_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredDrDictEnabled(bool enabled)
{
    if (!WriteConfiguredValue("dr_dict", "enabled", enabled ? "true" : "false"))
    {
        return false;
    }
    g_dr_dict_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredDrDictLookupCandidateHotkeySwitch()
{
    return g_dr_dict_lookup_candidate_hotkey.load(std::memory_order_relaxed);
}

bool SetConfiguredDrDictLookupCandidateHotkey(bool enabled)
{
    if (!WriteConfiguredValue("dr_dict", "lookup_candidate_ctrl_shift_enter", enabled ? "true" : "false"))
    {
        return false;
    }
    g_dr_dict_lookup_candidate_hotkey.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredDrDictLookupCandidateHotkey()
{
    return GetConfiguredDrDictEnabled() && GetConfiguredDrDictLookupCandidateHotkeySwitch();
}

bool GetConfiguredDrDictLookupPreeditHotkey()
{
    return GetConfiguredDrDictEnabled() && GetConfiguredBool(BoolConfig::LookupPreeditCtrlAltEnter);
}

bool GetConfiguredDrDictEnglishPopup()
{
    return GetConfiguredDrDictEnabled() && GetConfiguredBool(BoolConfig::EnglishPopup);
}
