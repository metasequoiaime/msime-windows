#include "typing/candidate_merge.h"
#include "tests/includes/fake_traditional_spelling_index.h"
#include "tests/includes/test_framework.h"

#include <string>
#include <utility>
#include <vector>

namespace
{
WordItem Word(const std::string &word, CandidateSource source = CandidateSource::Database)
{
    WordItem item;
    item.word = word;
    item.source = source;
    return item;
}

std::string Listed(const std::vector<WordItem> &items)
{
    std::string joined;
    for (const auto &item : items)
        joined += item.word + " ";
    return joined;
}

typing::OnlineRules Accepting(const WordItem &accepted, int &asked)
{
    typing::OnlineRules rules;
    rules.accept = [&asked, accepted]() -> std::optional<WordItem> {
        ++asked;
        return accepted;
    };
    rules.placement = [](const std::vector<WordItem> &) { return FanyImeIpc::EnglishPlacement{}; };
    return rules;
}

bool Merge(std::vector<WordItem> &items, const WordItem &candidate, std::size_t slot, const typing::OnlineRules &rules,
           std::size_t local_prefix_slots = 1)
{
    static const test::FakeTraditionalSpellingIndex index({});
    const FanyImeIpc::CandidateSpellingSettings spelling{index, FanyImeIpc::TraditionalRegion::Taiwan, false,
                                                         SchemeType::Quanpin, false};
    return typing::MergeOnlineCandidate(items, {"", candidate.word, candidate.source}, {slot, local_prefix_slots},
                                        spelling, rules);
}
} // namespace

TEST_CASE(candidate_merge_places_online_answers_by_the_ordering_rules_and_replaces_the_previous_one)
{
    std::vector<WordItem> items{Word("a"), Word("b"), Word("c")};
    int asked = 0;
    const WordItem ai = Word("ai", CandidateSource::AiSuggestion);
    REQUIRE(Merge(items, ai, typing::kAiSlot, Accepting(ai, asked)));
    REQUIRE_EQ(Listed(items), std::string("a ai b c "));
    const WordItem cloud = Word("cloud", CandidateSource::CloudSuggestion);
    REQUIRE(Merge(items, cloud, typing::kCloudSlot, Accepting(cloud, asked)));
    REQUIRE_EQ(Listed(items), std::string("a cloud ai b c "));
    const WordItem newer = Word("newer", CandidateSource::CloudSuggestion);
    REQUIRE(Merge(items, newer, typing::kCloudSlot, Accepting(newer, asked)));
    REQUIRE_EQ(Listed(items), std::string("a newer ai b c "));
    const WordItem later = Word("later", CandidateSource::AiSuggestion);
    REQUIRE(Merge(items, later, typing::kAiSlot, Accepting(later, asked)));
    REQUIRE_EQ(Listed(items), std::string("a newer later b c "));
    REQUIRE_EQ(asked, 4);
    std::vector<WordItem> two_local{Word("a"), Word("b"), Word("c")};
    REQUIRE(Merge(two_local, cloud, typing::kCloudSlot, Accepting(cloud, asked), 2));
    REQUIRE_EQ(Listed(two_local), std::string("a b cloud c "));
}

TEST_CASE(candidate_merge_leaves_the_list_alone_when_the_word_is_listed_or_the_engine_refuses)
{
    std::vector<WordItem> items{Word("a"), Word("old", CandidateSource::CloudSuggestion)};
    int asked = 0;
    const WordItem listed = Word("a", CandidateSource::CloudSuggestion);
    REQUIRE(!Merge(items, listed, typing::kCloudSlot, Accepting(listed, asked)));
    REQUIRE_EQ(asked, 0);
    auto refusing = Accepting(listed, asked);
    refusing.accept = []() -> std::optional<WordItem> { return std::nullopt; };
    REQUIRE(!Merge(items, Word("new", CandidateSource::CloudSuggestion), typing::kCloudSlot, refusing));
    REQUIRE_EQ(Listed(items), std::string("a old "));
}

TEST_CASE(candidate_merge_english_answer_keeps_the_typed_spelling_first_when_nothing_matches)
{
    typing::EnglishAnswerRules rules;
    std::string key;
    std::string fixed;
    rules.fix_positions = [&](const std::string &asked, std::vector<WordItem> &candidates) {
        key = asked;
        fixed = Listed(candidates);
    };
    const auto corrected = typing::EnglishAnswerList({Word("test", CandidateSource::Generated)}, "Tset", false, rules);
    REQUIRE_EQ(key, std::string("english:tset"));
    REQUIRE_EQ(fixed, std::string("test "));
    REQUIRE_EQ(Listed(corrected), std::string("Tset test "));
    WordItem correction = Word("test", CandidateSource::Generated);
    correction.corrected_from = "tset";
    const auto recased = typing::EnglishAnswerList({correction}, "Tset", false, rules);
    REQUIRE_EQ(recased.back().output_text, std::string("Test"));
    const auto matched =
        typing::EnglishAnswerList({Word("test", CandidateSource::EnglishDictionary)}, "Tes", false, rules);
    REQUIRE_EQ(Listed(matched), std::string("test "));
    REQUIRE_EQ(matched.front().output_text, std::string("Test"));
    const auto y_mode = typing::EnglishAnswerList(
        {Word("tes", CandidateSource::EnglishDictionary), Word("test", CandidateSource::EnglishDictionary)}, "Tes",
        true, rules);
    REQUIRE_EQ(Listed(y_mode), std::string("Tes test "));
}

TEST_CASE(candidate_merge_mixed_results_follow_the_switches_and_say_whether_the_page_changed)
{
    typing::MixedRules rules;
    rules.placement = [](const std::vector<WordItem> &) { return FanyImeIpc::EnglishPlacement{}; };
    std::vector<WordItem> items{Word("a"), Word("face", CandidateSource::Emoji)};
    MixedCandidates::Result result;
    result.emoji = {Word("a", CandidateSource::Emoji)};
    typing::MixedSwitches switches;
    switches.kaomoji = true;
    REQUIRE(!typing::MergeMixedCandidates(items, result, switches, rules));
    REQUIRE_EQ(Listed(items), std::string("a face "));
    switches.emoji = true;
    REQUIRE(typing::MergeMixedCandidates(items, result, switches, rules));
    REQUIRE_EQ(Listed(items), std::string("a "));

    WordItem menu = Word("date-menu", CandidateSource::DateTime);
    menu.pinyin = "menu:rq";
    for (const bool menu_enabled : {false, true})
    {
        std::vector<WordItem> page{Word("a")};
        MixedCandidates::Result dates;
        dates.date_time = {Word("today", CandidateSource::DateTime), menu};
        typing::MixedSwitches date_switches;
        date_switches.date_time = true;
        date_switches.date_time_menu = menu_enabled;
        REQUIRE(typing::MergeMixedCandidates(page, dates, date_switches, rules));
        REQUIRE_EQ(page.size(), menu_enabled ? std::size_t{3} : std::size_t{2});
    }
}
