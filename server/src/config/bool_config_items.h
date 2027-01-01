#pragma once

#include <array>
#include <cstddef>
#include <string_view>

enum class BoolConfig : std::size_t
{
    QuickPhraseCandidates,
    QuickPhraseFrequency,
    MixedCandidates,
    DateTimeCandidates,
    DateTimeMenu,
    DateTimeMode,
    EmojiMode,
    KaomojiMode,
    SymbolMode,
    JianpinMode,
    YMode,
    RMode,
    VMode,
    FloatingToolbar,
    CaretStateIndicator,
    CaretStateIndicatorOnFocus,
    FloatingToolbarAutoHide,
    FloatingToolbarEdgeHide,
    FloatingToolbarShadow,
    CnEnMixedInput,
    CloudCandidates,
    EmojiMixedInput,
    KaomojiMixedInput,
    SymbolMixedInput,
    PagingPageUpDown,
    PagingMouseWheel,
    CandidateArrowNavigation,
    SentenceWordlattice,
    SentenceGoogle,
    SentenceNeuralDesktop,
    SentenceNeuralKeyboard,
    ContextCandidateRerank,
    SentenceShowNextOnDuplicate,
    SentenceCollocationEnabled,
    SentenceSourceBadge,
    WubiMixedPinyin,
    WubiFourCodeAutoCommit,
    WubiFifthCodeTopCommit,
    EscapeKeepsSelectedWord,
    EnterLearnsEnglishWord,
    SmartPunctuation,
    SmartPunctuationSpaceConvert,
    SmartPunctuationDirectDigit,
    SmartPunctuationDirectLetter,
    PairedPunctuation,
    AutocorrectTransposition,
    AutocorrectNeighbor,
    AutocorrectDeletion,
    AutocorrectInsertion,
    AutocorrectMarker,
    FuzzyPinyinHint,
    CandidateWindowFollowCursor,
    CandidateWindowFitContent,
    CandidateWindowSingleLine,
    SettingsLaunchAnimation,
    AutoDownloadUpdate,
    TsfDiagnosticLog,
    CandidateHorizontalArrowNavigation,
    CandidateTranslationShowPos,
    CandidateTranslationSingleSense,
    CandidateTranslationPhonetics,
    PrefixCompletion,
    FirstCandidateBackground,
    CandidateWindowFixedWidth,
    CandidateWindowFixedHeight,
    CandidateWindowPreeditShuangpinQuanpin,
    SettingsTraditional,
    SmartPunctuationRepeatToChinese,
    FullwidthFollowsLanguage,
    FullwidthChinese,
    FullwidthJapanese,
    DiscardSpellingOnBlur,
    WubiCodeHint,
    JapaneseEditByKana,
    JapaneseCommaPeriodPaging,
    JapaneseBracketCandidates,
    EnglishCommitWithSpace,
    ChineseAsciiSpacing,
    ChineseAsciiSpacingWithinWord,
    SecondThirdShift,
    SecondThirdCtrl,
    QuanpinQuoteSelectsThird,
    TabJumpsOutOfPair,
    NumpadTypesDigits,
    ShowSpHelpcodeInCandidateWindow,
    ShowQpHelpcodeInCandidateWindow,
    PagingHelpcodeMinusEqual,
    PagingHelpcodeCommaPeriod,
    PagingHelpcodeBrackets,
    PagingHelpcodeTab,
    PagingHelpcodePageUpDown,
    LookupPreeditCtrlAltEnter,
    EnglishPopup,
    StatisticsEnabled,
    SettingsRememberWindowSize,
    Count
};

struct BoolConfigItem
{
    BoolConfig id;
    std::string_view section;
    std::string_view key;
    bool fallback;
};

