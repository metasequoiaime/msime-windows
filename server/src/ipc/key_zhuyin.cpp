#include "ipc/event_listener_internal.h"
#include "global/globals.h"
#include "ipc/input_key_policy.h"
#include "ipc/key_behaviors.h"
#include "utils/common_utils.h"

#include <algorithm>
#include <string>

using namespace event_listener_detail;

namespace
{
FanyNamedPipe::Reply ZhuyinCompositionRestored(const typing::TypingSession &session, bool now_open)
{
    if (session.composition().raw_input_with_cases.empty())
    {
        return FanyNamedPipe::Reply{Global::DataFromServerMsgType::CompositionRestored,
                                    FanyImeCreatingWord::Format({})};
    }
    const std::wstring remaining = string_to_wstring(session.composition().raw_input_with_cases);
    const std::wstring preedit = FanyImeZhuyin::EncodePreeditListOpen(GetTsfPreedit(), now_open);
    return FanyNamedPipe::Reply{
        Global::DataFromServerMsgType::CompositionRestored,
        FanyImeCreatingWord::Format({remaining, {}, preedit, session.composition().caret_position})};
}
} // namespace

namespace FanyNamedPipe
{
KeyOutcome Perform(const typing::CommitZhuyin &meaning, const typing::KeyRequest &, const KeyOrigin &,
                   typing::TypingSession &session)
{
    session.Engine()->handle_key(meaning.input.keycode, meaning.input.modifiers, meaning.input.wch);
    std::string committed = session.Engine()->take_zhuyin_committed();
    if (meaning.enter)
    {
        DismissCandidateWindow();
        if (!committed.empty())
        {
            return Reply{Global::DataFromServerMsgType::CommitExactText, string_to_wstring(committed),
                         [] { ClearState(); }};
        }
        // Incomplete pending bopomofo with no converted text: cancel composition cleanly.
        return Reply{Global::DataFromServerMsgType::CompositionRestored, FanyImeCreatingWord::Format({}),
                     [] { ClearState(); }};
    }
    if (meaning.composing)
    {
        DismissCandidateWindow();
        return Reply{Global::DataFromServerMsgType::CommitExactText, string_to_wstring(committed),
                     [] { ClearState(); }};
    }
    ClearState();
    return NoReply{"空闲时的注音 Shift 标点不回帧"};
}

KeyOutcome Perform(const typing::BrowseZhuyinList &meaning, const typing::KeyRequest &, typing::TypingSession &session)
{
    auto &ui = session.candidate_list().ui;
    bool refresh = false;
    if (meaning.move == typing::CandidateMove::Highlight)
    {
        ui.begin_selection();
        refresh = ui.move_selection(meaning.offset);
    }
    else if (meaning.move == typing::CandidateMove::Page)
    {
        refresh = MoveCandidatePage(meaning.offset) != PageMoveResult::Unchanged;
    }
    if (IsUiLessMode())
    {
        return AnswerUiLessBrowse(refresh, session);
    }
    return Reply{meaning.reply_type, std::nullopt, [refresh] {
                     if (refresh)
                     {
                         RefreshCandidatePageUi(true);
                     }
                 }};
}

KeyOutcome Perform(const typing::SelectZhuyin &meaning, const typing::KeyRequest &, const KeyOrigin &origin,
                   typing::TypingSession &session)
{
    const uint64_t client_id = origin.client_id;
    const uint64_t activation_epoch = origin.activation_epoch;
    const auto acting = ActingCandidatePage();
    const int slot = meaning.slot.value_or(acting.selected);
    if (const auto absolute = FanyImeIpc::ZhuyinSelectionIndex(acting, slot))
        session.Engine()->select_zhuyin_candidate(*absolute);
    const bool now_list_open = session.Engine()->zhuyin_list_open();
    session.composition().segmented_pinyin = session.Engine()->get_pinyin_segmentation_with_cases();
    session.composition().raw_input_with_cases = session.Engine()->get_pinyin_sequence_with_cases();
    session.composition().caret_position = session.composition().raw_input_with_cases.size();
    if (now_list_open)
    {
        PrepareCandidateList(client_id, activation_epoch);
        RequestShowCandidateWindow();
    }
    else
    {
        DismissCandidateWindow();
    }
    Reply restored = ZhuyinCompositionRestored(session, now_list_open);
    restored.then = [now_list_open] {
        if (IsUiLessMode() && now_list_open)
        {
            PushUiLessCandidatesToOwner();
        }
    };
    return restored;
}

KeyOutcome Perform(const typing::FeedZhuyin &meaning, const typing::KeyRequest &, const KeyOrigin &origin,
                   typing::TypingSession &session)
{
    if (!meaning.input)
    {
        return ZhuyinCompositionRestored(session, meaning.list_open);
    }
    const uint64_t client_id = origin.client_id;
    const uint64_t activation_epoch = origin.activation_epoch;
    const std::string input_before_key = session.Engine()->get_pinyin_sequence_with_cases();
    session.Engine()->handle_key(meaning.input->keycode, meaning.input->modifiers, meaning.input->wch);
    const std::string auto_committed = session.Engine()->take_zhuyin_committed();
    const bool now_list_open = session.Engine()->zhuyin_list_open();

    session.composition().segmented_pinyin = session.Engine()->get_pinyin_segmentation_with_cases();
    session.composition().raw_input_with_cases = session.Engine()->get_pinyin_sequence_with_cases();
    session.composition().caret_position = session.composition().raw_input_with_cases.size();

    if (!auto_committed.empty())
    {
        const std::size_t consumed_chars =
            input_before_key.size() > session.composition().raw_input_with_cases.size()
                ? (input_before_key.size() - session.composition().raw_input_with_cases.size())
                : 0;
        SessionOutlets().reply.SendToTsfWorkerThreadClientViaNamedpipe(
            client_id, activation_epoch, Global::DataFromServerMsgTypeToTsfWorkerThread::CommitCandidateAndContinue,
            std::to_wstring(consumed_chars) + L"\t" + string_to_wstring(auto_committed));
    }

    if (now_list_open)
    {
        PrepareCandidateList(client_id, activation_epoch);
        RequestShowCandidateWindow();
    }
    else if (session.composition().raw_input_with_cases.empty())
    {
        DismissCandidateWindow();
        ClearState();
    }
    else
    {
        DismissCandidateWindow();
    }

    if (meaning.preedit_reply)
    {
        if (IsUiLessMode())
        {
            PrepareCandidateList(client_id, activation_epoch);
            return UiLessPage{};
        }
        return Reply{Global::DataFromServerMsgType::Preedit,
                     FanyImeZhuyin::EncodePreeditListOpen(GetTsfPreedit(), now_list_open)};
    }
    // ToneOrSpace, OpenList, Backspace, Escape all use FUNCTION_SERVER_CANDIDATE_KEY on TSF
    // and consume CompositionRestored (carrying both rebuilt buffer/preedit and list state).
    Reply restored = ZhuyinCompositionRestored(session, now_list_open);
    restored.then = [now_list_open] {
        if (IsUiLessMode() && now_list_open)
        {
            PushUiLessCandidatesToOwner();
        }
    };
    return restored;
}
} // namespace FanyNamedPipe
