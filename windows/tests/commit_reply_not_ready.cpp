// The client-side commit-reply contract: a committing reply that has not arrived yet must never
// be reported as a transport failure, must never drop the key waiting for it, and must be handed
// back to the cooperative poll on the same window.

#include "Key/CommitReplyPoller.h"
#include "Key/DeferredReplayCompletion.h"

#include <functional>
#include <iostream>
#include <utility>
#include <vector>

#define CHECK(condition)                                                                                               \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(condition))                                                                                              \
        {                                                                                                              \
            std::cerr << "Failed at line " << __LINE__ << ": " << #condition << '\n';                                  \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (false)

namespace
{
using Failures = std::vector<std::pair<uint64_t, DeferredKeyFailureReason>>;
constexpr auto kAmbiguous = DeferredKeyFailureReason::DeliveryAmbiguous;
constexpr auto kSuperseded = DeferredKeyFailureReason::Superseded;

struct Host : CommitReplyPipe, CommitReplyClock, CommitReplyWindow, CommitReplyEffects
{
    ULONGLONG clockMs = 10000;
    bool usable = true;
    bool timerAvailable = true;
    bool postAvailable = true;
    bool timerStopped = false;
    int timerStarts = 0;
    int posts = 0;
    std::vector<DeferredKeyFailureKind> resets;
    std::vector<std::pair<uint64_t, double>> notReady;
    bool focusCurrent = true;
    UINT nextToken = 100;
    CommitReplyWaitStatus sliceStatus = CommitReplyWaitStatus::NotReady;
    FanyImeNamedpipeDataToTsf frame{};
    std::vector<uint64_t> reads;
    std::vector<uint64_t> cached;
    std::function<void(UINT token)> onSend;
    Failures failed;
    CommitReplyPoller poller{*this, *this, *this, *this};

    CommitReplyWaitStatus ReadSlice(uint64_t requestId, ULONGLONG, FanyImeNamedpipeDataToTsf **reply) override
    {
        reads.push_back(requestId);
        *reply = sliceStatus == CommitReplyWaitStatus::NotReady ? nullptr : &frame;
        return sliceStatus;
    }
    void Cache(uint64_t requestId, const FanyImeNamedpipeDataToTsf &) override
    {
        cached.push_back(requestId);
    }
    ULONGLONG NowMs() override
    {
        return clockMs;
    }
    bool IsUsable() override
    {
        return usable;
    }
    UINT NextToken() override
    {
        return nextToken++;
    }
    bool StartPollTimer() override
    {
        ++timerStarts;
        return timerAvailable;
    }
    void StopPollTimer() override
    {
        timerStopped = true;
    }
    bool Post(UINT, UINT) override
    {
        ++posts;
        return postAvailable;
    }
    void Send(UINT, UINT token) override
    {
        if (onSend)
            onSend(token);
    }
    bool IsFocusSessionCurrent(uint64_t) override
    {
        return focusCurrent;
    }
    void FailDeferredKey(uint64_t token, DeferredKeyFailureReason reason) override
    {
        failed.emplace_back(token, reason);
    }
    void ResetSession(DeferredKeyFailureKind kind) override
    {
        resets.push_back(kind);
    }
    void ReportNotReady(uint64_t requestId, double waitedMs) override
    {
        notReady.emplace_back(requestId, waitedMs);
    }

    void HandOff(uint64_t requestId, uint64_t replayToken, ULONGLONG windowEnd,
                 UINT message = WM_AsyncFinalizeCandidate)
    {
        poller.HandOff(requestId, replayToken, message, windowEnd, 0x20, L' ', FUNCTION_FINALIZE_CANDIDATELIST, L"一致",
                       5, 6);
    }
    bool Submit(uint64_t requestId, uint64_t replayToken = 0, UINT message = WM_AsyncFinalizeCandidate)
    {
        AsyncKeyRequest request;
        request.message = message;
        request.requestId = requestId;
        request.focusToken = 5;
        request.deferredReplayToken = replayToken;
        return poller.Submit(request);
    }
    bool Take(UINT token, AsyncKeyRequest &request, UINT message = WM_AsyncFinalizeCandidate)
    {
        return poller.Take(message, token, request);
    }
};

struct Source
{
    bool readable = false;
    bool yieldsFrame = false;
    int reads = 0;
    DWORD timeoutMs = 0;
    FanyImeNamedpipeDataToTsf frame{};

    bool HasReplyToRead(uint64_t) const
    {
        return readable;
    }
    FanyImeNamedpipeDataToTsf *Read(uint64_t, DWORD timeout, bool *notReady)
    {
        ++reads;
        timeoutMs = timeout;
        if (notReady)
            *notReady = !yieldsFrame;
        return yieldsFrame ? &frame : nullptr;
    }
};

int checkReplyReadContract()
{
    FanyImeNamedpipeDataToTsf *reply = nullptr;

    // A healthy pipe with nothing in it is NotReady without entering the read path.
    Source idle;
    CHECK(ReadSessionCommitReply(idle, 8818, 0, &reply) == CommitReplyWaitStatus::NotReady);
    CHECK(reply == nullptr && idle.reads == 0);

    // Readable, but only other requests' frames were there: still NotReady, on a zero-length wait.
    idle.readable = true;
    CHECK(ReadSessionCommitReply(idle, 8818, 0, &reply) == CommitReplyWaitStatus::NotReady);
    CHECK(reply == nullptr && idle.reads == 1 && idle.timeoutMs == 0);

    // A real transfer failure keeps its reset; an authoritative reply is handed over unchanged.
    Source source;
    source.readable = source.yieldsFrame = true;
    source.frame.msg_type = FanyImeReplyType::TransportUnavailable;
    CHECK(ReadSessionCommitReply(source, 8818, 0, &reply) == CommitReplyWaitStatus::Transport);
    CHECK(reply == &source.frame);
    source.frame.msg_type = FanyImeReplyType::Normal;
    CHECK(ReadSessionCommitReply(source, 8818, 0, &reply) == CommitReplyWaitStatus::Ready);
    CHECK(reply == &source.frame);

    // A session nothing can re-run reads even when the probe sees nothing, on the bounded wait.
    Source blocking;
    blocking.yieldsFrame = true;
    blocking.frame.msg_type = FanyImeReplyType::TransportUnavailable;
    CHECK(ReadSessionCommitReply(blocking, 8818, FANY_IME_COMMIT_REPLY_SESSION_WAIT_MS, &reply) ==
          CommitReplyWaitStatus::Transport);
    CHECK(reply == &blocking.frame && blocking.reads == 1);
    CHECK(blocking.timeoutMs == FANY_IME_COMMIT_REPLY_SESSION_WAIT_MS);
    return 0;
}

// Only a session whose request a poll owns, with a live message window, may read without waiting.
int checkSessionWaitContract()
{
    Host host;
    CHECK(host.poller.ExchangeSessionMessage(WM_AsyncFinalizeCandidate) == 0);
    CHECK(host.poller.SessionWaitMs() == 0);
    CHECK(host.poller.ExchangeSessionMessage(0) == WM_AsyncFinalizeCandidate);
    CHECK(host.poller.SessionWaitMs() == FANY_IME_COMMIT_REPLY_SESSION_WAIT_MS);
    host.poller.ExchangeSessionMessage(WM_AsyncFinalizeCandidate);
    host.usable = false;
    CHECK(host.poller.SessionWaitMs() == FANY_IME_COMMIT_REPLY_SESSION_WAIT_MS);
    return 0;
}

// The timer pass keeps running while any request still waits, including one a session handed
// back under a fresh token during the very dispatch that pass made.
int checkDispatchContract()
{
    Host host;
    // A key still in the posted queue has no window yet and is not the timer's to run.
    CHECK(host.Submit(8800));
    host.HandOff(8818, 77, host.clockMs + 700);
    host.HandOff(8819, 78, host.clockMs + 700);
    std::vector<uint64_t> dispatched;
    host.onSend = [&](UINT token) {
        AsyncKeyRequest request;
        host.Take(token, request);
        dispatched.push_back(request.requestId);
        host.HandOff(request.requestId, request.deferredReplayToken, request.commitReplyDeadlineTick);
    };
    host.poller.Dispatch();
    // The newer commit stays behind the one that is still waiting.
    CHECK(dispatched == std::vector<uint64_t>{8818});
    CHECK(!host.timerStopped && host.failed.empty());

    dispatched.clear();
    host.onSend = [&](UINT token) {
        AsyncKeyRequest request;
        host.Take(token, request);
        dispatched.push_back(request.requestId);
    };
    host.poller.Dispatch();
    CHECK((dispatched == std::vector<uint64_t>{8818, 8819}));
    CHECK(host.timerStopped);
    return 0;
}

int checkHandOffContract()
{
    // Back in the poll on exactly the window it had, with everything the re-run needs.
    Host host;
    host.clockMs = 20000;
    const ULONGLONG windowEnd = host.clockMs + 700;
    host.HandOff(8818, 77, windowEnd);
    CHECK(host.timerStarts == 1 && host.posts == 0);
    CHECK((host.notReady == std::vector<std::pair<uint64_t, double>>{{8818, 800.0}}));
    AsyncKeyRequest queued;
    CHECK(host.Take(100, queued));
    CHECK(queued.requestId == 8818 && queued.deferredReplayToken == 77 && queued.focusToken == 5);
    CHECK(queued.compositionEpoch == 6 && queued.keystrokeFunction == FUNCTION_FINALIZE_CANDIDATELIST);
    CHECK(queued.prefetchedText == L"一致" && queued.commitReplyDeadlineTick == windowEnd);
    CHECK(host.failed.empty());

    // A request that never started a window opens one now, and never stays at 0.
    host.HandOff(9000, 78, 0, WM_AsyncPunctuationCommit);
    CHECK(host.Take(101, queued, WM_AsyncPunctuationCommit));
    CHECK(queued.commitReplyDeadlineTick == host.clockMs + FANY_IME_COMMIT_REPLY_TIMEOUT_MS);

    // A hand-off takes a free slot instead of overwriting a key that is already waiting.
    Host occupied;
    CHECK(occupied.Submit(41));
    occupied.nextToken = 100;
    occupied.HandOff(9100, 79, windowEnd);
    CHECK(occupied.Take(100, queued) && queued.requestId == 41);
    CHECK(occupied.Take(101, queued) && queued.requestId == 9100);

    // Nothing can keep the request alive: dropped as unanswered, never left unpolled.
    Host noWindow;
    noWindow.usable = false;
    noWindow.HandOff(9200, 80, 0);
    CHECK((noWindow.failed == Failures{{80, kAmbiguous}}));

    // Without a timer the posted message keeps it; only losing both drops the key.
    Host posted;
    posted.timerAvailable = false;
    posted.HandOff(9300, 81, 0);
    CHECK(posted.failed.empty() && posted.Take(100, queued));
    Host dead;
    dead.timerAvailable = dead.postAvailable = false;
    dead.HandOff(9400, 82, 0);
    CHECK((dead.failed == Failures{{82, kAmbiguous}}) && !dead.Take(100, queued));

    // Only a committing message owns a poll.
    Host foreign;
    foreign.HandOff(9500, 83, windowEnd, WM_USER + 9);
    CHECK((foreign.failed == Failures{{83, kAmbiguous}}) && !foreign.Take(100, queued, WM_USER + 9));

    // The table is bounded for hand-offs and freshly posted keys alike.
    Host full;
    for (uint64_t id = 1; id <= CommitReplyPoller::kMaxPending; ++id)
        CHECK(full.Submit(id));
    full.HandOff(9600, 84, windowEnd);
    CHECK((full.failed == Failures{{84, kAmbiguous}}));
    CHECK(!full.Submit(9700, 85));
    CHECK(full.failed.back() == std::make_pair(uint64_t{85}, DeferredKeyFailureReason::AsyncPostFailed));
    return 0;
}

int checkPollContract()
{
    Host host;
    CHECK(host.Submit(10, 1) && host.Submit(11, 2));
    AsyncKeyRequest older;
    AsyncKeyRequest newer;
    FanyImeNamedpipeDataToTsf *reply = nullptr;
    CHECK(host.Take(100, older));
    CHECK(!host.poller.Poll(WM_AsyncFinalizeCandidate, 100, older, &reply));

    // Behind an older waiting commit nothing is read until this key's own window is over.
    host.reads.clear();
    CHECK(host.Take(101, newer));
    CHECK(!host.poller.Poll(WM_AsyncFinalizeCandidate, 101, newer, &reply));
    CHECK(host.reads.empty());
    host.sliceStatus = CommitReplyWaitStatus::Transport;
    host.frame.msg_type = FanyImeReplyType::TransportUnavailable;
    CHECK(host.Take(101, newer));
    host.clockMs += FANY_IME_COMMIT_REPLY_TIMEOUT_MS;
    CHECK(!host.poller.FetchForSession(WM_AsyncFinalizeCandidate, 101, newer));
    CHECK((host.failed == Failures{{2, kAmbiguous}}) && host.cached.empty());

    host.sliceStatus = CommitReplyWaitStatus::Ready;
    host.frame.msg_type = FanyImeReplyType::Normal;
    CHECK(host.Take(100, older));
    CHECK(host.poller.FetchForSession(WM_AsyncFinalizeCandidate, 100, older));
    CHECK(host.cached == std::vector<uint64_t>{10});

    // Superseded: a key that already waited was delivered, unless its focus is gone too.
    host.failed.clear();
    host.poller.FailSuperseded(older);
    host.focusCurrent = false;
    host.poller.FailSuperseded(older);
    CHECK((host.failed == Failures{{1, kAmbiguous}, {1, kSuperseded}}));

    host.failed.clear();
    host.focusCurrent = true;
    CHECK(host.Submit(12, 3) && !host.poller.LeaveWaitingCommits());
    CHECK(host.poller.Requeue(200, WM_AsyncFinalizeCandidate, older) && host.poller.LeaveWaitingCommits());
    CHECK(host.Take(200, older));
    host.poller.FailSuperseded(older);
    CHECK((host.failed == Failures{{1, kSuperseded}}));

    AsyncKeyRequest language = older;
    language.message = WM_AsyncLanguageSwitchMode;
    language.leftBehind = false;
    CHECK(host.poller.Requeue(201, language.message, language) && !host.poller.LeaveWaitingCommits());
    CHECK(host.Take(201, language, WM_AsyncLanguageSwitchMode));
    host.failed.clear();
    host.poller.FailSuperseded(language);
    CHECK((host.failed == Failures{{1, kAmbiguous}}));

    host.failed.clear();
    host.poller.Clear();
    CHECK((host.failed == Failures{{3, kSuperseded}}));
    return 0;
}

// A key that cannot be queued is reported, and a key without a replay token resets as much as its message needs.
int checkSubmitFailureContract()
{
    AsyncKeyRequest queued;
    Host unposted;
    unposted.postAvailable = false;
    CHECK(!unposted.Submit(20, 7));
    CHECK((unposted.failed == Failures{{7, DeferredKeyFailureReason::AsyncPostFailed}}));
    CHECK(!unposted.Take(100, queued));
    CHECK(!unposted.Submit(21));
    CHECK(!unposted.Submit(22, 0, WM_AsyncLanguageSwitchMode));

    Host noWindow;
    noWindow.usable = false;
    CHECK(!noWindow.Submit(23));
    CHECK(!noWindow.Submit(24, 0, WM_AsyncLanguageSwitchMode));

    Host full;
    for (uint64_t id = 1; id <= CommitReplyPoller::kMaxPending; ++id)
        CHECK(full.Submit(id));
    CHECK(!full.Submit(25));
    CHECK(!full.Submit(26, 0, WM_AsyncLanguageSwitchMode));

    const std::vector<DeferredKeyFailureKind> byMessage = {DeferredKeyFailureKind::Resync,
                                                           DeferredKeyFailureKind::Transport};
    CHECK(unposted.resets == byMessage && noWindow.resets == byMessage && full.resets == byMessage);

    // A posted key that has not started waiting does not hold a later one back.
    Host unstarted;
    CHECK(unstarted.Submit(5) && unstarted.Submit(11));
    AsyncKeyRequest later;
    FanyImeNamedpipeDataToTsf *reply = nullptr;
    CHECK(unstarted.Take(101, later));
    CHECK(!unstarted.poller.Poll(WM_AsyncFinalizeCandidate, 101, later, &reply));
    CHECK(unstarted.reads == std::vector<uint64_t>{11});
    return 0;
}

struct Service
{
    std::vector<uint64_t> completed;
    Failures failed;
    void _CompleteDeferredKeyReplay(uint64_t token)
    {
        completed.push_back(token);
    }
    void _FailDeferredKey(uint64_t token, DeferredKeyFailureReason reason)
    {
        failed.emplace_back(token, reason);
    }
};

// A not-ready reply is neither completing the key (not applied) nor failing it (it is in flight).
int checkSessionCompletionContract()
{
    Service service;
    const auto settle = [&](uint64_t token, HRESULT result) {
        DeferredReplayCompletion<Service> completion{&service, token};
        completion.superseded = false;
        completion.Record(result);
    };
    settle(77, FANY_S_COMMIT_REPLY_NOT_READY);
    settle(0, E_FAIL);
    CHECK(service.completed.empty() && service.failed.empty());
    settle(78, HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE));
    settle(79, S_OK);
    settle(82, FANY_E_COMMIT_REPLY_AMBIGUOUS);
    settle(83, FANY_S_PROJECTION_INVALIDATED);
    CHECK(service.completed == std::vector<uint64_t>{79});
    CHECK((service.failed == Failures{{78, DeferredKeyFailureReason::TransportBroken},
                                      {82, kAmbiguous},
                                      {83, DeferredKeyFailureReason::ProjectionInvalidated}}));
    return 0;
}
} // namespace

int main()
{
    for (const auto check :
         {checkReplyReadContract, checkSessionWaitContract, checkDispatchContract, checkHandOffContract,
          checkPollContract, checkSubmitFailureContract, checkSessionCompletionContract})
    {
        if (const int failed = check())
            return failed;
    }
    return 0;
}