inline constexpr std::array<BoolConfigItem, static_cast<std::size_t>(BoolConfig::Count)> kBoolConfigItems = {{
    {BoolConfig::QuickPhraseCandidates, "utility", "quick_phrase_candidates", false},
    {BoolConfig::QuickPhraseFrequency, "utility", "quick_phrase_frequency", true},
    {BoolConfig::MixedCandidates, "utility", "mixed_candidates", true},
    {BoolConfig::DateTimeCandidates, "utility", "date_time_candidates", false},
    {BoolConfig::DateTimeMenu, "utility", "date_time_menu", true},
    {BoolConfig::DateTimeMode, "utility", "date_time_mode", true},
    {BoolConfig::EmojiMode, "utility", "emoji_mode", false},
    {BoolConfig::KaomojiMode, "utility", "kaomoji_mode", false},
    {BoolConfig::SymbolMode, "utility", "symbol_mode", true},
    {BoolConfig::JianpinMode, "utility", "jianpin_mode", true},
    {BoolConfig::YMode, "utility", "y_mode", true},
    {BoolConfig::RMode, "utility", "r_mode", true},
    {BoolConfig::VMode, "utility", "v_mode", true},
    {BoolConfig::FloatingToolbar, "general", "floating_toolbar", true},
    {BoolConfig::CaretStateIndicator, "general", "caret_state_indicator", false},
    {BoolConfig::CaretStateIndicatorOnFocus, "general", "caret_state_indicator_on_focus", false},
    {BoolConfig::FloatingToolbarAutoHide, "general", "floating_toolbar_auto_hide", false},
    {BoolConfig::FloatingToolbarEdgeHide, "general", "floating_toolbar_edge_hide", true},
    {BoolConfig::FloatingToolbarShadow, "general", "floating_toolbar_shadow", true},
    {BoolConfig::CnEnMixedInput, "general", "cn_en_mixed_input", false},
    {BoolConfig::CloudCandidates, "general", "cloud_candidates", true},
    {BoolConfig::EmojiMixedInput, "general", "emoji_mixed_input", false},
    {BoolConfig::KaomojiMixedInput, "general", "kaomoji_mixed_input", false},
    {BoolConfig::SymbolMixedInput, "general", "symbol_mixed_input", false},
    {BoolConfig::PagingPageUpDown, "general", "paging_page_up_down", true},
    {BoolConfig::PagingMouseWheel, "general", "paging_mouse_wheel", false},
    {BoolConfig::CandidateArrowNavigation, "general", "candidate_arrow_navigation", true},
    {BoolConfig::SentenceWordlattice, "association", "sentence_wordlattice", false},
    {BoolConfig::SentenceGoogle, "association", "sentence_google", true},
    {BoolConfig::SentenceNeuralDesktop, "association", "sentence_neural_desktop", false},
    {BoolConfig::SentenceNeuralKeyboard, "association", "sentence_neural_keyboard", true},
    {BoolConfig::ContextCandidateRerank, "association", "context_candidate_rerank", false},
    {BoolConfig::SentenceShowNextOnDuplicate, "association", "sentence_show_next_on_duplicate", false},
    {BoolConfig::SentenceCollocationEnabled, "association", "sentence_collocation_enabled", false},
    {BoolConfig::SentenceSourceBadge, "association", "sentence_source_badge", false},
    {BoolConfig::WubiMixedPinyin, "input", "wubi_mixed_pinyin", false},
    {BoolConfig::WubiFourCodeAutoCommit, "input", "wubi_four_code_auto_commit", true},
    {BoolConfig::WubiFifthCodeTopCommit, "input", "wubi_fifth_code_top_commit", true},
    {BoolConfig::EscapeKeepsSelectedWord, "input", "escape_keeps_selected_word", false},
    {BoolConfig::EnterLearnsEnglishWord, "input", "enter_learns_english_word", true},
    {BoolConfig::SmartPunctuation, "input", "smart_punctuation", false},
    {BoolConfig::SmartPunctuationSpaceConvert, "input", "smart_punctuation_space_convert", false},
    {BoolConfig::SmartPunctuationDirectDigit, "input", "smart_punctuation_direct_digit", false},
    {BoolConfig::SmartPunctuationDirectLetter, "input", "smart_punctuation_direct_letter", false},
    {BoolConfig::PairedPunctuation, "input", "paired_punctuation", true},
    // The legacy single "quanpin.autocorrect" key is deliberately not read anymore:
    // all four correction types default to off and users opt in from the settings page.
    // The two legacy switches may still be set by users who had them on; the deletion and
    // insertion keys are new and get no inheritance from them (upgrade default: off).
    {BoolConfig::AutocorrectTransposition, "quanpin", "autocorrect_transposition", false},
    {BoolConfig::AutocorrectNeighbor, "quanpin", "autocorrect_neighbor", false},
    {BoolConfig::AutocorrectDeletion, "quanpin", "autocorrect_deletion", false},
    {BoolConfig::AutocorrectInsertion, "quanpin", "autocorrect_insertion", false},
    {BoolConfig::AutocorrectMarker, "quanpin", "autocorrect_marker", true},
    // Whether fuzzy pinyin candidates mark characters whose reading differs from the typed code with
    // their canonical spelling. On by default; display-only and independent of the master switch.
    {BoolConfig::FuzzyPinyinHint, "input", "fuzzy_pinyin_hint", true},
    {BoolConfig::CandidateWindowFollowCursor, "appearance", "candidate_window_follow_cursor", true},
    {BoolConfig::CandidateWindowFitContent, "appearance", "candidate_window_fit_content", false},
    {BoolConfig::CandidateWindowSingleLine, "appearance", "candidate_window_single_line", false},
    {BoolConfig::SettingsLaunchAnimation, "appearance", "settings_launch_animation", true},
    // 发现新版本时由后台自动下载安装包并校验。出厂关闭：自动下载会占带宽和磁盘，
    // 属于要用户主动打开的行为。
    {BoolConfig::AutoDownloadUpdate, "appearance", "auto_download_update", false},
    {BoolConfig::TsfDiagnosticLog, "general", "tsf_diagnostic_log", false},
    {BoolConfig::CandidateHorizontalArrowNavigation, "general", "candidate_horizontal_arrow_navigation", false},
    {BoolConfig::CandidateTranslationShowPos, "general", "candidate_translation_show_pos", true},
    {BoolConfig::CandidateTranslationSingleSense, "general", "candidate_translation_single_sense", false},
    {BoolConfig::CandidateTranslationPhonetics, "general", "candidate_translation_phonetics", false},
    {BoolConfig::PrefixCompletion, "association", "prefix_completion", true},
    {BoolConfig::FirstCandidateBackground, "appearance", "first_candidate_background", true},
    {BoolConfig::CandidateWindowFixedWidth, "appearance", "candidate_window_fixed_width", false},
    {BoolConfig::CandidateWindowFixedHeight, "appearance", "candidate_window_fixed_height", false},
    {BoolConfig::CandidateWindowPreeditShuangpinQuanpin, "appearance", "candidate_window_preedit_shuangpin_quanpin",
     false},
    {BoolConfig::SettingsTraditional, "appearance", "settings_traditional", false},
    {BoolConfig::SmartPunctuationRepeatToChinese, "input", "smart_punctuation_repeat_to_chinese", false},
    {BoolConfig::FullwidthFollowsLanguage, "input", "fullwidth_follows_language", false},
    {BoolConfig::FullwidthChinese, "input", "fullwidth_chinese", false},
    {BoolConfig::FullwidthJapanese, "input", "fullwidth_japanese", false},
    {BoolConfig::DiscardSpellingOnBlur, "input", "discard_spelling_on_blur", false},
    {BoolConfig::WubiCodeHint, "input", "wubi_code_hint", false},
    {BoolConfig::JapaneseEditByKana, "input", "japanese_edit_by_kana", true},
    {BoolConfig::JapaneseCommaPeriodPaging, "input", "japanese_comma_period_paging", false},
    {BoolConfig::JapaneseBracketCandidates, "input", "japanese_bracket_candidates", false},
    {BoolConfig::EnglishCommitWithSpace, "input", "english_commit_with_space", true},
    {BoolConfig::ChineseAsciiSpacing, "input", "chinese_ascii_spacing", false},
    {BoolConfig::ChineseAsciiSpacingWithinWord, "input", "chinese_ascii_spacing_within_word", false},
    {BoolConfig::SecondThirdShift, "input", "second_third_shift", false},
    {BoolConfig::SecondThirdCtrl, "input", "second_third_ctrl", false},
    {BoolConfig::QuanpinQuoteSelectsThird, "input", "quanpin_quote_selects_third", false},
    {BoolConfig::TabJumpsOutOfPair, "input", "tab_jumps_out_of_pair", false},
    {BoolConfig::NumpadTypesDigits, "input", "numpad_types_digits", false},
    {BoolConfig::ShowSpHelpcodeInCandidateWindow, "helpcode", "show_sp_helpcode_in_candidate_window", true},
    {BoolConfig::ShowQpHelpcodeInCandidateWindow, "helpcode", "show_qp_helpcode_in_candidate_window", true},
    {BoolConfig::PagingHelpcodeMinusEqual, "helpcode", "paging_helpcode_minus_equal", false},
    {BoolConfig::PagingHelpcodeCommaPeriod, "helpcode", "paging_helpcode_comma_period", false},
    {BoolConfig::PagingHelpcodeBrackets, "helpcode", "paging_helpcode_brackets", false},
    {BoolConfig::PagingHelpcodeTab, "helpcode", "paging_helpcode_tab", false},
    {BoolConfig::PagingHelpcodePageUpDown, "helpcode", "paging_helpcode_page_up_down", false},
    {BoolConfig::LookupPreeditCtrlAltEnter, "dr_dict", "lookup_preedit_ctrl_alt_enter", false},
    {BoolConfig::EnglishPopup, "dr_dict", "english_popup", true},
    // 本机输入统计，默认关闭。关闭是整个统计链路的门控：线程收到帧也只丢弃，
    // 不会创建 stats.db，这是隐私契约里可观察的那一半。
    {BoolConfig::StatisticsEnabled, "statistics", "enabled", false},
    {BoolConfig::SettingsRememberWindowSize, "appearance", "settings_remember_window_size", true},
}};

