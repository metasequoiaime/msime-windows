#pragma once

#include <algorithm>
#include <bitset>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "engine/contracts/v_mode_input.h"
#include "engine/core/scheme_type.h"
#include "typing/composition_view.h"

namespace typing
{
inline constexpr std::size_t CaretAfterReadout(std::size_t caret, bool temporary_japanese)
{
    return temporary_japanese ? caret + 1 : caret;
}

enum class SpecialMode
{
    Radical,
    DateTime,
    Emoji,
    Kaomoji,
    Symbol,
    Jianpin,
    English,
    TemporaryJapanese,
    JapaneseBracket,
    NumpadDigits,
    Count,
};

struct ShuangpinForms
{
    std::string raw;
    std::string quanpin;
};

struct EngineReadout
{
    SchemeType scheme = SchemeType::Quanpin;
    std::string raw_with_cases;
    std::string segmentation_with_cases;
    ShuangpinForms shuangpin_forms;
};

struct CompositionContext
{
    bool english_input_mode = false;
    FanyImeVModeInput::Trigger v_mode_trigger = FanyImeVModeInput::Trigger::Off;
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
    // （GetTsfPreedit），界面线程上的候选窗预编辑（FormatPreedit）。界面线程不碰会话与转换器，所以算好存成字段。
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
    // 这一段选中之前的 Composition::japanese_script_reading，撤回时和 previous_creating_word 一起还原。
    std::string previous_japanese_script_reading;
};

// One-shot hand-off from restore_last_selection to the frame builder: the
// recorded candidate position plus the page it belongs to, so the caller only
// re-highlights after rebuilding a page with the same prefix.
struct RestoredSelectionHighlight
{
    int absolute_index = -1;
    std::string page_prefix;
};

struct Composition
{
    bool japanese_romaji = false;
    bool japanese_kana = false;
    bool temporary_japanese = false;
    bool japanese_minus_guard = false;
    // 日语脚本转换（F6-F9）正在显示的文字对应的原始罗马音拼写。非空表示当前组合
    // 是转换结果，再次按 F6-F9 时以这段读音重新转换。
    std::string japanese_script_reading;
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

    void Reset()
    {
        japanese_romaji = false;
        japanese_kana = false;
        temporary_japanese = false;
        japanese_minus_guard = false;
        japanese_script_reading.clear();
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
        ClearModes();
    }

    void clear_creating_word()
    {
        // The composition is still alive (a longer phrase is possible), so the
        // selection history stays; only the finished word resets.
        creating_word.clear();
        japanese_script_reading.clear();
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
                                     selected_page_prefix, false, consumed_terminal_helpcode_with_cases,
                                     japanese_script_reading});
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
        japanese_script_reading = std::move(snapshot.previous_japanese_script_reading);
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
        japanese_script_reading = std::move(snapshot.previous_japanese_script_reading);
        return true;
    }

    void EnterMode(SpecialMode mode);
    bool InMode(SpecialMode mode) const;
    bool AnyModeEntered() const;
    void EnterJapaneseBracket(char key);
    char JapaneseBracketKey() const;
    bool JapaneseBracketActive() const;

    bool RadicalActive(const std::string &raw) const;
    bool DateTimeActive(const std::string &raw) const;
    bool EmojiActive(const std::string &raw) const;
    bool KaomojiActive(const std::string &raw) const;
    bool SymbolActive(const std::string &raw) const;
    bool JianpinActive(const std::string &raw) const;
    bool EnglishModeActive(const std::string &raw) const;
    bool EnglishModeHasInput(const std::string &raw) const;
    bool NumpadDigitsActive(const std::string &raw) const;
    static bool VModeActive(const std::string &raw, FanyImeVModeInput::Trigger trigger);
    bool SpecialModeActive(const std::string &raw, FanyImeVModeInput::Trigger trigger) const;
    bool WubiLiteral(const std::string &raw, FanyImeVModeInput::Trigger trigger) const;

    CompositionView View() const;

    void ApplyReadout(const EngineReadout &readout, const CompositionContext &context);
    void SyncShuangpinForms(const EngineReadout &readout, const CompositionContext &context);
    void KeepWordOnly();
    void EndAfterCommit();

  private:
    bool TypedTextModeActive(const std::string &raw, FanyImeVModeInput::Trigger trigger) const;
    void ClearModes();

    std::bitset<static_cast<std::size_t>(SpecialMode::Count)> modes_;
    char japanese_bracket_key_ = 0;
};
} // namespace typing
