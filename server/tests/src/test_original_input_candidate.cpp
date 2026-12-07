#include "tests/includes/fake_traditional_spelling_index.h"
#include "tests/includes/test_framework.h"
#include "src/ipc/candidate_selection_policy.h"
#include "src/ipc/original_input_candidate_policy.h"
#include "src/ipc/traditional_variant_expansion_policy.h"
#include "src/session/engine_input_session.h"
#include "statistics/stats_candidate_capture.h"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace
{
using FanyImeIpc::OriginalInputState;

OriginalInputState QuanpinAtEnd()
{
    OriginalInputState state;
    state.scheme = SchemeType::Quanpin;
    return state;
}

WordItem DictRow(const std::string &pinyin, const std::string &word, std::int64_t weight)
{
    return WordItem(pinyin, word, weight, CandidateSource::Database, pinyin);
}

WordItem EnglishRow(const std::string &key, const std::string &display)
{
    WordItem item(key, key, 0, CandidateSource::EnglishDictionary);
    if (display != key)
        item.output_text = display;
    return item;
}

WordItem OriginalRow(const std::string &input)
{
    WordItem item("", input, 0, CandidateSource::Generated);
    item.original_input = true;
    return item;
}

std::vector<std::string> Words(const std::vector<WordItem> &items)
{
    std::vector<std::string> words;
    for (const WordItem &item : items)
        words.push_back(item.word);
    return words;
}

std::vector<std::string> ShownTexts(const std::vector<WordItem> &items)
{
    std::vector<std::string> texts;
    for (const WordItem &item : items)
        texts.push_back(item.output_text.empty() ? item.word : item.output_text);
    return texts;
}

size_t CountShowing(const std::vector<WordItem> &items, const std::string &text)
{
    size_t count = 0;
    for (const std::string &shown : ShownTexts(items))
        if (shown == text)
            ++count;
    return count;
}

bool StartsWithOriginalRow(const std::vector<WordItem> &items, const std::string &input)
{
    return !items.empty() && items.front().word == input && items.front().source == CandidateSource::Generated &&
           items.front().pinyin.empty() && items.front().canonical_pinyin.empty() && items.front().weight == 0 &&
           items.front().original_input;
}

std::vector<WordItem> MixedRowsWithOriginalRow(const std::string &input)
{
    std::vector<WordItem> items;
    items.push_back(OriginalRow(input));
    items.push_back(DictRow("ni", "你", 300));
    items.push_back(DictRow("ni", "尼", 200));
    items.push_back(DictRow("ni", "拟", 100));
    items.emplace_back("", "你好吗", 0, CandidateSource::CloudSuggestion);
    items.emplace_back("", "AI回复", 0, CandidateSource::AiSuggestion);
    items.push_back(EnglishRow("nice", "nice"));
    items.push_back(EnglishRow("nida", "nida"));
    items.emplace_back("", "😀", 0, CandidateSource::Emoji);
    items.emplace_back("", "(^_^)", 0, CandidateSource::Kaomoji);
    items.emplace_back("", "°", 0, CandidateSource::Symbol);
    items.emplace_back("", "2026-12-02", 0, CandidateSource::DateTime);
    items.emplace_back("", "快速回复", 0, CandidateSource::QuickPhrase);
    return items;
}

FanyImeIpc::EnglishPlacement EnglishPlacementFor(const std::string &input, size_t page_size)
{
    FanyImeIpc::EnglishPlacement placement;
    placement.input = input;
    placement.page_size = page_size;
    return placement;
}

void InputLetters(EngineInputSession &session, const std::string &keys)
{
    for (const char ch : keys)
    {
        const bool is_upper = ch >= 'A' && ch <= 'Z';
        const char upper = is_upper ? ch : static_cast<char>(ch - ('a' - 'A'));
        session.handle_key(static_cast<UINT>(upper), 0, static_cast<WCHAR>(ch));
    }
}

void MoveWordTo(std::vector<WordItem> &list, const std::string &word, size_t index)
{
    const auto found = std::find_if(list.begin(), list.end(), [&](const WordItem &item) { return item.word == word; });
    if (found == list.end())
        return;
    WordItem moved = std::move(*found);
    list.erase(found);
    list.insert(list.begin() + static_cast<std::ptrdiff_t>(index), std::move(moved));
}
} // namespace

TEST_CASE(OriginalInputOfferIsWithheldInWubi)
{
    OriginalInputState state = QuanpinAtEnd();
    state.scheme = SchemeType::Wubi;
    REQUIRE(!FanyImeIpc::ShouldOfferOriginalInput("NiDa", state));
}

TEST_CASE(OriginalInputOfferIsWithheldInsideSpecialMode)
{
    OriginalInputState state = QuanpinAtEnd();
    state.special_mode_active = true;
    REQUIRE(!FanyImeIpc::ShouldOfferOriginalInput("NiDa", state));
    REQUIRE(!FanyImeIpc::ShouldOfferOriginalInput("UXin", state));
}

