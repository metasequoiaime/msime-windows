#pragma once

#include "engine/contracts/temporary_japanese_input.h"
#include "engine/core/scheme_type.h"

#include <cstddef>
#include <optional>
#include <string>

namespace typing
{
struct KeyProgress
{
    bool horizontal_arrow_key = false;
    bool arrow_moves_selection = false;
    bool japanese_page_ready = false;
    bool letter_committed_bracket = false;
};

struct KeySnapshot
{
    KeyProgress progress;
    bool native_chinese_mode = false;
    bool japanese_minus_guard = false;
    bool japanese_bracket_active = false;
    bool creating_word_active = false;
    std::string creating_word_prefix;
    bool has_selection_history = false;
    bool any_mode_entered = false;
    bool special_mode_composition = false;
    bool has_generated_candidates = false;
    std::size_t item_count = 0;
    bool zhuyin_list_open = false;
    bool caps_lock_on = false;
    bool all_complete_pure_pinyin = false;
    std::string quanpin;
    bool has_engine = false;
    SchemeType scheme = SchemeType::Quanpin;
    bool has_pinyin_sequence = false;
    std::string raw;
    std::string display_raw;
    std::string japanese_script_reading;
    std::size_t caret = 0;
    bool temporary_japanese_mode = false;
    std::string paging_helpcode_armed_raw;
    int page_index = 0;
    int highlighted_index = 0;
    int item_total_count = 0;
    bool sub_page_active = false;
    bool english_input_mode = false;
    bool ui_less = false;
    FanyImeTemporaryJapanese::Policy temporary_japanese_policy = 0;
    bool japanese_candidate_key = false;
    bool accepts_direct_helpcode_slash = false;
    bool accepts_mid_sentence_helpcode_marker = false;
    bool accepts_end_helpcode_marker = false;
    std::optional<std::string> direct_end_trigger_prefix;
    std::optional<std::string> paging_helpcode_prefix;
};
} // namespace typing
