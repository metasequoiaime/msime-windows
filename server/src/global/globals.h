#pragma once
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <tuple>
#include <utility>
#include <vector>
#include <windows.h>
#include "engine/core/word_item.h"
#include "ipc/candidate_render_sync.h"
#include "window/candidate_view_model.h"

namespace GlobalIme
{
inline std::wstring AppName = L"metasequoiaime";
inline std::wstring ServerName = L"metasequoiaime";
inline std::unordered_set<WCHAR> PUNC_SET = {
    L'`', //
    L'!', //
    L'@', //
    L'#', //
    L'$', //
    L'%', //
    L'^', //
    L'&', //
    L'*', //
    L'(', //
    L')', //
    // L'-',  //
    L'_', //
    // L'=',  //
    // L'+',  //
    L'[',  //
    L']',  //
    L'\\', //
    L';',  //
    L':',  //
    L'\'', //
    L'"',  //
    L',',  //
    L'<',  //
    L'.',  //
    L'>',  //
    L'?'   //
};

struct CreatingWordState
{
    std::string preedit;
    std::string pinyin;
    std::string word;
    // 已选各段选中时实际显示的文字拼起来的串。与 word 同处累积；不做简转繁时与 word 相同。
    // word 仍是简体底词，造词落库用它。
    std::string output_text;
    // 已选的每一段显示的都是它底词的整词第一写法（判定见 FanyImeIpc::ChosenTextOf），且每一段选中时的字形
    // 都与 first_segment_character_set 相同。与 output_text 同处更新，变成 false 之后不再变回 true。
    bool all_first_spellings = true;
    // 第一段选中时的字形（"traditional" 或 "simplified"）；还没选过段时是空串。
    std::string first_segment_character_set;
    // 已选各段选中时的字形都相同。变成 false 之后不再变回 true。
    bool all_segments_same_character_set = true;
    // 前缀的输出文字（规则见 FanyImeIpc::ChosenTextForOutput）。工作线程在每段选中后写（ProcessSelectionKey），
    // 撤回快照恢复时随整个结构一起回来。读方：工作线程上的造词中间态管道载荷、语言切换键与 TSF 行内预编辑
    // （GetTsfPreedit），界面线程上的候选窗预编辑（GetPreedit）。界面线程不碰会话与转换器，所以算好存成字段。
    std::string prefix_text;
    bool active = false;
    // 已选的每一段都是第 1 页第 1 位。首词命中率按整次上屏记账，任一段没选首位就不算命中。
    bool all_segments_first = true;

    void clear()
    {
        preedit.clear();
        pinyin.clear();
        word.clear();
        output_text.clear();
        all_first_spellings = true;
        first_segment_character_set.clear();
        all_segments_same_character_set = true;
        prefix_text.clear();
        active = false;
        all_segments_first = true;
    }
};

struct CreatingWordSnapshot
{
    // Raw spelling the selection consumed, in the user's original form. It is the
    // raw the engine returns to when the last selected segment is retracted.
    std::string consumed_raw_input_with_cases;
    // The word accumulated before that selection. On the first selection this is
    // an inactive empty state, so retracting it leaves a plain pinyin composition.
    CreatingWordState previous_creating_word;
    // Absolute candidate position (page * page_size + index_in_page) the user
    // picked for this segment. Retraction re-highlights that item on the rebuilt
    // page, so the next key can re-pick or change it without hunting (Rime's
    // reopen "keeps selection"). -1 when unknown.
    int selected_absolute_index = -1;
    // Normalized prefix the picked page was built for (see
    // FanyImeIpc::NormalizeCandidatePagePrefix). The rebuilt page only holds the
    // same items when it decodes the same prefix; the retraction compares the two
    // before re-applying the recorded position.
    std::string selected_page_prefix;
    // Rime's selected_before_editing: a character typed after this selection
    // locks it, and Backspace then goes back to deleting characters so the new
    // input stays editable. Caret moves deliberately do not set it -- the caret
    // may stand anywhere, retraction still wins.
    bool raw_edited_after_selection = false;
    // Restored after the current suffix, separately from the consumed prefix.
    std::string consumed_terminal_helpcode_with_cases;
};

// One-shot hand-off from restore_last_selection to the frame builder: the
// recorded candidate position plus the page it belongs to, so the caller only
// re-highlights after rebuilding a page with the same prefix.
struct RestoredSelectionHighlight
{
    int absolute_index = -1;
    std::string page_prefix;
};

struct CompositionState
{
    bool japanese_romaji = false;
    bool japanese_kana = false;
    bool temporary_japanese = false;
    bool japanese_minus_guard = false;
    std::string segmented_pinyin;
    // 双拼会话的原串切分与转换后的全拼切分，给外观里「双拼显示全拼」两个开关用。只在
    // shuangpin_forms_source 仍等于 segmented_pinyin 时有效：特殊模式、英文模式等改写了
    // segmented_pinyin 的组合会让它们自动失效。
    std::string shuangpin_raw_segmentation;
    std::string shuangpin_quanpin_segmentation;
    std::string shuangpin_forms_source;
    std::string raw_input_with_cases;
    size_t caret_position = 0;
    CreatingWordState creating_word;
    // One entry per selection that entered the creating-word state, newest last.
    // Retracting pops the newest entry and restores it, which is why an empty
    // history must disable retraction entirely.
    std::vector<CreatingWordSnapshot> selection_history;
    // One-shot hand-off: the absolute candidate position the newest restore wants
    // re-highlighted after the caller rebuilds the page, recorded with the page
    // prefix it belongs to. Set by restore_last_selection, consumed (and reset)
    // by the caller.
    RestoredSelectionHighlight restored_selection_highlight;
    // 直接辅助码下用 ; 进入末尾辅助码时整理前的原串，和整理后的整串（纯双拼 + 末尾段开头）。退格删掉这个
    // 末尾段开头时，raw 仍等于 direct_end_trigger_rewritten 才恢复原串；之后再改过前面就只删这一个字符。
    std::string direct_end_trigger_original;
    std::string direct_end_trigger_rewritten;

