#pragma once

#include <cstdint>

#include "../IPC/CommitReplyWait.h"
#include "DeferredKeyFailurePolicy.h"

// Settles the deferred key behind a committing edit session when the session
// returns, whichever way it returns.
template <class Service> struct DeferredReplayCompletion
{
    Service *textService;
    uint64_t token;
    bool applied = false;
    // Until the key handler runs, a return means the session was rejected
    // as belonging to an older focus token, composition epoch or reset.
    bool superseded = true;
    bool deliveryAmbiguous = false;
    bool transportBroken = false;
    bool projectionInvalidated = false;
    // The committing reply had not arrived: the session applied nothing and
    // hands the request (and this token) back to the poll.
    bool commitReplyNotReady = false;
    // What the key handler's result says about the key.
    void Record(HRESULT result)
    {
        applied = result == S_OK;
        deliveryAmbiguous = result == FANY_E_COMMIT_REPLY_AMBIGUOUS;
        transportBroken = result == HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE);
        projectionInvalidated = result == FANY_S_PROJECTION_INVALIDATED;
        commitReplyNotReady = result == FANY_S_COMMIT_REPLY_NOT_READY;
    }
    ~DeferredReplayCompletion()
    {
        if (textService && token != 0)
        {
            if (applied)
            {
                textService->_CompleteDeferredKeyReplay(token);
            }
            else if (!commitReplyNotReady)
            {
                textService->_FailDeferredKey(
                    token,
                    ClassifyEditSessionFailure(superseded, deliveryAmbiguous, transportBroken, projectionInvalidated));
            }
        }
    }
};
