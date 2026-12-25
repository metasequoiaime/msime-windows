#pragma once

#include <Windows.h>
#include <cstdint>

#include "../../../engine/contracts/windows_ipc.h"

// How one slice of a committing key's reply wait ended.
enum class CommitReplyWaitStatus
{
    // *reply holds the authoritative reply (or a cached one).
    Ready,
    // No reply yet and the total window is not over. The pipe is left up, the
    // reply is not consumed and nothing is torn down: the caller must yield
    // (re-post its message) and poll again.
    NotReady,
    // A real transfer failure, or the total window expired. *reply holds a
    // TransportUnavailable frame; the caller takes the existing reset path.
    Transport,
};
// Edit-session result for a commit whose reply had not arrived yet. Nothing was
// applied and the session itself put its request back into the cooperative poll,
// so the deferred key behind it stays alive and is never sent a second time.
// The message handler does not act on this value: the session performs that
// hand-off precisely in the cases where no handler can observe a result at all.
constexpr HRESULT FANY_S_COMMIT_REPLY_NOT_READY = MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_ITF, 0x0302);
// True when requestId names a request that was actually written to the Server,
// i.e. a lost reply is DeliveryAmbiguous rather than DefinitelyNotSent.
inline bool IsDeliveredServerRequestId(uint64_t requestId)
{
    return requestId != FANY_IME_NO_REQUEST_ID && requestId != FANY_IME_UNSOLICITED_REQUEST_ID;
}
// Edit-session result for a commit whose reply never arrived although the
// request was delivered. The key is dropped with the composition and never
// sent again (DeferredKeyFailureReason::DeliveryAmbiguous).
constexpr HRESULT FANY_E_COMMIT_REPLY_AMBIGUOUS = __HRESULT_FROM_WIN32(ERROR_TIMEOUT);
// A key handler applied its key, but the result differs from what the deferred
// FIFO projected for the keys queued behind it. Maps to ProjectionInvalidated.
constexpr HRESULT FANY_S_PROJECTION_INVALIDATED = MAKE_HRESULT(SEVERITY_SUCCESS, FACILITY_ITF, 0x0301);

// A session's own read of its committing reply. Source provides HasReplyToRead
// and Read with the pipe read path's contract.
template <class Source>
CommitReplyWaitStatus ReadSessionCommitReply(Source &source, uint64_t expectedRequestId, DWORD blockingWaitMs,
                                             _Out_ struct FanyImeNamedpipeDataToTsf **reply)
{
    *reply = nullptr;

    if (blockingWaitMs != 0)
    {
        // Nothing can re-run this session, so it waits the bounded single shot.
        // Without a notReady out-parameter the read path always yields a frame:
        // the reply, or TransportUnavailable for a timeout or a real failure.
        struct FanyImeNamedpipeDataToTsf *fetched = source.Read(expectedRequestId, blockingWaitMs, nullptr);
        *reply = fetched;
        return fetched->msg_type == FanyImeReplyType::TransportUnavailable ? CommitReplyWaitStatus::Transport
                                                                           : CommitReplyWaitStatus::Ready;
    }

    // Same nonblocking probe a slice uses: only read when there is something to
    // consume, or a state only the read path can report (a request id that can
    // never be paired, a missing or dead pipe). A healthy pipe with nothing in
    // it is NotReady — a session must not wait on the host UI thread.
    if (!source.HasReplyToRead(expectedRequestId))
    {
        return CommitReplyWaitStatus::NotReady;
    }

    bool notReady = true;
    struct FanyImeNamedpipeDataToTsf *fetched = source.Read(expectedRequestId, 0, &notReady);
    // With notReady set, the read path returns null only at its cooperative
    // boundaries (nothing readable, or only other requests' frames consumed
    // before the zero-length deadline). Every real failure still comes back as a
    // TransportUnavailable frame, so a broken pipe keeps its full reset.
    if (fetched == nullptr)
    {
        return CommitReplyWaitStatus::NotReady;
    }

    *reply = fetched;
    return fetched->msg_type == FanyImeReplyType::TransportUnavailable ? CommitReplyWaitStatus::Transport
                                                                       : CommitReplyWaitStatus::Ready;
}
