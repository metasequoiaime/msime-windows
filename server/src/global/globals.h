#pragma once
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include <windows.h>
#include "engine/core/word_item.h"
#include "window/candidate_view_model.h"

namespace Global
{
inline constexpr LONG INVALID_Y = -100000;

// 候选窗的卷轴展开面板是否打开。界面线程写，工作线程发布候选页时据此决定要不要附带后续候选。
inline std::atomic<bool> candidate_expand_panel_open{false};
using CandidateWordItem = WordItem;

struct CandidateUiState
{
    std::vector<CandidateWordItem> items;
    std::vector<CandidateViewItem> page_views;
    std::vector<std::wstring> page_words;
    std::vector<std::wstring> page_glosses;
    // Input string the published page was built for. Commit paths compare it
    // with the live composition before touching the page: a page from an older
    // input must never decide what this key commits.
    std::string page_input;
    // The prefix boundary the page was built with. Moving the caret can change
    // the queried prefix without changing the input string, so the identity
    // needs both fields.
    std::size_t page_prefix_end = 0;
    std::wstring selected_text = L"";
    int page_size = 8;
    int page_index = 0;
    int selected_index_in_page = 0;
    int item_total_count = 0;
    int cur_page_max_word_len = 2;
    int cur_page_item_cnt = 8;
    bool is_num_out_of_range = false;
    // 用户开始选词后保持候选顺序，直到输入变化后重新建立候选列表。
    bool selection_started = false;
    // 横排固定宽度一行放不下、或字号太大一页高过窗口上限时，一页实际放得下几个由界面按真实字形
    // 量出来回报（note_page_fit）。fitted_counts[i]
    // 是第 i 页量出来的个数，0 表示还没量过、按 page_size 算；没有任何回报时分页与等长分页完全一样。
    // 每页起点由前面各页的个数累加，换一批候选（set_items）或版式变了（reset_page_fit）就清空。
    std::vector<int> fitted_counts;

    void set_items(std::vector<CandidateWordItem> new_items)
    {
        items = std::move(new_items);
        item_total_count = static_cast<int>(items.size());
        page_index = 0;
        selected_index_in_page = 0;
        selection_started = false;
        fitted_counts.clear();
        clear_page();
    }

    void reset_page_fit()
    {
        fitted_counts.clear();
    }

    // 第 page 页最多放几个：量过的取回报值，否则取 page_size。
    int page_capacity(int page) const
    {
        if (page >= 0 && static_cast<size_t>(page) < fitted_counts.size() && fitted_counts[page] > 0)
        {
            return (std::min)(fitted_counts[page], page_size);
        }
        return page_size;
    }

    int page_start(int page) const
    {
        if (page <= 0 || page_size <= 0)
        {
            return 0;
        }
        if (fitted_counts.empty())
        {
            return page * page_size;
        }
        int start = 0;
        for (int i = 0; i < page; ++i)
        {
            start += page_capacity(i);
        }
        return start;
    }

    // 绝对下标落在第几页、页内第几项。
    std::pair<int, int> locate(int absolute) const
    {
        if (page_size <= 0 || absolute <= 0)
        {
            return {0, 0};
        }
        if (fitted_counts.empty())
        {
            return {absolute / page_size, absolute % page_size};
        }
        int page = 0;
        int start = 0;
        while (absolute >= start + page_capacity(page))
        {
            start += page_capacity(page);
            ++page;
        }
        return {page, absolute - start};
    }

    // 界面量出从 start 起的那一页只放得下 count 个。只记当前页；返回记录是否有变化。
    // 这一页之后各页的起点跟着变，它们原先量过的个数作废。
    bool note_page_fit(int start, int count)
    {
        if (page_size <= 0 || count <= 0 || count >= page_size || start != current_page_start())
        {
            return false;
        }
        const size_t page = static_cast<size_t>(page_index);
        if (page < fitted_counts.size() && fitted_counts[page] == count)
        {
            return false;
        }
        fitted_counts.resize(page + 1, 0);
        fitted_counts[page] = count;
        if (selected_index_in_page >= count)
        {
            selected_index_in_page = count - 1;
        }
        return true;
    }