    void clear_direct_end_trigger()
    {
        direct_end_trigger_original.clear();
        direct_end_trigger_rewritten.clear();
    }

    // 翻页键触发辅助码（engine/contracts/paging_helpcode.h）。按下开着的翻页键时记下当时的输入串：之后的字母只有
    // 在输入串还是这一串（没再敲、没选词、没撤回）、且当前不在第一页时才进辅助码。高亮上下移动不清它。
    std::string paging_helpcode_armed_raw;
    // 进了辅助码之后：改写前的输入串（万象式直接辅助码下还带着各音节的辅码）、改写后的整串，以及当时停在的那一页
    // 与高亮。退格删掉这个辅码、输入串仍等于 paging_helpcode_rewritten 时，回到改写前的输入串与那一页。
    std::string paging_helpcode_original;
    std::string paging_helpcode_rewritten;
    RestoredSelectionHighlight paging_helpcode_highlight;

    void clear_paging_helpcode()
    {
        paging_helpcode_armed_raw.clear();
        paging_helpcode_original.clear();
        paging_helpcode_rewritten.clear();
        paging_helpcode_highlight = {};
    }

    void clear()
    {
        japanese_romaji = false;
        japanese_kana = false;
        temporary_japanese = false;
        japanese_minus_guard = false;
        segmented_pinyin.clear();
        shuangpin_raw_segmentation.clear();
        shuangpin_quanpin_segmentation.clear();
        shuangpin_forms_source.clear();
        raw_input_with_cases.clear();
        caret_position = 0;
        creating_word.clear();
        selection_history.clear();
        restored_selection_highlight = {};
        clear_direct_end_trigger();
        clear_paging_helpcode();
    }

    void clear_creating_word()
    {
        // The composition is still alive (a longer phrase is possible), so the
        // selection history stays; only the finished word resets.
        creating_word.clear();
    }

    // Record the state the user is leaving when a selection continues the word.
    // An empty raw spelling means the candidate came from a source that consumed
    // no typed input, so there is nothing this selection could ever retract.
    // selected_absolute_index is where the picked candidate sat in the
    // pre-selection list (page * page_size + index_in_page) and
    // selected_page_prefix is the normalized prefix that list was built for, so a
    // restore can re-highlight that item once it rebuilt the same page.
    void push_selection_snapshot(const std::string &consumed_raw_input_with_cases, int selected_absolute_index = -1,
                                 const std::string &selected_page_prefix = std::string(),
                                 const std::string &consumed_terminal_helpcode_with_cases = std::string())
    {
        if (consumed_raw_input_with_cases.empty())
        {
            return;
        }
        selection_history.push_back({consumed_raw_input_with_cases, creating_word, selected_absolute_index,
                                     selected_page_prefix, false, consumed_terminal_helpcode_with_cases});
    }

    // Typing a character after a selection locks the newest snapshot: Backspace
    // must then keep deleting the freshly typed input instead of retracting the
    // selection out from under it (Rime's selected_before_editing guard). Only
    // the newest snapshot is tagged, matching Rime: a restore pops it and the
    // snapshot below becomes the newest untagged decision again.
    void note_raw_inserted()
    {
        if (!selection_history.empty())
        {
            selection_history.back().raw_edited_after_selection = true;
        }
    }

    bool last_selection_raw_edited() const
    {
        return !selection_history.empty() && selection_history.back().raw_edited_after_selection;
    }

    bool has_shuangpin_forms() const
    {
        return !shuangpin_quanpin_segmentation.empty() && shuangpin_forms_source == segmented_pinyin;
    }

    RestoredSelectionHighlight take_restored_selection_highlight()
    {
        RestoredSelectionHighlight highlight = std::move(restored_selection_highlight);
        restored_selection_highlight = {};
        return highlight;
    }

