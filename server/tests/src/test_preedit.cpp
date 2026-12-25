#include "typing/composition_view.h"
#include "typing/preedit.h"
#include "engine/contracts/preedit_caret_map.h"
#include "tests/includes/test_framework.h"

#include <string>
#include <vector>

namespace
{
using typing::CompositionView;
using typing::FormatPreedit;
using typing::FormatTsfPreedit;
using typing::PreeditSettings;

CompositionView Pinyin(const std::string &raw, const std::string &segmented, std::size_t caret,
                       const std::string &word = {})
{
    CompositionView view;
    view.raw_input_with_cases = raw;
    view.segmented_pinyin = segmented;
    view.caret_position = caret;
    view.word_prefix = word;
    return view;
}

CompositionView Shuangpin(std::size_t caret)
{
    CompositionView view = Pinyin("nihc", "ni'hc", caret);
    view.shuangpin_raw_segmentation = "ni'hc";
    view.shuangpin_quanpin_segmentation = "ni'hao";
    view.has_shuangpin_forms = true;
    return view;
}

std::wstring WithoutCaretMap(std::wstring payload, std::vector<std::size_t> *map = nullptr)
{
    std::vector<std::size_t> decoded;
    FanyImePreeditCaretMap::Decode(payload, decoded);
    if (map)
        *map = decoded;
    return payload;
}
} // namespace

TEST_CASE(preedit_window_marks_a_caret_in_the_middle)
{
    REQUIRE(FormatPreedit(Pinyin("nihao", "ni'hao", 1), {}) == L"n\uE000i'hao");
    REQUIRE(FormatPreedit(Pinyin("nihao", "ni'hao", 2), {}) == L"ni\uE000'hao");
    REQUIRE(FormatPreedit(Pinyin("ni'hao", "ni'hao", 3), {}) == L"ni'\uE000hao");
    REQUIRE(FormatPreedit(Pinyin("nihao", "ni'hao", 99), {}) == L"ni'hao\uE000");
}

TEST_CASE(preedit_puts_the_created_word_before_the_remaining_input)
{
    const CompositionView view = Pinyin("hao", "hao", 0, "你");
    REQUIRE(FormatPreedit(view, {}) == L"你\uE000hao");
    REQUIRE(FormatTsfPreedit(view, {}, L"你", "hao") == L"你hao");
}

TEST_CASE(preedit_window_shows_full_pinyin_for_shuangpin_only_when_asked)
{
    PreeditSettings settings;
    REQUIRE(FormatPreedit(Shuangpin(4), settings) == L"ni'hc\uE000");
    settings.window_shuangpin_quanpin = true;
    REQUIRE(FormatPreedit(Shuangpin(4), settings) == L"ni'hao\uE000");
    REQUIRE(FormatPreedit(Shuangpin(2), settings) == L"ni\uE000'hao");
    CompositionView without_forms = Shuangpin(4);
    without_forms.has_shuangpin_forms = false;
    REQUIRE(FormatPreedit(without_forms, settings) == L"ni'hc\uE000");
}

TEST_CASE(preedit_tsf_follows_the_raw_and_pinyin_styles_for_shuangpin)
{
    PreeditSettings settings;
    REQUIRE(FormatTsfPreedit(Shuangpin(4), settings, L"", "nihc") == L"ni'hc");

    settings.tsf_shuangpin_quanpin = true;
    std::vector<std::size_t> map;
    REQUIRE(WithoutCaretMap(FormatTsfPreedit(Shuangpin(4), settings, L"", "nihc"), &map) == L"ni'hao");
    REQUIRE_EQ(map.size(), std::size_t(5));
    REQUIRE_EQ(map.back(), std::size_t(6));

    settings.tsf_raw_style = true;
    REQUIRE(WithoutCaretMap(FormatTsfPreedit(Shuangpin(4), settings, L"你", "nihc"), &map) == L"你nihao");
    REQUIRE_EQ(map.front(), std::size_t(1));
    REQUIRE_EQ(map.back(), std::size_t(6));

    CompositionView special = Pinyin("Umu", "Umu", 3);
    REQUIRE(FormatTsfPreedit(special, settings, L"", "Umu") == L"Umu");
}

TEST_CASE(preedit_temporary_pinyin_in_japanese_keeps_the_r_marker)
{
    CompositionView view = Pinyin("Rni", "Rni", 3);
    view.temporary_japanese = true;
    REQUIRE(FormatPreedit(view, {}) == L"R'ni\uE000");
    view.caret_position = 1;
    REQUIRE(FormatPreedit(view, {}) == L"R'\uE000ni");
    REQUIRE(WithoutCaretMap(FormatTsfPreedit(view, {}, L"", "Rni")) == L"R'ni");
}

TEST_CASE(preedit_japanese_uses_the_window_and_tsf_styles_separately)
{
    CompositionView view = Pinyin("ka", "ka", 2);
    view.japanese_romaji = true;
    PreeditSettings settings;
    settings.window_japanese_style = japanese::PreeditStyle::Kana;
    settings.tsf_japanese_style = japanese::PreeditStyle::Raw;
    REQUIRE(FormatPreedit(view, settings) == L"か\uE000");
    REQUIRE(WithoutCaretMap(FormatTsfPreedit(view, settings, L"", "ka")) == L"ka");
}

TEST_CASE(preedit_japanese_marks_the_picked_word_as_confirmed)
{
    CompositionView view = Pinyin("ka", "ka", 2, "今");
    view.japanese_romaji = true;
    japanese::PreeditRange confirmed;
    FormatPreedit(view, {}, &confirmed);
    REQUIRE_EQ(confirmed.start, std::size_t(0));
    REQUIRE_EQ(confirmed.length, std::size_t(1));
}

TEST_CASE(preedit_tsf_zhuyin_is_the_word_and_the_engine_segmentation)
{
    const CompositionView view = Pinyin("su3", "ㄋㄧˇ", 3);
    REQUIRE(FormatTsfPreedit(view, {}, L"好", "su3") == L"好ㄋㄧˇ");
}

TEST_CASE(preedit_uiless_reply_carries_it_for_pinyin_style_or_reverse_r)
{
    REQUIRE(typing::CarriesPreedit("pinyin", false, false));
    REQUIRE(typing::CarriesPreedit("raw", true, true));
    REQUIRE(!typing::CarriesPreedit("raw", true, false));
    REQUIRE(!typing::CarriesPreedit("raw", false, true));
    REQUIRE(!typing::CarriesPreedit("empty", true, true));
}

TEST_CASE(published_composition_changes_only_when_the_content_does)
{
    typing::PublishedComposition published;
    REQUIRE(published.Load()->raw_input_with_cases.empty());
    published.Publish(Pinyin("n", "n", 1));
    const auto first = published.Load();
    published.Publish(Pinyin("n", "n", 1));
    REQUIRE(published.Load() == first);
    published.Publish(Pinyin("ni", "ni", 2));
    REQUIRE(published.Load() != first);
    REQUIRE_EQ(published.Load()->raw_input_with_cases, std::string("ni"));
    REQUIRE_EQ(first->raw_input_with_cases, std::string("n"));
}
