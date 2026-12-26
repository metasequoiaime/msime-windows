#include "ipc/event_listener_internal.h"
#include "ipc/input_key_policy.h"
#include "ipc/key_behaviors.h"
#include "typing/key_rules.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <variant>
#include <vector>

using namespace event_listener_detail;

namespace
{
struct RawEdit
{
    typing::TypingSession &session;
    typing::Composition &composition;
    std::string raw;
    bool client_supports_restore;
    bool composition_restored = false;
    // A spelling emptied by a segment Backspace keeps the creating-word
    // state alive with the word alone (PRD R3), so the empty-raw cleanup has to
    // know this key produced that state on purpose.
    bool keep_creating_word_after_empty_raw = false;
};

bool KeepsWordOnceEmptied(const RawEdit &edit)
{
    return edit.raw.empty() && FanyImeIpc::ShouldKeepCreatingWordAfterRawEmptied(
                                   edit.composition.creating_word.active, IsUiLessMode(), edit.client_supports_restore,
                                   edit.composition.selection_history.size());
}

// R2/R10：光标前缀重算总门控（与 Ctrl+Backspace / Ctrl+方向同一谓词族）。未协商、
// UILess、专用英文、特殊模式组合一律维持整串转换，光标只是显示层插入点。
// 箭头与 Ctrl+方向路径不改 raw、没有 pending 序列，喂完光标重解一次即可。串尾
// 也必须显式喂：引擎 caret_ 只在 set_pinyin_sequence 触发的 apply_pending_sequence
// 里复位，箭头路径绕过它——串尾不喂 nullopt（与 set_caret(size) 在量化边界上等
// 价）会残留上一次前缀激活的 caret_，候选停在旧前缀上、空格结算走错前缀路径（R7）。
void ResegmentByCaret(const RawEdit &edit, bool caret_resegmentation)
{
    if (!caret_resegmentation)
    {
        return;
    }
    edit.session.Engine()->set_caret(edit.composition.caret_position < edit.raw.size()
                                         ? std::optional<std::size_t>(edit.composition.caret_position)
                                         : std::nullopt);
    edit.session.Engine()->recompute_candidates();
}

// Ctrl+Left / Ctrl+Right jump the caret by one segmentation unit instead of
// one character, consuming the same engine boundaries Ctrl+Backspace
// deletes. The Server owns the unit model, so it moves the authoritative
// caret and answers with CompositionRestored; TSF only applies that caret.
// Everything unnegotiated, UILess or unit-less keeps the single-character
// move below, so both sides agree on when the jump happens.
bool JumpCaretByUnit(typing::CaretTarget to, RawEdit &edit)
{
    if (!edit.client_supports_restore || IsUiLessMode() || edit.session.english_input_mode() ||
        IsSpecialModeCompositionActive(edit.raw))
    {
        return false;
    }
    const std::vector<std::size_t> boundaries = edit.session.Engine()->segment_raw_boundaries();
    if (boundaries.empty())
    {
        return false;
    }
    auto &caret = edit.composition.caret_position;
    caret = to == typing::CaretTarget::Previous ? FanyImeIpc::PreviousSegmentBoundary(boundaries, caret)
                                                : FanyImeIpc::NextSegmentBoundary(boundaries, caret);
    edit.composition_restored = true;
    return true;
}

// Home / End: TSF moves its own caret to the same edge, as it does for plain Left / Right.
void MoveCompositionCaret(const typing::MoveCaret &move, RawEdit &edit)
{
    if (move.by_unit && JumpCaretByUnit(move.to, edit))
    {
        return;
    }
    auto &caret = edit.composition.caret_position;
    switch (move.to)
    {
    case typing::CaretTarget::Previous:
        if (caret > 0)
            --caret;
        break;
    case typing::CaretTarget::Next:
        if (caret < edit.raw.size())
            ++caret;
        break;
    case typing::CaretTarget::Start:
        caret = 0;
        break;
    case typing::CaretTarget::End:
        caret = edit.raw.size();
        break;
    }
}

void EraseBeforeCaret(RawEdit &edit)
{
    if (edit.composition.caret_position > 0)
    {
        edit.raw.erase(edit.composition.caret_position - 1, 1);
        --edit.composition.caret_position;
    }
}

// 删的是翻页后敲进来的辅码：回到进辅助码之前的输入串（万象式直接辅助码下连同各音节的辅码），候选回到当时
// 停的那一页与高亮，接着敲字母仍进辅助码。之后又改过输入串就只按下面照常删一个字符。
bool ReturnToSpellingBeforePagingHelpcode(RawEdit &edit)
{
    auto &composition = edit.composition;
    if (!edit.session.paging_helpcode_request() || composition.paging_helpcode_original.empty() ||
        edit.raw != composition.paging_helpcode_rewritten || composition.caret_position != edit.raw.size())
    {
        return false;
    }
    edit.raw = composition.paging_helpcode_original;
    composition.caret_position = edit.raw.size();
    composition.restored_selection_highlight = composition.paging_helpcode_highlight;
    composition.clear_paging_helpcode();
    composition.paging_helpcode_armed_raw = edit.raw;
    edit.composition_restored = true;
    return true;
}

// 删的是进入末尾辅助码的那个引导键：前面还是当时整理出的样子就恢复整理前的原串（句中辅码重新生效），
// 否则只删光标前的一个字符。两种结果都回 CompositionRestored，TSF 照着重建，自己不删。
void UndoDirectEndTrigger(RawEdit &edit)
{
    auto &composition = edit.composition;
    if (!composition.direct_end_trigger_original.empty() && edit.raw == composition.direct_end_trigger_rewritten)
    {
        edit.raw = composition.direct_end_trigger_original;
        composition.caret_position = edit.raw.size();
    }
    else
    {
        EraseBeforeCaret(edit);
    }
    composition.clear_direct_end_trigger();
    edit.composition_restored = true;
    edit.keep_creating_word_after_empty_raw = KeepsWordOnceEmptied(edit);
}

// Ctrl+Backspace deletes one segmentation unit (one character's pinyin)
// instead of one character. The boundaries are the engine's, so TSF
// cannot mirror the deletion: it rebuilds from the CompositionRestored
// reply, and everything unnegotiated or unit-less falls back to the
// ordinary single-character behavior.
void EraseUnit(RawEdit &edit)
{
    auto &composition = edit.composition;
    if (!edit.client_supports_restore || IsUiLessMode() || edit.session.english_input_mode() ||
        IsSpecialModeCompositionActive(edit.raw))
    {
        return;
    }
    if (FanyImeIpc::ShouldDropCreatingWordSegment(composition.creating_word.active, IsUiLessMode(),
                                                  edit.client_supports_restore, composition.caret_position,
                                                  composition.selection_history.size()))
    {
        // R3: nothing is left before the caret, so the key removes the last
        // selected segment itself. Its spelling is discarded -- unlike the
        // retraction below the user asked to delete the segment, not to
        // edit its pinyin again -- and the raw stays empty.
        edit.composition_restored = composition.drop_last_selection();
        edit.keep_creating_word_after_empty_raw = edit.composition_restored && composition.creating_word.active;
        return;
    }
    const std::vector<std::size_t> boundaries = edit.session.Engine()->segment_raw_boundaries();
    const std::size_t start = FanyImeIpc::PreviousSegmentBoundary(boundaries, composition.caret_position);
    if (start < composition.caret_position)
    {
        edit.raw.erase(start, composition.caret_position - start);
        composition.caret_position = start;
        FanyImeIpc::DropDanglingSegmentDelimiter(edit.raw, start);
        edit.composition_restored = true;
        // Emptying the raw does not end the word: the accumulated
        // segments stay on screen and the next Ctrl+Backspace drops one
        // of them (R3).
        edit.keep_creating_word_after_empty_raw = KeepsWordOnceEmptied(edit);
    }
}

// This Backspace must not also delete the character: the retraction
// removes the segment and restores its raw spelling instead. The
// restore is state only -- the engine sequence, its candidates and
// the restored-caret prefix are applied exactly once by ApplyRawToEngine,
// so nothing here may rebuild them; a helper that did cost
// a second full candidate query on every retraction.
void RetractLastSelection(RawEdit &edit)
{
    auto &composition = edit.composition;
    // The visible R marker is not part of the engine spelling being restored.
    composition.raw_input_with_cases = edit.raw;
    edit.composition_restored = composition.restore_last_selection();
    if (edit.composition_restored)
    {
        // The retraction already replaced the raw, the word and the
        // caret; the local copy must follow it so ApplyRawToEngine
        // re-applies the restored sequence with its caret prefix
        // recompute instead of clobbering it with the stale raw.
        edit.raw = composition.raw_input_with_cases;
    }
}

void EraseBackwardFromCaret(const typing::EraseBackward &erase, RawEdit &edit)
{
    auto &composition = edit.composition;
    if (!erase.by_unit && edit.client_supports_restore && !IsUiLessMode())
    {
        if (ReturnToSpellingBeforePagingHelpcode(edit))
        {
            return;
        }
        if (edit.session.direct_end_trigger_request())
        {
            UndoDirectEndTrigger(edit);
            return;
        }
    }
    if (erase.by_unit)
    {
        EraseUnit(edit);
    }
    if (edit.composition_restored)
    {
        return;
    }
    if (FanyImeIpc::ShouldRetreatCreatingWordSelection(
            composition.creating_word.active, IsUiLessMode(), edit.client_supports_restore, edit.raw.size(),
            composition.selection_history.size(), composition.last_selection_raw_edited() && !erase.japanese))
    {
        RetractLastSelection(edit);
    }
    else if (composition.caret_position > 0)
    {
        EraseBeforeCaret(edit);
        // Deleting the last raw character must not take the accumulated word
        // down with it: the composition stays alive showing the selected
        // segments alone -- the same R3 state a segment Backspace produces --
        // and the reply tells the client to keep composing instead of
        // cancelling. The next Backspace then retracts the newest selection
        // from that empty raw (the empty-raw override of the edit lock)
        // rather than discarding everything the user picked.
        edit.keep_creating_word_after_empty_raw = KeepsWordOnceEmptied(edit);
    }
}

void TakeRewrittenSpelling(const std::string &rewritten, RawEdit &edit)
{
    edit.raw = rewritten;
    edit.composition.caret_position = edit.raw.size();
    edit.composition.note_raw_inserted();
    edit.composition_restored = true;
}

// 翻页后敲的字母进辅助码：输入串改写成「前面的输入 + 末尾段」，记下改写前的串和当时的页，删掉这个辅码时
// 回得去。改写由 CompositionRestored 带给 TSF。
void EnterPagingHelpcode(const std::string &rewritten, RawEdit &edit)
{
    auto &composition = edit.composition;
    const auto &ui = edit.session.candidate_list().ui;
    composition.paging_helpcode_highlight = {
        ui.page_start(ui.page_index) + (std::max)(0, ui.selected_index_in_page),
        FanyImeIpc::NormalizeCandidatePagePrefix(edit.raw, edit.session.Engine()->prefix_end())};
    composition.paging_helpcode_original = edit.raw;
    composition.paging_helpcode_rewritten = rewritten;
    composition.paging_helpcode_armed_raw.clear();
    TakeRewrittenSpelling(rewritten, edit);
}

// 直接辅助码下用引导键进入末尾辅助码：各音节上的辅码删掉，整串改写成「纯双拼 + 末尾段开头」，记下
// 原串供删掉这个引导键时恢复。改写由 CompositionRestored 带给 TSF。
void EnterEndHelpcode(const std::string &rewritten, RawEdit &edit)
{
    edit.composition.direct_end_trigger_original = edit.raw;
    edit.composition.direct_end_trigger_rewritten = rewritten;
    TakeRewrittenSpelling(rewritten, edit);
}

// U 模式里引号、分号、斜杠、大写字母这些键不能在这里吞掉：TSF 已经把它们当输入键记进了
// 自己的按键缓冲，吞掉又不发 CompositionRestored 重同步，两侧的串和光标就会错位，之后的
// 退格删的也不是同一个字符。照常插入，拆字查询对含非 a-z 的码返回空候选即可。
// 返回 false：光标两侧已经有分隔符，这颗引号整个不理。
bool InsertAtCaret(char input, RawEdit &edit)
{
    auto &composition = edit.composition;
    const std::size_t caret = composition.caret_position;
    if (input == '\'' &&
        ((caret > 0 && edit.raw[caret - 1] == '\'') || (caret < edit.raw.size() && edit.raw[caret] == '\'')))
    {
        return false;
    }
    edit.raw.insert(edit.raw.begin() + static_cast<std::ptrdiff_t>(caret), input);
    ++composition.caret_position;
    // Typing locks the newest selection (Rime's selected_before_editing):
    // Backspace must keep deleting these fresh characters instead of
    // retracting the selection out from under them. Caret moves never reach
    // here and deliberately do not lock.
    composition.note_raw_inserted();
    return true;
}

void ApplyRawToEngine(const RawEdit &edit, bool caret_resegmentation)
{
    auto &composition = edit.composition;
    if (edit.raw.empty() && !edit.keep_creating_word_after_empty_raw)
    {
        // Without a kept state, TSF cancels the whole composition as soon as the
        // last remaining character is gone, so the accumulated word and the
        // snapshots a later Backspace could retract from must not survive here:
        // they would let a fresh pinyin composition retract a segment of the
        // previous one. Both Backspaces that legitimately empty the raw keep them
        // on purpose instead: the segment one through R3, the plain one because
        // its reply tells the client to keep composing with the word alone.
        composition.clear_creating_word();
        composition.selection_history.clear();
    }

    edit.session.Engine()->set_pinyin_sequence(edit.raw);
    edit.session.Engine()->set_pinyin_sequence_with_cases(edit.raw);
    // 五笔会把普通码的原样串裁成四码；T/V 模式的串得原样留着，形状判定才读得到，
    // 其中的字母也不能被当成码去查表、自动上屏或顶字（Tdate 归一出 tdat）。
    edit.session.Engine()->set_wubi_literal_input(IsWubiLiteralComposition(edit.raw));
    if (caret_resegmentation && composition.caret_position < edit.raw.size())
    {
        // apply_pending_sequence() 会复位引擎光标：先让新 raw 生效，再喂光标做前缀
        // 重解（R2/R6）。caret 在串尾时不进这里，上一次 recompute 就是现状整串解码
        // （R7 零回归）。
        edit.session.Engine()->recompute_candidates();
        edit.session.Engine()->set_caret(composition.caret_position);
        edit.session.Engine()->recompute_candidates();
    }
    else
    {
        edit.session.Engine()->recompute_candidates();
    }
    composition.raw_input_with_cases = edit.raw;
}
void TypeLetterKey(const typing::TypeLetter &letter, const typing::KeyRequest &request, RawEdit &edit)
{
    if (!request.paging_helpcode_rewrite)
    {
        InsertAtCaret(letter.value, edit);
        return;
    }
    const auto snapshot = FanyNamedPipe::TakeKeySnapshot(edit.session, request, edit.client_supports_restore);
    if (const auto rewritten = typing::PagingHelpcodeRewrite(request, snapshot))
    {
        EnterPagingHelpcode(*rewritten, edit);
    }
    else
    {
        InsertAtCaret(letter.value, edit);
    }
}
} // namespace