namespace bool_config_detail
{
constexpr bool IdsMatchIndices()
{
    for (std::size_t i = 0; i < kBoolConfigItems.size(); ++i)
    {
        if (static_cast<std::size_t>(kBoolConfigItems[i].id) != i)
            return false;
    }
    return true;
}

constexpr bool PathsAreUnique()
{
    for (std::size_t i = 0; i < kBoolConfigItems.size(); ++i)
    {
        for (std::size_t j = i + 1; j < kBoolConfigItems.size(); ++j)
        {
            if (kBoolConfigItems[i].section == kBoolConfigItems[j].section &&
                kBoolConfigItems[i].key == kBoolConfigItems[j].key)
                return false;
        }
    }
    return true;
}
} // namespace bool_config_detail

static_assert(bool_config_detail::IdsMatchIndices(),
              "bool_config_items.h: row i of kBoolConfigItems must carry the i-th BoolConfig value; "
              "add the missing row or move it to the position of its enumerator");
static_assert(bool_config_detail::PathsAreUnique(),
              "bool_config_items.h: two rows of kBoolConfigItems have the same section and key");

bool GetConfiguredBool(BoolConfig id);
bool SetConfiguredBool(BoolConfig id, bool enabled);
const BoolConfigItem *FindBoolConfigItem(std::string_view path);
