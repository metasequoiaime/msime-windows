#pragma once

#include "conversion/traditional_spelling_index.h"
#include "engine/core/candidate_traits.h"
#include "engine/core/word_item.h"
#include "ipc/candidate_text_policy.h"
#include "ipc/traditional_region_policy.h"
#include "ipc/traditional_variant_choice_policy.h"
#include "ipc/traditional_variant_order_policy.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace FanyImeIpc
{
/** 繁体模式下一个候选在列表里怎样体现它的繁体写法。 */
enum class VariantExpansion
{
    // 每种写法一项，紧挨着放在原位置。
    AllSpellings,
    // 只出一项，写法取排序后的第一种。
    FirstSpelling,
    // 原样保留，不填写法。
    Unchanged,
};

inline VariantExpansion VariantExpansionFor(const WordItem &item)
{
    if (item.scheme == SchemeType::JapaneseRomaji || item.scheme == SchemeType::Zhuyin || item.original_input)
        return VariantExpansion::Unchanged;
    if (is_dictionary_row_source(item.source))
        return VariantExpansion::AllSpellings;
    if (is_guessed_sentence_source(item.source) || is_online_suggestion_source(item.source))
        return VariantExpansion::FirstSpelling;
    return VariantExpansion::Unchanged;
}

namespace traditional_variant_detail
{
// 每种写法归哪个底词，依次判：
// 1. 单字写法被两个以上简体写法的单字底词展开、它的首选底词也在其中时，归首选底词；
// 2. 有底词就等于这种写法、且这个底词是简体写法时，归它；
// 3. 归第一个列出这种写法的底词。
inline std::unordered_map<std::string, std::string> SpellingOwners(
    const std::vector<WordItem> &items, const std::vector<std::vector<std::string>> &listed,
    const ChineseConverter::TraditionalSpellingIndex &index)
{
    std::unordered_map<std::string, std::string> owners;
    // 每种单字写法由哪些简体写法的单字底词展开，同一底词只记一次。
    std::unordered_map<std::string, std::vector<std::string>> simplified_character_listers;
    for (size_t position = 0; position < items.size(); ++position)
    {
        const std::string &word = items[position].word;
        const bool simplified = index.IsSimplifiedSpelling(word);
        const bool simplified_character = simplified && ChineseConverter::IsSingleUtf8CodePoint(word);
        for (const auto &spelling : listed[position])
        {
            const auto owner = owners.emplace(spelling, word);
            if (!owner.second && word == spelling && simplified)
                owner.first->second = word;
            if (!simplified_character || !ChineseConverter::IsSingleUtf8CodePoint(spelling))
                continue;
            auto &listers = simplified_character_listers[spelling];
            if (std::find(listers.begin(), listers.end(), word) == listers.end())
                listers.push_back(word);
        }
    }
    for (const auto &[spelling, listers] : simplified_character_listers)
    {
        if (listers.size() < 2)
            continue;
        const std::string preferred = index.PreferredWordOf(spelling);
        if (std::find(listers.begin(), listers.end(), preferred) != listers.end())
            owners[spelling] = preferred;
    }
    return owners;
}

inline std::optional<std::string> RememberedSpellingFor(const WordItem &item,
                                                        const RememberedSpellingLookup &remembered)
{
    if (is_online_suggestion_source(item.source))
        return std::nullopt;
    const std::string key = VariantChoiceKeyOf(item);
    if (key.empty() || !remembered)
        return std::nullopt;
    return remembered(key, item.word);
}
} // namespace traditional_variant_detail

inline bool SameCandidateIdentity(const WordItem &left, const WordItem &right)
{
    return left.word == right.word && left.pinyin == right.pinyin && left.source == right.source;
}

// 这些来源只活在界面列表里，会话扩展重建不出来。
inline bool IsUiOnlyCandidateSource(CandidateSource source)
{
    switch (source)
    {
    case CandidateSource::CloudSuggestion:
    case CandidateSource::AiSuggestion:
    case CandidateSource::EnglishDictionary:
    case CandidateSource::Emoji:
    case CandidateSource::Kaomoji:
    case CandidateSource::Symbol:
    case CandidateSource::DateTime:
        return true;
    default:
        return false;
    }
}

namespace traditional_variant_detail
{
// SameCandidateIdentity 比较的三个字段拼成的键。
inline std::string CandidateIdentityKey(const WordItem &item)
{
    return item.word + '\x1f' + item.pinyin + '\x1f' + std::to_string(static_cast<int>(item.source));
}

inline void CollectCandidateIdentities(const std::vector<WordItem> &items, std::unordered_set<std::string> &keys)
{
    for (const auto &item : items)
    {
        keys.insert(CandidateIdentityKey(item));
        CollectCandidateIdentities(item.attached_items, keys);
    }
}

inline void AppendWithHungItems(WordItem item, std::unordered_set<std::string> &listed, std::vector<WordItem> &out)
{
    std::vector<WordItem> hung(std::move(item.attached_items));
    out.push_back(std::move(item));
    for (auto &child : hung)
    {
        if (listed.insert(CandidateIdentityKey(child)).second)
            AppendWithHungItems(std::move(child), listed, out);
    }
}

inline std::vector<WordItem> ReattachHungItems(std::vector<WordItem> items)
{
    const bool any_hung =
        std::any_of(items.begin(), items.end(), [](const WordItem &item) { return !item.attached_items.empty(); });
    if (!any_hung)
        return items;
    // 顶层已有的身份与已放回的身份都不再放回。
    std::unordered_set<std::string> listed;
    listed.reserve(items.size() * 2);
    for (const auto &item : items)
        listed.insert(CandidateIdentityKey(item));
    std::vector<WordItem> out;
    out.reserve(items.size());
    for (auto &item : items)
        AppendWithHungItems(std::move(item), listed, out);
    return out;
}

// 能挂项的组首：本地候选的组首。界面独有的行（云、AI、英文等）会被整行替换或删掉，挂在上面的项会跟着丢。
inline bool CanHostHungItems(const WordItem &item)
{
    return item.variant_rank == 0 && !IsUiOnlyCandidateSource(item.source);
}

// 最后一个能挂项的组首；列表里没有本地组首时退到最后一个组首。
inline std::optional<size_t> LastGroupHeadIndex(const std::vector<WordItem> &items)
{
    for (size_t index = items.size(); index > 0; --index)
    {
        if (CanHostHungItems(items[index - 1]))
            return index - 1;
    }
    for (size_t index = items.size(); index > 0; --index)
    {
        if (items[index - 1].variant_rank == 0)
            return index - 1;
    }
    return std::nullopt;
}
} // namespace traditional_variant_detail

inline void HangOnLastGroupHead(std::vector<WordItem> &items, std::vector<WordItem> candidates)
{
    const auto head = traditional_variant_detail::LastGroupHeadIndex(items);
    if (!head)
        return;
    std::unordered_set<std::string> listed;
    traditional_variant_detail::CollectCandidateIdentities(items, listed);
    auto &hung = items[*head].attached_items;
    for (auto &candidate : candidates)
    {
        if (listed.insert(traditional_variant_detail::CandidateIdentityKey(candidate)).second)
            hung.push_back(std::move(candidate));
    }
}

/**
 * 把候选列表展开成繁体写法：按 VariantExpansionFor 决定每个候选出几项，每项复制原候选的全部字段，
 * output_text 填写法，variant_rank 是它在这个底词留下的写法里的序号（0 起）。写法取
 * TraditionalSpellingsOf(word, index, region, 记住的写法)，记住的写法是 remembered(键, word)，
 * 键见 VariantChoiceKeyOf，云、AI 候选和键为空的候选不查记录；remembered 不持有函数时按没有记录处理；
 * 没有写法的候选原样保留。
 * 填了写法的项之间，两个不同底词（word）出同一种写法时只留一项，依次按：
 * 单字写法被两个以上简体写法（index.IsSimplifiedSpelling 为真）的单字底词展开、且它的首选底词
 * （index.PreferredWordOf）也在其中时，留首选底词；写法就等于自己底词、且这个底词是简体写法时，留它；
 * 否则留前面的。另一项去掉这种写法；写法全被去掉的候选不占列表的一项，挂到输出里它之前、离它最近的本地组首上
 * （界面独有来源的行不挂项，见 IsUiOnlyCandidateSource；整张列表都没有本地组首时才挂到界面独有的组首上），
 * 挂着的项 output_text 为空、variant_rank 为 0，只有组首带挂着的项，同一组首挂多项时按输入顺序存。
 * 它之前没有本地组首（它排在第一，前面的项都被抢走）时，挂到它第一种写法的归属底词的组首上（归属底词是界面
 * 独有的行时挂到第一个本地组首上），这一条的收拢结果见
 * CollapseTraditionalVariants。同一底词以不同拼音或来源出现多次时各自保留。原样保留的项不参与比较，也不会被删。
 * 输入里已挂着的项先按 CollapseTraditionalVariants 的放回规则放回列表，再展开。
 *
 * list_native_forms 为真时，再给本身也是正式繁体字（index.IsAlsoTraditionalForm）、自己的写法里却没有它的单字
 * 词库底词补一项本形（native_form 为真，output_text 是底词，variant_rank 大于 0），按输入顺序接在全部结果之后；
 * 列表里别的底词已经显示这种写法时不补，每个底词只补一项。本形补在末尾，所以列表还要追加下一批时传假。
 */
inline std::vector<WordItem> ExpandTraditionalVariants(std::vector<WordItem> items,
                                                       const ChineseConverter::TraditionalSpellingIndex &index,
                                                       TraditionalRegion region,
                                                       const RememberedSpellingLookup &remembered,
                                                       bool list_native_forms = true)
{
    items = traditional_variant_detail::ReattachHungItems(std::move(items));
    // 每个候选要列出的写法；原样保留的候选为空。
    std::vector<std::vector<std::string>> listed(items.size());
    for (size_t position = 0; position < items.size(); ++position)
    {
        const VariantExpansion expansion = VariantExpansionFor(items[position]);
        if (expansion == VariantExpansion::Unchanged)
            continue;
        auto &spellings = listed[position];
        spellings =
            TraditionalSpellingsOf(items[position].word, index, region,
                                   traditional_variant_detail::RememberedSpellingFor(items[position], remembered));
        spellings.erase(std::remove(spellings.begin(), spellings.end(), std::string()), spellings.end());
        if (expansion == VariantExpansion::FirstSpelling && spellings.size() > 1)
            spellings.resize(1);
    }
    const auto owners = traditional_variant_detail::SpellingOwners(items, listed, index);

    std::vector<WordItem> expanded;
    expanded.reserve(items.size());
    std::vector<std::pair<std::string, WordItem>> leading;
    std::vector<WordItem> native_forms;
    for (size_t position = 0; position < items.size(); ++position)
    {
        auto &item = items[position];
        if (listed[position].empty())
        {
            expanded.push_back(std::move(item));
            continue;
        }
        const std::string first_owner = owners.at(listed[position].front());
        const bool lacks_native_form = list_native_forms &&
                                       VariantExpansionFor(item) == VariantExpansion::AllSpellings &&
                                       owners.count(item.word) == 0 && index.IsAlsoTraditionalForm(item.word);
        int variant_rank = 0;
        for (auto &spelling : listed[position])
        {
            if (owners.at(spelling) != item.word)
                continue;
            WordItem variant = item;
            variant.output_text = std::move(spelling);
            variant.variant_rank = variant_rank++;
            expanded.push_back(std::move(variant));
        }
        if (lacks_native_form)
        {
            WordItem native = item;
            native.output_text = item.word;
            native.variant_rank = (std::max)(variant_rank, 1);
            native.native_form = true;
            native_forms.push_back(std::move(native));
        }
        if (variant_rank > 0)
            continue;
        const auto head = traditional_variant_detail::LastGroupHeadIndex(expanded);
        if (head)
            expanded[*head].attached_items.push_back(std::move(item));
        else
            leading.emplace_back(first_owner, std::move(item));
    }
    for (auto reverse = leading.rbegin(); reverse != leading.rend(); ++reverse)
    {
        // 归属底词的组首是界面独有的行时，改挂到第一个本地组首；都没有时仍挂归属底词的组首。
        auto head = std::find_if(expanded.begin(), expanded.end(), [&](const WordItem &placed) {
            return traditional_variant_detail::CanHostHungItems(placed) && placed.word == reverse->first;
        });
        if (head == expanded.end())
            head = std::find_if(expanded.begin(), expanded.end(), traditional_variant_detail::CanHostHungItems);
        if (head == expanded.end())
            head = std::find_if(expanded.begin(), expanded.end(), [&](const WordItem &placed) {
                return placed.variant_rank == 0 && placed.word == reverse->first;
            });
        if (head != expanded.end())
            head->attached_items.insert(head->attached_items.begin(), std::move(reverse->second));
    }
    std::unordered_set<std::string> words_with_native_form;
    for (auto &native : native_forms)
    {
        if (words_with_native_form.insert(native.word).second)
            expanded.push_back(std::move(native));
    }
    return expanded;
}

/** 每个底词只留它在列表里留下的第一项（variant_rank 为 0 的项），其余项与列表顺序不变。 */
inline std::vector<WordItem> FirstVariantsOnly(const std::vector<WordItem> &items)
{
    std::vector<WordItem> first;
    first.reserve(items.size());
    std::copy_if(items.begin(), items.end(), std::back_inserter(first),
                 [](const WordItem &item) { return item.variant_rank == 0; });
    return first;
}

/**
 * 把展开过的列表收拢成每组写法一项：去掉 variant_rank 大于 0 的项，留下的项清空 output_text，再把每项挂着的项
 * 按存的顺序放回到它后面（挂着的项自己挂着的项同样放回；身份与结果里已有的项、或列表顶层已有的项相同的不放回；
 * 放回的项不再挂着项）。没有挂着项时，结果只去掉 variant_rank 大于 0 的项、清空 output_text，其余项不变。
 * 被抢项排在第一时，它的组首在它后面，收拢后它放在归属底词的组首后面，不回到原来的位置；它不丢失、也不重复。
 */
inline std::vector<WordItem> CollapseTraditionalVariants(std::vector<WordItem> items)
{
    items.erase(std::remove_if(items.begin(), items.end(), [](const WordItem &item) { return item.variant_rank > 0; }),
                items.end());
    for (auto &item : items)
        item.output_text.clear();
    return traditional_variant_detail::ReattachHungItems(std::move(items));
}

/**
 * 在每组写法只占一项的列表上做按 word 删插的重排，再展开回写法。apply_fixed_positions、
 * place_quick_phrases 这类操作按 word 删掉同字候选、只插回一项，直接作用在展开过的列表上会丢写法，
 * 插回的项还可能落进别的组中间。items 可以已经展开过：先收拢成每组一项，交给
 * reorder(std::vector<WordItem> &) 原地改，再交给 expand(std::vector<WordItem>)，返回它的结果。
 */
template <typename Reorder, typename Expand>
std::vector<WordItem> ReorderAsOneItemPerWord(std::vector<WordItem> items, Reorder &&reorder, Expand &&expand)
{
    auto collapsed = CollapseTraditionalVariants(std::move(items));
    reorder(collapsed);
    return expand(std::move(collapsed));
}

/**
 * index 处的候选所在写法组的第一写法的下标；不在组里的候选与末尾的本形项返回 index 本身，越界的 index
 * 原样返回。展开把同一底词的写法紧挨着放，第一写法在最前。
 */
inline size_t SpellingGroupStart(const std::vector<WordItem> &items, size_t index)
{
    if (index >= items.size())
        return index;
    while (index > 0 && items[index].variant_rank > 0 && !items[index].native_form)
        --index;
    return index;
}

/** 候选列表按每页 page_size 项分页后的一个位置：第几页（0 起）、页内第几项（0 起）。 */
struct CandidatePagePosition
{
    int page_index = 0;
    int index_in_page = 0;
};

/**
 * 列表里第一个底词为 word 的写法组的组首（variant_rank 为 0 的项）的下标；spelling 非空时，这一组里 output_text 等于
 * spelling 的那一项的下标优先，末尾的本形项也算。没有这个底词时返回空。
 */
inline std::optional<size_t> GroupIndexOfWord(const std::vector<WordItem> &items, const std::string &word,
                                              const std::string &spelling)
{
    const auto native = std::find_if(items.begin(), items.end(), [&](const WordItem &item) {
        return item.native_form && item.word == word && item.output_text == spelling;
    });
    if (native != items.end())
        return static_cast<size_t>(std::distance(items.begin(), native));
    const auto head = std::find_if(items.begin(), items.end(),
                                   [&](const WordItem &item) { return item.variant_rank == 0 && item.word == word; });
    if (head == items.end())
        return std::nullopt;
    const size_t start = static_cast<size_t>(std::distance(items.begin(), head));
    for (size_t index = start;
         index < items.size() && (index == start || (items[index].variant_rank > 0 && !items[index].native_form));
         ++index)
    {
        if (!spelling.empty() && items[index].output_text == spelling)
            return index;
    }
    return start;
}

/**
 * 列表里第一个底词为 word 的写法组中一项在每页 page_size 项时的位置（页码、页内下标）。这一项是
 * GroupIndexOfWord(items, word, spelling) 给出的下标：spelling 非空且这一组里有 output_text 等于 spelling 的项时取它，
 * 否则取组首。没有这个底词、或 page_size 不大于 0 时返回空。
 */
inline std::optional<CandidatePagePosition> PagePositionOfWord(const std::vector<WordItem> &items,
                                                               const std::string &word, int page_size,
                                                               const std::string &spelling = std::string())
{
    if (page_size <= 0)
        return std::nullopt;
    const auto index = GroupIndexOfWord(items, word, spelling);
    if (!index)
        return std::nullopt;
    const int position = static_cast<int>(*index);
    return CandidatePagePosition{position / page_size, position % page_size};
}

/** 切到简体时带出的要找的写法：写法、新高亮的绝对下标、该下标处的底词。 */
struct CarriedHighlightSpelling
{
    std::string spelling;
    size_t index = 0;
    std::string word;
};

/** 组字途中切换字形后的候选列表，与高亮在其中的位置；带出的写法见 CarriedHighlightSpelling。 */
struct RespelledCandidateList
{
    std::vector<WordItem> items;
    CandidatePagePosition highlight;
    std::optional<CarriedHighlightSpelling> carried;
};

inline std::optional<std::string> UsableCarriedSpelling(const std::vector<WordItem> &items, size_t highlighted_index,
                                                        const std::optional<CarriedHighlightSpelling> &carried)
{
    if (!carried || carried->index != highlighted_index || highlighted_index >= items.size() ||
        items[highlighted_index].word != carried->word)
        return std::nullopt;
    return carried->spelling;
}

namespace traditional_variant_detail
{
inline std::string SpellingToFind(const std::vector<WordItem> &items, size_t highlighted_index,
                                  const std::optional<CarriedHighlightSpelling> &carried)
{
    if (highlighted_index < items.size() && !items[highlighted_index].output_text.empty())
        return items[highlighted_index].output_text;
    return UsableCarriedSpelling(items, highlighted_index, carried).value_or(std::string());
}
} // namespace traditional_variant_detail

/**
 * 组字途中切换字形后的候选列表：items 先收拢成每组写法一项（CollapseTraditionalVariants），再交给
 * expand(std::vector<WordItem>) 按新字形展开，新列表是它的结果。候选的先后顺序不变。写法全归列表里别的底词的候选
 * （「余」「馀」同在列表时的「馀」）切到繁体时挂在它前面的组首上（它排在最前时，挂在归属底词的组首上），
 * 切回简体时收拢后放回组首后面，不丢。
 * 高亮落在 highlighted_index 处候选的底词在新列表里的写法组里：要找的写法（切换前高亮项的 output_text，
 * 没有时取 carried 中通过 UsableCarriedSpelling 校验的写法）在组里有对应的项就落在它上面，否则落组首；
 * 新列表里没有这个底词、highlighted_index 越界、或 page_size 不大于 0 时落在第 0 页第 0 项。
 * 切到简体（新高亮项没有写法）且有要找的写法时，带出这个写法、新高亮的绝对下标与该下标处的底词，供下一次切换使用。
 */
template <typename Expand>
RespelledCandidateList RespellCandidateList(std::vector<WordItem> items, size_t highlighted_index, int page_size,
                                            Expand &&expand,
                                            const std::optional<CarriedHighlightSpelling> &carried = std::nullopt)
{
    const std::string spelling = traditional_variant_detail::SpellingToFind(items, highlighted_index, carried);
    const std::optional<std::string> highlighted_word =
        highlighted_index < items.size() ? std::optional<std::string>(items[highlighted_index].word) : std::nullopt;
    RespelledCandidateList respelled{expand(CollapseTraditionalVariants(std::move(items))), {}, std::nullopt};
    std::optional<size_t> absolute;
    if (highlighted_word)
    {
        if (const auto position = PagePositionOfWord(respelled.items, *highlighted_word, page_size, spelling))
        {
            respelled.highlight = *position;
            absolute = static_cast<size_t>(position->page_index * page_size + position->index_in_page);
        }
    }
    // 高亮的底词在新列表里找不到、落到第 0 项时不带写法，否则会把旧写法记到别的底词上。
    if (!spelling.empty() && absolute && *absolute < respelled.items.size() &&
        respelled.items[*absolute].output_text.empty())
        respelled.carried = CarriedHighlightSpelling{spelling, *absolute, respelled.items[*absolute].word};
    return respelled;
}

/**
 * 快捷短语组之后的普通候选被选中时，「越过整组」要学的名次：selected_index 所在写法组之前有几个
 * counts_toward_slot 为真的候选。快捷短语组从 group_index 起；选中项所在组在快捷短语组之前、
 * 或这一组的第一写法不计数、或 selected_index 越界时返回空。同一底词的写法每组只算一个。
 */
template <typename CountsTowardSlot>
std::optional<size_t> QuickPhraseBypassRank(const std::vector<WordItem> &items, size_t selected_index,
                                            size_t group_index, CountsTowardSlot &&counts_toward_slot)
{
    if (selected_index >= items.size())
        return std::nullopt;
    const size_t selected_group = SpellingGroupStart(items, selected_index);
    if (selected_group < group_index || !counts_toward_slot(items[selected_group]))
        return std::nullopt;
    return static_cast<size_t>(std::count_if(items.begin(), items.begin() + static_cast<std::ptrdiff_t>(selected_group),
                                             [&](const WordItem &item) { return counts_toward_slot(item); }));
}

/**
 * output_text 只是 word 换了 ASCII 大小写：英文候选跟着用户敲的大小写（Tes → Test，
 * 见 EnglishIme::WithTypedCase）。这种写法与字形无关，简体下也要用。
 */
inline bool IsAsciiCaseVariant(const std::string &word, const std::string &output_text)
{
    if (output_text.empty() || output_text.size() != word.size() || output_text == word)
        return false;
    const auto lower = [](unsigned char ch) { return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch; };
    for (size_t i = 0; i < word.size(); ++i)
    {
        if (lower(static_cast<unsigned char>(word[i])) != lower(static_cast<unsigned char>(output_text[i])))
            return false;
    }
    return true;
}

/**
 * 候选显示与上屏的文字。convert 为假（不做简转繁）时是 word，只有大小写不同的写法（英文候选跟随
 * 输入的大小写）例外；为真时取展开填的写法，没有展开的候选由 to_output(word) 转换。
 */
template <typename ToOutput>
std::string CandidateOutputTextFor(const WordItem &item, bool convert, ToOutput &&to_output)
{
    if (!convert)
        return IsAsciiCaseVariant(item.word, item.output_text) ? item.output_text : item.word;
    if (!item.output_text.empty())
        return item.output_text;
    return to_output(item.word);
}

/**
 * 一条异步候选（云、AI）插入前要查的：列表 items 里已有同一底词（word），或已有填了写法的项显示
 * candidate 的写法（output_text）时为真，这时不插入。candidate 要先按当前字形填好写法；没填写法
 * （简体模式、原样保留的来源）时只比底词，列表里没填写法的项也只比底词。
 */
inline bool ListsWordOrSpellingOf(const std::vector<WordItem> &items, const WordItem &candidate)
{
    return std::any_of(items.begin(), items.end(), [&](const WordItem &item) {
        return item.word == candidate.word ||
               (!candidate.output_text.empty() && item.output_text == candidate.output_text);
    });
}

/** 给候选填繁体写法要看的设置与数据。 */
struct CandidateSpellingSettings
{
    const ChineseConverter::TraditionalSpellingIndex &index;
    TraditionalRegion region;
    // 字形设置是繁体。
    bool traditional_character_set;
    // 当前输入方案。
    SchemeType scheme;
    // 当前候选列表是 U 模式（部件拆字）的结果。
    bool radical_candidate_list;
};

/**
 * 给一条云或 AI 候选填上排序后的第一写法，插进列表的项与插入前判定用的探针都由它填。
 * 按 ShouldConvertCandidateTextToTraditional 不做简转繁时（简体字形、日语方案、U 模式拆字列表）原样返回；
 * 没有写法时也原样返回。不查写法记录。
 */
inline WordItem WithFirstTraditionalSpellingOf(WordItem item, const CandidateSpellingSettings &settings)
{
    if (!ShouldConvertCandidateTextToTraditional(settings.traditional_character_set, settings.scheme,
                                                 settings.radical_candidate_list))
        return item;
    auto spelled = ExpandTraditionalVariants({item}, settings.index, settings.region, NoRememberedSpellings());
    return spelled.empty() ? item : std::move(spelled.front());
}

/**
 * 一条云或 AI 候选（底词 word、拼音 pinyin、来源 source）该不该插进当前列表 items：按 settings 填好它插入后的
 * 第一写法（方案取 settings.scheme），列表里已有同一底词、或已有项显示同一种写法时为假。候选不查写法记录；
 * 列表里的项按各自的 output_text 比。
 */
inline bool ShouldInsertAsyncCandidate(const std::vector<WordItem> &items, const std::string &pinyin,
                                       const std::string &word, CandidateSource source,
                                       const CandidateSpellingSettings &settings)
{
    WordItem candidate(pinyin, word, 0, source);
    candidate.scheme = settings.scheme;
    return !ListsWordOrSpellingOf(items, WithFirstTraditionalSpellingOf(std::move(candidate), settings));
}
} // namespace FanyImeIpc
