#pragma once

#include "ipc/candidate_pages.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace FanyImeIpc
{
// 一个候选动作依据的页。用户看着某一页时取那一页，否则取工作线程的活列表。
struct ActingPage
{
    // 非空表示依据的是用户看着的那一页，items 指向它的候选。
    std::shared_ptr<const CandidatePage> seen;
    const std::vector<WordItem> *items = nullptr;
    std::vector<std::wstring> words;
    std::vector<std::wstring> glosses;
    int page_start = 0;
    int page_index = 0;
    int selected = 0;

    const WordItem *Item(int index_in_page) const
    {
        const int absolute = page_start + index_in_page;
        if (index_in_page < 0 || index_in_page >= static_cast<int>(words.size()) || absolute < 0 ||
            absolute >= static_cast<int>(items->size()))
            return nullptr;
        return &(*items)[static_cast<std::size_t>(absolute)];
    }
};

// 返回值引用 ui.items，只在工作线程改动列表之前有效。
inline ActingPage ActOnSeenPage(CandidatePages &pages, const Global::CandidateUiState &ui)
{
    ActingPage acting;
    if (const auto seen = pages.Seen())
    {
        const auto &snapshot = *seen->page->snapshot;
        acting.seen = seen->page;
        acting.items = seen->page->items.get();
        acting.words = snapshot.page_words;
        acting.words.resize(static_cast<std::size_t>(seen->shown));
        acting.glosses = snapshot.page_glosses;
        acting.page_start = snapshot.page_start;
        acting.page_index = snapshot.page_index;
        acting.selected = (std::max)(0, (std::min)(snapshot.selected_index_in_page, seen->shown - 1));
        return acting;
    }
    acting.items = &ui.items;
    acting.words = ui.page_words;
    acting.glosses = ui.page_glosses;
    acting.page_start = ui.current_page_start();
    acting.page_index = ui.page_index;
    acting.selected = ui.selected_index_in_page;
    return acting;
}

// 界面发起的动作的目标词。painted_generation 为 0 表示从没画出过页，按活列表取。
inline std::optional<WordItem> UiActionTarget(const CandidatePages &pages, const Global::CandidateUiState &ui,
                                              std::uint64_t painted_generation, int one_based_index)
{
    const int index = one_based_index - 1;
    if (painted_generation != 0)
        return pages.ItemOnPage(painted_generation, index);
    const int absolute = ui.current_page_start() + index;
    if (index < 0 || index >= static_cast<int>(ui.page_words.size()) || absolute < 0 ||
        absolute >= static_cast<int>(ui.items.size()))
        return std::nullopt;
    return ui.items[static_cast<std::size_t>(absolute)];
}

// 注音列表的数字选词换算成引擎列表的绝对下标。页起点按实际分页算：一页放不下 page_size 个时后面各页的起点跟着
// 提前。用户看着的页上没有那一格时返回空。
inline std::optional<std::size_t> ZhuyinSelectionIndex(const ActingPage &acting, int slot)
{
    if (slot < 0 || (acting.seen && slot >= static_cast<int>(acting.words.size())))
        return std::nullopt;
    return static_cast<std::size_t>(acting.page_start + slot);
}
} // namespace FanyImeIpc
