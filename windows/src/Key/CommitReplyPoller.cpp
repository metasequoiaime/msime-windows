#include "CommitReplyPoller.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace
{
// Messages whose handler waits for a committing reply and re-queues its request
// when the reply is not in yet (see Poll). Only a request whose
// wait has started (commitReplyDeadlineTick != 0) is re-dispatched by the
// timer; one still in the posted queue runs from its own message.
bool IsCommitReplyPollMessage(UINT message)
{
    return message == WM_AsyncServerCandidateKey || message == WM_AsyncLanguageSwitchMode ||
           message == WM_AsyncFinalizeCandidate || message == WM_AsyncNumberCandidateCommit ||
           message == WM_AsyncPunctuationCommit;
}
} // namespace

bool CommitReplyPoller::Submit(AsyncKeyRequest request)
{
    const UINT message = request.message;
    const uint64_t deferredReplayToken = request.deferredReplayToken;
    const DeferredKeyFailureKind resetKind =
        message == WM_AsyncLanguageSwitchMode ? DeferredKeyFailureKind::Transport : DeferredKeyFailureKind::Resync;
    if (request.focusToken == 0 || !_window.IsUsable())
    {
        if (deferredReplayToken != 0)
        {
            _effects.FailDeferredKey(deferredReplayToken, DeferredKeyFailureReason::AsyncPostFailed);
        }
        else
        {
            _effects.ResetSession(resetKind);
        }
        return false;
    }

    UINT token = 0;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (_pending.size() < kMaxPending)
        {
            do
            {
                token = _window.NextToken();
            } while (token == 0 || _pending.count(token) != 0);
            _pending.emplace(token, std::move(request));
        }
    }
    if (token == 0)
    {
        if (deferredReplayToken != 0)
        {
            _effects.FailDeferredKey(deferredReplayToken, DeferredKeyFailureReason::AsyncPostFailed);
        }
        else
        {
            _effects.ResetSession(resetKind);
        }
        return false;
    }
    if (!_window.Post(message, token))
    {
        {
            std::lock_guard<std::mutex> lock(_mutex);
            _pending.erase(token);
        }
        if (deferredReplayToken != 0)
        {
            _effects.FailDeferredKey(deferredReplayToken, DeferredKeyFailureReason::AsyncPostFailed);
        }
        else
        {
            _effects.ResetSession(resetKind);
        }
        return false;
    }
    return true;
}

bool CommitReplyPoller::Take(UINT message, UINT token, _Out_ AsyncKeyRequest &request)
{
    std::lock_guard<std::mutex> lock(_mutex);
    const auto entry = _pending.find(token);
    if (entry == _pending.end() || entry->second.message != message)
    {
        return false;
    }
    request = std::move(entry->second);
    _pending.erase(entry);
    return true;
}

bool CommitReplyPoller::Requeue(UINT token, UINT message, AsyncKeyRequest request)
{
    if (!_window.IsUsable())
    {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(_mutex);
        // A handler's own token was taken off the table before it ran, so it is
        // free to reuse. A session handing its request back never held one and
        // passes 0: it takes a free slot, bounded like a freshly posted key.
        if (token == 0 || _pending.count(token) != 0)
        {
            if (_pending.size() >= kMaxPending)
            {
                return false;
            }
            do
            {
                token = _window.NextToken();
            } while (token == 0 || _pending.count(token) != 0);
        }
        _pending[token] = std::move(request);
    }
    // Wake on a timer instead of re-posting the message: a posted message keeps
    // the thread queue non-empty for the whole wait, which defers every WM_PAINT
    // and WM_TIMER the host is waiting on. A timer yields the same slice and
    // still lets the host repaint (see TIMER_COMMIT_REPLY_POLL).
    if (_window.StartPollTimer())
    {
        return true;
    }
    // No timer slot left: the posted message is the pre-timer behaviour and
    // only costs the host its repaints, so it stays as the fallback.
    if (_window.Post(message, token))
    {
        return true;
    }
    std::lock_guard<std::mutex> lock(_mutex);
    _pending.erase(token);
    return false;
}

