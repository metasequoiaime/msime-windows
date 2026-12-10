#pragma once

#include "engine/core/scheme_type.h"
#include "engine/core/word_item.h"
#include "ipc/traditional_variant_expansion_policy.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace FanyImeIpc
{
struct OriginalInputState
{
    SchemeType scheme = SchemeType::Quanpin;
    bool english_input_mode = false;
    bool special_mode_active = false;
    bool creating_word_active = false;
    bool caret_at_end = true;
    bool candidate_sub_page_active = false;
};

inline bool IsOriginalInputText(const std::string &input) noexcept
{
    if (input.empty() || input.front() < 'A' || input.front() > 'Z')
        return false;
    return std::all_of(input.begin(), input.end(),
                       [](char ch) { return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z'); });
}

inline bool ShouldOfferOriginalInput(const std::string &input, const OriginalInputState &state) noexcept
{
    const bool scheme_accepted = state.scheme == SchemeType::Quanpin || state.scheme == SchemeType::Shuangpin;
    return scheme_accepted && !state.english_input_mode && !state.special_mode_active && !state.creating_word_active &&
           !state.candidate_sub_page_active && state.caret_at_end && IsOriginalInputText(input);
}

inline bool IsOriginalInputCandidate(const WordItem &item) noexcept
{
    return item.original_input;
}

inline bool ShowsOriginalInputText(const WordItem &item, const std::string &text)
{
    return (item.output_text.empty() ? item.word : item.output_text) == text;
}

inline WordItem MakeOriginalInputCandidate(const std::string &input)
{
    WordItem item("", input, 0, CandidateSource::Generated);
    item.original_input = true;
    return item;
}

inline void PlaceOriginalInputFirst(std::vector<WordItem> &items, const std::string &input)
{
    std::vector<WordItem> kept;
    kept.reserve(items.size() + 1);
    kept.push_back(MakeOriginalInputCandidate(input));
    for (WordItem &item : items)
    {
        if (IsOriginalInputCandidate(item) || ShowsOriginalInputText(item, input))
            continue;
        kept.push_back(std::move(item));
    }
    items = std::move(kept);
}

inline std::vector<WordItem> WithOriginalInputCandidate(std::vector<WordItem> items, const std::string &input,
                                                        const OriginalInputState &state)
{
    if (ShouldOfferOriginalInput(input, state))
        PlaceOriginalInputFirst(items, input);
    return items;
}

inline std::optional<WordItem> TakeOutOriginalInputCandidate(std::vector<WordItem> &items)
{
    const auto first = std::find_if(items.begin(), items.end(), IsOriginalInputCandidate);
    if (first == items.end())
        return std::nullopt;
    WordItem original = std::move(*first);
    const std::string text = original.word;
    std::vector<WordItem> kept;
    kept.reserve(items.size());
    for (auto item = items.begin(); item != items.end(); ++item)
    {
        if (item == first)
            continue;
        if (IsOriginalInputCandidate(*item) || ShowsOriginalInputText(*item, text))
            continue;
        kept.push_back(std::move(*item));
    }
    items = std::move(kept);
    return original;
}

inline size_t OrdinaryPageSizeBehindOriginalInput(size_t page_size, bool original_present) noexcept
{
    return original_present && page_size > 1 ? page_size - 1 : page_size;
}

inline size_t BehindOriginalRowOffset(const std::vector<WordItem> &items) noexcept
{
    return !items.empty() && IsOriginalInputCandidate(items.front()) ? 1 : 0;
}

inline bool IsFirstPageFirstBehindOriginalRow(bool original_row_first, int page_index, int index_in_page) noexcept
{
    if (page_index != 0)
        return false;
    return original_row_first ? index_in_page <= 1 : index_in_page == 0;
}

// english 不能为空：首个英文插在第二位，调用方须先判空。
template <typename Reorder, typename Expand>
void MergeEnglishIntoMixedList(std::vector<WordItem> &items, std::vector<WordItem> english, Reorder &&reorder,
                               Expand &&expand)
{
    std::optional<WordItem> original = TakeOutOriginalInputCandidate(items);
    const size_t insert_index = std::min<size_t>(1, items.size());
    items.insert(items.begin() + static_cast<std::ptrdiff_t>(insert_index), std::move(english.front()));
    items = ReorderAsOneItemPerWord(std::move(items), reorder, expand);
    for (size_t index = 1; index < english.size(); ++index)
        items.push_back(std::move(english[index]));
    if (original)
        items.insert(items.begin(), std::move(*original));
}
} // namespace FanyImeIpc
