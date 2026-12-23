// 通用功能开关：诊断日志、输入统计、中英与表情混输、候选翻译、云候选、整句联想、各工具模式与剪贴板历史。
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
    return g_tsf_diagnostic_log_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredTsfDiagnosticLogEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "tsf_diagnostic_log", enabled ? "true" : "false"))
        return false;
    g_tsf_diagnostic_log_enabled.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredStatisticsEnabled()
{
    return g_statistics_enabled.load(std::memory_order_relaxed);
}

bool SetConfiguredStatisticsEnabled(bool enabled)
{
    if (!WriteConfiguredValue("statistics", "enabled", enabled ? "true" : "false"))
        return false;
    g_statistics_enabled.store(enabled, std::memory_order_relaxed);
    return true;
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
    return g_english_candidates_enabled;
}

bool SetConfiguredEnglishCandidatesEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "cn_en_mixed_input", enabled ? "true" : "false"))
    {
        return false;
    }
    g_english_candidates_enabled = enabled;
    return true;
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
    return g_candidate_translation_show_pos.load(std::memory_order_relaxed);
}

bool SetConfiguredCandidateTranslationShowPos(bool show)
{
    if (!WriteConfiguredValue("general", "candidate_translation_show_pos", show ? "true" : "false"))
        return false;
    g_candidate_translation_show_pos.store(show, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredCandidateTranslationSingleSense()
{
    return g_candidate_translation_single_sense.load(std::memory_order_relaxed);
}

bool SetConfiguredCandidateTranslationSingleSense(bool single)
{
    if (!WriteConfiguredValue("general", "candidate_translation_single_sense", single ? "true" : "false"))
        return false;
    g_candidate_translation_single_sense.store(single, std::memory_order_relaxed);
    return true;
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
    return g_candidate_translation_phonetics.load(std::memory_order_relaxed);
}

bool SetConfiguredCandidateTranslationPhonetics(bool show)
{
    return WriteGeneralSwitch("candidate_translation_phonetics", g_candidate_translation_phonetics, show);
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
    return g_emoji_mixed_input_enabled;
}

bool SetConfiguredEmojiMixedInputEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "emoji_mixed_input", enabled ? "true" : "false"))
    {
        return false;
    }
    g_emoji_mixed_input_enabled = enabled;
    return true;
}

bool GetConfiguredKaomojiMixedInputEnabled()
{
    return g_kaomoji_mixed_input_enabled;
}

bool SetConfiguredKaomojiMixedInputEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "kaomoji_mixed_input", enabled ? "true" : "false"))
    {
        return false;
    }
    g_kaomoji_mixed_input_enabled = enabled;
    return true;
}

bool GetConfiguredSymbolMixedInputEnabled()
{
    return g_symbol_mixed_input_enabled;
}

bool SetConfiguredSymbolMixedInputEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "symbol_mixed_input", enabled ? "true" : "false"))
    {
        return false;
    }
    g_symbol_mixed_input_enabled = enabled;
    return true;
}

bool GetConfiguredCloudCandidatesEnabled()
{
    return g_cloud_candidates_enabled;
}

bool SetConfiguredCloudCandidatesEnabled(bool enabled)
{
    if (!WriteConfiguredValue("general", "cloud_candidates", enabled ? "true" : "false"))
    {
        return false;
    }
    g_cloud_candidates_enabled = enabled;
    return true;
}

// 整句候选来源与去重补位开关的 getter / setter。写入 [association] 段，值域为布尔。
bool GetConfiguredAssocSentenceWordLattice()
{
    return g_assoc_sentence_wordlattice;
}
bool SetConfiguredAssocSentenceWordLattice(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_wordlattice", enabled ? "true" : "false"))
    {
        return false;
    }
    g_assoc_sentence_wordlattice = enabled;
    return true;
}

bool GetConfiguredAssocSentenceGoogle()
{
    return g_assoc_sentence_google;
}
bool SetConfiguredAssocSentenceGoogle(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_google", enabled ? "true" : "false"))
    {
        return false;
    }
    g_assoc_sentence_google = enabled;
    return true;
}

