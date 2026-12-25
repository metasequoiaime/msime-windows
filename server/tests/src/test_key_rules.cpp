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

std::string Kinds(const typing::KeyRequest &request, const typing::KeySnapshot &snapshot)
{
    const typing::KeyKinds kinds = typing::ClassifyKey(request, snapshot, false);
    return std::string(kinds.composition_edit ? "E" : "") + (kinds.selection ? "S" : "") + (kinds.paging ? "P" : "") +
           (kinds.commit_punctuation ? "M" : "");
}
} // namespace

TEST_CASE(key_rules_digits_and_operators_belong_to_v_mode_and_date_time)
{
    REQUIRE(Kinds(Press('2', L'2'), Typed("V1")) == "E");
    REQUIRE(Kinds(Press(VK_OEM_PLUS, L'+'), Typed("V1")) == "EP" &&
            Kinds(Press(VK_OEM_MINUS, L'-'), Typed("V1")) == "EP");
    REQUIRE(Kinds(Press('2', L'2'), Typed("ni")) == "S");
    auto date = Press('2', L'2');
    REQUIRE(Kinds(date, Typed("T1")) == "E");
    date = Press(VK_OEM_1, L':');
    REQUIRE(Kinds(date, Typed("T")) == "M");
    date.settings.date_time_input = true;
    REQUIRE(Kinds(date, Typed("T")) == "E");
}

TEST_CASE(key_rules_first_japanese_page_takes_minus_as_long_vowel)
{
    auto request = Press(VK_OEM_MINUS, L'-');
    request.settings.japanese_input_mode = true;
    auto snapshot = Typed("ra", SchemeType::JapaneseRomaji);
    snapshot.japanese_candidate_key = true;
    REQUIRE(Kinds(request, snapshot) == "E");
    snapshot.page_index = 1;
    REQUIRE(Kinds(request, snapshot) == "P");
}

TEST_CASE(key_rules_semicolon_and_guide_keys_follow_the_spelling)
{
    auto ing = Press(VK_OEM_1, L';');
    ing.settings.shuangpin_semicolon_final = true;
    REQUIRE(Kinds(ing, Typed("b", SchemeType::Shuangpin)) == "E");
    REQUIRE(Kinds(ing, Typed("ba", SchemeType::Shuangpin)) == "M");
    auto guide = Press(VK_OEM_3, L'`');
    guide.settings.mid_sentence_helpcode_trigger = true;
    auto snapshot = Typed("ni", SchemeType::Shuangpin);
    REQUIRE(Kinds(guide, snapshot) == "M");
    snapshot.accepts_mid_sentence_helpcode_marker = true;
    REQUIRE(Kinds(guide, snapshot) == "E");
}

TEST_CASE(key_rules_comma_pages_only_when_its_switch_is_on)
{
    auto comma = Press(VK_OEM_COMMA, L',');
    REQUIRE(Kinds(comma, Typed("ni")) == "M");
    comma.settings.paging_comma_period = true;
    REQUIRE(Kinds(comma, Typed("ni")) == "P");
    REQUIRE(Kinds(comma, Typed("")) == "PM");
}

TEST_CASE(key_rules_decoding_turns_numpad_and_slot_keys_into_digits)
{
    const auto numpad = Press(VK_NUMPAD3, L'3', FanyImePipeFlags::UiLess | FanyImePipeFlags::SensitiveField);
    REQUIRE(numpad.key.keycode == '3' && numpad.raw_keycode == VK_NUMPAD3 && numpad.key.modifiers == 0);
    REQUIRE(numpad.sensitive_field && !numpad.paging_helpcode_rewrite);
    REQUIRE(Kinds(numpad, Typed("ni")) == "S");
    const auto second = Press(VK_OEM_1, L';', FanyImePipeFlags::CandidateSlotSelect | 1u);
    REQUIRE(second.key.keycode == '2' && second.key.wch == 0 && second.key.modifiers == 0);
    REQUIRE(Kinds(second, Typed("V1")) == "S");
}
