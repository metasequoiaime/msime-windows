#include "tests/includes/test_framework.h"
#include "src/ai/ai_candidate_position.h"
#include "src/ipc/candidate_expansion_policy.h"
#include "src/ipc/candidate_selection_policy.h"
#include "src/ipc/queried_candidate_arrangement_policy.h"
#include "src/ipc/traditional_variant_expansion_policy.h"

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace
{
using AiAssistant::CandidatePosition;

constexpr size_t kPageSize = 6;

WordItem Ai()
{
    return WordItem("work", "AI", 0, CandidateSource::AiSuggestion);
}

WordItem Cloud()
{
    return WordItem("work", "云", 0, CandidateSource::CloudSuggestion);
}

WordItem Emoji()
{
    return WordItem("work", "\xF0\x9F\x98\x80", 0, CandidateSource::Emoji);
}

WordItem English(const std::string &word)
{
    return WordItem(word, word, 0, CandidateSource::EnglishDictionary);
}

WordItem SpellingVariant(const std::string &word, int weight)
{
    WordItem item("work", word, weight);
    item.variant_rank = 1;
    return item;
}

std::vector<WordItem> ChineseItems(int count)
{
    std::vector<WordItem> items;
    for (int index = 0; index < count; ++index)
        items.emplace_back("work", "中文" + std::to_string(index), 100 - index);
    return items;
}

std::vector<std::string> ChineseWords(int from, int to)
{
    std::vector<std::string> words;
    for (int index = from; index < to; ++index)
        words.push_back("中文" + std::to_string(index));
    return words;
}

std::vector<std::string> Concat(std::initializer_list<std::vector<std::string>> parts)
{
    std::vector<std::string> words;
    for (const auto &part : parts)
        words.insert(words.end(), part.begin(), part.end());
    return words;
}

std::vector<std::string> Words(const std::vector<WordItem> &items)
{
    std::vector<std::string> words;
    for (const auto &item : items)
        words.push_back(item.word);
    return words;
}

std::string Joined(const std::vector<std::string> &words)
{
    std::string text;
    for (const auto &word : words)
        text += (text.empty() ? "" : " | ") + word;
    return text;
}

void RequireWords(const std::vector<WordItem> &items, const std::vector<std::string> &expected)
{
    const auto actual = Words(items);
    if (actual != expected)
        throw std::runtime_error("expected [" + Joined(expected) + "] but got [" + Joined(actual) + "]");
}

std::vector<WordItem> Normalized(std::vector<WordItem> items, const FanyImeIpc::EnglishPlacement &placement)
{
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, placement);
    return items;
}

void RequireNormalizesTo(const std::vector<WordItem> &items, const FanyImeIpc::EnglishPlacement &placement,
                         const std::vector<std::string> &expected)
{
    const auto once = Normalized(items, placement);
    RequireWords(once, expected);
    RequireWords(Normalized(once, placement), expected);
}

FanyImeIpc::EnglishPlacement Placement(CandidatePosition position, size_t page_size = kPageSize)
{
    FanyImeIpc::EnglishPlacement placement;
    placement.page_size = page_size;
    placement.ai_position = position;
    return placement;
}

FanyImeIpc::EnglishPlacement CompletionPlacement(CandidatePosition position)
{
    auto placement = Placement(position);
    placement.input = "wor";
    placement.require_exact = true;
    return placement;
}

FanyImeIpc::EnglishPlacement ExactPlacement(CandidatePosition position)
{
    auto placement = Placement(position);
    placement.input = "work";
    placement.require_exact = true;
    return placement;
}

size_t IndexOfAi(const std::vector<WordItem> &items)
{
    for (size_t index = 0; index < items.size(); ++index)
    {
        if (items[index].source == CandidateSource::AiSuggestion)
            return index;
    }
    throw std::runtime_error("no AI candidate in the list");
}

size_t IndexOfWord(const std::vector<WordItem> &items, const std::string &word)
{
    for (size_t index = 0; index < items.size(); ++index)
    {
        if (items[index].word == word)
            return index;
    }
    throw std::runtime_error("no candidate " + word);
}

struct Scenario
{
    bool cloud;
    bool exact_english;
    bool completion_english;
    bool emoji;
};

std::vector<WordItem> ChineseWithCloud(bool cloud)
{
    auto items = ChineseItems(12);
    if (cloud)
        items.insert(items.begin() + 1, Cloud());
    return items;
}

