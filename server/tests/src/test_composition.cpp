#include "typing/composition.h"
#include "tests/includes/test_framework.h"

#include <string>
#include <vector>

namespace
{
using typing::Composition;
using typing::CompositionContext;
using typing::EngineReadout;
using typing::SpecialMode;
using Trigger = FanyImeVModeInput::Trigger;

EngineReadout Readout(const std::string &raw, const std::string &segmentation, SchemeType scheme = SchemeType::Quanpin)
{
    return {scheme, raw, segmentation, {}};
}

const CompositionContext kChinese{false, Trigger::AnyCase};
const CompositionContext kEnglish{true, Trigger::AnyCase};

struct ModeInput
{
    SpecialMode mode;
    const char *raw;
};

const std::vector<ModeInput> kModeInputs = {{SpecialMode::Radical, "Umu"},   {SpecialMode::DateTime, "Tdate"},
                                            {SpecialMode::Emoji, "Esmile"},  {SpecialMode::Kaomoji, "Mhappy"},
                                            {SpecialMode::Symbol, "Sxl"},    {SpecialMode::Jianpin, "Jnh"},
                                            {SpecialMode::English, "Yhello"}};
} // namespace

TEST_CASE(composition_special_mode_preedit_is_the_typed_text)
{
    for (const auto &input : kModeInputs)
    {
        Composition composition;
        composition.EnterMode(input.mode);
        composition.ApplyReadout(Readout(input.raw, "x'y"), kChinese);
        REQUIRE_EQ(composition.segmented_pinyin, std::string(input.raw));
        REQUIRE(composition.InMode(input.mode));
    }
}

TEST_CASE(composition_special_mode_needs_its_key_to_have_been_entered)
{
    for (const auto &input : kModeInputs)
    {
        Composition composition;
        composition.ApplyReadout(Readout(input.raw, "x'y"), kChinese);
        REQUIRE_EQ(composition.segmented_pinyin, std::string("x'y"));
        REQUIRE(!composition.SpecialModeActive(input.raw, Trigger::AnyCase));
    }
}

TEST_CASE(composition_english_input_mode_shows_the_raw_spelling_without_mode_rewrites)
{
    Composition composition;
    composition.EnterMode(SpecialMode::TemporaryJapanese);
    composition.ApplyReadout(Readout("hello", "hel'lo", SchemeType::JapaneseRomaji), kEnglish);
    REQUIRE_EQ(composition.segmented_pinyin, std::string("hello"));
    REQUIRE_EQ(composition.raw_input_with_cases, std::string("hello"));
    REQUIRE(!composition.japanese_romaji);
    REQUIRE(composition.temporary_japanese);
}

TEST_CASE(composition_temporary_japanese_shows_the_r_prefix_and_shifts_the_caret)
{
    Composition composition;
    composition.EnterMode(SpecialMode::TemporaryJapanese);
    composition.caret_position = 2;
    composition.ApplyReadout(Readout("ka", "ka", SchemeType::JapaneseRomaji), kChinese);
    REQUIRE_EQ(composition.raw_input_with_cases, std::string("Rka"));
    REQUIRE_EQ(composition.segmented_pinyin, std::string("Rka"));
    REQUIRE_EQ(composition.caret_position, std::size_t(3));
    REQUIRE(composition.japanese_romaji);
    REQUIRE(composition.temporary_japanese);
}

TEST_CASE(composition_empty_input_leaves_every_mode_except_temporary_japanese)
{
    for (const auto &input : kModeInputs)
    {
        Composition composition;
        composition.EnterMode(input.mode);
        composition.ApplyReadout(Readout("", ""), kChinese);
        REQUIRE(!composition.InMode(input.mode));
        REQUIRE(!composition.AnyModeEntered());
    }
    Composition composition;
    composition.EnterMode(SpecialMode::TemporaryJapanese);
    composition.ApplyReadout(Readout("", "", SchemeType::JapaneseRomaji), kChinese);
    REQUIRE(composition.InMode(SpecialMode::TemporaryJapanese));
    REQUIRE_EQ(composition.raw_input_with_cases, std::string("R"));
}

