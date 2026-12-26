#include "ipc/event_listener_internal.h"
#include "global/globals.h"
#include "ipc.h"
#include "ipc/input_key_policy.h"
#include "ipc/key_behaviors.h"
#include "session/session_factory.h"
#include "typing/preedit.h"

#include <optional>
#include <string>

using namespace event_listener_detail;

namespace
{
struct EditedComposition
{
    bool composition_restored = false;
    bool retreat_shape_before_key = false;
};

bool MovesCaret(const typing::Edit &edit)
{
    return std::holds_alternative<typing::MoveCaret>(edit.change);
}

bool SendsPreedit(const typing::Edit &edit)
{
    const bool types_text = std::holds_alternative<typing::TypeLetter>(edit.change) ||
                            std::holds_alternative<typing::InsertChar>(edit.change) ||
                            std::holds_alternative<typing::RewriteEndTrigger>(edit.change);
    return types_text && !edit.skips_preedit_reply;
}

std::optional<char> TypedLetter(const typing::CompositionChange &change)
{
    if (const auto *letter = std::get_if<typing::TypeLetter>(&change))
    {
        return letter->value;
    }
    const auto *insert = std::get_if<typing::InsertChar>(&change);
    if (insert && ((insert->value >= 'a' && insert->value <= 'z') || (insert->value >= 'A' && insert->value <= 'Z')))
    {
        return insert->value;
    }
    return std::nullopt;
}

// 顶字要的是「插入之前」的原始串长度与光标位置：ApplyCompositionChange 会把第五个字母插进
// 本地 raw 并把光标推到 5，之后再问就分不清「用户又敲了一个字母」和「本来就停在别处」。引擎
// 随后会把 raw 裁回四码，改串之前这一刻是唯一能区分两者的地方（raw 长 4 且光标
// 在末尾 = 用户正在往后打，不是回来改码）。
bool AtWubiCodeEnd(typing::TypingSession &session)
{
    if (!session.Engine())
    {
        return false;
    }
    const std::size_t size = session.Engine()->get_pinyin_sequence_with_cases().size();
    return size == typing::kWubiCompleteCodeLength && session.composition().caret_position == size;
}

enum class EditFrameKind
{
    None,
    Restored,
    Preedit,
    UiLessPage,
    UiLessCleared,
    CaretOnly,
};

EditFrameKind ChooseEditFrame(const typing::Edit &meaning, bool client_supports_restore, typing::TypingSession &session,
                              const EditedComposition &edited)
{
    const bool backspace = std::holds_alternative<typing::EraseBackward>(meaning.change);
    const bool deletes = backspace || std::holds_alternative<typing::EraseForward>(meaning.change);
    // The shape the key leaves behind: a Backspace that keeps the creating word
    // alive still owes the client's hold a frame even when nothing was restored
    // (a plain deletion behind the edit lock, or a no-op).
    const bool retreat_backspace_shape_after_key =
        backspace && FanyImeIpc::HasRetreatBackspaceShape(session.composition().creating_word.active, IsUiLessMode(),
                                                          client_supports_restore);

    if (meaning.restores_frame)
    {
        return EditFrameKind::Restored;
    }
    //
    // 普通的拼音字符，发送 preedit 到 TSF 端
    //
    if (SendsPreedit(meaning))
    {
        if (IsUiLessMode())
        {
            return EditFrameKind::UiLessPage;
        }
        return typing::CarriesPreedit(GlobalSettings::getTsfPreeditStyle(),
                                      session.composition().InMode(typing::SpecialMode::TemporaryJapanese),
                                      session.Engine()->current_scheme_type() == SchemeType::Quanpin)
                   ? EditFrameKind::Preedit
                   : EditFrameKind::None;
    }
    if (deletes || edited.composition_restored)
    {
        if (IsUiLessMode())
        {
            return session.Engine()->get_pinyin_sequence().empty() ? EditFrameKind::UiLessCleared
                                                                   : EditFrameKind::UiLessPage;
        }
        // Unlike an ordinary deletion, the retraction and the unit caret
        // jump are not mirrored by TSF on its own: for a deletion TSF
        // rebuilds its keystroke buffer from this payload, and for a jump
        // it applies the caret field. It must therefore be sent in both
        // preedit styles, and the trailing caret field pins the
        // authoritative caret.
        //
        // Every Backspace the client may be holding for gets this frame --
        // retreat, plain character deletion behind the edit lock, or a
        // no-op behind an empty history: the DLL arms its hold from the
        // creating-word mirror it saw before the key (word_for_creating_word),
        // and without this frame the default raw preedit style would send no
        // reply at all, burning the hold's full 50 ms timeout. The pre-key
        // shape keeps that promise for the Backspace that deletes the last
        // raw character and ends the word: the post-key shape is gone by
        // then, while the client is still holding. The payload then
        // describes the state the key left behind -- restored, unchanged, or
        // one character shorter when the caret deletion in
        // ApplyCompositionChange ran -- which is what the hold applies in
        // every outcome. The candidate page follows it below.
        if (FanyImeIpc::ShouldAnswerRetreatBackspace(edited.composition_restored, edited.retreat_shape_before_key,
                                                     retreat_backspace_shape_after_key))
        {
            return EditFrameKind::Restored;
        }
        if (GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Pinyin &&
            !session.Engine()->get_pinyin_sequence().empty())
        {
            return EditFrameKind::Preedit;
        }
    }
    else if (IsUiLessMode() && !MovesCaret(meaning))
    {
        return EditFrameKind::UiLessPage;
    }
    if (!MovesCaret(meaning))
    {
        return EditFrameKind::None;
    }
    return IsUiLessMode() ? EditFrameKind::UiLessPage : EditFrameKind::CaretOnly;
}

std::optional<FanyNamedPipe::KeyOutcome> AnswerEditFrame(EditFrameKind kind, const typing::Edit &meaning,
                                                         bool client_supports_restore,
                                                         const FanyNamedPipe::KeyOrigin &origin,
                                                         typing::TypingSession &session)
{
    using namespace FanyNamedPipe;
    const auto [client_id, activation_epoch, request_id] = origin;
    const auto show_window_after_bracket = [client_id, activation_epoch, request_id,
                                            letter_committed_bracket = meaning.bracket_committed] {
        if (!letter_committed_bracket)
        {
            return;
        }
        // TSF ends the bracket's composition and hides the window; the new composition needs it back.
        if (!IsUiLessMode())
        {
            ScopedKeyStage prepare_next_letter{client_id, activation_epoch, request_id, L"handle-candidates"};
            PrepareCandidateList(client_id, activation_epoch);
        }
        RequestShowCandidateWindow();
    };

    switch (kind)
    {
    case EditFrameKind::Restored:
        return Reply{Global::DataFromServerMsgType::CompositionRestored,
                     BuildCreateWordPipePayload(session.composition().raw_input_with_cases,
                                                session.composition().creating_word.prefix_text,
                                                session.composition().caret_position),
                     [origin, &session, is_caret_move = MovesCaret(meaning), client_supports_restore] {
                         {
                             ScopedKeyStage publish_restored{origin.client_id, origin.activation_epoch,
                                                             origin.request_id, L"handle-candidates"};
                             PublishRestoredCompositionCandidates(origin.client_id, origin.activation_epoch, session);
                         }
                         if (is_caret_move)
                         {
                             PublishCaretMove(origin, session, client_supports_restore);
                         }
                     }};
    case EditFrameKind::Preedit:
        return Reply{Global::DataFromServerMsgType::Preedit, GetTsfPreedit(), show_window_after_bracket};
    case EditFrameKind::UiLessPage: {
        ScopedKeyStage prepare_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
        PrepareCandidateList(client_id, activation_epoch);
        prepare_uiless.Stop();
        return UiLessPage{show_window_after_bracket};
    }
    case EditFrameKind::UiLessCleared:
        ClearState();
        return Reply{Global::DataFromServerMsgType::UiLessComposition, L"\t"};
    case EditFrameKind::CaretOnly:
        PublishCaretMove(origin, session, client_supports_restore);
        return NoReply{"移光标由 TSF 自己完成"};
    case EditFrameKind::None:
        show_window_after_bracket();
        break;
    }
    return std::nullopt;
}
} // namespace