    void clear_page()
    {
        page_views.clear();
        page_words.clear();
        page_glosses.clear();
        selected_text.clear();
        cur_page_item_cnt = 0;
        cur_page_max_word_len = 2;
    }

    void select_first_on_page()
    {
        selected_index_in_page = 0;
    }

    void begin_selection()
    {
        selection_started = item_total_count > 0;
    }

    bool move_selection(int offset)
    {
        if (page_size <= 0)
        {
            page_index = 0;
            selected_index_in_page = 0;
            return false;
        }
        const int count = current_page_count();
        if (count <= 0)
        {
            selected_index_in_page = 0;
            return false;
        }
        begin_selection();
        selected_index_in_page = std::clamp(selected_index_in_page, 0, count - 1);
        const int next = current_page_start() + selected_index_in_page + offset;
        if (next < 0 || next >= item_total_count)
        {
            return false;
        }
        const auto [page, index] = locate(next);
        page_index = page;
        selected_index_in_page = index;
        return true;
    }

    int current_page_start() const
    {
        return page_start(page_index);
    }

    int current_page_count() const
    {
        const int remaining = item_total_count - current_page_start();
        if (remaining <= 0)
        {
            return 0;
        }
        const int capacity = page_capacity(page_index);
        return remaining < capacity ? remaining : capacity;
    }

    bool has_prev_page() const
    {
        return page_index > 0;
    }

    bool has_next_page() const
    {
        if (page_size <= 0)
        {
            return false;
        }
        if (fitted_counts.empty())
        {
            return page_index < (item_total_count - 1) / page_size;
        }
        return current_page_start() + page_capacity(page_index) < item_total_count;
    }

    // 这一页放满了：界面量出的个数（没量过就是 page_size）全占上，后面可能还能展开出下一页。
    bool is_current_page_full() const
    {
        return page_size > 0 && current_page_count() == page_capacity(page_index);
    }

    bool is_next_page_partial_last_page() const
    {
        if (page_size <= 0 || item_total_count <= 0)
        {
            return false;
        }
        if (fitted_counts.empty())
        {
            if (item_total_count % page_size == 0)
            {
                return false;
            }
            const int last_page = (item_total_count - 1) / page_size;
            return page_index + 1 == last_page;
        }
        const int next_start = current_page_start() + page_capacity(page_index);
        const int remaining = item_total_count - next_start;
        return remaining > 0 && remaining < page_capacity(page_index + 1);
    }

    bool is_selection_at_current_page_end() const
    {
        const int count = current_page_count();
        return count > 0 && selected_index_in_page + 1 >= count;
    }