bool GetConfiguredAssocSentenceNeuralDesktop()
{
    return g_assoc_sentence_neural_desktop;
}
bool SetConfiguredAssocSentenceNeuralDesktop(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_neural_desktop", enabled ? "true" : "false"))
    {
        return false;
    }
    g_assoc_sentence_neural_desktop = enabled;
    return true;
}

bool GetConfiguredAssocContextCandidateRerank()
{
    return g_assoc_context_candidate_rerank;
}
bool SetConfiguredAssocContextCandidateRerank(bool enabled)
{
    if (!WriteConfiguredValue("association", "context_candidate_rerank", enabled ? "true" : "false"))
        return false;
    g_assoc_context_candidate_rerank = enabled;
    return true;
}

bool GetConfiguredAssocPrefixCompletion()
{
    return g_assoc_prefix_completion;
}
bool SetConfiguredAssocPrefixCompletion(bool enabled)
{
    if (!WriteConfiguredValue("association", "prefix_completion", enabled ? "true" : "false"))
        return false;
    g_assoc_prefix_completion = enabled;
    return true;
}
metasequoia::PrefixCompletionOptions GetConfiguredPrefixCompletionOptions()
{
    metasequoia::PrefixCompletionOptions options;
    options.enabled = g_assoc_prefix_completion;
    options.minimum_chars = g_assoc_prefix_completion_min_chars;
    return options;
}

bool GetConfiguredAssocSentenceNeuralKeyboard()
{
    return g_assoc_sentence_neural_keyboard;
}
bool SetConfiguredAssocSentenceNeuralKeyboard(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_neural_keyboard", enabled ? "true" : "false"))
    {
        return false;
    }
    g_assoc_sentence_neural_keyboard = enabled;
    return true;
}

// octagram 语法模型总开关。开启时解码期叠加字级搭配分，并在 n-best 上重排出整句来源行
// （标签由模型包自带：万象〔万象〕、八股文〔八股〕、白霜〔墨奇〕）。引擎侧加成没有独立
// 开关——它由 collocation_model 非空隐含开启，所以单个键就够。
bool GetConfiguredAssocSentenceCollocationEnabled()
{
    return g_assoc_sentence_collocation_enabled;
}
bool SetConfiguredAssocSentenceCollocationEnabled(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_collocation_enabled", enabled ? "true" : "false"))
    {
        return false;
    }
    g_assoc_sentence_collocation_enabled = enabled;
    return true;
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
    return g_assoc_sentence_show_next_on_duplicate;
}
bool SetConfiguredAssocSentenceShowNextOnDuplicate(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_show_next_on_duplicate", enabled ? "true" : "false"))
    {
        return false;
    }
    g_assoc_sentence_show_next_on_duplicate = enabled;
    return true;
}