TEST_CASE(NormalizeKeepsTheOriginalRowFirstWithCloudAiEnglishAndModeRows)
{
    for (const size_t page_size : {size_t{0}, size_t{1}, size_t{6}, size_t{10}})
    {
        auto items = MixedRowsWithOriginalRow("NiDa");
        FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, EnglishPlacementFor("nida", page_size));
        REQUIRE(StartsWithOriginalRow(items, "NiDa"));
        REQUIRE_EQ(CountShowing(items, "NiDa"), size_t{1});
    }
}

TEST_CASE(NormalizeDropsEnglishRowsShowingTheSameTextAsTheOriginalRow)
{
    std::vector<WordItem> items{OriginalRow("New"), EnglishRow("new", "New"), DictRow("ni", "你", 3),
                                EnglishRow("news", "news")};
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, EnglishPlacementFor("new", 6));
    REQUIRE(StartsWithOriginalRow(items, "New"));
    REQUIRE_EQ(CountShowing(items, "New"), size_t{1});
    REQUIRE_EQ(CountShowing(items, "news"), size_t{1});
}

TEST_CASE(SpellingExpansionNeverExpandsTheOriginalRow)
{
    const test::FakeTraditionalSpellingIndex index({});
    std::vector<WordItem> items{OriginalRow("NiDa"), DictRow("ni", "你", 3), DictRow("ni", "尼", 2)};
    const auto expanded = FanyImeIpc::ExpandTraditionalVariants(
        std::move(items), index, FanyImeIpc::TraditionalRegion::Taiwan, FanyImeIpc::NoRememberedSpellings());
    REQUIRE(StartsWithOriginalRow(expanded, "NiDa"));
    REQUIRE(expanded.front().output_text.empty());
}

TEST_CASE(OriginalRowIsNeverStoredOrLearnedWhenSelected)
{
    const WordItem row = FanyImeIpc::MakeOriginalInputCandidate("NiDa");
    REQUIRE(!FanyImeIpc::ShouldStoreEarlyReturnPhrase(row.source, false, "", row.canonical_pinyin));
    REQUIRE(!FanyImeIpc::ShouldStoreEarlyReturnPhrase(row.source, true, "ni", row.canonical_pinyin));
    REQUIRE(!FanyImeIpc::ShouldStoreStandaloneSentence(row.source, row.canonical_pinyin));
    REQUIRE(FanyImeIpc::IsFirstPageFirstBehindOriginalRow(true, 0, 0));
    REQUIRE(FanyImeIpc::IsFirstPageFirstBehindOriginalRow(true, 0, 1));
}

TEST_CASE(EngineSessionUppercaseInputGetsTheOriginalRowFirst)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputLetters(session, "NiDa");
    REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), std::string("NiDa"));

    const std::vector<WordItem> engine = session.get_candidates();
    OriginalInputState state;
    state.scheme = session.current_scheme_type();
    state.caret_at_end = session.prefix_end() == session.get_pinyin_sequence_with_cases().size();
    const auto items = FanyImeIpc::WithOriginalInputCandidate(engine, "NiDa", state);
    REQUIRE(StartsWithOriginalRow(items, "NiDa"));
    REQUIRE_EQ(items.size(), engine.size() + 1);
}

TEST_CASE(EngineSessionLowercaseStartKeepsTheEngineCandidatesUnchanged)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputLetters(session, "ulpbXihfa");
    REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), std::string("ulpbXihfa"));

    const std::vector<WordItem> engine = session.get_candidates();
    OriginalInputState state;
    state.scheme = session.current_scheme_type();
    state.caret_at_end = session.prefix_end() == session.get_pinyin_sequence_with_cases().size();
    const auto items = FanyImeIpc::WithOriginalInputCandidate(engine, "ulpbXihfa", state);
    REQUIRE(Words(items) == Words(engine));
    REQUIRE(items.size() == engine.size());
}

TEST_CASE(NormalizeKeepsEveryUnflaggedGeneratedRowInOrder)
{
    std::vector<WordItem> items{WordItem("", "1", 0, CandidateSource::Generated), DictRow("ni", "你", 3),
                                WordItem("", "2", 0, CandidateSource::Generated),
                                WordItem("", "3", 0, CandidateSource::Generated)};
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, EnglishPlacementFor("", 6));
    REQUIRE(Words(items) == (std::vector<std::string>{"1", "你", "2", "3"}));
}