std::vector<WordItem> EngineCandidates(bool cloud)
{
    auto items = ChineseWithCloud(cloud);
    items.insert(items.begin() + 2, Ai());
    return items;
}

std::vector<WordItem> MixedRows(const Scenario &scenario)
{
    std::vector<WordItem> rows;
    if (scenario.exact_english)
        rows.push_back(English("work"));
    if (scenario.completion_english)
        rows.push_back(English("works"));
    if (scenario.emoji)
        rows.push_back(Emoji());
    return rows;
}

std::vector<WordItem> Append(std::vector<WordItem> items, const std::vector<WordItem> &extra)
{
    items.insert(items.end(), extra.begin(), extra.end());
    return items;
}

FanyImeIpc::EnglishPlacement ScenarioPlacement(const Scenario &scenario, CandidatePosition position)
{
    if (scenario.exact_english)
        return ExactPlacement(position);
    if (scenario.completion_english)
        return CompletionPlacement(position);
    return Placement(position);
}

std::vector<std::pair<std::string, std::vector<WordItem>>> ArrivalPaths(const Scenario &scenario,
                                                                        const FanyImeIpc::EnglishPlacement &placement)
{
    const auto rows = MixedRows(scenario);
    std::vector<std::pair<std::string, std::vector<WordItem>>> paths;
    paths.emplace_back("engine order with mixed rows",
                       Normalized(Append(EngineCandidates(scenario.cloud), rows), placement));

    auto first_arrival = Normalized(Append(ChineseWithCloud(scenario.cloud), rows), placement);
    first_arrival.insert(
        first_arrival.begin() + static_cast<std::ptrdiff_t>((std::min)(size_t{2}, first_arrival.size())), Ai());
    paths.emplace_back("first arrival of the AI candidate", Normalized(first_arrival, placement));

    auto requery = FanyImeIpc::ArrangeQueriedCandidatesForPage(
        EngineCandidates(scenario.cloud), false, [](std::vector<WordItem> items) { return items; }, placement, false,
        [](std::vector<WordItem> items) { return items; });
    if (!rows.empty())
        requery = Normalized(Append(std::move(requery), rows), placement);
    paths.emplace_back("requery of the engine order", requery);

    if (scenario.cloud)
    {
        auto ai_first = ChineseItems(12);
        ai_first.insert(ai_first.begin() + 2, Ai());
        auto cloud_late = Normalized(Append(std::move(ai_first), rows), placement);
        cloud_late.insert(cloud_late.begin() + 1, Cloud());
        paths.emplace_back("cloud candidate arriving after the AI candidate", Normalized(cloud_late, placement));
    }

    Global::CandidateUiState ui;
    ui.page_size = kPageSize;
    ui.set_items(paths.front().second);
    FanyImeIpc::SetExpandedCandidatesKeepingPagePosition(ui, EngineCandidates(scenario.cloud), placement);
    paths.emplace_back("expansion of the page", ui.items);
    return paths;
}

void RequireEveryArrivalPathBuildsTheSameList(const Scenario &scenario, CandidatePosition position, size_t expected_ai)
{
    REQUIRE_EQ(IndexOfAi(EngineCandidates(scenario.cloud)), size_t{2});
    const auto paths = ArrivalPaths(scenario, ScenarioPlacement(scenario, position));
    const auto &reference = paths.front().second;
    REQUIRE_EQ(IndexOfAi(reference), expected_ai);
    for (const auto &[name, items] : paths)
    {
        if (Words(items) != Words(reference))
            throw std::runtime_error(name + ": [" + Joined(Words(items)) + "] differs from [" +
                                     Joined(Words(reference)) + "]");
    }
}

struct Combo
{
    bool cloud;
    bool exact;
    bool completion;
    bool emoji;
    bool group;
    bool fixed;
    bool quick;
};

std::vector<Combo> AllCombos()
{
    return {
        {false, false, false, false, false, false, false}, {true, false, false, false, false, false, false},
        {false, true, false, false, false, false, false},  {false, false, true, false, false, false, false},
        {false, false, false, true, false, false, false},  {false, false, false, false, true, false, false},
        {false, false, false, false, false, true, false},  {false, false, false, false, false, false, true},
        {true, true, false, true, false, false, false},    {false, false, true, true, false, false, false},
        {false, false, false, true, true, false, false},   {false, false, false, true, false, true, false},
        {false, false, false, true, false, false, true},   {true, false, true, true, false, false, false},
        {false, true, false, true, true, false, false},    {false, false, true, true, false, true, false},
    };
}