    bool is_selection_at_last_candidate() const
    {
        if (page_size <= 0 || item_total_count <= 0 || current_page_count() <= 0)
        {
            return false;
        }
        const int selected = std::clamp(selected_index_in_page, 0, current_page_count() - 1);
        return current_page_start() + selected == item_total_count - 1;
    }
};
// candidate_ui belongs to the IPC worker thread, which rebuilds and destroys its vectors while the UI thread paints;
// the handoff is an asynchronous PostMessage, so nothing serialises the two. The worker therefore copies each finished
// page into one of these immutable snapshots and publishes it atomically, and every UI-thread reader (candidate
// presenter and its mouse callbacks) loads a snapshot once and reads only from that copy.
struct CandidatePageSnapshot
{
    std::vector<CandidateViewItem> page_views;
    std::vector<std::wstring> page_words;
    std::vector<std::wstring> page_glosses;
    std::wstring candidate_string;
    int page_index = 0;
    // 这一页第一个候选的绝对下标。横排固定宽度时各页个数不等，不能再用 page_index * page_size 推。
    int page_start = 0;
    int selected_index_in_page = 0;
    // V 模式的候选按字母选（a 是第一个），左侧标签跟着换；其余模式仍是 1..9。
    bool letter_labels = false;
    // page_count mirrors current_page_count() and page_item_count mirrors cur_page_item_cnt. Both are carried because
    // the height estimate prefers the derived count and only falls back to the rendered one.
    int page_count = 0;
    int page_item_count = 0;
    // 翻页箭头的可用状态。候选是分批展开的，满页的最后一页后面可能还能展开出下一页，
    // 所以满页且引擎还能展开首字母候选时下一页箭头保持可点；展开不了的末页满页置灰。
    bool has_previous_page = false;
    bool has_next_page = false;
    // 卷轴展开面板打开时（candidate_expand_panel_open）才填：当前页之后的候选显示文字，
    // 第一个的绝对下标是 expanded_start。点选时连同文字一起交回工作线程核对。
    std::vector<std::wstring> expanded_words;
    int expanded_start = 0;
    // 英文候选模式里停靠在候选窗旁的 DR Dict 弹窗要显示的词（高亮的英文候选，小写）；为空时收起弹窗。
    // 界面线程放好候选窗后连同卡片位置交给 DrDictDock。
    std::wstring dr_dict_dock_word;
    // Generation stamped by the worker at publish time. The UI thread echoes this exact value back
    // after painting, which is what lets a selection distinguish "what the user sees" from "what
    // the worker has just rebuilt".
    std::uint64_t generation = 0;
};

using CandidatePageSnapshotPtr = std::shared_ptr<const CandidatePageSnapshot>;

inline std::mutex &CandidatePageSnapshotMutex()
{
    static std::mutex mutex;
    return mutex;
}

inline CandidatePageSnapshotPtr &CandidatePageSnapshotStorage()
{
    static CandidatePageSnapshotPtr snapshot = std::make_shared<const CandidatePageSnapshot>();
    return snapshot;
}

inline CandidatePageSnapshotPtr LoadCandidatePageSnapshot()
{
    std::lock_guard lock(CandidatePageSnapshotMutex());
    return CandidatePageSnapshotStorage();
}

inline void PublishCandidatePageSnapshot(CandidatePageSnapshotPtr snapshot)
{
    std::lock_guard lock(CandidatePageSnapshotMutex());
    CandidatePageSnapshotStorage() = std::move(snapshot);
}

inline void ClearCandidatePageSnapshot()
{
    PublishCandidatePageSnapshot(std::make_shared<const CandidatePageSnapshot>());
}
} // namespace Global

namespace GlobalSettings
{
//
// 支持的 TSF 预编辑格式，这里是为了和 TSF 端进行同步
//  - raw: 原始按键序列
//  - pinyin: 分词后的拼音序列
//  - empty: 行内不显示预编辑
//  - cand: 当前高亮的候选词序列（预留）
//
namespace TsfPreeditStyle
{
constexpr std::string_view Raw = "raw";
constexpr std::string_view Pinyin = "pinyin";
constexpr std::string_view Empty = "empty";
constexpr std::string_view Cand = "cand";
} // namespace TsfPreeditStyle

inline bool isKnownTsfPreeditStyle(std::string_view style)
{
    return style == TsfPreeditStyle::Raw || style == TsfPreeditStyle::Pinyin || style == TsfPreeditStyle::Empty;
}

inline std::string normalizeTsfPreeditStyle(std::string_view style)
{
    if (style == TsfPreeditStyle::Pinyin || style == TsfPreeditStyle::Empty)
    {
        return std::string(style);
    }
    return std::string(TsfPreeditStyle::Raw);
}

inline std::string &tsfPreeditStyleStorage()
{
    static std::string style = std::string(TsfPreeditStyle::Raw); // 默认的原始按键序列
    return style;
}

inline const std::string &getTsfPreeditStyle()
{
    return tsfPreeditStyleStorage();
}

inline void setTsfPreeditStyle(std::string_view newStyle)
{
    tsfPreeditStyleStorage() = normalizeTsfPreeditStyle(newStyle);
}
} // namespace GlobalSettings
