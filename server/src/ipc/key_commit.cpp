#include "ipc/event_listener_internal.h"
#include "config/ime_config.h"
#include "ipc/candidate_commit_guard_policy.h"
#include "ipc/candidate_text_policy.h"
#include "ipc/input_key_policy.h"
#include "ipc/key_behaviors.h"
#include "ipc/original_input_candidate_policy.h"
#include "statistics/stats_candidate_capture.h"
#include "typing/key_rules.h"
#include "utils/common_utils.h"

#include <algorithm>
#include <string_view>

using namespace event_listener_detail;

namespace FanyNamedPipe
{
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
        if (SessionOutlets().reply.SendToTsfWorkerThreadClientViaNamedpipe(
                client_id, activation_epoch, Global::DataFromServerMsgTypeToTsfWorkerThread::CommitCandidateAndContinue,
                L"1\t" + bracket))
        {
            scope.top_commit_hides.Note(client_id, activation_epoch, GetTickCount64());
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
