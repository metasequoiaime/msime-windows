#include "input_session.h"

#include "../common/helpcode_utils.h"
#include "../contracts/date_time_input.h"
#include "../contracts/direct_helpcode.h"
#include "../contracts/temporary_japanese_input.h"
#include "../local_modes/date_time_query.h"
#include "../local_modes/emoji_query.h"
#include "../local_modes/jianpin_query.h"
#include "../local_modes/kaomoji_query.h"
#include "../local_modes/quick_phrase_query.h"
#include "../quanpin/quanpin_query.h"
#include "../quanpin/quanpin_utils.h"
#include "../shuangpin/shuangpin_query.h"
#include "../user_dictionary/user_dictionary_journal.h"
#include "data_path.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <unordered_set>
#include <utf8/cpp17.h>
#include <utility>

namespace metasequoia
{
namespace
{
// 引擎没有页长的概念，快捷短语组最多退到默认页长 6 的末位。
constexpr int kQuickPhraseMaxSlot = 5;

const char *frequency_mode_name(FrequencyAdjustmentMode mode)
{
    switch (mode)
    {
    case FrequencyAdjustmentMode::Disabled:
        return "disabled";
    case FrequencyAdjustmentMode::Pin:
        return "pin";
    case FrequencyAdjustmentMode::Halve:
        return "halve";
    case FrequencyAdjustmentMode::Linear:
        return "linear";
    case FrequencyAdjustmentMode::Promote:
        return "promote";
    }
    return nullptr;
}

std::string online_identity(const QueryRequest &request)
{
    const std::string &input = request.raw_input_with_cases.empty() ? request.raw_input : request.raw_input_with_cases;
    return std::to_string(static_cast<int>(request.scheme)) + ":" + input;
}

} // namespace

InputSession::InputSession(SchemeType scheme_type, unsigned quanpin_autocorrect_types, bool helpcode_enabled,
                           bool chinese_punctuation_enabled, bool candidate_learning_enabled, RuntimePaths paths)
    : paths_(std::move(paths)), candidate_queries_(paths_, GetXiaoheShuangpinProfile()),
      engine_(scheme_type, GetXiaoheShuangpinProfile(), paths_), quanpin_autocorrect_types_(quanpin_autocorrect_types),
      quanpin_helpcode_enabled_(helpcode_enabled), shuangpin_helpcode_enabled_(helpcode_enabled),
      chinese_punctuation_enabled_(chinese_punctuation_enabled),
      candidate_learning_enabled_(candidate_learning_enabled), shuangpin_profile_(GetXiaoheShuangpinProfile())
{
    engine_.set_quanpin_autocorrect_types(quanpin_autocorrect_types_);
    engine_.set_quanpin_helpcode_enabled(quanpin_helpcode_enabled_);
    engine_.set_shuangpin_helpcode_enabled(shuangpin_helpcode_enabled_);
}

InputSession::InputSession(SchemeType scheme_type, const ShuangpinProfile &shuangpin_profile, RuntimePaths paths)
    : paths_(std::move(paths)), candidate_queries_(paths_, shuangpin_profile),
      engine_(scheme_type, shuangpin_profile, paths_), shuangpin_profile_(shuangpin_profile)
{
    engine_.set_quanpin_autocorrect_types(quanpin_autocorrect_types_);
    engine_.set_quanpin_helpcode_enabled(quanpin_helpcode_enabled_);
    engine_.set_shuangpin_helpcode_enabled(shuangpin_helpcode_enabled_);
}

KeyResult InputSession::handle_character(char character, bool shift_only)
{
    if (caret_position() < editing_text().size())
        return insert_at_caret(character);
    caret_.reset();
    if (dedicated_english_mode_)
    {
        const bool ascii_letter = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
        if (!ascii_letter)
        {
            return {true, std::nullopt, std::nullopt};
        }
        dedicated_english_preedit_.push_back(character);
        update_dedicated_english_candidates();
        return {true, std::nullopt, std::nullopt};
    }
    if (local_input_mode_ != LocalInputMode::None)
    {
        return handle_local_character(character);
    }

    if (scheme() == SchemeType::Zhuyin)
    {
        // Zhuyin claims Dachen phonetic keys, tone keys, and Taiwan Shift punctuation directly
        // without activating pinyin local modes (U/T/K/E/M/J/Y/R).
        const bool shift_punct = FanyImeZhuyin::LookupShiftPunctuation(character) != nullptr;
        const bool dachen_key = FanyImeZhuyin::LookupSymbol(character) != nullptr;
        const bool tone_key = FanyImeZhuyin::LookupToneMark(character) != nullptr && has_composition();
        if (!shift_punct && !dachen_key && !tone_key)
        {
            return {};
        }
        const std::string previous_preedit = preedit();
        const auto uch = static_cast<unsigned char>(character);
        const ImeKeyCode vk = character == ' ' ? ImeKey::Space : static_cast<ImeKeyCode>(std::toupper(uch));
        engine_.handle_key(vk, shift_only ? FanyImeZhuyin::kModShift : 0, static_cast<ImeCharacter>(uch));
        std::string committed = engine_.take_zhuyin_committed();
        update_mixed_candidates();
        if (!committed.empty())
        {
            online_requests_.invalidate();
            return {true, std::move(committed), std::nullopt};
        }
        const bool handled = preedit() != previous_preedit || has_composition();
        if (handled)
            online_requests_.invalidate();
        return {handled, std::nullopt, std::nullopt};
    }

    if (shift_only && character == 'U' && local_mode_options_.radical && !has_composition() &&
        (scheme() == SchemeType::Quanpin || scheme() == SchemeType::Shuangpin))
    {
        local_input_mode_ = LocalInputMode::Radical;
        local_preedit_ = "U";
        local_candidates_.clear();
        return {true, std::nullopt, std::nullopt};
    }
    if (shift_only && character == 'T' && local_mode_options_.date_time && !has_composition() &&
        (scheme() == SchemeType::Quanpin || scheme() == SchemeType::Shuangpin))
    {
        local_input_mode_ = LocalInputMode::DateTime;
        local_preedit_ = "T";
        local_candidates_.clear();
        return {true, std::nullopt, std::nullopt};
    }
    if (shift_only && character == 'K' && local_mode_options_.quick_phrase && !has_composition() &&
        (scheme() == SchemeType::Quanpin || scheme() == SchemeType::Shuangpin))
    {
        local_input_mode_ = LocalInputMode::QuickPhrase;
        local_preedit_ = "K";
        local_candidates_.clear();
        return {true, std::nullopt, std::nullopt};
    }
    if (shift_only && character == 'E' && local_mode_options_.emoji && !has_composition() &&
        (scheme() == SchemeType::Quanpin || scheme() == SchemeType::Shuangpin))
    {
        local_input_mode_ = LocalInputMode::Emoji;
        local_preedit_ = "E";
        local_candidates_.clear();
        return {true, std::nullopt, std::nullopt};
    }
    if (shift_only && character == 'M' && local_mode_options_.kaomoji && !has_composition() &&
        (scheme() == SchemeType::Quanpin || scheme() == SchemeType::Shuangpin))
    {
        local_input_mode_ = LocalInputMode::Kaomoji;
        local_preedit_ = "M";
        local_candidates_.clear();
        return {true, std::nullopt, std::nullopt};
    }
    // 超级简拼只保留给双拼：全拼直接打声母就是简拼，Shift+J 留作普通大写 J。
    if (shift_only && character == 'J' && local_mode_options_.super_jianpin && !has_composition() &&
        scheme() == SchemeType::Shuangpin)
    {
        local_input_mode_ = LocalInputMode::SuperJianpin;
        local_preedit_ = "J";
        local_candidates_.clear();
        return {true, std::nullopt, std::nullopt};
    }
    if (shift_only && character == 'Y' && local_mode_options_.temporary_english && !has_composition() &&
        (scheme() == SchemeType::Quanpin || scheme() == SchemeType::Shuangpin))
    {
        local_input_mode_ = LocalInputMode::TemporaryEnglish;
        local_preedit_ = "Y";
        local_candidates_.clear();
        return {true, std::nullopt, std::nullopt};
    }
    if (shift_only && character == 'R' && local_mode_options_.temporary_japanese && !has_composition() &&
        (scheme() == SchemeType::Quanpin || scheme() == SchemeType::Shuangpin || is_japanese()))
    {
        temporary_original_scheme_ = scheme();
        const bool reverse = is_japanese();
        engine_.switch_scheme(reverse ? SchemeType::Quanpin : SchemeType::JapaneseRomaji);
        local_input_mode_ = reverse ? LocalInputMode::TemporaryChinese : LocalInputMode::TemporaryJapanese;
        local_preedit_ = "R";
        local_candidates_.clear();
        return {true, std::nullopt, std::nullopt};
    }

    const bool lowercase_letter = character >= 'a' && character <= 'z';
    const bool japanese_long_vowel = is_japanese() && character == '-';
    const bool semicolon_final =
        character == ';' && scheme() == SchemeType::Shuangpin && ShuangpinProfileUsesSemicolonFinal(shuangpin_profile_);
    const bool mid_sentence_marker = character == shuangpin::kMidSentenceHelpcodeMarker && has_composition() &&
                                     accepts_mid_sentence_helpcode_marker();
    const bool end_helpcode_marker = character == shuangpin::kEndHelpcodeMarker && has_composition() &&
                                     accepts_end_helpcode_marker_at(get_pinyin_sequence_with_cases().size());
    // 句中辅助码：反引号后的第一码大小写都收，紧跟的大写字母是第二码，与辅助码开关无关。
    const bool mid_sentence_code = accepts_mid_sentence_code_at(get_pinyin_sequence_with_cases().size(), character);
    // 直接辅助码：辅码可以用大写敲（万象的大写变体），四码后接 / 终止。
    const bool direct_slash = character == '/' && has_composition() &&
                              accepts_direct_helpcode_slash_at(get_pinyin_sequence_with_cases().size());
    const bool active_helpcode =
        character >= 'A' && character <= 'Z' && has_composition() &&
        ((scheme() == SchemeType::Quanpin && quanpin_helpcode_enabled_) ||
         (scheme() == SchemeType::Shuangpin && (shuangpin_helpcode_enabled_ || direct_helpcode_enabled_)));
    if (!lowercase_letter && !active_helpcode && !mid_sentence_code && !mid_sentence_marker && !end_helpcode_marker &&
        character != '\'' && !semicolon_final && !direct_slash && !japanese_long_vowel)
    {
        return {};
    }
    if (character == '\'' && !has_composition())
    {
        return {};
    }

    const std::string previous_preedit = preedit();
    const auto unsigned_character = static_cast<unsigned char>(character);
    const ImeKeyCode key_code = character == '\''     ? ImeKey::Apostrophe
                                : japanese_long_vowel ? ImeKey::Minus
                                : direct_slash        ? ImeKey::Slash
                                : mid_sentence_marker ? ImeKey::Backquote
                                : end_helpcode_marker ? ImeKey::Backquote
                                : semicolon_final     ? ImeKey::Semicolon
                                                      : static_cast<ImeKeyCode>(std::toupper(unsigned_character));
    engine_.handle_key(key_code, 0, static_cast<ImeCharacter>(unsigned_character));
    update_mixed_candidates();
    const bool handled = preedit() != previous_preedit;
    if (handled)
    {
        online_requests_.invalidate();
    }
    return {handled, std::nullopt, std::nullopt};
}

KeyResult InputSession::handle_candidate_key(char character)
{
    if (!has_composition() || character < '1' || character > '9')
    {
        return {};
    }
    return select_candidate(static_cast<std::size_t>(character - '1'));
}

KeyResult InputSession::handle_punctuation(char character)
{
    std::string punctuation;
    if (!dedicated_english_mode_ && is_japanese())
    {
        // A typed hyphen belongs to the romaji long-vowel handler.
        if (character == '-')
            return {};
        const auto mark = FanyImeTemporaryJapanese::CandidatePunctuation(0, static_cast<unsigned char>(character));
        if (!mark)
            return {};
        utf8::append(mark, std::back_inserter(punctuation));
        const auto &raw = get_pinyin_sequence_with_cases();
        if (has_composition() && !FanyImeTemporaryJapanese::HasRomajiBody(raw.data(), raw.size()))
            reset_composition();
    }
    else
    {
        const auto translated = chinese_punctuation_enabled_ ? punctuation_.translate(character) : nullptr;
        if (!translated)
            return {};
        punctuation = translated;
    }

    KeyResult result = finish_composition();
    result.handled = true;
    std::string text = result.commit.value_or("");
    text += punctuation;
    result.commit = std::move(text);
    return result;
}

KeyResult InputSession::handle_command(Command command)
{
    if (!has_composition())
    {
        return {};
    }

    switch (command)
    {
    case Command::MoveLeft:
    case Command::MoveRight:
    case Command::MoveHome:
    case Command::MoveEnd:
    case Command::DeleteForward:
        return edit_at_caret(command);
    case Command::Backspace:
        if (caret_position() < editing_text().size())
            return edit_at_caret(command);
        caret_.reset();
        if (dedicated_english_mode_)
        {
            dedicated_english_preedit_.pop_back();
            update_dedicated_english_candidates();
            return {true, std::nullopt, std::nullopt};
        }
        if (local_input_mode_ != LocalInputMode::None)
        {
            std::optional<std::string> diagnostic;
            if (local_preedit_.size() <= 1)
            {
                reset_composition();
            }
            else if (IsTemporaryRMode(local_input_mode_))
            {
                engine_.handle_key(ImeKey::Backspace);
                local_preedit_ = "R" + engine_.get_preedit();
                local_candidates_ = engine_.get_candidates();
            }
            else
            {
                local_preedit_.pop_back();
                diagnostic = update_local_candidates();
            }
            return {true, std::nullopt, std::move(diagnostic)};
        }
        engine_.handle_key(ImeKey::Backspace);
        update_mixed_candidates();
        discard_abandoned_phrase_progress();
        online_requests_.invalidate();
        return {true, std::nullopt, std::nullopt};
    case Command::CommitCandidate:
        return commit(0);
    case Command::CommitRaw: {
        std::string raw = preedit();
        if ((local_input_mode_ == LocalInputMode::TemporaryEnglish || IsTemporaryRMode(local_input_mode_)) &&
            !raw.empty())
        {
            raw.erase(raw.begin());
        }
        std::optional<std::string> diagnostic;
        if (dedicated_english_mode_ &&
            !user_dictionary::learn_entered_english_word(path_to_utf8(paths_.dictionary(assets::english_dictionary)),
                                                         path_to_utf8(paths_.user(assets::user_journal)), raw))
        {
            diagnostic = "English word could not be learned.";
        }
        reset_composition();
        return {true, std::move(raw), std::move(diagnostic)};
    }
    case Command::Cancel:
        reset_composition();
        return {true, std::nullopt, std::nullopt};
    }
    return {};
}

KeyResult InputSession::select_candidate(std::size_t index)
{
    if (!has_composition() || index >= candidates().size())
    {
        return {};
    }
    return commit(index);
}

KeyResult InputSession::finish_composition(std::size_t first_index)
{
    KeyResult result;
    while (has_composition())
    {
        auto part = commit(first_index);
        first_index = 0;
        result.handled = true;
        if (part.commit)
        {
            if (!result.commit)
            {
                result.commit = std::string{};
            }
            *result.commit += *part.commit;
        }
        if (part.diagnostic)
        {
            result.diagnostic = std::move(part.diagnostic);
        }
    }
    return result;
}

KeyResult InputSession::select_candidate(const std::string &candidate)
{
    const auto found = std::find_if(candidates().begin(), candidates().end(),
                                    [&](const WordItem &item) { return item.word == candidate; });
    if (found == candidates().end())
    {
        return {};
    }
    return commit(static_cast<std::size_t>(std::distance(candidates().begin(), found)));
}

KeyResult InputSession::select_candidate_edge(std::size_t index, CandidateEdge edge)
{
    if (!has_composition() || index >= candidates().size())
    {
        return {};
    }

    const std::string &candidate = candidates()[index].word;
    std::string character = edge == CandidateEdge::FirstHan ? HelpcodeUtils::get_first_han_char(candidate)
                                                            : HelpcodeUtils::get_last_han_char(candidate);
    if (character.empty())
    {
        return {};
    }

    reset_composition();
    return {true, std::move(character), std::nullopt};
}

void InputSession::set_shuangpin_helpcode_enabled(bool enabled)
{
    if (shuangpin_helpcode_enabled_ == enabled)
    {
        return;
    }
    shuangpin_helpcode_enabled_ = enabled;
    engine_.set_shuangpin_helpcode_enabled(enabled);
    update_mixed_candidates();
    online_requests_.invalidate();
}

void InputSession::set_shuangpin_helpcode_triggers(bool direct, bool uppercase_trigger)
{
    if (shuangpin_helpcode_direct_ == direct && end_helpcode_uppercase_trigger_enabled_ == uppercase_trigger)
    {
        return;
    }
    shuangpin_helpcode_direct_ = direct;
    end_helpcode_uppercase_trigger_enabled_ = uppercase_trigger;
    engine_.set_shuangpin_helpcode_triggers(direct, uppercase_trigger);
    update_mixed_candidates();
    online_requests_.invalidate();
}

bool InputSession::accepts_end_helpcode_marker_at(std::size_t caret) const
{
    // 直接辅助码接管辅码时末尾辅助码整个让位，引导键也就不收。
    if (!shuangpin_helpcode_enabled_ || shuangpin_helpcode_direct_ || direct_helpcode_enabled_ || !is_shuangpin() ||
        dedicated_english_mode_ || local_input_mode_ != LocalInputMode::None)
    {
        return false;
    }
    const std::string &typed = get_pinyin_sequence_with_cases();
    return FanyImeMidSentenceHelpcode::AcceptsEndMarkerAt(typed.data(), typed.size(), caret,
                                                          engine_.helpcode_uppercase_triggers());
}

void InputSession::set_mid_sentence_helpcode_enabled(bool enabled)
{
    if (mid_sentence_helpcode_enabled_ == enabled)
    {
        return;
    }
    mid_sentence_helpcode_enabled_ = enabled;
    engine_.set_mid_sentence_helpcode_enabled(enabled);
    update_mixed_candidates();
    online_requests_.invalidate();
}

void InputSession::set_direct_helpcode_enabled(bool enabled)
{
    if (direct_helpcode_enabled_ == enabled)
    {
        return;
    }
    direct_helpcode_enabled_ = enabled;
    engine_.set_direct_helpcode_enabled(enabled);
    update_mixed_candidates();
    online_requests_.invalidate();
}

void InputSession::set_direct_helpcode_markers(bool slash, bool uppercase)
{
    if (direct_helpcode_slash_marker_ == slash && direct_helpcode_uppercase_marker_ == uppercase)
    {
        return;
    }
    direct_helpcode_slash_marker_ = slash;
    direct_helpcode_uppercase_marker_ = uppercase;
    engine_.set_direct_helpcode_markers(slash, uppercase);
    update_mixed_candidates();
    online_requests_.invalidate();
}

void InputSession::set_direct_helpcode_end_trigger_enabled(bool enabled)
{
    if (direct_helpcode_end_trigger_enabled_ == enabled)
    {
        return;
    }
    direct_helpcode_end_trigger_enabled_ = enabled;
    engine_.set_direct_helpcode_end_trigger_enabled(enabled);
    update_mixed_candidates();
    online_requests_.invalidate();
}

std::optional<std::string> InputSession::direct_helpcode_end_trigger_prefix(const std::string &typed)
{
    if (!direct_helpcode_enabled_ || !direct_helpcode_end_trigger_enabled_ || !is_shuangpin() ||
        dedicated_english_mode_ || local_input_mode_ != LocalInputMode::None)
    {
        return std::nullopt;
    }
    return engine_.direct_helpcode_end_trigger_prefix(typed);
}

bool InputSession::accepts_direct_helpcode_slash_at(std::size_t caret) const
{
    if (!direct_helpcode_enabled_ || !direct_helpcode_slash_marker_ || !is_shuangpin() || dedicated_english_mode_ ||
        local_input_mode_ != LocalInputMode::None)
    {
        return false;
    }
    const std::string &typed = get_pinyin_sequence_with_cases();
    return FanyImeDirectHelpcode::AcceptsSlashAt(typed.data(), typed.size(), caret);
}

bool InputSession::accepts_mid_sentence_helpcode_marker() const
{
    return accepts_mid_sentence_helpcode_marker_at(caret_position());
}

bool InputSession::accepts_mid_sentence_helpcode_marker_at(std::size_t caret) const
{
    // 直接辅助码开着时反引号不再是编码键：两套辅码同时生效，同一个音节会被约束两遍。
    if (!mid_sentence_helpcode_enabled_ || direct_helpcode_enabled_ || !is_shuangpin() || dedicated_english_mode_ ||
        local_input_mode_ != LocalInputMode::None)
    {
        return false;
    }
    return shuangpin::accepts_mid_sentence_helpcode_marker_at(get_pinyin_sequence_with_cases(), caret,
                                                              engine_.helpcode_uppercase_triggers());
}

void InputSession::set_mid_sentence_uppercase_trigger_enabled(bool enabled)
{
    if (mid_sentence_uppercase_trigger_enabled_ == enabled)
    {
        return;
    }
    mid_sentence_uppercase_trigger_enabled_ = enabled;
    engine_.set_mid_sentence_uppercase_trigger_enabled(enabled);
    update_mixed_candidates();
    online_requests_.invalidate();
}

bool InputSession::accepts_mid_sentence_code_at(std::size_t caret, char character) const
{
    const std::string &typed = get_pinyin_sequence_with_cases();
    if (!mid_sentence_helpcode_enabled_ || direct_helpcode_enabled_ || !is_shuangpin() || character < 'A' ||
        character > 'Z' || caret == 0 || caret > typed.size())
    {
        return false;
    }
    const auto triggers = engine_.helpcode_uppercase_triggers();
    const std::string before = typed.substr(0, caret);
    // 反引号后的第一码、只有第一码的段后的第二码，或（大写触发开着时）完整音节后自己开一段。
    return before.back() == shuangpin::kMidSentenceHelpcodeMarker ||
           shuangpin::accepts_mid_sentence_second_code(before, character, triggers) ||
           (triggers.mid && FanyImeMidSentenceHelpcode::AcceptsMarkerAt(typed.data(), typed.size(), caret, true));
}

bool InputSession::has_mid_sentence_helpcode() const
{
    return (mid_sentence_helpcode_enabled_ || direct_helpcode_enabled_) && !dedicated_english_mode_ &&
           local_input_mode_ == LocalInputMode::None && !request().syllable_helpcodes.empty();
}

std::vector<WordItem> InputSession::candidates_without_mid_sentence_helpcode()
{
    if (!has_mid_sentence_helpcode())
    {
        return engine_.get_candidates();
    }
    return engine_.query_without_syllable_helpcodes();
}

void InputSession::set_quanpin_helpcode_enabled(bool enabled)
{
    if (quanpin_helpcode_enabled_ == enabled)
    {
        return;
    }
    quanpin_helpcode_enabled_ = enabled;
    engine_.set_quanpin_helpcode_enabled(enabled);
    update_mixed_candidates();
    online_requests_.invalidate();
}

bool InputSession::is_supported_helpcode_schema(const std::string &schema)
{
    return HelpcodeUtils::is_supported_helpcode_schema(schema);
}

bool InputSession::set_helpcode_schema(const std::string &schema)
{
    if (!HelpcodeUtils::is_supported_helpcode_schema(schema))
        return false;
    engine_.set_helpcode_keymap(HelpcodeUtils::load_helpcode_keymap(paths_.resources, schema));
    update_mixed_candidates();
    return true;
}

bool InputSession::select_helpcode_schema(const std::string &schema)
{
    return HelpcodeUtils::select_helpcode_schema(schema);
}

bool InputSession::set_frequency_adjustment(FrequencyAdjustmentOptions options)
{
    if (frequency_mode_name(options.mode) == nullptr || options.trigger_count < 1 || options.trigger_count > 10 ||
        options.linear_step < 1 || options.linear_step > 10)
    {
        return false;
    }
    frequency_adjustment_ = options;
    frequency_adjustment_configured_ = true;
    return true;
}

const FrequencyAdjustmentOptions &InputSession::frequency_adjustment() const
{
    return frequency_adjustment_;
}

void InputSession::set_local_mode_options(LocalModeOptions options)
{
    const bool quick_phrase_changed = local_mode_options_.quick_phrase_candidates != options.quick_phrase_candidates ||
                                      local_mode_options_.quick_phrase_frequency != options.quick_phrase_frequency;
    local_mode_options_ = options;
    if (quick_phrase_changed && local_input_mode_ == LocalInputMode::None && !dedicated_english_mode_)
    {
        update_mixed_candidates();
    }
    if ((local_input_mode_ == LocalInputMode::Radical && !local_mode_options_.radical) ||
        (local_input_mode_ == LocalInputMode::DateTime && !local_mode_options_.date_time) ||
        (local_input_mode_ == LocalInputMode::QuickPhrase && !local_mode_options_.quick_phrase) ||
        (local_input_mode_ == LocalInputMode::Emoji && !local_mode_options_.emoji) ||
        (local_input_mode_ == LocalInputMode::Kaomoji && !local_mode_options_.kaomoji) ||
        (local_input_mode_ == LocalInputMode::SuperJianpin && !local_mode_options_.super_jianpin) ||
        (local_input_mode_ == LocalInputMode::TemporaryEnglish && !local_mode_options_.temporary_english) ||
        (IsTemporaryRMode(local_input_mode_) && !local_mode_options_.temporary_japanese))
    {
        reset_composition();
    }
}

const LocalModeOptions &InputSession::local_mode_options() const
{
    return local_mode_options_;
}

bool InputSession::set_english_input_options(EnglishInputOptions options)
{
    if (options.minimum_prefix < 1 || options.minimum_prefix > 8)
    {
        return false;
    }
    english_input_options_ = options;
    update_mixed_candidates();
    return true;
}

const EnglishInputOptions &InputSession::english_input_options() const
{
    return english_input_options_;
}

void InputSession::set_mixed_expressive_options(MixedExpressiveOptions options)
{
    mixed_expressive_options_ = options;
    update_mixed_candidates();
}

void InputSession::set_wubi_input_options(metasequoia::WubiInputOptions options)
{
    // Server 每次击键都重读配置并调用这里；值没变就不能重建候选，否则五笔会话每键会多跑一轮
    // 码表（混输时再加一轮拼音）查询，而那次结果紧接着被真正按键的重建覆盖。
    const auto &current = engine_.wubi_input_options();
    if (current.mixed_pinyin == options.mixed_pinyin && current.z_wildcard == options.z_wildcard &&
        current.profile == options.profile)
    {
        return;
    }
    engine_.set_wubi_input_options(options);
    // The setting decides which dictionaries answer the code in hand, so a live composition has to
    // be asked again. Leaving it alone shows the previous answer: the pinyin candidates stay on
    // screen after the setting is switched off, and switching it on leaves a code only pinyin
    // answers empty until the next keystroke.
    if (is_wubi() && !dedicated_english_mode_ && local_input_mode_ == LocalInputMode::None)
    {
        recompute_candidates();
    }
}

const metasequoia::WubiInputOptions &InputSession::wubi_input_options() const
{
    return engine_.wubi_input_options();
}

const MixedExpressiveOptions &InputSession::mixed_expressive_options() const
{
    return mixed_expressive_options_;
}

void InputSession::set_dedicated_english_mode(bool enabled)
{
    if (dedicated_english_mode_ == enabled)
    {
        return;
    }
    reset_composition();
    dedicated_english_mode_ = enabled;
}

bool InputSession::dedicated_english_mode() const
{
    return dedicated_english_mode_;
}

LocalInputMode InputSession::local_input_mode() const
{
    return local_input_mode_;
}

void InputSession::set_local_date_time_provider(std::function<local_modes::LocalDateTime()> provider)
{
    local_date_time_provider_ = std::move(provider);
}

std::optional<OnlineQuery> InputSession::online_query() const
{
    if (dedicated_english_mode_ || local_input_mode_ != LocalInputMode::None || !has_composition())
    {
        return std::nullopt;
    }

    const QueryRequest &request = engine_.get_request();
    OnlineQuery query;
    query.scheme = request.scheme;
    online_requests_.stamp(query);
    query.identity = online_identity(request);

    const auto state = get_cloud_query_state();
    if (!state.should_query)
        return std::nullopt;
    query.query_text = state.query_text;
    query.cache_key = state.cache_key;
    if (request.scheme == SchemeType::JapaneseRomaji)
    {
        query.cloud_eligible = true;
        return query;
    }

    if (query.query_text.empty())
    {
        return std::nullopt;
    }
    query.pinyin_segments = quanpin::split_segments(
        request.normalized_segmentation.empty() ? query.query_text : request.normalized_segmentation);
    query.cloud_eligible = true;
    query.ai_eligible =
        !query.pinyin_segments.empty() &&
        std::all_of(query.pinyin_segments.begin(), query.pinyin_segments.end(),
                    [](const std::string &segment) { return quanpin::is_complete_pinyin_input(segment); });
    return query;
}

bool InputSession::apply_online_candidate(const OnlineQuery &query, std::string candidate, CandidateSource source)
{
    if (candidate.empty() || (source != CandidateSource::CloudSuggestion && source != CandidateSource::AiSuggestion))
    {
        return false;
    }
    const auto current = online_query();
    if (!current.has_value() || !online_requests_.matches(*current, query) ||
        (source == CandidateSource::CloudSuggestion && !current->cloud_eligible) ||
        (source == CandidateSource::AiSuggestion && !current->ai_eligible) ||
        std::any_of(candidates().begin(), candidates().end(),
                    [&](const WordItem &item) { return item.word == candidate; }))
    {
        return false;
    }
    if (engine_.apply_dynamic_candidate(candidate, source) != 0)
    {
        return false;
    }
    update_mixed_candidates();
    return std::any_of(candidates().begin(), candidates().end(),
                       [&](const WordItem &item) { return item.word == candidate && item.source == source; });
}

void InputSession::switch_scheme(SchemeType scheme_type)
{
    reset_composition();
    engine_.switch_scheme(scheme_type);
    update_mixed_candidates();
}

SchemeType InputSession::scheme() const
{
    return temporary_original_scheme_.value_or(engine_.current_scheme_type());
}

bool InputSession::has_composition() const
{
    if (dedicated_english_mode_)
    {
        return !dedicated_english_preedit_.empty();
    }
    return !preedit().empty();
}

const std::string &InputSession::preedit() const
{
    if (dedicated_english_mode_)
    {
        return dedicated_english_preedit_;
    }
    if (local_input_mode_ != LocalInputMode::None)
    {
        return local_preedit_;
    }
    return engine_.get_preedit();
}

const std::string &InputSession::raw_segmentation() const
{
    if (dedicated_english_mode_)
    {
        return dedicated_english_preedit_;
    }
    if (local_input_mode_ != LocalInputMode::None)
    {
        return local_preedit_;
    }
    return engine_.get_request().raw_segmentation;
}

const std::string &InputSession::normalized_segmentation() const
{
    if (dedicated_english_mode_)
    {
        return dedicated_english_preedit_;
    }
    if (local_input_mode_ != LocalInputMode::None)
    {
        return local_preedit_;
    }
    return engine_.get_request().normalized_segmentation;
}

const std::vector<WordItem> &InputSession::candidates() const
{
    if (dedicated_english_mode_)
    {
        return dedicated_english_candidates_;
    }
    if (local_input_mode_ != LocalInputMode::None)
    {
        return local_candidates_;
    }
    if (mixed_candidates_active())
    {
        // update_mixed_candidates() assembles this from the decoded prefix while it is active.
        return mixed_candidates_;
    }
    if (prefix_candidates_active_)
    {
        return prefix_candidates_;
    }
    return engine_.get_candidates();
}

SchemeType InputSession::scheme_type() const
{
    return scheme();
}

unsigned InputSession::quanpin_autocorrect_types() const
{
    return quanpin_autocorrect_types_;
}

bool InputSession::helpcode_enabled() const
{
    if (scheme() == SchemeType::Quanpin)
    {
        return quanpin_helpcode_enabled_;
    }
    if (scheme() == SchemeType::Shuangpin)
    {
        return shuangpin_helpcode_enabled_;
    }
    return false;
}

bool InputSession::chinese_punctuation_enabled() const
{
    return chinese_punctuation_enabled_;
}

bool InputSession::candidate_learning_enabled() const
{
    return candidate_learning_enabled_;
}

KeyResult InputSession::commit(std::size_t index)
{
    caret_.reset();
    std::optional<std::string> text;
    std::optional<WordItem> selected;
    if (index < candidates().size())
    {
        selected = candidates()[index];
        text = selected->word;
    }
    else if (!((local_input_mode_ == LocalInputMode::TemporaryEnglish || IsTemporaryRMode(local_input_mode_)) &&
               local_preedit_.size() == 1))
    {
        text = preedit();
    }
    std::optional<std::string> diagnostic = learn_candidate(index);
    if (selected && is_japanese())
    {
        const auto transition = advance_composition_after_selection(selected->pinyin, selected->word,
                                                                    selected->canonical_pinyin, selected->scheme);
        if (transition.continues_composition)
            return {true, std::move(text), std::move(diagnostic)};
    }
    if (selected &&
        (local_input_mode_ == LocalInputMode::None || local_input_mode_ == LocalInputMode::TemporaryChinese) &&
        !dedicated_english_mode_ && !is_japanese() && !is_wubi_native_candidate(*selected) &&
        (selected->source == CandidateSource::Database || selected->source == CandidateSource::UserDatabase))
    {
        // Selecting a pinyin answer out of a wubi mixed composition hands its rest to pinyin: the tail
        // may be a code the wubi table knows, but committing a spelling the user is still in the
        // middle of must not drop it. A wubi-native candidate consumes the whole code instead and is
        // handled below by reset_composition.
        const auto transition = advance_composition_after_selection(selected->pinyin, selected->word,
                                                                    selected->canonical_pinyin, selected->scheme);
        auto progress = update_creating_word_progress(immediate_phrase_progress_.pinyin,
                                                      immediate_phrase_progress_.word, selected->word, transition);
        if (transition.continues_composition)
        {
            if (local_input_mode_ == LocalInputMode::TemporaryChinese)
            {
                local_preedit_ = "R" + engine_.get_preedit();
                local_candidates_ = engine_.get_candidates();
            }
            immediate_phrase_progress_ = std::move(progress);
            discard_abandoned_phrase_progress();
            return {true, std::move(text), std::move(diagnostic)};
        }
        if (!immediate_phrase_progress_.word.empty() && progress.can_store && candidate_learning_enabled_ &&
            store_user_phrase_from_canonical_pinyin(progress.pinyin, progress.word, /*permanent=*/true) != 0)
        {
            diagnostic = "Unable to persist the composed phrase.";
        }
    }
    reset_composition();
    return {true, std::move(text), std::move(diagnostic)};
}

KeyResult InputSession::handle_local_character(char character)
{
    if (local_input_mode_ == LocalInputMode::TemporaryEnglish)
    {
        const bool ascii_letter = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
        if (!ascii_letter)
        {
            return {};
        }
        local_preedit_.push_back(character);
        return {true, std::nullopt, update_local_candidates()};
    }
    if (IsTemporaryRMode(local_input_mode_))
    {
        const auto unsigned_character = static_cast<unsigned char>(character);
        if (local_input_mode_ == LocalInputMode::TemporaryChinese && character == '\'' &&
            engine_.get_request().raw_input.empty())
            return {true, std::nullopt, std::nullopt};
        if (!std::isalpha(unsigned_character) && character != '\'' && !(character == '-' && is_japanese()))
        {
            return {};
        }
        const ImeKeyCode key_code = character == '\''  ? ImeKey::Apostrophe
                                    : character == '-' ? ImeKey::Minus
                                                       : static_cast<ImeKeyCode>(std::toupper(unsigned_character));
        engine_.handle_key(key_code, 0, static_cast<ImeCharacter>(unsigned_character));
        local_preedit_ = "R" + engine_.get_preedit();
        local_candidates_ = engine_.get_candidates();
        return {true, std::nullopt, std::nullopt};
    }
    if (local_input_mode_ == LocalInputMode::SuperJianpin)
    {
        const bool ascii_letter = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
        if (!ascii_letter)
        {
            return {true, std::nullopt, std::nullopt};
        }
        local_preedit_.push_back(character);
        return {true, std::nullopt, update_local_candidates()};
    }
    if (local_input_mode_ == LocalInputMode::Emoji || local_input_mode_ == LocalInputMode::Kaomoji)
    {
        const bool ascii_letter = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
        if (!ascii_letter && character != '\'')
        {
            return {true, std::nullopt, std::nullopt};
        }
        local_preedit_.push_back(character);
        return {true, std::nullopt, update_local_candidates()};
    }
    // 快捷短语码与 U 模式的部件拼音连写都只收小写 a-z：其它键吞掉、预编辑不变。双拼下 U 模式打的是
    // 部件的双拼码，用 ; 当 ing 韵母的方案还收 ;。
    if (local_input_mode_ == LocalInputMode::QuickPhrase || local_input_mode_ == LocalInputMode::Radical)
    {
        const bool radical_semicolon = local_input_mode_ == LocalInputMode::Radical && character == ';' &&
                                       accepts_local_mode_semicolon_at(local_preedit_, local_preedit_.size());
        if ((character < 'a' || character > 'z') && !radical_semicolon)
        {
            return {true, std::nullopt, std::nullopt};
        }
        local_preedit_.push_back(character);
        return {true, std::nullopt, update_local_candidates()};
    }
    if (local_input_mode_ == LocalInputMode::DateTime)
    {
        // 唤醒词只收小写字母（双拼的整拼还收 ing 韵母 ;，微软 xingqi 打成 x;qi）；数字、/ 和 : 开头的指定日期时间
        // 收数字、/ 和 :，形状与 TSF、Server 共用 contracts/date_time_input.h。引擎的日期时间模式只由 Shift+T 进入，
        // 进了这里就表示模式是开着的，所以开头的 / 和 : 直接按开着算。
        const bool keyword_so_far = std::all_of(local_preedit_.begin() + 1, local_preedit_.end(),
                                                [](char ch) { return (ch >= 'a' && ch <= 'z') || ch == ';'; });
        const bool keyword_key =
            keyword_so_far &&
            ((character >= 'a' && character <= 'z') ||
             (character == ';' && accepts_local_mode_semicolon_at(local_preedit_, local_preedit_.size())));
        if (!keyword_key && !FanyImeDateTimeInput::AcceptsAt(local_preedit_.data(), local_preedit_.size(),
                                                             local_preedit_.size(), character, true))
        {
            return {true, std::nullopt, std::nullopt};
        }
        local_preedit_.push_back(character);
        return {true, std::nullopt, update_local_candidates()};
    }
    return {};
}

std::optional<std::string> InputSession::update_local_candidates()
{
    auto result = candidate_queries_.local(local_input_mode_, local_preedit_, scheme(), local_date_time_provider_,
                                           engine_.get_candidates());
    local_candidates_ = std::move(result.candidates);
    apply_candidate_positions(local_candidates_);
    return std::move(result.diagnostic);
}

void InputSession::update_mixed_candidates()
{
    refresh_prefix_candidates();
    // 只有混排列表才会被 candidates() 返回；Server 自己混排，不走这里，没必要每键再复制一份候选。
    // 混排开关、方案与固定位置每次变动都会重新调用本函数，所以这里清空后不会读到旧列表。
    if (!mixed_candidates_active())
    {
        mixed_candidates_.clear();
        return;
    }
    const auto &decoded = prefix_candidates_active_ ? prefix_candidates_ : engine_.get_candidates();
    // Association (English/emoji suggestions) follows the string being converted: the caret
    // prefix while it is active, the full raw input otherwise.
    const std::string association_prefix =
        prefix_candidates_active_ ? prefix_query_input_ : engine_.get_request().raw_input;
    mixed_candidates_ = candidate_queries_.mixed(decoded, association_prefix, scheme(), english_input_options_,
                                                 mixed_expressive_options_, dedicated_english_mode_, local_input_mode_);
    apply_candidate_positions(mixed_candidates_);
    const auto code = quick_phrase_code();
    if (!code)
    {
        return;
    }
    auto phrases = local_modes::query_quick_phrases_by_code(*code, paths_.dictionary(assets::main_dictionary));
    if (phrases.candidates.empty())
    {
        return;
    }
    std::size_t slot = 0;
    if (local_mode_options_.quick_phrase_frequency && frequency_adjustment_configured_ &&
        frequency_adjustment_.mode != FrequencyAdjustmentMode::Disabled)
    {
        const int stored = user_dictionary::quick_phrase_slot(path_to_utf8(paths_.user(assets::user_journal)), *code);
        slot = static_cast<std::size_t>(std::clamp(stored, 0, kQuickPhraseMaxSlot));
    }
    local_modes::place_quick_phrases(mixed_candidates_, std::move(phrases.candidates), slot);
}

bool InputSession::mixed_candidates_active() const
{
    return fixed_positions_enabled_ ||
           ((english_input_options_.mixed_candidates || mixed_expressive_options_.emoji_candidates ||
             mixed_expressive_options_.kaomoji_candidates) &&
            (scheme() == SchemeType::Quanpin || scheme() == SchemeType::Shuangpin));
}

// 不看辅助码：双拼辅助码会把「完整音节 + 一个字母」的编码（dia）都认成带辅助码，
// 整串精确等于用户编码时按短语处理。
std::optional<std::string> InputSession::quick_phrase_code() const
{
    if (!local_mode_options_.quick_phrase_candidates || local_input_mode_ != LocalInputMode::None ||
        dedicated_english_mode_ || (scheme() != SchemeType::Quanpin && scheme() != SchemeType::Shuangpin) ||
        prefix_candidates_active_ || !immediate_phrase_progress_.word.empty())
    {
        return std::nullopt;
    }
    const auto &request = engine_.get_request();
    const std::string &code = request.raw_input_with_cases.empty() ? request.raw_input : request.raw_input_with_cases;
    if (code.empty() || !std::all_of(code.begin(), code.end(),
                                     [](unsigned char character) { return character >= 'a' && character <= 'z'; }))
    {
        return std::nullopt;
    }
    return code;
}

std::optional<std::string> InputSession::learn_quick_phrase_order(std::size_t index)
{
    if (!local_mode_options_.quick_phrase_frequency || !frequency_adjustment_configured_ ||
        frequency_adjustment_.mode == FrequencyAdjustmentMode::Disabled)
    {
        return std::nullopt;
    }
    const auto code = quick_phrase_code();
    if (!code)
    {
        return std::nullopt;
    }
    const auto &list = candidates();
    const WordItem &selected = list[index];
    const std::string main_db = path_to_utf8(paths_.dictionary(assets::main_dictionary));
    const std::string user_db = path_to_utf8(paths_.user(assets::user_journal));
    const std::string mode = frequency_mode_name(frequency_adjustment_.mode);
    if (selected.source == CandidateSource::QuickPhrase)
    {
        const auto first = std::find_if(
            list.begin(), list.end(), [](const WordItem &item) { return item.source == CandidateSource::QuickPhrase; });
        const bool first_in_group = first == list.begin() + static_cast<std::ptrdiff_t>(index);
        if (!user_dictionary::learn_quick_phrase_selection(main_db, user_db, *code, selected.word, first_in_group, mode,
                                                           frequency_adjustment_.linear_step,
                                                           frequency_adjustment_.trigger_count))
        {
            return std::string("Unable to persist quick phrase frequency adjustment.");
        }
        return std::nullopt;
    }
    if (!local_modes::counts_toward_quick_phrase_slot(selected) ||
        std::none_of(list.begin(), list.end(),
                     [](const WordItem &item) { return item.source == CandidateSource::QuickPhrase; }))
    {
        return std::nullopt;
    }
    const auto ordinary_rank = std::count_if(list.begin(), list.begin() + static_cast<std::ptrdiff_t>(index),
                                             local_modes::counts_toward_quick_phrase_slot);
    if (!user_dictionary::learn_quick_phrase_bypass(user_db, *code, static_cast<int>(ordinary_rank), mode,
                                                    frequency_adjustment_.linear_step,
                                                    frequency_adjustment_.trigger_count, kQuickPhraseMaxSlot))
    {
        return std::string("Unable to persist quick phrase frequency adjustment.");
    }
    return std::nullopt;
}

void InputSession::set_caret(std::optional<std::size_t> caret)
{
    if (caret.has_value())
    {
        *caret = std::min(*caret, editing_text().size());
    }
    caret_ = caret;
}

std::size_t InputSession::quantized_prefix_end() const
{
    // Unset caret means the end of the string: full-string decoding, exactly the legacy path.
    const std::string &raw = get_pinyin_sequence_with_cases();
    if (!caret_.has_value())
    {
        return raw.size();
    }
    // Segmentation contract (engine spec #187): the caret prefix may only be quantized against
    // segment_raw_boundaries(), never against a re-derived segmentation.
    const std::vector<std::size_t> boundaries = segment_raw_boundaries();
    // No unit model (wubi, japanese, local modes, dedicated English): do not quantize.
    if (boundaries.empty())
    {
        return raw.size();
    }
    // Floor to the last complete unit at or before the caret: an incomplete trailing unit
    // belongs to the pending suffix. boundaries always contains 0, so the boundary before
    // upper_bound always exists.
    const auto next = std::upper_bound(boundaries.begin(), boundaries.end(), caret_position());
    const std::size_t floored = *std::prev(next);
    // A floor of 0 with the caret past the string head means the caret sits inside the FIRST
    // unit, not at the true head. Round up to the end of that unit instead (the whole string
    // when it is the only unit): prefix_end == 0 is reserved for caret == 0, which the host
    // reads as an empty prefix and hides the candidate window for (IsCaretPrefixEmpty).
    if (floored == 0 && caret_position() > 0)
    {
        return next != boundaries.end() ? *next : raw.size();
    }
    return floored;
}

std::size_t InputSession::prefix_end() const
{
    return quantized_prefix_end();
}

std::string InputSession::pending_suffix() const
{
    const std::string &raw = get_pinyin_sequence_with_cases();
    const std::size_t end = quantized_prefix_end();
    return end < raw.size() ? raw.substr(end) : std::string{};
}

void InputSession::refresh_prefix_candidates()
{
    prefix_candidates_active_ = false;
    if (!caret_.has_value() || dedicated_english_mode_ || local_input_mode_ != LocalInputMode::None)
    {
        prefix_candidates_.clear();
        prefix_query_input_.clear();
        return;
    }
    const std::string &raw_with_cases = get_pinyin_sequence_with_cases();
    const std::size_t end = quantized_prefix_end();
    if (end >= raw_with_cases.size())
    {
        // The caret sits on the final boundary or the scheme has no unit model: the full-string
        // engine decode already on hand is the answer.
        prefix_candidates_.clear();
        prefix_query_input_.clear();
        return;
    }
    std::string prefix;
    prefix.reserve(end);
    std::transform(raw_with_cases.begin(), raw_with_cases.begin() + static_cast<std::ptrdiff_t>(end),
                   std::back_inserter(prefix),
                   [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
    if (prefix_query_input_ != prefix)
    {
        // The with-cases prefix keeps the display casing the scheme expects; the lowercased
        // copy doubles as the cache key (the query key itself is always lowercase).
        prefix_candidates_ = engine_.query_raw_candidates(prefix, raw_with_cases.substr(0, end));
        prefix_query_input_ = prefix;
    }
    // An empty prefix (caret == 0; a caret inside the first unit rounds up to its end instead)
    // decodes to no candidates on purpose: the host hides its candidate window while the
    // preedit keeps showing the full pinyin.
    prefix_candidates_active_ = true;
}

void InputSession::update_dedicated_english_candidates()
{
    dedicated_english_candidates_.clear();
    if (dedicated_english_preedit_.empty())
    {
        return;
    }

    std::string prefix = dedicated_english_preedit_;
    std::transform(prefix.begin(), prefix.end(), prefix.begin(),
                   [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
    dedicated_english_candidates_ = candidate_queries_.english_dictionary().query_prefix(prefix, 1000);
    apply_candidate_positions(dedicated_english_candidates_);
    if (dedicated_english_candidates_.empty())
    {
        dedicated_english_candidates_.emplace_back("", dedicated_english_preedit_, 0, CandidateSource::Generated);
    }
}

void InputSession::reset_composition()
{
    caret_.reset();
    prefix_candidates_.clear();
    prefix_query_input_.clear();
    prefix_candidates_active_ = false;
    immediate_phrase_progress_ = {};
    clear_pending_sequence();
    online_requests_.invalidate();
    const std::optional<SchemeType> original_scheme = temporary_original_scheme_;
    local_input_mode_ = LocalInputMode::None;
    temporary_original_scheme_.reset();
    local_preedit_.clear();
    local_candidates_.clear();
    dedicated_english_preedit_.clear();
    dedicated_english_candidates_.clear();
    mixed_candidates_.clear();
    engine_.reset();
    if (original_scheme.has_value() && engine_.current_scheme_type() != *original_scheme)
    {
        engine_.switch_scheme(*original_scheme);
    }
}

// The phrase assembled across segmented selections only means anything while its composition stays alive. Every path
// that empties the preedit without going through reset_composition() - backspacing the remaining pinyin away, or a
// continuing selection whose leftover input collapses to nothing - abandons that phrase, so it has to be dropped here
// instead of being concatenated with the next composition's selections and stored as a phrase nobody typed.
void InputSession::discard_abandoned_phrase_progress()
{
    if (!has_composition())
    {
        immediate_phrase_progress_ = {};
    }
}

std::optional<std::string> InputSession::learn_candidate(std::size_t index)
{
    if (!candidate_learning_enabled_ || index >= candidates().size())
    {
        return std::nullopt;
    }
    const bool temporary_english = local_input_mode_ == LocalInputMode::TemporaryEnglish;
    if ((dedicated_english_mode_ || temporary_english) &&
        candidates()[index].source == CandidateSource::EnglishDictionary && frequency_adjustment_configured_ &&
        frequency_adjustment_.mode != FrequencyAdjustmentMode::Disabled && index != 0)
    {
        return adjust_candidate_frequency(index, frequency_adjustment_, false);
    }

    const WordItem selected = candidates()[index];
    if (selected.scheme == SchemeType::JapaneseRomaji)
    {
        if (index == 0 ||
            (frequency_adjustment_configured_ && frequency_adjustment_.mode == FrequencyAdjustmentMode::Disabled))
            return std::nullopt;
        return adjust_candidate_frequency(index, frequency_adjustment_, false);
    }
    std::optional<std::string> quick_phrase_diagnostic = learn_quick_phrase_order(index);
    if (selected.source == CandidateSource::QuickPhrase)
    {
        return quick_phrase_diagnostic;
    }
    // 字母词在 tbl_* 里没有行，调频改不到它，只会白记一笔选择计数；它的位置只由出厂权重和语言模型定（#1340）。
    if (selected.latin_word)
    {
        return std::nullopt;
    }
    // 自动新词首次以低权重临时保留。第二次选用时无论它是否已排第一、调频是否关闭，都先转正；
    // 这次确认不再叠加普通调频，后续选择才进入常规调频路径。
    if ((selected.source == CandidateSource::Database || selected.source == CandidateSource::UserDatabase) &&
        (selected.scheme == SchemeType::Quanpin || selected.scheme == SchemeType::Shuangpin))
    {
        const std::string &canonical = selected.canonical_pinyin.empty() ? selected.pinyin : selected.canonical_pinyin;
        if (user_dictionary::confirm_temporary_pinyin_word(path_to_utf8(paths_.dictionary(assets::main_dictionary)),
                                                           path_to_utf8(paths_.user(assets::user_journal)), canonical,
                                                           selected.word))
        {
            reset_cache();
            return std::nullopt;
        }
    }
    // 长词前缀补全（#1343）：它的键比首选长，和同页其他候选不是一个读音，按排位挪位置会拿别的键的权重
    // 当阶梯（engine/AGENTS.md「用户词库权重」）。只按它自己的键加一次权重：出厂的长词几乎都是同一个低
    // 权重，选过一次就高过它们，下次补全打分时排在前面。选的是首页第一个也照样记。
    if (selected.prefix_completion)
    {
        if (frequency_adjustment_configured_ && frequency_adjustment_.mode == FrequencyAdjustmentMode::Disabled)
            return std::nullopt;
        (void)engine_.update_weight_by_pinyin_and_word(selected.scheme, selected.canonical_pinyin, selected.word);
        return std::nullopt;
    }
    // 整句候选走造词，不走调频：它在词库里没有行可改。不受 frequency_adjustment_
    // 约束（那是候选词频策略），也不跳过 index == 0——首位整句同样没有落库，
    // 下次仍要靠猜，存下来才稳定。
    if (selected.source == CandidateSource::Generated || selected.source == CandidateSource::Fallback ||
        selected.source == CandidateSource::NeuralDesktop || selected.source == CandidateSource::NeuralKeyboard ||
        selected.source == CandidateSource::Collocation)
    {
        return learn_sentence_candidate(selected);
    }
    if (!frequency_adjustment_configured_)
    {
        if (selected.source == CandidateSource::Database || selected.source == CandidateSource::UserDatabase)
        {
            const std::string &pinyin = selected.canonical_pinyin.empty() ? selected.pinyin : selected.canonical_pinyin;
            (void)engine_.update_weight_by_pinyin_and_word(selected.scheme, pinyin, selected.word);
        }
        return std::nullopt;
    }
    // 句中辅助码筛过的列表里排第一的词，不敲辅助码时未必排第一：排位参照换成不带约束的候选，
    // 选的是第一个也照样调。
    if (frequency_adjustment_.mode != FrequencyAdjustmentMode::Disabled && has_mid_sentence_helpcode() &&
        (selected.source == CandidateSource::Database || selected.source == CandidateSource::UserDatabase))
    {
        return adjust_pinyin_candidate_frequency(selected, candidates_without_mid_sentence_helpcode(),
                                                 frequency_adjustment_, false);
    }
    if (frequency_adjustment_.mode == FrequencyAdjustmentMode::Disabled || index == 0)
    {
        return std::nullopt;
    }
    if ((selected.source != CandidateSource::Database && selected.source != CandidateSource::UserDatabase) ||
        engine_.current_scheme_type() == SchemeType::JapaneseRomaji ||
        engine_.current_scheme_type() == SchemeType::Zhuyin)
    {
        return std::nullopt;
    }

    return adjust_candidate_frequency(index, frequency_adjustment_, false);
}

KeyResult InputSession::pin_candidate(std::size_t index)
{
    if (index >= candidates().size())
        return {};
    const auto source = candidates()[index].source;
    // 前缀补全的位置由打分定，置顶会把它钉在首选的键下面，下次首选换了它还占着那一格。
    if (candidates()[index].latin_word || candidates()[index].prefix_completion)
        return {};
    if (candidates()[index].scheme != SchemeType::JapaneseRomaji && source != CandidateSource::EnglishDictionary &&
        ((source != CandidateSource::Database && source != CandidateSource::UserDatabase) ||
         scheme() == SchemeType::JapaneseRomaji || scheme() == SchemeType::Zhuyin))
        return {};

    // Manual pinning is independent of automatic learning preferences and never selects text.
    auto diagnostic = adjust_candidate_frequency(index, {FrequencyAdjustmentMode::Pin, 1, 1}, true);
    if (diagnostic)
        return {true, std::nullopt, std::move(diagnostic)};
    reset_cache();
    if (dedicated_english_mode_)
        update_dedicated_english_candidates();
    else if (local_input_mode_ != LocalInputMode::None)
        diagnostic = update_local_candidates();
    else
        recompute_candidates();
    return {true, std::nullopt, std::move(diagnostic)};
}

std::optional<std::string> InputSession::adjust_candidate_frequency(std::size_t index,
                                                                    FrequencyAdjustmentOptions options, bool force_top)
{
    const WordItem &selected = candidates()[index];
    if (selected.scheme == SchemeType::JapaneseRomaji)
    {
        const auto &key = selected.canonical_pinyin;
        bool changed = false;
        const bool ok = user_dictionary::adjust_candidate_ranking(
            {}, path_to_utf8(paths_.user(assets::user_journal)), "japanese:" + key, candidates(), key, selected.word,
            frequency_mode_name(options.mode), options.linear_step, options.trigger_count, force_top, &changed,
            user_dictionary::DictionaryKind::Japanese);
        if (changed)
            engine_.reset_cache();
        return ok ? std::nullopt : std::optional<std::string>("日语候选调频未保存");
    }
    if (selected.source == CandidateSource::EnglishDictionary)
    {
        std::string context = dedicated_english_mode_ ? dedicated_english_preedit_
                                                      : (local_input_mode_ == LocalInputMode::TemporaryEnglish
                                                             ? local_preedit_.substr(1)
                                                             : engine_.get_request().raw_input);
        std::transform(context.begin(), context.end(), context.begin(),
                       [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
        std::vector<WordItem> ranked_candidates;
        std::copy_if(candidates().begin(), candidates().end(), std::back_inserter(ranked_candidates),
                     [](const WordItem &candidate) { return candidate.source == CandidateSource::EnglishDictionary; });
        const bool adjusted = user_dictionary::adjust_english_candidate_ranking(
            path_to_utf8(paths_.dictionary(assets::english_dictionary)),
            path_to_utf8(paths_.user(assets::user_journal)), "english:" + context, ranked_candidates, selected.pinyin,
            selected.word, frequency_mode_name(options.mode), options.linear_step, options.trigger_count, force_top);
        return adjusted ? std::nullopt
                        : std::optional<std::string>("English candidate frequency could not be persisted.");
    }
    return adjust_pinyin_candidate_frequency(selected, candidates(), options, force_top);
}

std::optional<std::string> InputSession::adjust_pinyin_candidate_frequency(const WordItem &selected,
                                                                           const std::vector<WordItem> &ranked,
                                                                           FrequencyAdjustmentOptions options,
                                                                           bool force_top)
{
    const bool super_jianpin = local_input_mode_ == LocalInputMode::SuperJianpin;
    // A wubi code the table could not answer carries quanpin words, so it is ranked, keyed and
    // stored as pinyin; only a code the wubi table answered is ranked under the code itself. The
    // mixed composition holds both kinds at once, so the choice follows the selected candidate's
    // own scheme. A pinyin candidate in a wubi composition reuses the context the fixed positions
    // are written under, otherwise a pinned candidate would not be recognised here.
    const bool wubi = is_wubi_native_candidate(selected);
    const bool pinyin_candidate = is_wubi() && !wubi;
    std::string context_key =
        super_jianpin ? local_modes::jianpin_ranking_context(local_preedit_.substr(1), scheme(), shuangpin_profile_)
        : wubi        ? position_context(false, true)
        : pinyin_candidate ? position_context(false, false)
                           : engine_.get_request().normalized_segmentation;
    if (!super_jianpin && context_key.empty())
    {
        context_key = engine_.get_request().segmentation;
    }
    const std::string entry_key = (wubi && !super_jianpin)
                                      ? selected.pinyin
                                      : (selected.canonical_pinyin.empty() ? context_key : selected.canonical_pinyin);
    bool ranking_changed = false;
    const bool adjusted = user_dictionary::adjust_candidate_ranking(
        path_to_utf8(paths_.dictionary(assets::main_dictionary)), path_to_utf8(paths_.user(assets::user_journal)),
        context_key, ranked, entry_key, selected.word, frequency_mode_name(options.mode), options.linear_step,
        options.trigger_count, force_top, &ranking_changed,
        (wubi && !super_jianpin) ? user_dictionary::wubi_dictionary_kind(wubi_input_options().profile)
                                 : user_dictionary::DictionaryKind::Pinyin);
    if (!adjusted)
    {
        return std::string("Unable to persist candidate frequency adjustment.");
    }
    if (ranking_changed)
    {
        engine_.reset_cache();
    }
    return std::nullopt;
}
void InputSession::set_quanpin_autocorrect_types(unsigned autocorrect_types)
{
    // The Server re-applies its configuration before every key; an unchanged
    // value must not rebuild (and copy) the mixed candidate list each time.
    if (quanpin_autocorrect_types_ == autocorrect_types)
    {
        return;
    }
    quanpin_autocorrect_types_ = autocorrect_types;
    engine_.set_quanpin_autocorrect_types(autocorrect_types);
    update_mixed_candidates();
}

} // namespace metasequoia