TEST_CASE(FixedChineseAtSecondAndEnglishAtThirdShowAtThirdAndFourthBehindTheOriginalRow)
{
    std::vector<WordItem> items{DictRow("ni", "你", 3), DictRow("ni", "泥", 90), DictRow("ni", "尼", 2),
                                DictRow("ni", "拟", 1)};
    items[1].fixed_position = 2;
    items = FanyImeIpc::WithOriginalInputCandidate(std::move(items), "NiDa", QuanpinAtEnd());
    auto fixed_english = EnglishRow("nice", "nice");
    fixed_english.fixed_position = 3;
    items.push_back(fixed_english);
    const std::vector<std::string> expected{"NiDa", "你", "泥", "nice", "尼", "拟"};
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, EnglishPlacementFor("nice", 6));
    REQUIRE(Words(items) == expected);
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, EnglishPlacementFor("nice", 6));
    REQUIRE(Words(items) == expected);
}

TEST_CASE(OriginalInputKeepsTheFirstPageEmojiAtTheLastPositionOfThePage)
{
    std::vector<WordItem> items{OriginalRow("NiDa"),    DictRow("ni", "你", 9), DictRow("ni", "尼", 8),
                                DictRow("ni", "拟", 7), DictRow("ni", "泥", 6), DictRow("ni", "倪", 5),
                                DictRow("ni", "匿", 4)};
    items.emplace_back("", "😀", 0, CandidateSource::Emoji);
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, EnglishPlacementFor("nida", 6));
    REQUIRE(StartsWithOriginalRow(items, "NiDa"));
    REQUIRE(items[5].word == std::string("😀"));
    const auto once = Words(items);
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, EnglishPlacementFor("nida", 6));
    REQUIRE(Words(items) == once);
}

TEST_CASE(EnglishSlotLearningCountsFromBehindTheOriginalRow)
{
    const std::vector<WordItem> with_row{OriginalRow("Beijing"), DictRow("bei", "北京", 9),
                                         EnglishRow("beijing", "beijing"), DictRow("bei", "背景", 8)};
    const std::vector<WordItem> without_row{DictRow("bei", "北京", 9), EnglishRow("beijing", "beijing"),
                                            DictRow("bei", "背景", 8)};
    const auto bypass = FanyImeIpc::EnglishSlotLearningFor(with_row[3], 3, with_row, 6);
    const auto bypass_plain = FanyImeIpc::EnglishSlotLearningFor(without_row[2], 2, without_row, 6);
    REQUIRE(bypass && bypass_plain);
    REQUIRE_EQ(bypass->english_index, bypass_plain->english_index);
    REQUIRE(bypass->selected_index == bypass_plain->selected_index);
    REQUIRE_EQ(bypass->max_slot + 1, bypass_plain->max_slot);
    const auto select = FanyImeIpc::EnglishSlotLearningFor(with_row[2], 2, with_row, 6);
    const auto select_plain = FanyImeIpc::EnglishSlotLearningFor(without_row[1], 1, without_row, 6);
    REQUIRE(select && select_plain);
    REQUIRE_EQ(select->english_index, select_plain->english_index);
    REQUIRE(!select->selected_index && !select_plain->selected_index);
}

TEST_CASE(EnglishMergeKeepsAFixedChineseAtItsPositionBehindTheOriginalRow)
{
    std::vector<WordItem> items{OriginalRow("NiDa"), DictRow("ni", "你", 9), DictRow("ni", "尼", 8),
                                DictRow("ni", "泥", 7), DictRow("ni", "拟", 6)};
    FanyImeIpc::MergeEnglishIntoMixedList(
        items, {EnglishRow("nice", "nice")}, [](std::vector<WordItem> &list) { MoveWordTo(list, "泥", 1); },
        [](std::vector<WordItem> list) { return list; });
    REQUIRE(StartsWithOriginalRow(items, "NiDa"));
    REQUIRE(items[2].word == std::string("泥"));
}

TEST_CASE(FirstChineseBehindTheOriginalRowIsFirstPageFirst)
{
    REQUIRE(FanyImeIpc::IsFirstPageFirstBehindOriginalRow(true, 0, 0));
    REQUIRE(FanyImeIpc::IsFirstPageFirstBehindOriginalRow(true, 0, 1));
    REQUIRE(!FanyImeIpc::IsFirstPageFirstBehindOriginalRow(true, 0, 2));
    REQUIRE(FanyImeIpc::IsFirstPageFirstBehindOriginalRow(false, 0, 0));
    REQUIRE(!FanyImeIpc::IsFirstPageFirstBehindOriginalRow(false, 0, 1));
    REQUIRE(!FanyImeIpc::IsFirstPageFirstBehindOriginalRow(true, 1, 1));
}

TEST_CASE(OriginalRowDoesNotCountTowardFirstWordSelection)
{
    REQUIRE(!MsimeStats::CountsTowardFirstWordSelection(OriginalRow("NiDa")));
    REQUIRE(MsimeStats::CountsTowardFirstWordSelection(DictRow("ni", "你", 3)));
}
