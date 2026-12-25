#include "ipc/event_listener_internal.h"
#include "ipc/candidate_text_policy.h"
#include "ipc/key_behaviors.h"
#include "typing/key_rules.h"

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
    return Reply{Global::DataFromServerMsgType::CommitExactText, meaning.text};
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
} // namespace FanyNamedPipe
