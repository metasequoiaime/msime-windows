#pragma once

#include "engine/contracts/v_mode_input.h"
#include "engine/contracts/windows_ipc.h"
#include "typing/key_event.h"

#include <cstdint>

namespace typing
{
struct ClientCapabilities
{
    bool temporary_japanese = false;
    bool reverse_temporary_input = false;
    bool japanese_kana_layout = false;
    bool japanese_unit_editing = false;
    bool japanese_candidate_keys = false;
    bool japanese_script_keys = false;
    bool japanese_script_composition = false;
    bool japanese_bracket_candidates = false;
    bool japanese_mode_shortcut = false;
    bool language_switch_request = false;
    bool language_switch_target = false;
    bool input_state_shortcuts = false;
    bool composition_restore = false;
    bool caret_state_indicator = false;
    bool verbatim_candidate = false;
    bool ascii_punctuation = false;
};

struct KeySettings
{
    bool japanese_input_mode = false;
    bool japanese_romaji_schema = false;
    bool japanese_bracket_candidates = false;
    bool japanese_comma_period_paging = false;
    bool paging_minus_equal = false;
    bool paging_comma_period = false;
    bool paging_brackets = false;
    bool paging_tab = false;
    bool paging_page_up_down = false;
    bool candidate_arrow_navigation = false;
    bool word_to_character = false;
    bool word_to_character_minus_equal = false;
    bool character_set_shortcut = false;
    bool enter_learns_english_word = false;
    bool radical_mode = false;
    bool date_time_mode = false;
    bool date_time_input = false;
    bool emoji_mode = false;
    bool kaomoji_mode = false;
    bool symbol_mode = false;
    bool jianpin_mode = false;
    bool y_mode = false;
    bool r_mode = false;
    bool escape_keeps_selected_word = false;
    bool paging_helpcode_key = false;
    bool shuangpin_semicolon_final = false;
    bool shuangpin_direct_helpcode = false;
    bool mid_sentence_helpcode_trigger = false;
    bool mid_sentence_helpcode_uppercase = false;
    bool end_helpcode_trigger = false;
    bool end_helpcode_uppercase = false;
    FanyImeVModeInput::Trigger v_mode_trigger = FanyImeVModeInput::Trigger::Off;
};

struct KeyRequest
{
    KeyEvent key;
    UINT raw_keycode = 0;
    bool input_state_action = false;
    int badge_x = 0;
    int badge_y = 0;
    bool japanese_kana_key = false;
    bool japanese_unit_edit_key = false;
    bool japanese_mark = false;
    bool sensitive_field = false;
    bool horizontal_arrow = false;
    bool direct_end_trigger_rewrite = false;
    bool paging_helpcode_rewrite = false;
    bool numpad_digit_input = false;
    UINT language_switch_request = 0;
    ClientCapabilities client;
    KeySettings settings;
};

KeyRequest DecodeKeyPacket(const FanyImeNamedpipeData &packet);
} // namespace typing