namespace FanyNamedPipe
{
bool ApplyCompositionChange(const typing::CompositionChange &change, const typing::KeyRequest &request,
                            typing::TypingSession &session, bool client_supports_restore)
{
    RawEdit edit{session, session.composition(), session.Engine()->get_pinyin_sequence_with_cases(),
                 client_supports_restore};
    auto &composition = edit.composition;
    // The R prefix makes display raw differ from engine raw even at a valid body-start caret.
    composition.caret_position =
        FanyImeIpc::ResolveCompositionCaret(composition.caret_position, composition.raw_input_with_cases, edit.raw,
                                            composition.InMode(typing::SpecialMode::TemporaryJapanese));
    composition.caret_position = (std::min)(composition.caret_position, edit.raw.size());

    const bool caret_resegmentation = FanyImeIpc::ShouldResegmentCompositionByCaret(
        client_supports_restore, IsUiLessMode(), session.english_input_mode(),
        IsSpecialModeCompositionActive(edit.raw));

    if (const auto *move = std::get_if<typing::MoveCaret>(&change))
    {
        MoveCompositionCaret(*move, edit);
        ResegmentByCaret(edit, caret_resegmentation);
        return edit.composition_restored;
    }

    if (const auto *erase = std::get_if<typing::EraseBackward>(&change))
    {
        EraseBackwardFromCaret(*erase, edit);
    }
    else if (std::holds_alternative<typing::EraseForward>(change))
    {
        if (composition.caret_position < edit.raw.size())
        {
            edit.raw.erase(composition.caret_position, 1);
        }
    }
    else if (const auto *end = std::get_if<typing::RewriteEndTrigger>(&change))
    {
        EnterEndHelpcode(end->raw, edit);
    }
    else if (const auto *insert = std::get_if<typing::InsertChar>(&change))
    {
        if (!InsertAtCaret(insert->value, edit))
        {
            return edit.composition_restored;
        }
    }
    else if (const auto *letter = std::get_if<typing::TypeLetter>(&change))
    {
        TypeLetterKey(*letter, request, edit);
    }
    ApplyRawToEngine(edit, caret_resegmentation);
    return edit.composition_restored;
}
} // namespace FanyNamedPipe