std::vector<WordItem> ComboItems(const Combo &combo)
{
    std::vector<WordItem> items;
    for (int index = 0; index < 12; ++index)
    {
        items.emplace_back("work", "中文" + std::to_string(index), 100 - index);
        if (index == 0 && combo.quick)
        {
            items.emplace_back("work", "短语A", 0, CandidateSource::QuickPhrase);
            items.emplace_back("work", "短语B", 0, CandidateSource::QuickPhrase);
        }
        if (index == 2 && combo.group)
            items.push_back(SpellingVariant("中文2繁", 98));
    }
    if (combo.cloud)
        items.push_back(Cloud());
    if (combo.exact)
        items.push_back(English("work"));
    if (combo.completion)
        items.push_back(English("works"));
    if (combo.fixed)
    {
        auto fixed = English("fixedword");
        fixed.fixed_position = 3;
        items.push_back(fixed);
    }
    if (combo.emoji)
        items.push_back(Emoji());
    items.insert(items.begin() + 2, Ai());
    return items;
}

FanyImeIpc::EnglishPlacement ComboPlacement(const Combo &combo, CandidatePosition position, size_t page_size)
{
    FanyImeIpc::EnglishPlacement placement = combo.exact                         ? ExactPlacement(position)
                                             : (combo.completion || combo.fixed) ? CompletionPlacement(position)
                                                                                 : Placement(position);
    placement.page_size = page_size;
    return placement;
}

void Require(bool condition, const std::string &what, const std::vector<WordItem> &list, size_t page_size)
{
    if (!condition)
        throw std::runtime_error(what + " (page " + std::to_string(page_size) + "): [" + Joined(Words(list)) + "]");
}

bool EmojiIsPinned(const Combo &combo, size_t page_size)
{
    return combo.emoji && !combo.group && !(combo.fixed && page_size == 3);
}

void RequireSharedInvariants(const Combo &combo, const std::vector<WordItem> &list, size_t page_size,
                             const std::string &first_word)
{
    Require(list[0].word == first_word, "first candidate must stay first", list, page_size);
    if (EmojiIsPinned(combo, page_size))
        Require(list[page_size - 1].source == CandidateSource::Emoji, "first-page emoji must stay at the page end",
                list, page_size);
    if (combo.group)
        Require(IndexOfWord(list, "中文2繁") == IndexOfWord(list, "中文2") + 1, "spelling group must stay whole", list,
                page_size);
    if (combo.quick && !combo.emoji)
        Require(IndexOfWord(list, "短语B") == IndexOfWord(list, "短语A") + 1, "quick phrase group must stay whole",
                list, page_size);
    if (combo.fixed)
        Require(list[2].word == "fixedword", "fixed English must stay at its fixed index", list, page_size);
}

void RequirePageEndInvariants(const Combo &combo, size_t page_size)
{
    const auto placement = ComboPlacement(combo, CandidatePosition::PageEnd, page_size);
    auto items = ComboItems(combo);
    const auto list = Normalized(items, placement);
    RequireWords(Normalized(list, placement), Words(list));
    items.erase(items.begin() + 2);
    const auto without = Normalized(items, placement);
    RequireSharedInvariants(combo, list, page_size, without[0].word);
    if (combo.cloud)
        Require(IndexOfWord(list, "云") == IndexOfWord(without, "云"), "AI must not move the cloud candidate", list,
                page_size);

    const size_t ai = IndexOfWord(list, "AI");
    const size_t protected_count = 1 + (combo.cloud ? 1 : 0) + (combo.exact ? 1 : 0);
    Require(ai >= protected_count, "AI must not move in front of the protected prefix", list, page_size);
    if (combo.exact && !(EmojiIsPinned(combo, page_size) && protected_count - 1 >= page_size - 1))
        Require(IndexOfWord(list, "work") == protected_count - 1, "exact English must follow the first Chinese", list,
                page_size);
    if (EmojiIsPinned(combo, page_size) && ai < page_size)
        Require(ai < page_size - 1, "AI must sit before the first-page emoji", list, page_size);

    const size_t stop = page_size - (combo.emoji ? 1 : 0);
    if (!combo.group && !combo.quick && !combo.fixed && !combo.completion && protected_count < stop)
        Require(ai < page_size, "AI must stay on the first page when a cell is free", list, page_size);

    const size_t room = protected_count + (combo.completion ? 1 : 0) + 1 + (combo.emoji ? 1 : 0);
    if (combo.completion && !combo.group && !combo.quick && !combo.fixed && room <= page_size)
    {
        Require(IndexOfWord(list, "works") == page_size - 1 - (combo.emoji ? 1 : 0),
                "completion keeps its slot without AI", list, page_size);
        Require(ai + 1 == IndexOfWord(list, "works"), "AI must take the cell right before the completion", list,
                page_size);
    }
}

