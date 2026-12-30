#include "ipc/key_behaviors.h"
#include "tests/includes/test_framework.h"
#include "typing/key_rules.h"

#include <string>
#include <utility>
#include <variant>

namespace
{
typing::KeyRequest Press(UINT keycode, WCHAR wch, UINT modifiers = 0)
{
    FanyImeNamedpipeData packet{};
    packet.keycode = keycode;
    packet.wch = wch;
    packet.modifiers_down = modifiers;
    return typing::DecodeKeyPacket(packet);
}

typing::KeySnapshot Japanese(std::string raw)
{
    typing::KeySnapshot snapshot;
    snapshot.has_engine = true;
    snapshot.scheme = SchemeType::JapaneseRomaji;
    snapshot.has_pinyin_sequence = !raw.empty();
    snapshot.raw = snapshot.display_raw = std::move(raw);
    snapshot.caret = snapshot.raw.size();
    return snapshot;
}

std::pair<std::string, typing::KeyMeaning> Walk(const typing::KeyRequest &request, typing::KeySnapshot snapshot)
{
    std::string settled;
    auto meaning = FanyNamedPipe::InterpretKey(
        request, snapshot, [&settled](const FanyNamedPipe::KeySettle &settle, typing::KeySnapshot &) {
            settled += settle.applies == &typing::LeavesSubPage                   ? "leave "
                       : settle.applies == &typing::PreparesJapaneseCandidatePage ? "page "
                       : settle.applies == &typing::DropsBracketList              ? "bracket "
                                                                                  : "caret ";
        });
    return {settled, std::move(meaning)};
}
} // namespace

TEST_CASE(key_order_chords_answer_before_the_sub_page_is_left)
{
    auto snapshot = Japanese("ni");
    snapshot.sub_page_active = true;
    snapshot.native_chinese_mode = true;
    const auto lookup = Walk(Press(VK_RETURN, L'\r', 3u), snapshot);
    REQUIRE(lookup.first.empty() && std::holds_alternative<typing::LookUpHighlighted>(lookup.second));
    const auto charset = Walk(Press('F', 0, 3u), snapshot);
    REQUIRE(charset.first.empty() && std::holds_alternative<typing::ToggleCharacterSet>(charset.second));
}

TEST_CASE(key_order_the_sub_page_is_left_before_the_japanese_keys_edit)
{
    auto request = Press(VK_LEFT, 0, FanyImePipeFlags::JapaneseUnitEditKey);
    request.client.japanese_unit_editing = true;
    request.settings.japanese_input_mode = true;
    auto snapshot = Japanese("kaki");
    snapshot.temporary_japanese_policy = FanyImeTemporaryJapanese::EditByKana;
    snapshot.sub_page_active = true;
    const auto walked = Walk(request, snapshot);
    REQUIRE(walked.first == "leave " && std::holds_alternative<typing::EditKana>(walked.second));
}

TEST_CASE(key_order_a_standalone_mark_wins_over_the_candidate_punctuation)
{
    auto request = Press(VK_OEM_PERIOD, L'.', FanyImePipeFlags::JapaneseMarkRequest);
    request.settings.japanese_input_mode = true;
    auto snapshot = Japanese("'");
    snapshot.japanese_candidate_key = true;
    const auto walked = Walk(request, snapshot);
    REQUIRE(walked.first.empty() && std::holds_alternative<typing::CommitText>(walked.second));
}

TEST_CASE(key_order_the_listed_bracket_takes_punctuation_before_it_is_dropped)
{
    auto request = Press(VK_OEM_2, L'?');
    request.settings.japanese_input_mode = true;
    auto snapshot = Japanese("[");
    snapshot.japanese_candidate_key = true;
    snapshot.japanese_bracket_active = true;
    const auto walked = Walk(request, snapshot);
    REQUIRE(walked.first == "page " && std::holds_alternative<typing::CommitHighlighted>(walked.second));
}

TEST_CASE(key_order_zhuyin_and_mode_triggers_answer_before_the_general_rows)
{
    auto snapshot = Japanese("");
    snapshot.scheme = SchemeType::Zhuyin;
    REQUIRE(std::holds_alternative<typing::FeedZhuyin>(Walk(Press(VK_ESCAPE, 0), snapshot).second));
    snapshot.scheme = SchemeType::Quanpin;
    auto request = Press('U', L'U', 1u);
    request.settings.radical_mode = true;
    const auto walked = Walk(request, snapshot);
    const auto *edit = std::get_if<typing::Edit>(&walked.second);
    REQUIRE(edit && edit->enter == typing::SpecialMode::Radical);
}

TEST_CASE(key_order_lowercase_u_enters_radical_only_in_quanpin)
{
    auto snapshot = Japanese("");
    snapshot.scheme = SchemeType::Quanpin;
    auto request = Press('U', L'u', 0u);
    request.settings.radical_mode = true;
    const auto walked = Walk(request, snapshot);
    const auto *edit = std::get_if<typing::Edit>(&walked.second);
    REQUIRE(edit && edit->enter == typing::SpecialMode::Radical);
    const auto *letter = std::get_if<typing::TypeLetter>(&edit->change);
    REQUIRE(letter && letter->value == 'U');

    snapshot.scheme = SchemeType::Shuangpin;
    const auto shuangpin = Walk(request, snapshot);
    const auto *shuangpin_edit = std::get_if<typing::Edit>(&shuangpin.second);
    REQUIRE(shuangpin_edit && !shuangpin_edit->enter.has_value());
    const auto *shuangpin_letter = std::get_if<typing::TypeLetter>(&shuangpin_edit->change);
    REQUIRE(shuangpin_letter && shuangpin_letter->value == 'u');

    snapshot.scheme = SchemeType::Quanpin;
    auto uppercase = Press('U', L'U', 0u);
    uppercase.settings.radical_mode = true;
    const auto uppercase_walked = Walk(uppercase, snapshot);
    const auto *uppercase_edit = std::get_if<typing::Edit>(&uppercase_walked.second);
    REQUIRE(uppercase_edit && !uppercase_edit->enter.has_value());

    auto disabled = Press('U', L'u', 0u);
    disabled.settings.radical_mode = false;
    const auto disabled_walked = Walk(disabled, snapshot);
    const auto *disabled_edit = std::get_if<typing::Edit>(&disabled_walked.second);
    REQUIRE(disabled_edit && !disabled_edit->enter.has_value());
    const auto *disabled_letter = std::get_if<typing::TypeLetter>(&disabled_edit->change);
    REQUIRE(disabled_letter && disabled_letter->value == 'u');
}