    // Restore the newest snapshot: the raw spelling that selection consumed, the
    // word accumulated before it, and the previously picked candidate position.
    // Returns false when there is nothing to retract.
    //
    // One placement rule regardless of the caret: the spelling goes back in front
    // of the current suffix (raw only ever holds what follows the newest
    // selection), and the caret shifts by the restored prefix length, keeping its
    // distance to the suffix. That is Rime's "input grows, the caret does not
    // move" translated to this shrinking-raw model: caret 0 (standing behind the
    // word) lands at the end of the restored word, caret at the end of the raw
    // stays at the end. A separately consumed terminal helpcode goes after the
    // current suffix; only a caret at its end follows the restored helpcode.
    bool restore_last_selection()
    {
        if (selection_history.empty())
        {
            return false;
        }
        CreatingWordSnapshot snapshot = std::move(selection_history.back());
        selection_history.pop_back();
        const std::size_t restored_length = snapshot.consumed_raw_input_with_cases.size();
        if (!snapshot.consumed_terminal_helpcode_with_cases.empty())
        {
            caret_position = (std::min)(caret_position, raw_input_with_cases.size());
        }
        const bool caret_at_end = caret_position == raw_input_with_cases.size();
        raw_input_with_cases.insert(0, snapshot.consumed_raw_input_with_cases);
        caret_position += restored_length;
        raw_input_with_cases += snapshot.consumed_terminal_helpcode_with_cases;
        if (caret_at_end)
        {
            caret_position += snapshot.consumed_terminal_helpcode_with_cases.size();
        }
        creating_word = std::move(snapshot.previous_creating_word);
        restored_selection_highlight = {snapshot.selected_absolute_index, std::move(snapshot.selected_page_prefix)};
        return true;
    }

    // Drop the newest snapshot without restoring its spelling: the accumulated
    // word returns to its pre-selection state while the raw stays empty. This is
    // the Ctrl+Backspace semantics for a selected segment -- the user asked to
    // delete it, not to edit its pinyin again -- so candidates are not rebuilt
    // from the consumed input. Returns false when there is nothing to drop.
    bool drop_last_selection()
    {
        if (selection_history.empty())
        {
            return false;
        }
        CreatingWordSnapshot snapshot = std::move(selection_history.back());
        selection_history.pop_back();
        creating_word = std::move(snapshot.previous_creating_word);
        return true;
    }
};

inline CompositionState composition;
} // namespace GlobalIme

namespace CandidateUi
{
inline std::string NumHanSeparator = " "; // Number and Hanzi separator
} // namespace CandidateUi

namespace Global
{
inline LONG INVALID_Y = -100000;

// Candidate pages are published by the IPC worker thread but painted by the UI thread. The worker
// stamps every published page (candidate_page_generation), the UI echoes back the generation it
// actually painted (rendered_candidate_page_generation), and a digit/space selection waits for that
// echo before settling against page_words. Without it, pin-frequency reorders the page between
// publish and paint and the selection commits a candidate the user never saw. 0 means "nothing
// published/rendered yet".
inline std::atomic<std::uint64_t> candidate_page_generation{0};
inline std::atomic<std::uint64_t> rendered_candidate_page_generation{0};
// Mirrors ::is_global_wnd_cand_shown so the worker thread can cheaply tell whether an on-screen
// candidate list exists. Kept in lockstep at every write site of the plain flag.
inline std::atomic<bool> candidate_window_rendered_visible{false};
// 候选窗的卷轴展开面板是否打开。界面线程写，工作线程发布候选页时据此决定要不要附带后续候选。
inline std::atomic<bool> candidate_expand_panel_open{false};
// Wakes a selection waiting for the render echo the moment it lands. Polling with sleep_for(1ms)
// sleeps a whole timer tick (~15.6ms by default, worse on battery), which turned a short paint lag
// into a 30-47ms stall inside the TSF reply budget. The mutex only orders the store against the
// waiter's predicate check so a notification cannot slip in between.
inline std::mutex candidate_render_mutex;
inline std::condition_variable candidate_render_cv;

inline void PublishRenderedCandidatePageGeneration(std::uint64_t generation)
{
    {
        std::lock_guard lock(candidate_render_mutex);
        rendered_candidate_page_generation.store(
            FanyImeIpc::AdvanceRenderedCandidateGeneration(
                rendered_candidate_page_generation.load(std::memory_order_relaxed), generation),
            std::memory_order_release);
    }
    candidate_render_cv.notify_all();
}

inline void SetCandidateWindowRenderedVisible(bool visible)
{
    {
        std::lock_guard lock(candidate_render_mutex);
        candidate_window_rendered_visible.store(visible, std::memory_order_relaxed);
    }
    candidate_render_cv.notify_all();
}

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
inline CandidateUiState candidate_ui;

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

//
// 云候选
//
struct CloudCandidate
{
    bool added = false;
    std::string word;
    std::string pinyin;
};
inline CloudCandidate cloud_candidate;
struct AiCandidate
{
    bool added = false;
    std::string word;
    std::string pinyin;
};
inline AiCandidate ai_candidate;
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