void RequireSecondInvariants(const Combo &combo, size_t page_size)
{
    const auto placement = ComboPlacement(combo, CandidatePosition::Second, page_size);
    const auto list = Normalized(ComboItems(combo), placement);
    RequireWords(Normalized(list, placement), Words(list));
    if (!(combo.fixed && combo.completion && page_size == 3))
        RequireSharedInvariants(combo, list, page_size, "中文0");
    if (combo.cloud && page_size >= 4)
        Require(IndexOfWord(list, "云") < page_size, "cloud candidate must stay on the first page", list, page_size);
}
constexpr unsigned kSampleSeed = 1195;
constexpr int kSampleCount = 1200;

struct Sample
{
    size_t page_size;
    FanyImeIpc::EnglishPlacement placement;
    std::vector<WordItem> with_ai;
    std::vector<WordItem> without_ai;
};

WordItem Quick(const std::string &word)
{
    return WordItem("work", word, 0, CandidateSource::QuickPhrase);
}

WordItem Latin(const std::string &word, int variant_rank = 0)
{
    WordItem item("work", word, 50);
    item.latin_word = true;
    item.variant_rank = variant_rank;
    return item;
}

WordItem Symbol(const std::string &word)
{
    return WordItem("work", word, 0, CandidateSource::Symbol);
}

WordItem DateLine()
{
    return WordItem("", "日期", 0, CandidateSource::DateTime);
}

WordItem DateMenu()
{
    return WordItem("menu:rq", "\xF0\x9F\x93\x85", 0, CandidateSource::DateTime);
}

std::string BaseWord(const WordItem &item)
{
    return item.variant_rank == 0 ? item.word : item.word.substr(0, item.word.find("繁"));
}

bool IsProtected(const WordItem &item)
{
    return item.word == "中文0" || item.source == CandidateSource::CloudSuggestion ||
           item.source == CandidateSource::DateTime ||
           (item.source == CandidateSource::EnglishDictionary && item.pinyin == "work");
}

bool StaysAtItsIndexWithAi(const std::vector<WordItem> &without, size_t index, size_t page_size)
{
    const WordItem &item = without[index];
    const bool on_first_page = index < page_size;
    return item.word == "中文0" ||
           (on_first_page && (item.fixed_position > 0 || item.latin_word || item.word == "符号0" ||
                              item.source == CandidateSource::EnglishDictionary)) ||
           (item.source == CandidateSource::Emoji && index + 1 == page_size);
}

bool IsInALetterWordGroupStartingOnTheFirstPage(const std::vector<WordItem> &without, size_t index, size_t page_size)
{
    size_t head = index;
    while (head > 0 && without[head].variant_rank > 0 && without[head - 1].latin_word)
        --head;
    return without[index].latin_word && head < page_size;
}

bool FollowsItsOwnPlacementRule(const std::vector<WordItem> &without, size_t index, size_t page_size)
{
    return StaysAtItsIndexWithAi(without, index, page_size) || without[index].fixed_position > 0 ||
           IsInALetterWordGroupStartingOnTheFirstPage(without, index, page_size);
}

void InsertUnit(std::vector<WordItem> &items, const std::vector<WordItem> &unit, int position)
{
    auto at = static_cast<size_t>(position);
    while (at < items.size() && items[at].variant_rank > 0)
        ++at;
    items.insert(items.begin() + static_cast<std::ptrdiff_t>(at), unit.begin(), unit.end());
}

