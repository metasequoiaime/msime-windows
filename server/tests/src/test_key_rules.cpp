#include "ipc/key_behaviors.h"
#include "tests/includes/test_framework.h"
#include "typing/key_rules.h"

#include <string>
#include <utility>

namespace
{
typing::KeyRequest Press(UINT keycode, WCHAR wch, UINT modifiers = 0)
{
    FanyImeNamedpipeData packet{};
    packet.keycode = keycode;
    packet.wch = wch;
    packet.modifiers_down = modifiers;
    typing::KeyRequest request = typing::DecodeKeyPacket(packet);
    request.settings.paging_minus_equal = true;
    request.settings.v_mode_trigger = FanyImeVModeInput::Trigger::AnyCase;
    return request;
}

typing::KeySnapshot Typed(std::string raw, SchemeType scheme = SchemeType::Quanpin)
{
    typing::KeySnapshot snapshot;
    snapshot.has_engine = true;
    snapshot.scheme = scheme;
    snapshot.has_pinyin_sequence = !raw.empty();
    snapshot.raw = snapshot.display_raw = std::move(raw);
    snapshot.caret = snapshot.raw.size();
    return snapshot;
}

template <typename Meaning> bool Means(const typing::KeyRequest &request, typing::KeySnapshot snapshot)
{
    const auto settle = [](const auto &, auto &) {};
    return std::holds_alternative<Meaning>(FanyNamedPipe::InterpretKey(request, snapshot, settle));
}
} // namespace

TEST_CASE(key_rules_digits_and_operators_belong_to_v_mode_and_date_time)
{
    REQUIRE(Means<typing::Edit>(Press('2', L'2'), Typed("V1")));
    REQUIRE(Means<typing::Edit>(Press(VK_OEM_PLUS, L'+'), Typed("V1")) &&
            Means<typing::Edit>(Press(VK_OEM_MINUS, L'-'), Typed("V1")));
    REQUIRE(Means<typing::Select>(Press('2', L'2'), Typed("ni")));
    auto date = Press('2', L'2');
    REQUIRE(Means<typing::Edit>(date, Typed("T1")));
    date = Press(VK_OEM_1, L':');
    REQUIRE(Means<typing::CommitPunctuation>(date, Typed("T")));
    date.settings.date_time_input = true;
    REQUIRE(Means<typing::Edit>(date, Typed("T")));
}

TEST_CASE(key_rules_first_japanese_page_takes_minus_as_long_vowel)
{
    auto request = Press(VK_OEM_MINUS, L'-');
    request.settings.japanese_input_mode = true;
    auto snapshot = Typed("ra", SchemeType::JapaneseRomaji);
    snapshot.japanese_candidate_key = true;
    REQUIRE(Means<typing::Edit>(request, snapshot));
    snapshot.page_index = 1;
    REQUIRE(Means<typing::Browse>(request, snapshot));
}

TEST_CASE(key_rules_full_japanese_script_keys_keep_converting_in_place)
{
    auto request = Press(VK_F7, 0);
    request.settings.japanese_input_mode = true;
    request.client.japanese_script_keys = true;
    request.client.japanese_script_composition = true;
    auto snapshot = Typed("nihongo", SchemeType::JapaneseRomaji);
    REQUIRE(Means<typing::ConvertJapaneseScript>(request, snapshot));
    auto legacy = request;
    legacy.client.japanese_script_composition = false;
    REQUIRE(Means<typing::CommitText>(legacy, snapshot));

    snapshot.creating_word_active = true;
    snapshot.creating_word_prefix = "ニホンゴ";
    snapshot.japanese_script_reading = "nihongo";
    snapshot.raw.clear();
    snapshot.display_raw.clear();
    snapshot.has_pinyin_sequence = false;
    snapshot.caret = 0;
    REQUIRE(Means<typing::ConvertJapaneseScript>(request, snapshot));
}

TEST_CASE(key_rules_semicolon_and_guide_keys_follow_the_spelling)
{
    auto ing = Press(VK_OEM_1, L';');
    ing.settings.shuangpin_semicolon_final = true;
    REQUIRE(Means<typing::Edit>(ing, Typed("b", SchemeType::Shuangpin)));
    REQUIRE(Means<typing::CommitPunctuation>(ing, Typed("ba", SchemeType::Shuangpin)));
    auto guide = Press(VK_OEM_3, L'`');
    guide.settings.mid_sentence_helpcode_trigger = true;
    auto snapshot = Typed("ni", SchemeType::Shuangpin);
    REQUIRE(Means<typing::CommitPunctuation>(guide, snapshot));
    snapshot.accepts_mid_sentence_helpcode_marker = true;
    REQUIRE(Means<typing::Edit>(guide, snapshot));
}

TEST_CASE(key_rules_comma_pages_only_when_its_switch_is_on)
{
    auto comma = Press(VK_OEM_COMMA, L',');
    REQUIRE(Means<typing::CommitPunctuation>(comma, Typed("ni")));
    comma.settings.paging_comma_period = true;
    REQUIRE(Means<typing::Browse>(comma, Typed("ni")));
    REQUIRE(Means<typing::ResetComposition>(comma, Typed("")));
}

