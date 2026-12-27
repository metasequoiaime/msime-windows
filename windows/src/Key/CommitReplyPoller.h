#pragma once

#include <Windows.h>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>

#include "../IME/MetasequoiaIMEBaseStructure.h"
#include "../IPC/CommitReplyWait.h"
#include "DeferredKeyFailurePolicy.h"

const DWORD WM_AsyncFinalizeCandidate = WM_USER + 11;
const DWORD WM_AsyncPunctuationCommit = WM_USER + 12;
const DWORD WM_AsyncNumberCandidateCommit = WM_USER + 13;
const DWORD WM_AsyncServerCandidateKey = WM_USER + 14;
const DWORD WM_AsyncLanguageSwitchMode = WM_USER + 29;

struct AsyncKeyRequest
{
    UINT message = 0;
    UINT code = 0;
    WCHAR wch = L'\0';
    uint64_t requestId = UINT64_MAX;
    uint64_t focusToken = 0;
    uint64_t compositionEpoch = 0;
    uint64_t deferredReplayToken = 0;
    // Which key function the edit session must run. WM_AsyncFinalizeCandidate
    // carries the two finalize variants as well as the bare convert it was
    // built for, so the classification travels with the request instead of
    // being re-derived from the key.
    KEYSTROKE_FUNCTION keystrokeFunction = FUNCTION_FINALIZE_CANDIDATELIST;
    std::wstring prefetchedText;
    // End of the cooperative commit-reply window (GetTickCount64 domain),
    // 0 until the first slice starts it. Kept on the request so a re-posted
    // slice resumes the same window instead of restarting it.
    ULONGLONG commitReplyDeadlineTick = 0;
    bool leftBehind = false;
};

struct CommitReplyPipe
{
    virtual CommitReplyWaitStatus ReadSlice(uint64_t requestId, ULONGLONG deadlineTick,
                                            FanyImeNamedpipeDataToTsf **reply) = 0;
    virtual void Cache(uint64_t requestId, const FanyImeNamedpipeDataToTsf &reply) = 0;
};

struct CommitReplyClock
{
    virtual ULONGLONG NowMs() = 0;
};

struct CommitReplyWindow
{
    virtual bool IsUsable() = 0;
    virtual UINT NextToken() = 0;
    virtual bool StartPollTimer() = 0;
    virtual void StopPollTimer() = 0;
    virtual bool Post(UINT message, UINT token) = 0;
    virtual void Send(UINT message, UINT token) = 0;
};

struct CommitReplyEffects
{
    virtual bool IsFocusSessionCurrent(uint64_t focusToken) = 0;
    virtual void FailDeferredKey(uint64_t replayToken, DeferredKeyFailureReason reason) = 0;
    virtual void ResetSession(DeferredKeyFailureKind kind) = 0;
    virtual void ReportNotReady(uint64_t requestId, double waitedMs) = 0;
};

class CommitReplyPoller
{
  public:
    // Bound on the table. Every path that takes a fresh slot,
    // posting a key or a session handing its request back, checks it.
    static constexpr size_t kMaxPending = 64;

    CommitReplyPoller(CommitReplyPipe &pipe, CommitReplyClock &clock, CommitReplyWindow &window,
                      CommitReplyEffects &effects)
        : _pipe(pipe), _clock(clock), _window(window), _effects(effects)
    {
    }

    // Takes a slot for a key that carries its focus token and composition epoch,
    // and posts its message. The key is failed when that is not possible.
    bool Submit(AsyncKeyRequest request);
    bool Take(UINT message, UINT token, _Out_ AsyncKeyRequest &request);
    // One slice of a committing key's reply wait. The wait runs on the host UI
    // thread, so instead of blocking for the whole window this polls without
    // blocking, re-queues the request on "not ready", and returns false so the
    // handler yields the message pump. A request that is behind an older
    // waiting commit yields without reading, so commits settle in send order.
    // Returns true with *receivedData set to the reply or to a
    // TransportUnavailable frame.
    bool Poll(UINT message, UINT token, _Inout_ AsyncKeyRequest &request,
              _Outptr_result_maybenull_ FanyImeNamedpipeDataToTsf **receivedData);
    // Puts a request back in the table and wakes the poll timer.
    // token == 0 means the caller never held a slot of its own (an edit session
    // handing a request back): a free slot is taken instead.
    bool Requeue(UINT token, UINT message, AsyncKeyRequest request);
    // Runs on TIMER_COMMIT_REPLY_POLL: re-dispatches, oldest request first, the
    // requests that yielded waiting for their committing reply, and stops the
    // timer once none is left.
    void Dispatch();
    // Fetches the reply a commit key's edit session would otherwise wait for and
    // caches it by request id, so the session consumes it at once. Returns false
    // when the caller must not invoke the session: it yielded, or the reply was
    // a transport failure that has already been settled here.
    bool FetchForSession(UINT message, UINT token, AsyncKeyRequest &request);
    // A delivered commit key whose reply is lost: the Server may already have
    // committed, so it is dropped and never resent, with a transport reset.
    void FailUnanswered(uint64_t requestId, uint64_t deferredReplayToken);
    // The request's focus token or composition epoch was replaced. A commit
    // key that already yielded waiting for its reply was delivered, so on the
    // same focus it fails as unanswered instead of being dropped as stale.
    void FailSuperseded(const AsyncKeyRequest &request);
    bool LeaveWaitingCommits();
    void Clear();
    // Hands a committing key whose reply has not arrived back to
    // Poll, resuming the window the request already started so
    // TIMER_COMMIT_REPLY_POLL picks it up again. Called from the edit session
    // itself, because that is the only place that runs both when the session is
    // granted synchronously and when it is granted asynchronously. A request
    // that cannot be kept alive is dropped as unanswered, the same cost the
    // poll's own end-of-window failure takes.
    void HandOff(uint64_t requestId, uint64_t deferredReplayToken, UINT message, ULONGLONG commitReplyDeadlineTick,
                 UINT code, WCHAR wch, KEYSTROKE_FUNCTION keystrokeFunction, const std::wstring &prefetchedText,
                 uint64_t focusToken, uint64_t compositionEpoch);
    // The committing sessions record, for the length of their key handler, which
    // poll message owns the request they apply (0 when none does), so the reply
    // read inside the handler knows whether a not-ready reply can be handed back.
    // Returns the previous value for the caller to restore.
    UINT ExchangeSessionMessage(UINT message);
    // How long the running session's own commit-reply read may block: 0 when its
    // request can be handed back to Poll, otherwise the bounded
    // single-shot wait (FANY_IME_COMMIT_REPLY_SESSION_WAIT_MS) a session with
    // nothing to hand back to has always had.
    DWORD SessionWaitMs() const;

  private:
    CommitReplyPipe &_pipe;
    CommitReplyClock &_clock;
    CommitReplyWindow &_window;
    CommitReplyEffects &_effects;
    std::mutex _mutex;
    std::map<UINT, AsyncKeyRequest> _pending;
    // See ExchangeSessionMessage. UI thread only, like the sessions.
    UINT _sessionMessage = 0;
};