std::vector<Sample> GenerateSamples()
{
    std::mt19937 rng(kSampleSeed);
    const auto chance = [&rng](int percent) { return std::uniform_int_distribution<int>(0, 99)(rng) < percent; };
    const auto between = [&rng](int low, int high) { return std::uniform_int_distribution<int>(low, high)(rng); };
    std::vector<Sample> samples;
    for (int round = 0; round < kSampleCount; ++round)
    {
        Sample sample;
        sample.page_size = static_cast<size_t>(between(3, 9));
        sample.placement = Placement(CandidatePosition::PageEnd, sample.page_size);
        sample.placement.input = "work";
        sample.placement.require_exact = chance(70);
        if (chance(25))
            sample.placement.slot = static_cast<size_t>(between(0, static_cast<int>(sample.page_size) - 1));
        if (chance(25))
            sample.placement.first_page_count = static_cast<size_t>(between(2, 3));

        std::vector<WordItem> items;
        for (int index = 0, plain = between(4, 12); index < plain; ++index)
        {
            items.emplace_back("work", "中文" + std::to_string(index), 100 - index);
            if (chance(25))
                items.push_back(SpellingVariant("中文" + std::to_string(index) + "繁", 99 - index));
        }

        std::vector<std::vector<WordItem>> units;
        if (chance(25))
            units.push_back({Quick("短语A"), Quick("短语B")});
        if (chance(30))
            units.push_back(chance(30) ? std::vector<WordItem>{Latin("字母词"), Latin("字母词繁", 1)}
                                       : std::vector<WordItem>{Latin("字母词")});
        if (chance(20))
            units.push_back({Latin("T恤")});
        if (chance(35))
            units.push_back({Cloud()});
        if (chance(35))
            units.push_back({English("work")});
        else if (chance(30))
            units.push_back({English("works")});
        if (chance(25))
            units.push_back({English("worker"), English("workers")});
        if (chance(20))
        {
            auto fixed = English("fixedword");
            fixed.fixed_position = between(1, static_cast<int>(sample.page_size));
            units.push_back({fixed});
        }
        if (chance(40))
            units.push_back({Emoji(), WordItem("work", "\xF0\x9F\x98\x81", 0, CandidateSource::Emoji)});
        if (chance(20))
            units.push_back({WordItem("work", "(^_^)", 0, CandidateSource::Kaomoji)});
        if (chance(30))
            units.push_back({Symbol("符号0"), Symbol("符号1")});
        if (chance(15))
            units.push_back({DateLine()});
        if (chance(50))
            units.push_back({DateMenu()});
        for (const auto &unit : units)
            InsertUnit(items, unit, between(1, static_cast<int>(items.size())));
        sample.without_ai = items;
        InsertUnit(items, {Ai()}, between(1, static_cast<int>(items.size())));
        sample.with_ai = items;
        samples.push_back(std::move(sample));
    }
    return samples;
}

const std::vector<Sample> &Samples()
{
    static const std::vector<Sample> samples = GenerateSamples();
    return samples;
}

void CheckFirstChoiceAndPinnedCells(const Sample &sample)
{
    const auto without = Normalized(sample.without_ai, sample.placement);
    const auto list = Normalized(sample.with_ai, sample.placement);
    for (size_t index = 0; index < without.size(); ++index)
    {
        const WordItem &item = without[index];
        const bool pinned = StaysAtItsIndexWithAi(without, index, sample.page_size);
        Require(!pinned || list[index].word == item.word, item.word + " must stay at index " + std::to_string(index),
                list, sample.page_size);
    }
}

void CheckProtectedPrefixStaysInFront(const Sample &sample)
{
    const auto list = Normalized(sample.with_ai, sample.placement);
    const size_t ai = IndexOfAi(list);
    for (const WordItem &item : list)
        Require(!IsProtected(item) || IndexOfWord(list, item.word) < ai, "AI sits in front of " + item.word, list,
                sample.page_size);
}

void CheckRemovingPinnedCellsAndAiKeepsTheOrderOfTheOtherRows(const Sample &sample)
{
    const auto without = Normalized(sample.without_ai, sample.placement);
    const auto list = Normalized(sample.with_ai, sample.placement);
    std::vector<std::string> pinned;
    for (size_t index = 0; index < without.size(); ++index)
    {
        if (FollowsItsOwnPlacementRule(without, index, sample.page_size))
            pinned.push_back(without[index].word);
    }
    const auto others = [&pinned](const std::vector<WordItem> &items) {
        std::vector<std::string> words;
        for (const WordItem &item : items)
        {
            const bool skipped = item.source == CandidateSource::AiSuggestion ||
                                 std::find(pinned.begin(), pinned.end(), item.word) != pinned.end();
            if (!skipped)
                words.push_back(item.word);
        }
        return words;
    };
    const auto expected = others(without);
    const auto actual = others(list);
    if (actual != expected)
        throw std::runtime_error("AI changes the order of the other rows: [" + Joined(actual) + "] but without AI [" +
                                 Joined(expected) + "]");
}