TEST_CASE(composition_v_mode_follows_the_configured_trigger)
{
    REQUIRE(Composition::VModeActive("V12", Trigger::UppercaseOnly));
    REQUIRE(Composition::VModeActive("v12", Trigger::AnyCase));
    REQUIRE(!Composition::VModeActive("v12", Trigger::UppercaseOnly));
    REQUIRE(!Composition::VModeActive("V12", Trigger::Off));

    Composition composition;
    composition.ApplyReadout(Readout("V1+2", "v'1+2"), {false, Trigger::UppercaseOnly});
    REQUIRE_EQ(composition.segmented_pinyin, std::string("V1+2"));
    composition.ApplyReadout(Readout("V1+2", "v'1+2"), {false, Trigger::Off});
    REQUIRE_EQ(composition.segmented_pinyin, std::string("v'1+2"));
}

TEST_CASE(composition_numpad_digits_are_literal_only_while_marked_and_present)
{
    Composition composition;
    REQUIRE(!composition.SpecialModeActive("su3", Trigger::Off) && !composition.WubiLiteral("abc1", Trigger::Off));
    composition.EnterMode(SpecialMode::NumpadDigits);
    REQUIRE(!composition.AnyModeEntered());
    REQUIRE(composition.SpecialModeActive("abc1", Trigger::Off) && composition.WubiLiteral("abc1", Trigger::Off));
    REQUIRE(!composition.SpecialModeActive("abc", Trigger::Off) && !composition.WubiLiteral("abc", Trigger::Off));
    composition.ApplyReadout(Readout("", ""), {false, Trigger::Off});
    REQUIRE(!composition.InMode(SpecialMode::NumpadDigits));
}

TEST_CASE(composition_mode_shapes_reject_text_the_mode_does_not_take)
{
    Composition composition;
    composition.EnterMode(SpecialMode::DateTime);
    REQUIRE(composition.DateTimeActive("T2024/1/2"));
    REQUIRE(!composition.DateTimeActive("TdatE"));
    REQUIRE(composition.WubiLiteral("TdatE", Trigger::Off));
    composition.EnterMode(SpecialMode::Emoji);
    REQUIRE(!composition.EmojiActive("E1"));
    composition.EnterMode(SpecialMode::English);
    REQUIRE(composition.EnglishModeActive("Y"));
    REQUIRE(!composition.EnglishModeHasInput("Y"));
    REQUIRE(composition.EnglishModeHasInput("Ya"));
}

TEST_CASE(composition_shuangpin_forms_are_kept_only_for_the_engine_segmentation)
{
    EngineReadout readout{SchemeType::Shuangpin, "nihc", "ni'hao", {"ni'hc", "ni'hao"}};
    Composition composition;
    composition.ApplyReadout(readout, kChinese);
    REQUIRE(composition.has_shuangpin_forms());
    REQUIRE_EQ(composition.shuangpin_raw_segmentation, std::string("ni'hc"));
    REQUIRE_EQ(composition.shuangpin_quanpin_segmentation, std::string("ni'hao"));

    const EngineReadout single{SchemeType::Shuangpin, "hc", "hc", {"hc", "hao"}};
    composition.ApplyReadout(single, kChinese);
    REQUIRE(composition.has_shuangpin_forms());
    composition.ApplyReadout(single, kEnglish);
    REQUIRE(!composition.has_shuangpin_forms());

    composition.ApplyReadout(readout, kChinese);
    composition.segmented_pinyin = "rewritten";
    composition.SyncShuangpinForms(readout, kChinese);
    REQUIRE(!composition.has_shuangpin_forms());

    composition.ApplyReadout(readout, kChinese);
    readout.scheme = SchemeType::Quanpin;
    composition.ApplyReadout(readout, kChinese);
    REQUIRE(!composition.has_shuangpin_forms());

    readout.scheme = SchemeType::Shuangpin;
    composition.EnterMode(SpecialMode::Emoji);
    readout.raw_with_cases = "Ea";
    readout.segmentation_with_cases = "Ea";
    composition.ApplyReadout(readout, kChinese);
    REQUIRE(!composition.has_shuangpin_forms());
}