// 只影响候选窗展示，组页时读取，不需要重建引擎会话。
bool GetConfiguredAssocSentenceSourceBadge()
{
    return g_assoc_sentence_source_badge;
}
bool SetConfiguredAssocSentenceSourceBadge(bool enabled)
{
    if (!WriteConfiguredValue("association", "sentence_source_badge", enabled ? "true" : "false"))
    {
        return false;
    }
    g_assoc_sentence_source_badge = enabled;
    return true;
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

bool GetConfiguredQuickPhraseEnabled()
{
    return g_quick_phrase_enabled;
}

bool SetConfiguredQuickPhraseEnabled(bool enabled)
{
    if (!WriteConfiguredValue("utility", "quick_phrase", enabled ? "true" : "false"))
    {
        return false;
    }
    g_quick_phrase_enabled = enabled;
    return true;
}

bool GetConfiguredQuickPhraseCandidatesEnabled()
{
    return g_quick_phrase_candidates_enabled;
}

bool SetConfiguredQuickPhraseCandidatesEnabled(bool enabled)
{
    if (!WriteConfiguredValue("utility", "quick_phrase_candidates", enabled ? "true" : "false"))
    {
        return false;
    }
    g_quick_phrase_candidates_enabled = enabled;
    return true;
}

bool GetConfiguredQuickPhraseFrequencyEnabled()
{
    return g_quick_phrase_frequency_enabled;
}

bool SetConfiguredQuickPhraseFrequencyEnabled(bool enabled)
{
    if (!WriteConfiguredValue("utility", "quick_phrase_frequency", enabled ? "true" : "false"))
    {
        return false;
    }
    g_quick_phrase_frequency_enabled = enabled;
    return true;
}

bool GetConfiguredMixedCandidatesEnabled()
{
    return g_mixed_candidates_enabled;
}

bool SetConfiguredMixedCandidatesEnabled(bool enabled)
{
    if (!WriteConfiguredValue("utility", "mixed_candidates", enabled ? "true" : "false"))
    {
        return false;
    }
    g_mixed_candidates_enabled = enabled;
    return true;
}

bool GetConfiguredDateTimeCandidatesEnabled()
{
    return g_date_time_candidates_enabled;
}

bool SetConfiguredDateTimeCandidatesEnabled(bool enabled)
{
    if (!WriteConfiguredValue("utility", "date_time_candidates", enabled ? "true" : "false"))
    {
        return false;
    }
    g_date_time_candidates_enabled = enabled;
    return true;
}

bool GetConfiguredDateTimeMenuEnabled()
{
    return g_date_time_menu_enabled;
}

bool SetConfiguredDateTimeMenuEnabled(bool enabled)
{
    if (!WriteConfiguredValue("utility", "date_time_menu", enabled ? "true" : "false"))
    {
        return false;
    }
    g_date_time_menu_enabled = enabled;
    return true;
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
    current = pattern;
    return true;
}
} // namespace

const std::string &GetConfiguredDateTimeDateFormat()
{
    return g_date_time_date_format;
}

bool SetConfiguredDateTimeDateFormat(const std::string &pattern)
{
    return WriteDateTimeFormat("date_time_date_format", pattern, g_date_time_date_format);
}

const std::string &GetConfiguredDateTimeTimeFormat()
{
    return g_date_time_time_format;
}

bool SetConfiguredDateTimeTimeFormat(const std::string &pattern)
{
    return WriteDateTimeFormat("date_time_time_format", pattern, g_date_time_time_format);
}

bool GetConfiguredDateTimeModeEnabled()
{
    return g_date_time_mode_enabled;
}

bool SetConfiguredDateTimeModeEnabled(bool enabled)
{
    if (!WriteConfiguredValue("utility", "date_time_mode", enabled ? "true" : "false"))
    {
        return false;
    }
    g_date_time_mode_enabled = enabled;
    return true;
}

bool GetConfiguredEmojiModeEnabled()
{
    return g_emoji_mode_enabled;
}

bool SetConfiguredEmojiModeEnabled(bool enabled)
{
    if (!WriteConfiguredValue("utility", "emoji_mode", enabled ? "true" : "false"))
    {
        return false;
    }
    g_emoji_mode_enabled = enabled;
    return true;
}

bool GetConfiguredKaomojiModeEnabled()
{
    return g_kaomoji_mode_enabled;
}

bool SetConfiguredKaomojiModeEnabled(bool enabled)
{
    if (!WriteConfiguredValue("utility", "kaomoji_mode", enabled ? "true" : "false"))
    {
        return false;
    }
    g_kaomoji_mode_enabled = enabled;
    return true;
}

bool GetConfiguredSymbolModeEnabled()
{
    return g_symbol_mode_enabled;
}

bool SetConfiguredSymbolModeEnabled(bool enabled)
{
    if (!WriteConfiguredValue("utility", "symbol_mode", enabled ? "true" : "false"))
    {
        return false;
    }
    g_symbol_mode_enabled = enabled;
    return true;
}

bool GetConfiguredJianpinModeEnabled()
{
    return g_jianpin_mode_enabled;
}

