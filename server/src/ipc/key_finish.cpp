#include "ipc/event_listener_internal.h"
#include "config/ime_config.h"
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
using typing::kWubiCompleteCodeLength;

// 真顶字与自动上屏的推送负载："<消费字符数>\t<上屏文本>"。TSF 拿这个数字裁自己的
// 组合缓冲，所以服务端看到的是四码、用户已抢敲第五个字母时，第五个字母不会被旧快照覆盖。
// 消费数就是五笔完整码的字母数（engine/schemes/wubi_scheme.h 的 kMaxCodeLength）。
std::wstring BuildWubiCommitAndContinuePayload(const std::wstring &text)
{
    return std::to_wstring(kWubiCompleteCodeLength) + L"\t" + text;
}

// Paging / selection must not bump async generations or re-apply cached
// cloud/AI results (that previously reset page_index and re-cached duplicates).
void UpdateAsyncLookups(const FanyNamedPipe::KeyOrigin &origin, typing::TypingSession &session)
{
    const auto [client_id, activation_epoch, request_id] = origin;
    const auto cloud_query_state = session.Engine()->get_cloud_query_state();
    if (!session.english_input_mode() &&
        !IsSpecialModeCompositionActive(session.Engine()->get_pinyin_sequence_with_cases()) &&
        cloud_query_state.should_query)
    {
        FanyNamedPipe::ScopedKeyStage cloud_query{client_id, activation_epoch, request_id, L"handle-async-query"};
        UpdateCloudInput(cloud_query_state.query_text, client_id, activation_epoch);
    }

    const bool ai_eligible = !session.english_input_mode() &&
                             !IsSpecialModeCompositionActive(session.Engine()->get_pinyin_sequence_with_cases()) &&
                             (session.Engine()->current_scheme_type() == SchemeType::Quanpin ||
                              session.Engine()->current_scheme_type() == SchemeType::Shuangpin) &&
                             session.Engine()->is_all_complete_pure_pinyin() &&
                             !session.Engine()->has_active_helpcode() && !session.composition().creating_word.active;
    FanyNamedPipe::ScopedKeyStage ai_query{client_id, activation_epoch, request_id, L"handle-async-query"};
    UpdateAiInput(ai_eligible ? session.Engine()->get_pinyin_segmentation() : std::string{}, client_id,
                  activation_epoch);
}
} // namespace