TEST_CASE(composition_reset_ends_everything_including_modes)
{
    Composition composition;
    composition.EnterMode(SpecialMode::Radical);
    composition.ApplyReadout(Readout("Umu", "Umu"), kChinese);
    composition.creating_word.word = "词";
    composition.creating_word.active = true;
    composition.push_selection_snapshot("ci");
    composition.Reset();
    REQUIRE(composition.raw_input_with_cases.empty());
    REQUIRE(composition.segmented_pinyin.empty());
    REQUIRE(composition.creating_word.word.empty());
    REQUIRE(composition.selection_history.empty());
    REQUIRE(!composition.AnyModeEntered());
}

TEST_CASE(composition_keep_word_only_keeps_the_selected_word_retractable)
{
    Composition composition;
    composition.push_selection_snapshot("te");
    composition.creating_word.word = "特";
    composition.creating_word.prefix_text = "特";
    composition.creating_word.active = true;
    composition.EnterMode(SpecialMode::Symbol);
    composition.raw_input_with_cases = "le";
    composition.segmented_pinyin = "le";
    composition.caret_position = 2;
    composition.restored_selection_highlight = {3, "le"};
    composition.KeepWordOnly();
    REQUIRE(composition.raw_input_with_cases.empty());
    REQUIRE(composition.segmented_pinyin.empty());
    REQUIRE_EQ(composition.caret_position, std::size_t(0));
    REQUIRE_EQ(composition.restored_selection_highlight.absolute_index, -1);
    REQUIRE_EQ(composition.creating_word.prefix_text, std::string("特"));
    REQUIRE(!composition.AnyModeEntered());
    REQUIRE(composition.restore_last_selection());
    REQUIRE_EQ(composition.raw_input_with_cases, std::string("te"));
}

TEST_CASE(composition_end_after_commit_drops_input_history_and_modes)
{
    Composition composition;
    composition.push_selection_snapshot("te");
    composition.EnterMode(SpecialMode::Jianpin);
    composition.raw_input_with_cases = "le";
    composition.caret_position = 2;
    composition.EndAfterCommit();
    REQUIRE(composition.raw_input_with_cases.empty());
    REQUIRE_EQ(composition.caret_position, std::size_t(0));
    REQUIRE(composition.selection_history.empty());
    REQUIRE(!composition.restore_last_selection());
    REQUIRE(!composition.AnyModeEntered());
}

TEST_CASE(composition_every_cleanup_leaves_the_japanese_bracket)
{
    const std::vector<void (*)(Composition &)> cleanups = {
        [](Composition &c) { c.Reset(); }, [](Composition &c) { c.KeepWordOnly(); },
        [](Composition &c) { c.EndAfterCommit(); }, [](Composition &c) { c.ApplyReadout(Readout("", ""), kChinese); }};
    for (const auto cleanup : cleanups)
    {
        Composition composition;
        composition.EnterJapaneseBracket('[');
        cleanup(composition);
        REQUIRE(!composition.JapaneseBracketActive());
        REQUIRE_EQ(composition.JapaneseBracketKey(), '\0');
    }
}

TEST_CASE(composition_reset_forgets_the_helpcode_rewrites_and_the_remembered_highlight)
{
    Composition composition;
    composition.paging_helpcode_armed_raw = "ni";
    composition.paging_helpcode_original = "ni";
    composition.direct_end_trigger_original = "ni";
    composition.restored_selection_highlight = {3, "ni"};
    composition.Reset();
    REQUIRE(composition.paging_helpcode_armed_raw.empty() && composition.paging_helpcode_original.empty());
    REQUIRE(composition.direct_end_trigger_original.empty());
    REQUIRE_EQ(composition.restored_selection_highlight.absolute_index, -1);
}