void CommitReplyPoller::HandOff(uint64_t requestId, uint64_t deferredReplayToken, UINT message,
                                ULONGLONG commitReplyDeadlineTick, UINT code, WCHAR wch,
                                KEYSTROKE_FUNCTION keystrokeFunction, const std::wstring &prefetchedText,
                                uint64_t focusToken, uint64_t compositionEpoch)
{
    AsyncKeyRequest request;
    request.message = message;
    request.code = code;
    request.wch = wch;
    request.requestId = requestId;
    request.focusToken = focusToken;
    request.compositionEpoch = compositionEpoch;
    request.deferredReplayToken = deferredReplayToken;
    request.keystrokeFunction = keystrokeFunction;
    request.prefetchedText = prefetchedText;
    // Carry the window the first slice already started; a hand-off must not
    // extend how long a key can wait for its reply. Only a path that reached its
    // session without one starts a window here — the punctuation handler skips
    // its prefetch when the highlighted-candidate condition is false at dispatch
    // and the session then still finds the candidate state applicable — and such
    // a key has not waited at all yet, so waitedMs stays 0.
    const ULONGLONG now = _clock.NowMs();
    request.commitReplyDeadlineTick =
        commitReplyDeadlineTick != 0 ? commitReplyDeadlineTick : now + FANY_IME_COMMIT_REPLY_TIMEOUT_MS;
    const ULONGLONG remainingMs = request.commitReplyDeadlineTick > now ? request.commitReplyDeadlineTick - now : 0;
    const double waitedMs = static_cast<double>(FANY_IME_COMMIT_REPLY_TIMEOUT_MS - remainingMs);

    if (IsCommitReplyPollMessage(message) && Requeue(/*token=*/0, message, std::move(request)))
    {
        // The single-shot read this replaces logged the timeout it took; there
        // is no timeout here, so the hand-off itself is the record. Without it a
        // commit that sits out a stalled engine leaves nothing in the key-latency
        // log until the re-run that finally settles it.
        _effects.ReportNotReady(requestId, waitedMs);
        return;
    }
    // The request cannot be kept alive, so its reply may never be observed. That
    // is the same "delivered but unanswered" state the poll's own end-of-window
    // failure reports: drop the key with a transport reset and never send it
    // again. Reached when the request is not one the cooperative poll owns, which
    // in practice means a session started off the key path (commitReplyMessage
    // == 0): the dispatch could not use the message window, so there is nothing
    // to hand the request back to.
    FailUnanswered(requestId, deferredReplayToken);
}

DWORD CommitReplyPoller::SessionWaitMs() const
{
    if (IsCommitReplyPollMessage(_sessionMessage) && _window.IsUsable())
    {
        return 0;
    }
    return FANY_IME_COMMIT_REPLY_SESSION_WAIT_MS;
}

void CommitReplyPoller::Dispatch()
{
    if (!_window.IsUsable())
    {
        return;
    }

    struct PendingPoll
    {
        uint64_t requestId;
        UINT token;
        UINT message;
    };
    std::vector<PendingPoll> polls;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        for (const auto &entry : _pending)
        {
            // A request still in the posted queue has not started waiting and
            // runs from its own message; dispatching it here would run it ahead
            // of the messages posted before it.
            if (IsCommitReplyPollMessage(entry.second.message) && entry.second.commitReplyDeadlineTick != 0)
            {
                polls.push_back({entry.second.requestId, entry.first, entry.second.message});
            }
        }
    }
    // Commits settle in the order they were sent, not in token order.
    std::sort(polls.begin(), polls.end(),
              [](const PendingPoll &a, const PendingPoll &b) { return a.requestId < b.requestId; });

    // Synchronous dispatch: the timer pass already yielded to the host, and
    // returning with an empty queue is what lets the system generate the next
    // WM_PAINT. Every handler either settles its request or re-arms the timer.
    // Nothing is held while dispatching: the handlers take the same mutex.
    // Waiting requests are matched by request id, not token: an edit session
    // that finds its reply missing hands the request back under a fresh token.
    const auto isWaiting = [](const auto &entry) {
        return IsCommitReplyPollMessage(entry.second.message) && entry.second.commitReplyDeadlineTick != 0;
    };
    for (const PendingPoll &poll : polls)
    {
        _window.Send(poll.message, poll.token);
        std::lock_guard<std::mutex> lock(_mutex);
        if (std::any_of(_pending.begin(), _pending.end(), [&](const auto &entry) {
                return isWaiting(entry) && entry.second.requestId == poll.requestId;
            }))
        {
            // Still waiting: the newer commits stay behind it.
            break;
        }
    }
    bool stillPolling = false;
    {
        // Checked over the whole table: a dispatch may also have started a wait
        // this pass did not snapshot.
        std::lock_guard<std::mutex> lock(_mutex);
        stillPolling = std::any_of(_pending.begin(), _pending.end(), isWaiting);
    }
    if (!stillPolling)
    {
        // Self-limiting: with nothing left to poll the timer would otherwise
        // wake this thread once a tick for the life of the message window.
        _window.StopPollTimer();
    }
}

