#include "ipc/event_listener_internal.h"
#include "ipc/key_behaviors.h"
#include "mixed/date_time_candidates.h"

using namespace event_listener_detail;

namespace FanyNamedPipe
{
// 把候选框换回 Ctrl+Enter 或选中「📅日期」之前的那一屏。子页期间输入串一个字都没动，session
// 里的候选还是原来那批，所以这里直接把存下来的 items / 页码 / 高亮位放回去。子页期间切过字形时，
// 放回的列表还是按旧字形展开的写法，要按当前字形换写法，显示与上屏才跟得上切换。随后这颗按键
// 继续走它本来的流程，就像子页从来没出现过一样。
void ExitCandidateSubPage()
{
    if (!typing::Session().candidate_list().ExitSubPage())
    {
        return;
    }
    RefreshCandidatePageUi(false);
    if (typing::Session().candidate_list().CharacterSet() != GetConfiguredCharacterSet())
        RespellCandidatesForCharacterSetChange();
}

// 混输里的「📅日期」入口：把候选框换成这组的全部格式（顺序与 Shift+T 模式同一份），空格/数字键
// 照常选一条上屏，其它键先换回原来那一屏（见 HandleImeKey）。
bool EnterDateTimeCandidatePage(const std::string &keyword)
{
    if (IsCandidateSubPageActive())
    {
        return false;
    }
    auto items = OrderedDateTimeCandidates(keyword);
    if (items.empty())
    {
        return false;
    }
    typing::Session().candidate_list().EnterDateTimePage(keyword, std::move(items));
    RefreshCandidatePageUi(true);
    PushUiLessCandidatesToOwner();
    return true;
}

void RebuildDateTimeCandidatePage()
{
    auto &list = typing::Session().candidate_list();
    if (!list.DateTimePageActive())
    {
        return;
    }
    list.RebuildDateTimePage(OrderedDateTimeCandidates(list.DateTimeKeyword()));
    RefreshCandidatePageUi(true);
}

void LeaveSubPage(SettleScope &)
{
    ExitCandidateSubPage();
}

void PrepareJapaneseCandidatePage(SettleScope &scope)
{
    scope.progress.japanese_page_ready =
        EnsureCandidatePageForComposition(scope.origin.client_id, scope.origin.activation_epoch);
}

namespace
{
KeyOutcome TurnCandidatePage(const typing::Browse &meaning, const KeyOrigin &origin, typing::TypingSession &session)
{
    const auto [client_id, activation_epoch, request_id] = origin;
    const bool timed = meaning.timed;
    auto &ui = session.candidate_list().ui;
    bool refresh = false;
    if (meaning.move == typing::CandidateMove::Page)
    {
        // Keyboard paging keeps the in-page selection where it is; the wheel
        // path in WorkerThread is the one that restarts it at the top.
        ScopedKeyStage move_page_nav{client_id, activation_epoch, request_id, L"handle-candidates", timed};
        refresh = MoveCandidatePage(meaning.offset) != PageMoveResult::Unchanged;
        if (refresh && meaning.arms_minus_guard)
            session.composition().japanese_minus_guard = true;
    }
    else if (meaning.move == typing::CandidateMove::Highlight)
    {
        // 要在下面的扩展之前标记：扩展得按「已开始选词」只追加，不能重排已显示的候选。
        ui.begin_selection();
        if (meaning.highlight_expands && meaning.offset > 0 &&
            (ui.is_selection_at_last_candidate() ||
             (ui.is_selection_at_current_page_end() && ui.is_next_page_partial_last_page())))
        {
            ScopedKeyStage expand_nav{client_id, activation_epoch, request_id, L"handle-candidates", timed};
            ExpandCandidatesKeepingPagePosition();
        }
        refresh = ui.move_selection(meaning.offset);
    }

    // 翻页键触发辅助码：开着的翻页键记下此刻的输入串，之后的字母进不进辅助码看输入串还是不是这一串、当前在不在
    // 第一页（见 PagingHelpcodeRewrite）。翻回第一页不用清：那时页码就把它挡住了，再往后翻又能接着用。
    if (meaning.arms_paging_helpcode)
    {
        session.composition().paging_helpcode_armed_raw = session.Engine()->get_pinyin_sequence_with_cases();
    }

    if (IsUiLessMode())
    {
        ScopedKeyStage show_nav_uiless{client_id, activation_epoch, request_id, L"handle-candidates", timed};
        if (refresh)
        {
            RefreshCandidatePageUi(false);
        }
        else
        {
            EnsureCandidatePageReady();
        }
        // Prefer selection index in page for host-drawn lists.
        if (!ui.page_words.empty())
        {
            ui.selected_index_in_page =
                std::clamp(ui.selected_index_in_page, 0, static_cast<int>(ui.page_words.size()) - 1);
        }
        return UiLessPage{};
    }
    return Reply{meaning.reply_type, std::nullopt, [client_id, activation_epoch, request_id, refresh, timed] {
                     if (refresh)
                     {
                         ScopedKeyStage refresh_nav{client_id, activation_epoch, request_id, L"handle-candidates",
                                                    timed};
                         RefreshCandidatePageUi(true);
                     }
                 }};
}
} // namespace

KeyOutcome Perform(const typing::Browse &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session, FanyImeIpc::TopCommitHideLedger &top_commit_hides)
{
    const auto [client_id, activation_epoch, request_id] = origin;
    if (meaning.reads_back)
    {
        typing::KeystrokeTail tail;
        tail.lookup = meaning.forward_to_engine;
        if (meaning.forward_to_engine)
        {
            ScopedKeyStage engine_forward{client_id, activation_epoch, request_id, L"handle-engine"};
            session.Engine()->handle_key(request.key.keycode, request.key.modifiers, request.key.wch);
        }
        if (auto outcome = FinishKeystroke(tail, origin, session, top_commit_hides))
        {
            return std::move(*outcome);
        }
    }
    return TurnCandidatePage(meaning, origin, session);
}

// A literal character that would otherwise be swallowed as a candidate-navigation
// key becomes part of the raw spelling. The engine cannot split a spelling that
// carries it, so the candidate list collapses to the single fallback entry
// showing the typed string, and Space commits exactly that string.
// Only hosts that negotiated composition restore can apply the frame.
KeyOutcome Perform(const typing::AppendSymbol &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session, FanyImeIpc::TopCommitHideLedger &top_commit_hides)
{
    const uint64_t client_id = origin.client_id;
    const uint64_t activation_epoch = origin.activation_epoch;
    typing::KeystrokeTail tail;
    tail.lookup = false;
    if (auto outcome = FinishKeystroke(tail, origin, session, top_commit_hides))
    {
        return std::move(*outcome);
    }
    // Reuse the ordinary edit-key path so the engine sequence, the literal-input
    // flag, wubi truncation and the caret rule all match a normal typed letter.
    const UINT keycode = meaning.symbol == L'+' ? VK_OEM_PLUS : VK_OEM_MINUS;
    bool composition_restored = false;
    if (!ApplyCompositionEditKey(request, keycode, meaning.symbol, request.key.modifiers, true, composition_restored))
    {
        return TurnCandidatePage(meaning.otherwise, origin, session);
    }
    if (composition_restored)
    {
        return TurnCandidatePage(meaning.otherwise, origin, session);
    }

    // PrepareCandidateList emits the same single fallback for an unsplittable
    // spelling, so later rebuilds keep the entry instead of dropping it right
    // before Space.
    PrepareCandidateList(client_id, activation_epoch);
    return Reply{Global::DataFromServerMsgType::CompositionRestored,
                 BuildCreateWordPipePayload(session.Engine()->get_pinyin_sequence_with_cases(),
                                            session.composition().creating_word.word)};
}
} // namespace FanyNamedPipe