TEST_CASE(key_rules_decoding_turns_numpad_and_slot_keys_into_digits)
{
    const auto numpad = Press(VK_NUMPAD3, L'3', FanyImePipeFlags::UiLess | FanyImePipeFlags::SensitiveField);
    REQUIRE(numpad.key.keycode == '3' && numpad.raw_keycode == VK_NUMPAD3 && numpad.key.modifiers == 0);
    REQUIRE(numpad.sensitive_field && !numpad.paging_helpcode_rewrite);
    REQUIRE(Means<typing::Select>(numpad, Typed("ni")));
    const auto second = Press(VK_OEM_1, L';', FanyImePipeFlags::CandidateSlotSelect | 1u);
    REQUIRE(second.key.keycode == '2' && second.key.wch == 0 && second.key.modifiers == 0);
    REQUIRE(Means<typing::Select>(second, Typed("V1")));
}

TEST_CASE(key_rules_marked_numpad_digits_are_input_and_unmarked_ones_select)
{
    const auto marked = Press(VK_NUMPAD3, L'3', FanyImePipeFlags::NumpadDigitInput);
    REQUIRE(marked.numpad_digit_input && marked.key.modifiers == 0);
    for (const SchemeType scheme : {SchemeType::Quanpin, SchemeType::Shuangpin, SchemeType::Wubi})
    {
        const auto snapshot = Typed("abc", scheme);
        REQUIRE(Means<typing::Edit>(marked, snapshot));
        REQUIRE_EQ(std::get<typing::InsertChar>(typing::SymbolKeyInput(marked, snapshot)->change).value, '3');
        REQUIRE(Means<typing::Select>(Press(VK_NUMPAD3, L'3'), snapshot));
        REQUIRE(Means<typing::Select>(Press('3', L'3'), snapshot));
    }
    const auto main_row = Press('3', L'3', FanyImePipeFlags::NumpadDigitInput);
    REQUIRE(!main_row.numpad_digit_input && main_row.key.modifiers == 0);
}

TEST_CASE(key_rules_control_turns_backspace_and_arrows_into_unit_edits)
{
    const auto change = [](UINT keycode, UINT modifiers) {
        auto snapshot = Typed("nihao");
        const auto settle = [](const auto &, auto &) {};
        const auto request = Press(keycode, 0, modifiers);
        return std::get<typing::Edit>(FanyNamedPipe::InterpretKey(request, snapshot, settle)).change;
    };
    const UINT control = FanyImeIpc::kModifierControl;
    REQUIRE(std::get<typing::EraseBackward>(change(VK_BACK, control)).by_unit);
    REQUIRE(!std::get<typing::EraseBackward>(change(VK_BACK, 0)).by_unit);
    REQUIRE(std::get<typing::MoveCaret>(change(VK_LEFT, control)).by_unit);
    REQUIRE(std::get<typing::MoveCaret>(change(VK_END, control)).by_unit == false);
}

TEST_CASE(key_rules_every_symbol_key_names_what_it_writes)
{
    const auto writes = [](const typing::KeyRequest &request, const typing::KeySnapshot &snapshot) {
        const typing::SymbolInput input = *typing::SymbolKeyInput(request, snapshot);
        return std::pair{std::get<typing::InsertChar>(input.change).value, input.skips_preedit_reply};
    };
    auto shuangpin = Typed("ni", SchemeType::Shuangpin);
    REQUIRE((writes(Press(VK_OEM_7, L'\''), shuangpin) == std::pair{'\'', false}));
    auto semicolon = Press(VK_OEM_1, L';');
    semicolon.settings.shuangpin_semicolon_final = true;
    REQUIRE((writes(semicolon, Typed("n", SchemeType::Shuangpin)) == std::pair{';', false}));
    auto backtick = Press(VK_OEM_3, L'`');
    backtick.settings.mid_sentence_helpcode_trigger = true;
    shuangpin.accepts_mid_sentence_helpcode_marker = true;
    REQUIRE((writes(backtick, shuangpin) == std::pair{'`', true}));
    backtick.settings.mid_sentence_helpcode_trigger = false;
    backtick.settings.end_helpcode_trigger = true;
    shuangpin.accepts_end_helpcode_marker = true;
    REQUIRE((writes(backtick, shuangpin) == std::pair{FanyImeMidSentenceHelpcode::kEndMarker, true}));
    auto guide = Press(VK_OEM_3, L'`');
    guide.direct_end_trigger_rewrite = true;
    guide.client.composition_restore = true;
    shuangpin.direct_end_trigger_prefix = "ni";
    REQUIRE(std::get<typing::RewriteEndTrigger>(typing::SymbolKeyInput(guide, shuangpin)->change).raw == "ni|");
    shuangpin.accepts_direct_helpcode_slash = true;
    REQUIRE((writes(Press(VK_OEM_2, L'/'), shuangpin) == std::pair{'/', true}));
    auto minus = Press(VK_OEM_MINUS, L'-');
    minus.settings.japanese_input_mode = true;
    REQUIRE((writes(minus, Typed("a", SchemeType::JapaneseRomaji)) == std::pair{'-', false}));
    REQUIRE((writes(Press('1', L'1'), Typed("v")) == std::pair{'1', false}));
    auto date_slash = Press(VK_OEM_2, L'/');
    date_slash.settings.date_time_input = true;
    auto date = Typed("T2026", SchemeType::Shuangpin);
    date.accepts_direct_helpcode_slash = true;
    REQUIRE((writes(date_slash, date) == std::pair{'/', false}));
    REQUIRE(!typing::SymbolKeyInput(Press(VK_OEM_2, L'/'), Typed("ni")));
}