bool CommitReplyPoller::Poll(UINT message, UINT token, _Inout_ AsyncKeyRequest &request,
                             _Outptr_result_maybenull_ FanyImeNamedpipeDataToTsf **receivedData)
{
    *receivedData = nullptr;
    if (request.commitReplyDeadlineTick == 0)
    {
        request.commitReplyDeadlineTick = _clock.NowMs() + FANY_IME_COMMIT_REPLY_TIMEOUT_MS;
    }

    // An older commit that is still waiting settles first. The Server answers in
    // send order, so its reply is ahead of this one and this one cannot be
    // applied before it; the older key's deadline is also the earlier one.
    bool behindOlderCommit = false;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        for (const auto &entry : _pending)
        {
            if (IsCommitReplyPollMessage(entry.second.message) && entry.second.commitReplyDeadlineTick != 0 &&
                entry.second.requestId < request.requestId)
            {
                behindOlderCommit = true;
                break;
            }
        }
    }

    // Past its own deadline the slice reads anyway, so this key can never wait
    // longer than its window.
    if (!behindOlderCommit || _clock.NowMs() >= request.commitReplyDeadlineTick)
    {
        FanyImeNamedpipeDataToTsf *reply = nullptr;
        const CommitReplyWaitStatus status =
            _pipe.ReadSlice(request.requestId, request.commitReplyDeadlineTick, &reply);
        if (status != CommitReplyWaitStatus::NotReady)
        {
            *receivedData = reply;
            return true;
        }
    }

    // Yield instead of blocking: keep the request pending and wake on the poll
    // timer, so the host message pump runs until the next slice. The fresh
    // dispatch revalidates the token, the focus token and the composition
    // epoch before touching state.
    const uint64_t requestId = request.requestId;
    const uint64_t deferredReplayToken = request.deferredReplayToken;
    if (Requeue(token, message, std::move(request)))
    {
        return false;
    }

    // The request was delivered but can no longer be re-posted, so its reply may
    // never be observed. That is the same "delivered but unanswered" state the
    // transport branch reports: drop the key and never resend it.
    FailUnanswered(requestId, deferredReplayToken);
    return false;
}

bool CommitReplyPoller::FetchForSession(UINT message, UINT token, AsyncKeyRequest &request)
{
    FanyImeNamedpipeDataToTsf *receivedData = nullptr;
    if (!Poll(message, token, request, &receivedData))
    {
        return false;
    }
    if (receivedData->msg_type == FanyImeReplyType::TransportUnavailable)
    {
        // Settled here rather than handed to the session: the transport is
        // already being reset, which may clear the reply cache before the
        // session runs, and a session that misses the cache would block the
        // host again and tear down the freshly reconnected pipe.
        FailUnanswered(request.requestId, request.deferredReplayToken);
        return false;
    }
    // The session that applies the key must not wait for the same reply again.
    _pipe.Cache(request.requestId, *receivedData);
    return true;
}

void CommitReplyPoller::FailUnanswered(uint64_t requestId, uint64_t deferredReplayToken)
{
    const DeferredKeyFailureReason reason = IsDeliveredServerRequestId(requestId)
                                                ? DeferredKeyFailureReason::DeliveryAmbiguous
                                                : DeferredKeyFailureReason::TransportBroken;
    if (deferredReplayToken != 0)
    {
        _effects.FailDeferredKey(deferredReplayToken, reason);
    }
    else
    {
        _effects.ResetSession(DeferredKeyFailureKind::Transport);
    }
}

void CommitReplyPoller::FailSuperseded(const AsyncKeyRequest &request)
{
    // A key that yielded waiting for its commit reply was delivered: the Server
    // may already have committed while the host ended the composition. Dropping
    // it as stale would leave the Server ahead of TSF. A focus change already
    // discarded everything the key belonged to, so that one stays stale.
    if (request.commitReplyDeadlineTick != 0 && !request.leftBehind &&
        _effects.IsFocusSessionCurrent(request.focusToken))
    {
        FailUnanswered(request.requestId, request.deferredReplayToken);
        return;
    }
    _effects.FailDeferredKey(request.deferredReplayToken, DeferredKeyFailureReason::Superseded);
}

bool CommitReplyPoller::LeaveWaitingCommits()
{
    std::lock_guard<std::mutex> lock(_mutex);
    for (const auto &entry : _pending)
    {
        if (entry.second.message == WM_AsyncLanguageSwitchMode)
        {
            return false;
        }
    }
    bool left = false;
    for (auto &entry : _pending)
    {
        if (entry.second.commitReplyDeadlineTick != 0)
        {
            entry.second.leftBehind = true;
            left = true;
        }
    }
    return left;
}

void CommitReplyPoller::Clear()
{
    std::vector<uint64_t> deferredReplayTokens;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        for (const auto &entry : _pending)
        {
            if (entry.second.deferredReplayToken != 0)
            {
                deferredReplayTokens.push_back(entry.second.deferredReplayToken);
            }
        }
        _pending.clear();
    }
    for (uint64_t replayToken : deferredReplayTokens)
    {
        _effects.FailDeferredKey(replayToken, DeferredKeyFailureReason::Superseded);
    }
}

UINT CommitReplyPoller::ExchangeSessionMessage(UINT message)
{
    const UINT previous = _sessionMessage;
    _sessionMessage = message;
    return previous;
}