void CheckLettersAndFirstSymbolStayOnTheFirstPage(const Sample &sample)
{
    const auto without = Normalized(sample.without_ai, sample.placement);
    const auto list = Normalized(sample.with_ai, sample.placement);
    for (size_t index = 0; index < without.size() && index < sample.page_size; ++index)
    {
        const WordItem &item = without[index];
        if (item.latin_word || item.word == "符号0")
            Require(IndexOfWord(list, item.word) < sample.page_size, item.word + " was pushed off the first page", list,
                    sample.page_size);
    }
}

void CheckSpellingAndQuickGroupsStayWhole(const Sample &sample)
{
    const auto without = Normalized(sample.without_ai, sample.placement);
    const auto list = Normalized(sample.with_ai, sample.placement);
    for (size_t index = 1; index < list.size(); ++index)
    {
        const WordItem &before = list[index - 1];
        const WordItem &item = list[index];
        if (item.variant_rank > 0)
            Require(BaseWord(before) == BaseWord(item), "spelling group " + item.word + " is split", list,
                    sample.page_size);
        if (item.word == "短语B" && IndexOfWord(without, "短语B") == IndexOfWord(without, "短语A") + 1)
            Require(before.word == "短语A", "AI splits the quick phrase group", list, sample.page_size);
    }
}

void CheckAiAheadOfTheTailRowsOnAShortList(const Sample &sample)
{
    const auto without = Normalized(sample.without_ai, sample.placement);
    if (without.size() >= sample.page_size)
        return;
    size_t tail_from = 0;
    for (size_t index = 0; index < without.size(); ++index)
    {
        if (without[index].source == CandidateSource::Database || IsProtected(without[index]))
            tail_from = index + 1;
    }
    const auto list = Normalized(sample.with_ai, sample.placement);
    const size_t ai = IndexOfAi(list);
    for (size_t index = tail_from; index < without.size(); ++index)
    {
        const WordItem &item = without[index];
        const bool tail_row =
            item.source == CandidateSource::Emoji || item.source == CandidateSource::Kaomoji || item.word == "符号1";
        Require(!tail_row || ai < IndexOfWord(list, item.word), "AI must sit before " + item.word, list,
                sample.page_size);
    }
}

void CheckNormalizingTheResultAgainKeepsAiAndAnchorsInPlace(const Sample &sample)
{
    const auto without = Normalized(sample.without_ai, sample.placement);
    const auto without_again = Normalized(without, sample.placement);
    const auto once = Normalized(sample.with_ai, sample.placement);
    const auto twice = Normalized(once, sample.placement);
    const bool without_ai_is_stable = Words(without_again) == Words(without);
    Require(!without_ai_is_stable || IndexOfAi(twice) == IndexOfAi(once), "normalizing again moves AI", twice,
            sample.page_size);
    for (size_t index = 0; index < without.size(); ++index)
    {
        const bool moves_without_ai = without_again[index].word != without[index].word;
        if (StaysAtItsIndexWithAi(without, index, sample.page_size) && !moves_without_ai)
            Require(twice[index].word == once[index].word,
                    "normalizing again moves " + once[index].word + " at index " + std::to_string(index), twice,
                    sample.page_size);
    }
}
} // namespace

TEST_CASE(AiPageEndTakesTheLastSlotOfTheFirstPageWhenNothingElseIsThere)
{
    auto items = ChineseItems(12);
    items.insert(items.begin() + 2, Ai());
    RequireNormalizesTo(items, Placement(CandidatePosition::PageEnd),
                        Concat({ChineseWords(0, 5), {"AI"}, ChineseWords(5, 12)}));
}

TEST_CASE(AiPageEndSitsBeforeTheFirstPageEmoji)
{
    auto items = ChineseItems(12);
    items.insert(items.begin() + 2, Ai());
    items.push_back(Emoji());
    RequireNormalizesTo(items, Placement(CandidatePosition::PageEnd),
                        Concat({ChineseWords(0, 4), {"AI", "\xF0\x9F\x98\x80"}, ChineseWords(4, 12)}));
}