namespace FanyNamedPipe
{
// Paging / selection must not bump async generations or re-apply cached
// cloud/AI results (that previously reset page_index and re-cached duplicates).
void UpdateAsyncLookups(const KeyOrigin &origin, typing::TypingSession &session)
{
    const auto [client_id, activation_epoch, request_id] = origin;
    const auto cloud_query_state = session.Engine()->get_cloud_query_state();
    if (!session.english_input_mode() &&
        !IsSpecialModeCompositionActive(session.Engine()->get_pinyin_sequence_with_cases()) &&
        cloud_query_state.should_query)
    {
        ScopedKeyStage cloud_query{client_id, activation_epoch, request_id, L"handle-async-query"};
        UpdateCloudInput(cloud_query_state.query_text, client_id, activation_epoch);
    }

    const bool ai_eligible = !session.english_input_mode() &&
                             !IsSpecialModeCompositionActive(session.Engine()->get_pinyin_sequence_with_cases()) &&
                             (session.Engine()->current_scheme_type() == SchemeType::Quanpin ||
                              session.Engine()->current_scheme_type() == SchemeType::Shuangpin) &&
                             session.Engine()->is_all_complete_pure_pinyin() &&
                             !session.Engine()->has_active_helpcode() && !session.composition().creating_word.active;
    ScopedKeyStage ai_query{client_id, activation_epoch, request_id, L"handle-async-query"};
    UpdateAiInput(ai_eligible ? session.Engine()->get_pinyin_segmentation() : std::string{}, client_id,
                  activation_epoch);
}

void PublishCaretMove(const KeyOrigin &origin, typing::TypingSession &session, bool client_supports_restore)
{
    const auto [client_id, activation_epoch, request_id] = origin;
    // R2/R4：前缀重算生效时光标移动会改变候选内容——前缀为空则收起候选窗，
    // 其余（含移回串尾）一律从引擎重读重建页面。移回串尾时引擎已按整串重算，
    // 但页面 items 还是旧前缀候选，只刷新页面会让那批旧候选参与结算（真机回归：
    // ni'hao'ya 右移回串尾后空格只上屏「你好」+「ya」）。整串解码（未启用或未协商）
    // 维持只刷新页面的现状（R7/AC8 零差异）。
    const std::string caret_raw = session.Engine()->get_pinyin_sequence_with_cases();
    const std::size_t prefix_end = session.Engine()->prefix_end();
    const bool caret_resegmentation = FanyImeIpc::ShouldResegmentCompositionByCaret(
        client_supports_restore, IsUiLessMode(), session.english_input_mode(),
        IsSpecialModeCompositionActive(caret_raw));
    switch (FanyImeIpc::ResolveCaretArrowCandidatePublish(caret_resegmentation, prefix_end, caret_raw.size()))
    {
    case FanyImeIpc::CaretArrowCandidatePublish::Hide:
        HideCandidateWindowAndDropItems();
        break;
    case FanyImeIpc::CaretArrowCandidatePublish::RebuildFromEngine:
        // 窗口可能因之前的前缀为空状态被收起（单音节后缀从 caret=0 右移两次），
        // 必须显式请求显示；PrepareCandidateList 末尾自带 RefreshCandidatePageUi(false)。
        {
            ScopedKeyStage prepare_arrow_rebuild{client_id, activation_epoch, request_id, L"handle-candidates"};
            PrepareCandidateList(client_id, activation_epoch);
        }
        RequestShowCandidateWindow();
        break;
    case FanyImeIpc::CaretArrowCandidatePublish::RefreshPageOnly: {
        ScopedKeyStage refresh_arrow_page{client_id, activation_epoch, request_id, L"handle-candidates"};
        RefreshCandidatePageUi(true);
    }
    break;
    }
}

void ReadBackComposition(typing::TypingSession &session)
{
    session.composition().ApplyReadout(ReadCompositionEngine(), CurrentCompositionContext());
}

KeyOutcome Perform(const typing::Edit &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session, FanyImeIpc::TopCommitHideLedger &top_commit_hides)
{
    const auto [client_id, activation_epoch, request_id] = origin;
    if (meaning.enter)
    {
        session.composition().EnterMode(*meaning.enter);
    }
    if (meaning.kind == typing::Edit::Kind::EnterTemporaryJapanese)
    {
        session.engine_sessions().EnterTemporary([reverse_r = meaning.reverse_input] {
            return CreateTemporaryInputSession(reverse_r ? SchemeType::Quanpin : SchemeType::JapaneseRomaji);
        });
        session.composition().EnterMode(typing::SpecialMode::TemporaryJapanese);
    }

    const bool client_supports_restore = request.client.composition_restore;
    const bool at_wubi_code_end = AtWubiCodeEnd(session);
    EditedComposition edited;
    if (meaning.kind == typing::Edit::Kind::DropTemporaryPrefix)
    {
        ClearState();
    }
    else if (meaning.kind == typing::Edit::Kind::Change)
    {
        // The client arms its Backspace reply hold from its own creating-word mirror,
        // which mirrors the state before this key. Capture that shape here so the
        // reply below can still answer a Backspace that ends the word (the post-key
        // shape is gone by then, and the hold would otherwise burn its full timeout).
        edited.retreat_shape_before_key =
            std::holds_alternative<typing::EraseBackward>(meaning.change) &&
            FanyImeIpc::HasRetreatBackspaceShape(session.composition().creating_word.active, IsUiLessMode(),
                                                 client_supports_restore);
        ScopedKeyStage engine_edit{client_id, activation_epoch, request_id, L"handle-engine"};
        edited.composition_restored = ApplyCompositionChange(meaning.change, request, session, client_supports_restore);
        // 横排候选左右键移的是光标：TSF 不再自己移，等 CompositionRestored 里的光标（原地不动也要回这一帧）。
        if (meaning.arrow_moves_caret)
        {
            edited.composition_restored = true;
        }
    }
    ReadBackComposition(session);

    if (const auto letter = TypedLetter(meaning.change); letter && !session.english_input_mode())
    {
        if (auto outcome = AutoCommitUniqueWubiCode(origin, session, top_commit_hides))
        {
            return std::move(*outcome);
        }
        if (at_wubi_code_end)
        {
            if (auto outcome = TopCommitWubiCode(*letter, origin, session, top_commit_hides))
            {
                return std::move(*outcome);
            }
        }
    }

    //
    // 先判断要不要触发云联想
    // 判断依据：
    //  - 拼音序列长度是偶数
    //  - 最后一个字符不是大写字母
    //
    if (meaning.lookup)
    {
        UpdateAsyncLookups(origin, session);
    }
    const EditFrameKind frame = ChooseEditFrame(meaning, client_supports_restore, session, edited);
    if (auto outcome = AnswerEditFrame(frame, meaning, client_supports_restore, origin, session))
    {
        return std::move(*outcome);
    }
    return NoReply{"其余的键 TSF 不等回复"};
}

KeyOutcome Perform(const typing::ForwardToEngine &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session)
{
    const auto [client_id, activation_epoch, request_id] = origin;
    const typing::KeyEvent &key = request.key;
    if (meaning.learn_word)
    {
        SessionOutlets().learning.EnqueueLearnEnteredEnglishWordTask(*meaning.learn_word);
    }
    ScopedKeyStage engine_forward{client_id, activation_epoch, request_id, L"handle-engine"};
    session.Engine()->handle_key(key.keycode, key.modifiers, key.wch);
    engine_forward.Stop();
    ReadBackComposition(session);
    UpdateAsyncLookups(origin, session);
    return NoReply{"其余的键 TSF 不等回复"};
}

// 在以下情况下，TSF 端会请求候选字符串
//  - 空格，会上屏第一个候选项
//  - 数字，会上屏相应序号对应的候选项
//
// 空格和数字键可能会触发造词，如果数字键上屏的汉字字符串所对应的拼音比实际的拼音要短的话，
// 那么，就可能会触发造词事件，那么，就要适时改变候选框的状态
KeyOutcome Perform(const typing::Select &meaning, const typing::KeyRequest &, const KeyOrigin &origin,
                   typing::TypingSession &session)
{
    const auto [client_id, activation_epoch, request_id] = origin;
    if (meaning.read_back)
    {
        ReadBackComposition(session);
    }
    ScopedKeyStage select{client_id, activation_epoch, request_id, L"handle-selection"};
    const typing::KeyReply selected =
        ProcessSelectionKey(meaning.keycode, client_id, activation_epoch, meaning.index_in_page);
    select.Stop();
    return Reply{selected};
}
} // namespace FanyNamedPipe
