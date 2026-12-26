#include "ipc/event_listener_internal.h"
#include "config/ime_config.h"
#include "global/globals.h"
#include "ipc.h"
#include "ipc/candidate_commit_guard_policy.h"
#include "ipc/candidate_text_policy.h"
#include "ipc/input_key_policy.h"
#include "ipc/key_behaviors.h"
#include "ipc/original_input_candidate_policy.h"
#include "statistics/stats_candidate_capture.h"
#include "typing/key_rules.h"
#include "typing/preedit.h"
#include "utils/common_utils.h"

#include <algorithm>
#include <string_view>

using namespace event_listener_detail;

namespace FanyNamedPipe
{
namespace
{
using typing::kWubiCompleteCodeLength;

typing::KeyReply SelectFirstCandidate(const KeyOrigin &origin, typing::TypingSession &session, bool count_first_word)
{
    const auto [client_id, activation_epoch, request_id] = origin;
    // 候选页是异步发布的：此刻 ui.items / ui.page_words 可能还停在第 3 码那一拍，而提交
    // 路径读的正是这两份数据。先按当前组合同步重建一次，否则会把上一拍的候选上屏。
    // forced_index_in_page = 0 让结算不进入渲染等待（与鼠标点击同类），自动上屏的语义
    // 是「这个码只有一个候选」，必须显式取 0 而不是跟随页内选择。
    ScopedKeyStage prepare{client_id, activation_epoch, request_id, L"handle-candidates"};
    PrepareCandidateList(client_id, activation_epoch);
    prepare.Stop();
    session.candidate_list().ui.select_first_on_page();
    ScopedKeyStage select{client_id, activation_epoch, request_id, L"handle-selection"};
    return ProcessSelectionKey(VK_SPACE, client_id, activation_epoch, /*forced_index_in_page=*/0, count_first_word,
                               /*resolve_live_page=*/true);
}
} // namespace

// 真顶字与自动上屏的推送负载："<消费字符数>\t<上屏文本>"。TSF 拿这个数字裁自己的
// 组合缓冲，所以服务端看到的是四码、用户已抢敲第五个字母时，第五个字母不会被旧快照覆盖。
bool PushCommitAndContinue(const KeyOrigin &origin, std::size_t consumed, const std::wstring &text,
                           FanyImeIpc::TopCommitHideLedger *hide_ledger)
{
    if (!SessionOutlets().reply.SendToTsfWorkerThreadClientViaNamedpipe(
            origin.client_id, origin.activation_epoch,
            Global::DataFromServerMsgTypeToTsfWorkerThread::CommitCandidateAndContinue,
            std::to_wstring(consumed) + L"\t" + text))
    {
        return false;
    }
    if (hide_ledger)
    {
        hide_ledger->Note(origin.client_id, origin.activation_epoch, GetTickCount64());
    }
    return true;
}

// 五笔四码唯一自动上屏：敲满四码且码表只给一个候选时，直接走与空格完全相同的提交路径，
// 用户不必再按一次空格。判定只发生在字母键插入之后（ApplyCompositionEditKey）：
// 退格、方向键、composition_restored 等路径都不会到这里，所以「打满第四键就上屏」只有
// 这一个入口。开关默认开；关掉后组合停在四码上等用户选。两个开关作用在不同的按键上：
// 本分支只看第四键（落键前 raw 是 3 码），下面的顶字分支只看第五键，第四键上不会互相影响。
std::optional<KeyOutcome> AutoCommitUniqueWubiCode(const KeyOrigin &origin, typing::TypingSession &session,
                                                   FanyImeIpc::TopCommitHideLedger &top_commit_hides)
{
    if (!FanyImeIpc::ShouldAutoCommitCompleteWubiCode(GetConfiguredWubiFourCodeAutoCommit(),
                                                      session.Engine()->wubi_unique_four_code(),
                                                      session.composition().creating_word.active))
    {
        return std::nullopt;
    }
    const auto [client_id, activation_epoch, request_id] = origin;
    const typing::KeyReply selected = SelectFirstCandidate(origin, session, /*count_first_word=*/false);
    ScopedKeyStage push_auto_commit{client_id, activation_epoch, request_id, L"handle-worker-push"};
    if (selected.type == Global::DataFromServerMsgType::Normal)
    {
        // 真上屏只能靠 worker 管道推送：字母键在默认 raw 预编辑样式下不读请求-回复管道，
        // 回一帧 Normal 既不会上屏，还会被 TSF 当成「不属于本次请求」的帧缓存起来，
        // 而本函数返回前 Server 已经清掉组合，两边就此分叉。推送携带消费的 4 个字符，
        // TSF 裁自己的缓冲；快打时用户已多敲的字母因此不会被旧快照覆盖。
        // 推送同样会引来 HideCandidateWnd；用户若已抢敲下一个字母，那时服务端组合
        // 就是这个字母，不能被这次 Hide 清掉。
        if (PushCommitAndContinue(origin, kWubiCompleteCodeLength, session.candidate_list().ui.selected_text,
                                  &top_commit_hides))
        {
            ClearState();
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
std::optional<KeyOutcome> TopCommitWubiCode(char letter, const KeyOrigin &origin, typing::TypingSession &session,
                                            FanyImeIpc::TopCommitHideLedger &top_commit_hides)
{
    if (!FanyImeIpc::ShouldCommitCompleteWubiCodeOnNextKey(
            GetConfiguredWubiFifthCodeTopCommit(), GetConfiguredWubiMixedPinyin(),
            session.Engine()->wubi_four_code_is_complete(), /*key_is_letter=*/true, /*caret_at_end=*/true,
            session.composition().creating_word.active))
    {
        return std::nullopt;
    }
    const auto [client_id, activation_epoch, request_id] = origin;
    const typing::KeyReply selected = SelectFirstCandidate(origin, session, /*count_first_word=*/true);
    const std::wstring committed_text = session.candidate_list().ui.selected_text;

    // 用刚敲下的这个字母重建服务端组合。ProcessSelectionKey 已经把引擎与组合清空，这里
    // 把字母写回去；引擎此刻的 raw 仍是被裁回的四码，所以必须显式设置而不是继续追加。
    // 大小写照 ApplyCompositionEditKey 的同一套规则取，保持 preedit 与用户敲键一致。
    const std::string next_raw(1, letter);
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
        PushCommitAndContinue(origin, kWubiCompleteCodeLength, committed_text, &top_commit_hides);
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

void DropBracketList(SettleScope &scope)
{
    const UINT keycode = scope.request.key.keycode;
    const bool letter_key = keycode >= 'A' && keycode <= 'Z';
    const auto [client_id, activation_epoch, request_id] = scope.origin;
    std::wstring bracket;
    if (letter_key)
    {
        ScopedKeyStage commit_bracket{client_id, activation_epoch, request_id, L"handle-selection"};
        EnsureCandidatePageForComposition(client_id, activation_epoch);
        const typing::KeyReply selected =
            ProcessSelectionKey(VK_SPACE, client_id, activation_epoch, /*forced_index_in_page=*/-1,
                                /*count_first_word=*/false, /*resolve_live_page=*/true);
        commit_bracket.Stop();
        if (selected.type == Global::DataFromServerMsgType::Normal)
            bracket = scope.session.candidate_list().ui.selected_text;
    }
    // Every other key drops the one-key list. A letter continues below exactly like one typed with no
    // composition, so mode prefixes such as the temporary-pinyin R are recognized as usual.
    ClearState();
    scope.session.candidate_list().ui.selected_text.clear();
    if (!bracket.empty())
    {
        // The letter's own reply is not read in every preedit style, so the bracket travels on the worker
        // pipe. TSF trims the one bracket from its buffer and keeps the letters typed after it.
        ScopedKeyStage push_bracket_commit{client_id, activation_epoch, request_id, L"handle-worker-push"};
        if (PushCommitAndContinue(scope.origin, 1, bracket, &scope.top_commit_hides))
        {
            // Set when this letter pushed the highlighted bracket out: the rest of the key path then handles the
            // letter as the first key of a new composition, and the candidate window has to be asked for again at
            // the end.
            scope.progress.letter_committed_bracket = true;
        }
        push_bracket_commit.Stop();
    }
}

KeyOutcome Perform(const typing::CommitText &meaning, const typing::KeyRequest &)
{
    if (meaning.learn_word)
    {
        SessionOutlets().learning.EnqueueLearnEnteredEnglishWordTask(*meaning.learn_word);
    }
    return Reply{meaning.reply_type, meaning.text};
}

KeyOutcome Perform(const typing::CommitHighlighted &meaning, const typing::KeyRequest &,
                   const typing::TypingSession &session)
{
    const auto acting = ActingCandidatePage();
    // Like Chinese punctuation, commit the highlighted candidate, not the first one.
    const int highlighted =
        acting.selected >= 0 && static_cast<size_t>(acting.selected) < acting.words.size() ? acting.selected : 0;
    const auto candidate = FanyImeIpc::HighlightedCandidateText(acting.words, highlighted);
    Reply committed{Global::DataFromServerMsgType::OutofRange};
    if (session.Engine())
    {
        // Preserve unfinished keys when a separator or incomplete spelling has no candidate.
        const auto &raw = session.Engine()->get_pinyin_sequence_with_cases();
        std::wstring body = meaning.page_ready ? candidate : std::wstring{};
        const WordItem *selected = acting.Item(highlighted);
        if (body.empty())
            body = typing::JapaneseScriptText(raw, VK_F6);
        else if (selected && !selected->pinyin.empty() && selected->pinyin.size() < raw.size() &&
                 raw.compare(0, selected->pinyin.size(), selected->pinyin) == 0)
            body += typing::JapaneseScriptText(std::string_view(raw).substr(selected->pinyin.size()), VK_F6);
        committed = {Global::DataFromServerMsgType::CommitExactText, body + meaning.kana_punctuation};
    }
    return committed;
}

KeyOutcome Perform(const typing::Decline &meaning, const typing::KeyRequest &, typing::Composition &composition)
{
    if (meaning.disarm_japanese_minus_guard)
    {
        composition.japanese_minus_guard = false;
    }
    return Reply{meaning.reply_type};
}

// Punctuation needs a synchronous highlighted-candidate response on the TSF pipe.
// Reply before cloud-query and candidate recomputation work so the TSF-side
// timeout sentinel keeps its original meaning instead of masking latency here.
KeyOutcome Perform(const typing::CommitPunctuation &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session)
{
    const uint64_t client_id = origin.client_id;
    const uint64_t activation_epoch = origin.activation_epoch;
    const uint64_t request_id = origin.request_id;
    const typing::KeyEvent &key = request.key;
    typing::KeyReply reply{Global::DataFromServerMsgType::Normal};
    ScopedKeyStage ensure_punct{client_id, activation_epoch, request_id, L"handle-candidates"};
    const bool page_ready = EnsureCandidatePageForComposition(client_id, activation_epoch);
    ensure_punct.Stop();
    // 标点带出的是用户看着的那一页上的高亮候选。
    const auto acting = ActingCandidatePage();
    auto &ui = session.candidate_list().ui;
    // A stale highlight must not turn a usable page into a rejected
    // commit that repeats as a no-op on every punctuation press.
    const int selected =
        acting.words.empty() ? 0 : std::clamp(acting.selected, 0, static_cast<int>(acting.words.size()) - 1);
    const std::wstring highlighted = FanyImeIpc::HighlightedCandidateText(acting.words, selected);
    if (FanyImeIpc::ShouldRejectPunctuationCommit(true, page_ready, highlighted.empty()))
    {
        // TSF would replace the preedit with the punctuation if we sent
        // Normal with an empty candidate string. Leave the composition
        // intact and answer like an out-of-range selection instead. The
        // reply must still go out: a missing reply is read as a transport
        // failure.
        CAND_DIAG_LOGF(L"punctuation-page-missing key={} input_units={} page_units={}",
                       FanyImeDiagnosticKey::Label(key.keycode, L'\0'),
                       session.Engine() ? session.Engine()->get_pinyin_sequence_with_cases().size() : 0,
                       acting.words.size());
        return Reply{Global::DataFromServerMsgType::OutofRange, L"OutofRange"};
    }
    ui.selected_text = highlighted;

    WordItem highlighted_item;
    const bool highlighted_resolved = acting.Item(selected) != nullptr;
    if (highlighted_resolved)
    {
        highlighted_item = *acting.Item(selected);
    }
    // 首词命中率：标点收尾带上屏候选时也是一次中文候选提交（用户决策 1：只有
    // 「纯标点收尾不带候选」才排除）。真正上屏的那条候选要么是高亮项，要么（高亮
    // 停在「📅日期」入口上时）是本页第一条；is_first 按实际提交的那条算。
    // 日语候选与 ProcessSelectionKey 的 japanese_candidate 门同款排除：日语 UI
    // 模式与 R 模式临时日语解析出的 WordItem scheme 都是 JapaneseRomaji，
    // 标点收尾把它们带出来的路径不经过 ProcessSelectionKey，必须在这里单独
    // 挡住（用户决策 3）。
    int committed_index_in_page = -2;
    WordItem committed_item;
    bool committed_verbatim = false;
    if (highlighted_resolved && metasequoia::local_modes::is_date_time_menu_item(highlighted_item))
    {
        // 「📅日期」入口不是要上屏的字：高亮停在它上面时，标点带出本页首个候选。
        ui.selected_text = FanyImeIpc::HighlightedCandidateText(acting.words, 0);
        // 计数门要看真正上屏的那条（本页第一条），不是高亮的日期入口（DateTime 会被排除）。
        if (const WordItem *first = acting.Item(0))
        {
            committed_item = *first;
            committed_index_in_page = 0;
            committed_verbatim = committed_item.source == CandidateSource::QuickPhrase;
        }
    }
    else if (highlighted_resolved)
    {
        committed_index_in_page = selected;
        committed_item = highlighted_item;
        committed_verbatim = highlighted_item.source == CandidateSource::QuickPhrase;
        if (meaning.character_direction != 0)
        {
            const auto edge = meaning.character_direction < 0 ? FanyImeIpc::HanCharacterEdge::First
                                                              : FanyImeIpc::HanCharacterEdge::Last;
            const auto character = FanyImeIpc::ExtractHanCharacter(CandidateOutputText(highlighted_item), edge);
            if (character)
            {
                reply.type = Global::DataFromServerMsgType::CommitExactText;
                ui.selected_text = string_to_wstring(*character);
                committed_verbatim = false;
            }
        }
    }
    if (committed_verbatim && request.client.verbatim_candidate)
    {
        // 标点带走的高亮候选是快捷短语时，短语正文保持原样，只转换补上的标点。
        reply.type = Global::DataFromServerMsgType::NormalVerbatim;
    }
    if (committed_index_in_page >= 0 && meaning.count_first_word &&
        committed_item.scheme != SchemeType::JapaneseRomaji &&
        MsimeStats::CountsTowardFirstWordSelection(committed_item))
    {
        // 造词途中按标点收尾时，前面各段也要都是首位才算命中（同 ProcessSelectionKey）。
        const auto &creating_word = session.composition().creating_word;
        const bool prior_segments_first = !creating_word.active || creating_word.all_segments_first;
        const bool original_row_first =
            !acting.items->empty() && FanyImeIpc::IsOriginalInputCandidate(acting.items->front());
        SessionOutlets().learning.RecordCandidateSelection(
            prior_segments_first && FanyImeIpc::IsFirstPageFirstBehindOriginalRow(original_row_first, acting.page_index,
                                                                                  committed_index_in_page));
    }
    return Reply{reply};
}

// Esc inside the creating-word shape (see HasEscapeCreatingWordShape). TSF is
// holding for a CompositionRestored frame, so it is sent in both outcomes:
//   - keep (ShouldEscapeKeepSelectedWord): drop only the unselected spelling
//     and leave the selected word alone on screen -- the R3 state a segment
//     Backspace already produces, except that the candidate window stays up
//     showing just the word as its preedit. The selection history stays, so a
//     later Backspace can still retract the word;
//   - otherwise reset everything like any other Esc; the empty payload makes
//     TSF cancel its composition.
KeyOutcome Perform(const typing::CancelCreatingWord &meaning, const typing::KeyRequest &,
                   typing::TypingSession &session)
{
    if (meaning.keep_word)
    {
        ResetRescoreRequeryBudget();
        session.Engine()->set_pinyin_sequence("");
        session.Engine()->set_pinyin_sequence_with_cases("");
        session.Engine()->recompute_candidates();
        UpdateCloudInput("");
        UpdateEnglishInput("");
        UpdateMixedInput({});
        UpdateAiInput("");
        session.late_results().ExpectEnglishAnswer(false);
        auto &composition = session.composition();
        composition.KeepWordOnly();
        return Reply{Global::DataFromServerMsgType::CompositionRestored,
                     BuildCreateWordPipePayload(std::string{}, composition.creating_word.prefix_text, 0), [&session] {
                         if (GetConfiguredCandidateWindowPreeditStyle() == "empty")
                         {
                             // The window draws no preedit, so an empty page would be a blank card.
                             HideCandidateWindowAndDropItems();
                             return;
                         }
                         // Keep the window up with the word alone as its preedit (Weasel style): an
                         // empty page, so the stale candidates of the dropped spelling go away.
                         session.candidate_list().ui.set_items({});
                         RefreshCandidatePageUi(true);
                     }};
    }

    DismissCandidateWindow();
    ClearState();
    return Reply{Global::DataFromServerMsgType::CompositionRestored, FanyImeCreatingWord::Format({{}, {}, {}, 0})};
}

KeyOutcome Perform(const typing::ResetComposition &meaning, const typing::KeyRequest &)
{
    if (!meaning.dismiss_window)
    {
        ClearState();
        return NoReply{"没有组合的纯标点由 TSF 在本地处理"};
    }
    DismissCandidateWindow();
    ClearState();
    return NoReply{"复位键由 TSF 在本地处理"};
}
} // namespace FanyNamedPipe