TEST_CASE(AiPageEndSitsBeforeACompletionThatKeepsItsSlot)
{
    auto items = ChineseItems(12);
    items.insert(items.begin() + 2, Ai());
    items.push_back(English("works"));
    RequireNormalizesTo(items, CompletionPlacement(CandidatePosition::PageEnd),
                        Concat({ChineseWords(0, 4), {"AI", "works"}, ChineseWords(4, 12)}));
}

TEST_CASE(AiPageEndDoesNotSplitASpellingGroupAtThePageEnd)
{
    auto items = ChineseItems(4);
    items.emplace_back("work", "中文4", 96);
    items.push_back(SpellingVariant("中文4繁", 96));
    for (int index = 5; index < 8; ++index)
        items.emplace_back("work", "中文" + std::to_string(index), 100 - index);
    items.insert(items.begin() + 2, Ai());
    RequireNormalizesTo(items, Placement(CandidatePosition::PageEnd),
                        Concat({ChineseWords(0, 4), {"AI", "中文4", "中文4繁"}, ChineseWords(5, 8)}));
}

TEST_CASE(AiPageEndMovesOneCellForwardWhenAFixedEnglishPinsThePageEnd)
{
    auto items = ChineseItems(12);
    items.insert(items.begin() + 2, Ai());
    auto fixed = English("work");
    fixed.fixed_position = 6;
    items.push_back(fixed);
    RequireNormalizesTo(items, Placement(CandidatePosition::PageEnd),
                        Concat({ChineseWords(0, 4), {"AI", "work"}, ChineseWords(4, 12)}));
}

TEST_CASE(ArrivalPathsBuildTheSameWholeListWithPageEnd)
{
    RequireEveryArrivalPathBuildsTheSameList({false, false, false, false}, CandidatePosition::PageEnd, 5);
    RequireEveryArrivalPathBuildsTheSameList({true, false, false, false}, CandidatePosition::PageEnd, 5);
    RequireEveryArrivalPathBuildsTheSameList({false, true, false, true}, CandidatePosition::PageEnd, 4);
    RequireEveryArrivalPathBuildsTheSameList({true, false, true, true}, CandidatePosition::PageEnd, 3);
}

TEST_CASE(ArrivalPathsBuildTheSameWholeListWithSecond)
{
    RequireEveryArrivalPathBuildsTheSameList({false, false, false, false}, CandidatePosition::Second, 1);
    RequireEveryArrivalPathBuildsTheSameList({true, false, false, false}, CandidatePosition::Second, 2);
    RequireEveryArrivalPathBuildsTheSameList({false, true, false, true}, CandidatePosition::Second, 2);
    RequireEveryArrivalPathBuildsTheSameList({true, false, true, true}, CandidatePosition::Second, 2);
}

TEST_CASE(PageEndKeepsTheFirstPageInvariantsForEverySmallPageAndCombination)
{
    for (const Combo &combo : AllCombos())
    {
        for (size_t page_size = 3; page_size <= 9; ++page_size)
            RequirePageEndInvariants(combo, page_size);
    }
}

TEST_CASE(SecondKeepsTheFirstPageInvariantsForEverySmallPageAndCombination)
{
    for (const Combo &combo : AllCombos())
    {
        for (size_t page_size = 3; page_size <= 9; ++page_size)
            RequireSecondInvariants(combo, page_size);
    }
}

TEST_CASE(PageEndKeepsAQuickPhraseGroupAdjacentEvenAcrossThePageEnd)
{
    auto items = ChineseItems(4);
    items.emplace_back("work", "短语A", 0, CandidateSource::QuickPhrase);
    items.emplace_back("work", "短语B", 0, CandidateSource::QuickPhrase);
    for (int index = 4; index < 12; ++index)
        items.emplace_back("work", "中文" + std::to_string(index), 100 - index);
    items.insert(items.begin() + 2, Ai());
    RequireNormalizesTo(items, Placement(CandidatePosition::PageEnd),
                        Concat({ChineseWords(0, 4), {"AI", "短语A", "短语B"}, ChineseWords(4, 12)}));
}

FanyImeIpc::RespelledCandidateList RespelledWithChineseOneVariant(const FanyImeIpc::EnglishPlacement &placement,
                                                                  const std::vector<WordItem> &list,
                                                                  size_t highlighted_index)
{
    const auto variant_expansion = [](std::vector<WordItem> expanded) {
        const auto head =
            std::find_if(expanded.begin(), expanded.end(), [](const WordItem &item) { return item.word == "中文1"; });
        expanded.insert(head + 1, SpellingVariant("中文1繁", 99));
        return expanded;
    };
    return FanyImeIpc::RespellCandidateList(
        list, highlighted_index, static_cast<int>(kPageSize), [&](std::vector<WordItem> candidates) {
            return FanyImeIpc::ExpandedWithAiPlacement(std::move(candidates), placement, variant_expansion);
        });
}

