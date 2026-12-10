#pragma once

#include "engine/core/word_item.h"
#include "candidate_selection_policy.h"
#include "ordinary_slot_placement_policy.h"

#include <cstddef>
#include <utility>
#include <vector>

namespace FanyImeIpc
{
// 单字母输入组页时最多留几个候选。
inline constexpr size_t kSingleLetterCandidateLimit = 24;

/**
 * 组页时查询结果在固定位置与快捷短语放好之后的整理：单字母输入先截到 kSingleLetterCandidateLimit 个候选，
 * 再用 expand_spellings 展开繁体写法（截的是候选个数，不切开写法组），最后把字母词放进普通候选的位置
 * （PlaceQueriedLatinWords，page_size 是每页候选数）。
 */
template <typename SpellingExpansion>
std::vector<WordItem> ArrangeQueriedCandidates(std::vector<WordItem> items, bool single_letter_input,
                                               SpellingExpansion expand_spellings, size_t page_size)
{
    if (single_letter_input && items.size() > kSingleLetterCandidateLimit)
        items.resize(kSingleLetterCandidateLimit);
    items = expand_spellings(std::move(items));
    PlaceQueriedLatinWords(items, page_size);
    return items;
}

/**
 * 组页时的完整整理：ArrangeQueriedCandidates 按原样输入行占掉一格之后的每页候选数放字母词，add_original_row
 * 放上原样输入行，最后把缓存的 AI 候选按 placement 归一化。AI 必须在原样输入行放好之后再摆，否则原样输入行
 * 插到最前面会把排在首页末位的 AI 挤到第二页。
 */
template <typename SpellingExpansion, typename OriginalRow>
std::vector<WordItem> ArrangeQueriedCandidatesForPage(std::vector<WordItem> items, bool single_letter_input,
                                                      SpellingExpansion expand_spellings,
                                                      const EnglishPlacement &placement, bool original_offered,
                                                      OriginalRow add_original_row)
{
    items = ArrangeQueriedCandidates(std::move(items), single_letter_input, expand_spellings,
                                     OrdinaryPageSizeBehindOriginalInput(placement.page_size, original_offered));
    return ArrangeWithAiPlacement(add_original_row(std::move(items)), placement);
}
} // namespace FanyImeIpc