namespace FanyNamedPipe
{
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

std::optional<KeyOutcome> FinishKeystroke(const typing::KeystrokeTail &tail, const KeyOrigin &origin,
                                          typing::TypingSession &session,
                                          FanyImeIpc::TopCommitHideLedger &top_commit_hides,
                                          bool client_supports_restore, bool composition_restored,
                                          bool retreat_backspace_shape_before_key)
{
    const auto [client_id, activation_epoch, request_id] = origin;
    session.composition().ApplyReadout(ReadCompositionEngine(), CurrentCompositionContext());

    // 五笔四码唯一自动上屏：敲满四码且码表只给一个候选时，直接走与空格完全相同的提交路径，
    // 用户不必再按一次空格。判定只发生在字母键插入之后（ApplyCompositionEditKey）：
    // 退格、方向键、composition_restored 等路径都不会到这里，所以「打满第四键就上屏」只有
    // 这一个入口。开关默认开；关掉后组合停在四码上等用户选。两个开关作用在不同的按键上：
    // 本分支只看第四键（落键前 raw 是 3 码），下面的顶字分支只看第五键，第四键上不会互相影响。
    if (tail.wubi_letter && FanyImeIpc::ShouldAutoCommitCompleteWubiCode(GetConfiguredWubiFourCodeAutoCommit(),
                                                                         session.Engine()->wubi_unique_four_code(),
                                                                         session.composition().creating_word.active))
    {
        // 候选页是异步发布的：此刻 ui.items / ui.page_words 可能还停在第 3 码那一拍，而提交
        // 路径读的正是这两份数据。先按当前组合同步重建一次，否则会把上一拍的候选上屏。
        // forced_index_in_page = 0 让结算不进入渲染等待（与鼠标点击同类），自动上屏的语义
        // 是「这个码只有一个候选」，必须显式取 0 而不是跟随页内选择。
        ScopedKeyStage prepare_auto_commit{client_id, activation_epoch, request_id, L"handle-candidates"};
        PrepareCandidateList(client_id, activation_epoch);
        prepare_auto_commit.Stop();
        session.candidate_list().ui.select_first_on_page();
        ScopedKeyStage select_auto_commit{client_id, activation_epoch, request_id, L"handle-selection"};
        const typing::KeyReply selected =
            ProcessSelectionKey(VK_SPACE, client_id, activation_epoch, /*forced_index_in_page=*/0,
                                /*count_first_word=*/false, /*resolve_live_page=*/true);
        select_auto_commit.Stop();
        ScopedKeyStage push_auto_commit{client_id, activation_epoch, request_id, L"handle-worker-push"};
        if (selected.type == Global::DataFromServerMsgType::Normal)
        {
            // 真上屏只能靠 worker 管道推送：字母键在默认 raw 预编辑样式下不读请求-回复管道，
            // 回一帧 Normal 既不会上屏，还会被 TSF 当成「不属于本次请求」的帧缓存起来，
            // 而本函数返回前 Server 已经清掉组合，两边就此分叉。推送携带消费的 4 个字符，
            // TSF 裁自己的缓冲；快打时用户已多敲的字母因此不会被旧快照覆盖。
            if (SessionOutlets().reply.SendToTsfWorkerThreadClientViaNamedpipe(
                    client_id, activation_epoch,
                    Global::DataFromServerMsgTypeToTsfWorkerThread::CommitCandidateAndContinue,
                    BuildWubiCommitAndContinuePayload(session.candidate_list().ui.selected_text)))
            {
                ClearState();
                // 推送同样会引来 HideCandidateWnd；用户若已抢敲下一个字母，那时服务端组合
                // 就是这个字母，不能被这次 Hide 清掉。
                top_commit_hides.Note(client_id, activation_epoch, GetTickCount64());
            }
        }
        push_auto_commit.Stop();
        // UILess 与 pinyin 预编辑样式会为字母键等一帧回复（上限 50ms）：给它们一帧免得空等；
        // raw 样式不读回复，塞一帧反而变成死帧。
        if (IsUiLessMode() || GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Pinyin)
        {
            return Reply{selected};
        }
        return NoReply{"raw 预编辑样式不读字母键的回复"};
    }

    // 真顶字：完整四码（不论是否唯一）之后再敲一个字母时，先上屏该码的首选候选，再把这个字母
    // 留作下一次组合的开头——用户已经在打下一个字，字母绝不能丢。这条路径有自己的开关，
    // 与上面的自动上屏开关互相独立。开关关闭只在混输开启时生效：字母并入混输串，两端一致。
    // 混输关闭时引擎会把码裁回四位，Server 丢掉这个字母而 raw 预编辑样式的 TSF 已经显示了它，
    // 两边就此分叉，所以这时仍走顶字。判定复用同一份引擎事实，
    // 但不要求唯一；上屏取候选 0（首选），不进入 30ms 渲染等待。
    if (tail.wubi_letter && tail.at_wubi_code_end &&
        FanyImeIpc::ShouldCommitCompleteWubiCodeOnNextKey(
            GetConfiguredWubiFifthCodeTopCommit(), GetConfiguredWubiMixedPinyin(),
            session.Engine()->wubi_four_code_is_complete(), /*key_is_letter=*/true, /*caret_at_end=*/true,
            session.composition().creating_word.active))
    {
        ScopedKeyStage prepare_top_commit{client_id, activation_epoch, request_id, L"handle-candidates"};
        PrepareCandidateList(client_id, activation_epoch);
        prepare_top_commit.Stop();
        session.candidate_list().ui.select_first_on_page();
        ScopedKeyStage select_top_commit{client_id, activation_epoch, request_id, L"handle-selection"};
        const typing::KeyReply selected =
            ProcessSelectionKey(VK_SPACE, client_id, activation_epoch, /*forced_index_in_page=*/0,
                                /*count_first_word=*/true, /*resolve_live_page=*/true);
        select_top_commit.Stop();
        const std::wstring committed_text = session.candidate_list().ui.selected_text;

        // 用刚敲下的这个字母重建服务端组合。ProcessSelectionKey 已经把引擎与组合清空，这里
        // 把字母写回去；引擎此刻的 raw 仍是被裁回的四码，所以必须显式设置而不是继续追加。
        // 大小写照 ApplyCompositionEditKey 的同一套规则取，保持 preedit 与用户敲键一致。
        const std::string next_raw(1, *tail.wubi_letter);
        session.composition().clear_creating_word();
        session.composition().selection_history.clear();
        session.Engine()->set_pinyin_sequence(next_raw);
        session.Engine()->set_pinyin_sequence_with_cases(next_raw);
        ScopedKeyStage recompute_top_commit{client_id, activation_epoch, request_id, L"handle-engine"};
        session.Engine()->recompute_candidates();
        recompute_top_commit.Stop();
        session.composition().raw_input_with_cases = session.Engine()->get_pinyin_sequence_with_cases();
        session.composition().segmented_pinyin = session.Engine()->get_pinyin_segmentation_with_cases();
        SyncShuangpinPreeditForms();
        session.composition().caret_position = session.composition().raw_input_with_cases.size();
        ScopedKeyStage prepare_rebuild_top_commit{client_id, activation_epoch, request_id, L"handle-candidates"};
        PrepareCandidateList(client_id, activation_epoch);
        prepare_rebuild_top_commit.Stop();
        // 组合被提交时 TSF 会送 HideCandidateWnd 把候选窗藏起来；顶字重建的新组合必须
        // 显式把窗口再请出来，否则后续整词的候选（xyyf 的统计）用户永远看不到。
        RequestShowCandidateWindow();

        // 推送与用户下一个按键是两条独立路径：TSF 裁的是它自己那一刻的缓冲，所以「服务端说
        // 消费 4 个、TSF 手里已经有 5 个」时，第 5 个自然留下来继续组词。服务端的组合也正好
        // 是同一批多出来的字母，两边都从同一条按键流派生，不会错位。不要 ClearState：重建的
        // 组合正是下一次按键要用的状态。
        ScopedKeyStage push_top_commit{client_id, activation_epoch, request_id, L"handle-worker-push"};
        if (selected.type == Global::DataFromServerMsgType::Normal)
        {
            // 推送会让 DLL 结束旧组合，TSF 随之发来 HideCandidateWnd；标记本客户端的余码
            // 组合仍然存活，HideCandidate 处理器据此跳过 ClearState。推送失败就不会有这次 Hide，
            // 也就不记账。
            if (SessionOutlets().reply.SendToTsfWorkerThreadClientViaNamedpipe(
                    client_id, activation_epoch,
                    Global::DataFromServerMsgTypeToTsfWorkerThread::CommitCandidateAndContinue,
                    BuildWubiCommitAndContinuePayload(committed_text)))
            {
                top_commit_hides.Note(client_id, activation_epoch, GetTickCount64());
            }
        }
        push_top_commit.Stop();
        // UILess 与 pinyin 预编辑样式会为字母键等一帧回复（上限 50ms）。这里绝不能回 Normal
        // （SendCurrentDataToClient 会 ClearState，把刚重建的组合再清掉），只能回渲染帧。
        if (IsUiLessMode())
        {
            return UiLessPage{};
        }
        if (GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Pinyin)
        {
            return Reply{Global::DataFromServerMsgType::Preedit, GetTsfPreedit()};
        }
        return NoReply{"raw 预编辑样式不读字母键的回复"};
    }

    //
    // 先判断要不要触发云联想
    // 判断依据：
    //  - 拼音序列长度是偶数
    //  - 最后一个字符不是大写字母
    //
    if (tail.lookup)
    {
        UpdateAsyncLookups(origin, session);
    }

    // The shape the key leaves behind: a Backspace that keeps the creating word
    // alive still owes the client's hold a frame even when nothing was restored
    // (a plain deletion behind the edit lock, or a no-op).
    const bool retreat_backspace_shape_after_key =
        tail.backspace && FanyImeIpc::HasRetreatBackspaceShape(session.composition().creating_word.active,
                                                               IsUiLessMode(), client_supports_restore);

    std::optional<KeyOutcome> edit_frame;

    //
    // 普通的拼音字符，发送 preedit 到 TSF 端
    //
    if (tail.restores_frame)
    {
        edit_frame = Reply{Global::DataFromServerMsgType::CompositionRestored,
                           BuildCreateWordPipePayload(session.composition().raw_input_with_cases,
                                                      session.composition().creating_word.prefix_text,
                                                      session.composition().caret_position),
                           [client_id, activation_epoch, request_id] {
                               ScopedKeyStage publish_paging_helpcode{client_id, activation_epoch, request_id,
                                                                      L"handle-candidates"};
                               PublishRestoredCompositionCandidates(client_id, activation_epoch);
                           }};
    }
    else if (tail.sends_preedit)
    {
        const auto show_window_after_bracket = [client_id, activation_epoch, request_id,
                                                letter_committed_bracket = tail.bracket_committed] {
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
        if (IsUiLessMode())
        {
            ScopedKeyStage prepare_reply_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
            PrepareCandidateList(client_id, activation_epoch);
            prepare_reply_uiless.Stop();
            edit_frame = UiLessPage{show_window_after_bracket};
        }
        else if (typing::CarriesPreedit(GlobalSettings::getTsfPreeditStyle(),
                                        session.composition().InMode(typing::SpecialMode::TemporaryJapanese),
                                        session.Engine()->current_scheme_type() == SchemeType::Quanpin))
        {
            edit_frame = Reply{Global::DataFromServerMsgType::Preedit, GetTsfPreedit(), show_window_after_bracket};
        }
        else
        {
            show_window_after_bracket();
        }
    }
    else if (tail.deletes || composition_restored)
    {
        if (IsUiLessMode())
        {
            if (session.Engine()->get_pinyin_sequence().empty())
            {
                ClearState();
                edit_frame = Reply{Global::DataFromServerMsgType::UiLessComposition, L"\t"};
            }
            else
            {
                ScopedKeyStage prepare_backspace_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
                PrepareCandidateList(client_id, activation_epoch);
                prepare_backspace_uiless.Stop();
                edit_frame = UiLessPage{};
            }
        }
        else if (FanyImeIpc::ShouldAnswerRetreatBackspace(composition_restored, retreat_backspace_shape_before_key,
                                                          retreat_backspace_shape_after_key))
        {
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
            // ApplyCompositionEditKey ran -- which is what the hold applies in
            // every outcome. The candidate page follows it below.
            edit_frame = Reply{Global::DataFromServerMsgType::CompositionRestored,
                               BuildCreateWordPipePayload(session.composition().raw_input_with_cases,
                                                          session.composition().creating_word.prefix_text,
                                                          session.composition().caret_position),
                               [client_id, activation_epoch, request_id, is_caret_move = tail.caret_move, origin,
                                &session, client_supports_restore] {
                                   {
                                       ScopedKeyStage publish_restored{client_id, activation_epoch, request_id,
                                                                       L"handle-candidates"};
                                       PublishRestoredCompositionCandidates(client_id, activation_epoch);
                                   }
                                   if (is_caret_move)
                                   {
                                       PublishCaretMove(origin, session, client_supports_restore);
                                   }
                               }};
        }
        else if (GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Pinyin)
        {
            if (!session.Engine()->get_pinyin_sequence().empty())
            {
                edit_frame = Reply{Global::DataFromServerMsgType::Preedit, GetTsfPreedit()};
            }
        }
    }
    else if (IsUiLessMode() && tail.edits && !tail.caret_move && !tail.backspace)
    {
        ScopedKeyStage prepare_edit_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
        PrepareCandidateList(client_id, activation_epoch);
        prepare_edit_uiless.Stop();
        edit_frame = UiLessPage{};
    }
    return edit_frame;
}

KeyOutcome Perform(const typing::Edit &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session, FanyImeIpc::TopCommitHideLedger &top_commit_hides)
{
    const auto [client_id, activation_epoch, request_id] = origin;
    const typing::KeyEvent &key = request.key;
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

    bool composition_restored = false;
    // The client arms its Backspace reply hold from its own creating-word mirror,
    // which mirrors the state before this key. Capture that shape here so the
    // reply below can still answer a Backspace that ends the word (the post-key
    // shape is gone by then, and the hold would otherwise burn its full timeout).
    bool retreat_backspace_shape_before_key = false;
    // 前缀重算让所有编辑键（含字母/Delete）都需要协商结果；段操作（Ctrl+Backspace /
    // Ctrl+方向）的键位与修饰键条件仍由各自的 chord 判定把守，这里放宽键位限制不影
    // 响它们。
    const bool client_supports_restore = request.client.composition_restore;
    if (meaning.kind == typing::Edit::Kind::DropTemporaryPrefix)
    {
        ClearState();
    }
    else if (meaning.kind == typing::Edit::Kind::Key)
    {
        retreat_backspace_shape_before_key =
            key.keycode == VK_BACK && FanyImeIpc::HasRetreatBackspaceShape(session.composition().creating_word.active,
                                                                           IsUiLessMode(), client_supports_restore);
        ScopedKeyStage engine_edit{client_id, activation_epoch, request_id, L"handle-engine"};
        ApplyCompositionEditKey(request, key.keycode, key.wch, key.modifiers, client_supports_restore,
                                composition_restored);
        // 横排候选左右键移的是光标：TSF 不再自己移，等 CompositionRestored 里的光标（原地不动也要回这一帧）。
        if (meaning.arrow_moves_caret)
        {
            composition_restored = true;
        }
    }
    if (auto outcome = FinishKeystroke(meaning.tail, origin, session, top_commit_hides, client_supports_restore,
                                       composition_restored, retreat_backspace_shape_before_key))
    {
        return std::move(*outcome);
    }
    if (!meaning.tail.caret_move)
    {
        return NoReply{"其余的键 TSF 不等回复"};
    }
    if (IsUiLessMode())
    {
        ScopedKeyStage prepare_arrow_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
        PrepareCandidateList(client_id, activation_epoch);
        prepare_arrow_uiless.Stop();
        return UiLessPage{};
    }
    PublishCaretMove(origin, session, client_supports_restore);
    return NoReply{"移光标由 TSF 自己完成"};
}

KeyOutcome Perform(const typing::ForwardToEngine &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session, FanyImeIpc::TopCommitHideLedger &top_commit_hides)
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
    if (auto outcome = FinishKeystroke({}, origin, session, top_commit_hides))
    {
        return std::move(*outcome);
    }
    return NoReply{"其余的键 TSF 不等回复"};
}

// 在以下情况下，TSF 端会请求候选字符串
//  - 空格，会上屏第一个候选项
//  - 数字，会上屏相应序号对应的候选项
//
// 空格和数字键可能会触发造词，如果数字键上屏的汉字字符串所对应的拼音比实际的拼音要短的话，
// 那么，就可能会触发造词事件，那么，就要适时改变候选框的状态
KeyOutcome Perform(const typing::Select &meaning, const typing::KeyRequest &, const KeyOrigin &origin,
                   typing::TypingSession &session, FanyImeIpc::TopCommitHideLedger &top_commit_hides)
{
    const auto [client_id, activation_epoch, request_id] = origin;
    if (meaning.read_back)
    {
        typing::KeystrokeTail tail;
        tail.lookup = false;
        if (auto outcome = FinishKeystroke(tail, origin, session, top_commit_hides))
        {
            return std::move(*outcome);
        }
    }
    ScopedKeyStage select{client_id, activation_epoch, request_id, L"handle-selection"};
    const typing::KeyReply selected =
        ProcessSelectionKey(meaning.keycode, client_id, activation_epoch, meaning.index_in_page);
    select.Stop();
    return Reply{selected};
}
} // namespace FanyNamedPipe