TEST_CASE(RespellPageEndExpandsThenPlacesAiByTheSameRule)
{
    auto list = ChineseItems(12);
    list.insert(list.begin() + 5, Ai());
    const auto respelled = RespelledWithChineseOneVariant(Placement(CandidatePosition::PageEnd), list, 1);
    RequireWords(respelled.items, Concat({{"中文0", "中文1", "中文1繁", "中文2", "中文3", "AI"}, ChineseWords(4, 12)}));
    REQUIRE_EQ(respelled.highlight.page_index, 0);
    REQUIRE_EQ(respelled.highlight.index_in_page, 1);
}

TEST_CASE(RespellSecondOnlyExpandsAndLeavesAiWhereItWas)
{
    auto list = ChineseItems(5);
    list.insert(list.begin() + 1, Ai());
    list.push_back(English("works"));
    const auto respelled = RespelledWithChineseOneVariant(Placement(CandidatePosition::Second), list, 2);
    RequireWords(respelled.items, Concat({{"中文0", "AI", "中文1", "中文1繁", "中文2", "中文3", "中文4", "works"}}));
    REQUIRE_EQ(respelled.highlight.page_index, 0);
    REQUIRE_EQ(respelled.highlight.index_in_page, 2);
}

TEST_CASE(PageEndRandomListsKeepTheFirstChoiceAndPinnedCells)
{
    for (const Sample &sample : Samples())
        CheckFirstChoiceAndPinnedCells(sample);
}

TEST_CASE(PageEndRandomListsPutAiBehindTheProtectedPrefix)
{
    for (const Sample &sample : Samples())
        CheckProtectedPrefixStaysInFront(sample);
}

TEST_CASE(PageEndRandomListsKeepLettersAndFirstSymbolOnTheFirstPage)
{
    for (const Sample &sample : Samples())
        CheckLettersAndFirstSymbolStayOnTheFirstPage(sample);
}

TEST_CASE(PageEndRandomListsNeverSplitASpellingOrQuickPhraseGroup)
{
    for (const Sample &sample : Samples())
        CheckSpellingAndQuickGroupsStayWhole(sample);
}

TEST_CASE(PageEndRandomListsKeepTheOrderOfTheOtherRowsWithoutAi)
{
    for (const Sample &sample : Samples())
        CheckRemovingPinnedCellsAndAiKeepsTheOrderOfTheOtherRows(sample);
}

TEST_CASE(PageEndAiGoesBehindThePinnedEmojiWhenTheProtectedPrefixFillsThePage)
{
    auto items = ChineseItems(3);
    items.insert(items.begin() + 1, Cloud());
    items.insert(items.begin() + 2, English("work"));
    items.push_back(Emoji());
    items.insert(items.begin() + 2, Ai());
    auto placement = ExactPlacement(CandidatePosition::PageEnd);
    placement.page_size = 4;
    RequireNormalizesTo(items, placement,
                        Concat({{"中文0", "云", "work", "\xF0\x9F\x98\x80"}, {"AI"}, ChineseWords(1, 3)}));
}

TEST_CASE(PageEndAiGoesBehindThePinnedEmojiWhenTheCellBeforeItIsASpellingGroup)
{
    auto items = ChineseItems(5);
    items.insert(items.begin() + 3, SpellingVariant("中文2繁", 98));
    items.push_back(Emoji());
    items.insert(items.begin() + 1, Ai());
    RequireNormalizesTo(
        items, Placement(CandidatePosition::PageEnd, 5),
        Concat({{"中文0", "中文1", "中文2", "中文2繁", "\xF0\x9F\x98\x80"}, {"AI"}, ChineseWords(3, 5)}));
}

TEST_CASE(PageEndRandomListsPlaceAiAheadOfTheTailRowsOnAShortList)
{
    for (const Sample &sample : Samples())
        CheckAiAheadOfTheTailRowsOnAShortList(sample);
}

TEST_CASE(PageEndRandomListsKeepAiAndAnchorsWhenNormalizedAgain)
{
    for (const Sample &sample : Samples())
        CheckNormalizingTheResultAgainKeepsAiAndAnchorsInPlace(sample);
}