bool SetConfiguredJianpinModeEnabled(bool enabled)
{
    if (!WriteConfiguredValue("utility", "jianpin_mode", enabled ? "true" : "false"))
    {
        return false;
    }
    g_jianpin_mode_enabled = enabled;
    return true;
}

bool GetConfiguredYModeEnabled()
{
    return g_y_mode_enabled;
}

bool SetConfiguredYModeEnabled(bool enabled)
{
    if (!WriteConfiguredValue("utility", "y_mode", enabled ? "true" : "false"))
    {
        return false;
    }
    g_y_mode_enabled = enabled;
    return true;
}

bool GetConfiguredRModeEnabled()
{
    return g_r_mode_enabled;
}

bool SetConfiguredRModeEnabled(bool enabled)
{
    if (!WriteConfiguredValue("utility", "r_mode", enabled ? "true" : "false"))
    {
        return false;
    }
    g_r_mode_enabled = enabled;
    return true;
}

bool GetConfiguredVModeEnabled()
{
    return g_v_mode_enabled;
}

bool SetConfiguredVModeEnabled(bool enabled)
{
    if (!WriteConfiguredValue("utility", "v_mode", enabled ? "true" : "false"))
    {
        return false;
    }
    g_v_mode_enabled = enabled;
    return true;
}

std::wstring FormatVModeWorkerPayload()
{
    using FanyImeVModeInput::Trigger;
    // 日语模式下当前方案是 JapaneseRomaji，自然落到 Off。
    // 五笔与双拼同款：只认大写 V。小写 v 是合法码字，v+数字现状是「码 v 选第 N 个候选」，
    // 大小写都认会把它变成 V 模式，破坏选词。
    const SchemeType scheme = GetConfiguredActiveInputScheme();
    const Trigger trigger = !g_v_mode_enabled                 ? Trigger::Off
                            : scheme == SchemeType::Quanpin   ? Trigger::AnyCase
                            : scheme == SchemeType::Shuangpin ? Trigger::UppercaseOnly
                            : scheme == SchemeType::Wubi      ? Trigger::UppercaseOnly
                                                              : Trigger::Off;
    return std::wstring(1, FanyImeVModeInput::PayloadFromTrigger(trigger));
}

// 日期时间模式只在全拼、双拼、五笔里开放，和 Shift+T 的触发条件一致；日语模式下方案是 JapaneseRomaji，
// 自然落到关。方案与开关在这里合成一个布尔，TSF 只收这一位，不把方案名传过去。
bool IsDateTimeModeActive()
{
    const SchemeType scheme = GetConfiguredActiveInputScheme();
    return g_date_time_mode_enabled &&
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

bool GetConfiguredDrDictLookupPreeditHotkeySwitch()
{
    return g_dr_dict_lookup_preedit_hotkey.load(std::memory_order_relaxed);
}

bool SetConfiguredDrDictLookupPreeditHotkey(bool enabled)
{
    if (!WriteConfiguredValue("dr_dict", "lookup_preedit_ctrl_alt_enter", enabled ? "true" : "false"))
    {
        return false;
    }
    g_dr_dict_lookup_preedit_hotkey.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredDrDictLookupCandidateHotkey()
{
    return GetConfiguredDrDictEnabled() && GetConfiguredDrDictLookupCandidateHotkeySwitch();
}

bool GetConfiguredDrDictLookupPreeditHotkey()
{
    return GetConfiguredDrDictEnabled() && GetConfiguredDrDictLookupPreeditHotkeySwitch();
}

bool GetConfiguredDrDictEnglishPopupSwitch()
{
    return g_dr_dict_english_popup.load(std::memory_order_relaxed);
}

bool SetConfiguredDrDictEnglishPopup(bool enabled)
{
    if (!WriteConfiguredValue("dr_dict", "english_popup", enabled ? "true" : "false"))
    {
        return false;
    }
    g_dr_dict_english_popup.store(enabled, std::memory_order_relaxed);
    return true;
}

bool GetConfiguredDrDictEnglishPopup()
{
    return GetConfiguredDrDictEnabled() && GetConfiguredDrDictEnglishPopupSwitch();
}
