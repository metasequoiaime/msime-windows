#include "typing/candidate_merge.h"

#include "engine/local_modes/date_time_query.h"
#include "english/english_candidate_text_policy.h"
#include "ipc/original_input_candidate_policy.h"
#include "ipc/traditional_variant_expansion_policy.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <utility>

namespace typing
{
namespace
{
void RemoveSource(std::vector<WordItem> &items, CandidateSource source)
{
    items.erase(
        std::remove_if(items.begin(), items.end(), [source](const WordItem &item) { return item.source == source; }),
        items.end());
}

bool SameWordIgnoringAsciiCase(const std::string &a, const std::string &b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char left, char right) {
        return std::tolower(static_cast<unsigned char>(left)) == std::tolower(static_cast<unsigned char>(right));
    });
}

// 去掉列表里同来源的旧候选和与已有候选同文本的新候选，返回剩下的新候选。
std::vector<WordItem> ReplaceSourceAndDeduplicate(std::vector<WordItem> &items, CandidateSource source,
                                                  std::vector<WordItem> candidates)
{
    RemoveSource(items, source);
    std::vector<WordItem> unique_candidates;
    for (auto &candidate : candidates)
    {
        const bool duplicate = std::any_of(items.begin(), items.end(),
                                           [&](const WordItem &item) { return item.word == candidate.word; }) ||
                               std::any_of(unique_candidates.begin(), unique_candidates.end(),
                                           [&](const WordItem &item) { return item.word == candidate.word; });
        if (!duplicate)
            unique_candidates.push_back(std::move(candidate));
    }
    return unique_candidates;
}

// Merge query results; NormalizeMixedCandidateOrder determines their final positions.
bool AppendSource(std::vector<WordItem> &items, CandidateSource source, std::vector<WordItem> candidates)
{
    auto added = ReplaceSourceAndDeduplicate(items, source, std::move(candidates));
    const bool any = !added.empty();
    items.insert(items.end(), std::make_move_iterator(added.begin()), std::make_move_iterator(added.end()));
    return any;
}

// 首个插到第二位（最终位置由 NormalizeMixedCandidateOrder 按来源统一摆），其余追加到末尾。
bool MergeDateTime(std::vector<WordItem> &items, std::vector<WordItem> candidates, bool menu)
{
    // 「📅日期」入口有自己的开关。
    if (!menu)
        candidates.erase(
            std::remove_if(candidates.begin(), candidates.end(),
                           [](const WordItem &item) { return metasequoia::local_modes::is_date_time_menu_item(item); }),
            candidates.end());
    auto added = ReplaceSourceAndDeduplicate(items, CandidateSource::DateTime, std::move(candidates));
    if (added.empty())
        return false;
    items.insert(items.begin() + static_cast<std::ptrdiff_t>((std::min)(std::size_t{1}, items.size())),
                 std::move(added.front()));
    items.insert(items.end(), std::make_move_iterator(added.begin() + 1), std::make_move_iterator(added.end()));
    return true;
}

bool MergeEnglish(std::vector<WordItem> &items, std::vector<WordItem> candidates, const MixedRules &rules)
{
    auto english = ReplaceSourceAndDeduplicate(items, CandidateSource::EnglishDictionary, std::move(candidates));
    if (english.empty())
        return false;
    rules.fix_english_positions(english);
    FanyImeIpc::MergeEnglishIntoMixedList(items, std::move(english), rules.fix_listed_positions,
                                          rules.expand_spellings);
    return true;
}
} // namespace

bool MergeOnlineCandidate(std::vector<WordItem> &items, const OnlineCandidate &candidate, OnlineSlot slot,
                          const FanyImeIpc::CandidateSpellingSettings &spelling, const OnlineRules &rules)
{
    // 同一底词或同一种写法已经显示（词库、上一条云或 AI 候选）：不动页面，也不让引擎再缓存一次；
    // 缓存命中后再次应用时才不会把翻页打乱。
    if (!FanyImeIpc::ShouldInsertAsyncCandidate(items, candidate.pinyin, candidate.word, candidate.source, spelling))
        return false;
    std::optional<WordItem> accepted = rules.accept();
    if (!accepted)
        return false;
    RemoveSource(items, candidate.source);
    items.insert(items.begin() + static_cast<std::ptrdiff_t>((std::min)(slot.index, items.size())),
                 FanyImeIpc::WithFirstTraditionalSpellingOf(std::move(*accepted), spelling));
    FanyImeIpc::NormalizeMixedCandidateOrder(items, slot.local_prefix_slots, rules.placement(items));
    return true;
}

std::vector<WordItem> EnglishAnswerList(std::vector<WordItem> candidates, const std::string &input, bool y_mode,
                                        const EnglishAnswerRules &rules)
{
    std::string context_input = input;
    std::transform(context_input.begin(), context_input.end(), context_input.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    rules.fix_positions("english:" + context_input, candidates);
    if (y_mode)
    {
        candidates.erase(
            std::remove_if(candidates.begin(), candidates.end(),
                           [&](const WordItem &item) { return SameWordIgnoringAsciiCase(item.word, input); }),
            candidates.end());
        candidates.insert(candidates.begin(), WordItem("", input, 0, CandidateSource::Generated));
    }
    else if (!input.empty() && std::none_of(candidates.begin(), candidates.end(), [](const WordItem &item) {
                 return item.source == CandidateSource::EnglishDictionary || item.english_phrase;
             }))
    {
        // A raw fallback is selectable, but it is not an english.db row
        // and therefore must not participate in dictionary mutations.
        // 前缀查不到词时后台给的是纠错候选：原文仍排第一，空格上屏的是用户敲的字，改正要自己选。
        candidates.insert(candidates.begin(), WordItem("", input, 0, CandidateSource::Generated));
    }
    // 显示与上屏跟着用户敲的大小写走（Tes → Test、NA → NASA）。word 仍是词库写法，调频、删词、
    // 固定排位都按它找行；原文那一行本来就是用户敲的字，不用改。
    for (auto &candidate : candidates)
    {
        if (candidate.source == CandidateSource::Generated && candidate.corrected_from.empty() &&
            !candidate.english_phrase)
            continue;
        std::string cased = EnglishIme::WithTypedCase(input, candidate.word);
        if (cased != candidate.word)
            candidate.output_text = std::move(cased);
    }
    return candidates;
}

bool MergeMixedCandidates(std::vector<WordItem> &items, MixedCandidates::Result result, const MixedSwitches &switches,
                          const MixedRules &rules)
{
    const std::size_t size_before = items.size();
    bool changed = false;
    if (switches.date_time)
        changed = MergeDateTime(items, std::move(result.date_time), switches.date_time_menu) || changed;
    if (switches.english)
        changed = MergeEnglish(items, std::move(result.english), rules) || changed;
    if (switches.emoji)
        changed = AppendSource(items, CandidateSource::Emoji, std::move(result.emoji)) || changed;
    if (switches.kaomoji)
        changed = AppendSource(items, CandidateSource::Kaomoji, std::move(result.kaomoji)) || changed;
    if (switches.symbol)
        changed = AppendSource(items, CandidateSource::Symbol, std::move(result.symbol)) || changed;
    // 全被去重掉、列表也没少东西时，屏幕上的那页就是对的，不必重画。
    if (!changed && items.size() == size_before)
        return false;
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, rules.placement(items));
    return true;
}
} // namespace typing
