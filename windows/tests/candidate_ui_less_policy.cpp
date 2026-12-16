#include "UI/CandidateUiLessPolicy.h"

// Do not use assert: Release builds must execute these checks too.
int main()
{
    using namespace CandidateUiLessPolicy;

    // A normal host asks for the UI element, so the IME draws it.
    if (!ImeDrawsElement(true, false, false))
    {
        return 1;
    }
    // A host that answers pbShow=FALSE draws the candidates itself. This is the
    // Overwatch case: activation flags did not carry UIELEMENTENABLEDONLY.
    if (ImeDrawsElement(false, false, false))
    {
        return 2;
    }
    // IgnoreHostUiLess keeps the IME window for Valve games.
    if (!ImeDrawsElement(false, true, true))
    {
        return 3;
    }
    // Activation flags still force UI-less for hosts that never answer.
    if (ImeDrawsElement(true, false, true))
    {
        return 4;
    }
    // The ignored-host override wins over the activation flag.
    if (!ImeDrawsElement(false, true, false))
    {
        return 5;
    }

    // Every composition starts before BeginUIElement can report the host's
    // choice. The session-level flag is cleared at EndUIElement, so the page
    // request runs again for the next composition instead of relying on a
    // latch that could leak into a password field or another document.
    if (!ShouldRequestPageAfterBegin(false, false))
    {
        return 6;
    }
    if (ShouldRequestPageAfterBegin(true, false))
    {
        return 7;
    }
    if (ShouldRequestPageAfterBegin(false, true))
    {
        return 8;
    }
    if (ShouldRequestPageAfterBegin(true, true))
    {
        return 9;
    }

    // CommitCandidateAndContinue starts a fresh composition for the remaining
    // keystrokes after deleting the old presenter. When the session was already
    // known to be UI-less, BeginUIElement does not re-request the page, so this
    // path must request it; otherwise ShouldRequestPageAfterBegin already does.
    if (!ShouldRequestPageAfterCommitContinue(true, false))
    {
        return 10;
    }
    if (ShouldRequestPageAfterCommitContinue(false, false))
    {
        return 11;
    }
    if (ShouldRequestPageAfterCommitContinue(true, true))
    {
        return 12;
    }
    if (ShouldRequestPageAfterCommitContinue(false, true))
    {
        return 13;
    }

    // Normal hosts always refresh the IME-owned candidate window from the worker,
    // regardless of whether a synchronous UI-less payload or worker push exists.
    if (ResolveWorkerCandidateAction(true, false, false) != WorkerCandidateAction::RefreshImeWindow)
    {
        return 14;
    }
    if (ResolveWorkerCandidateAction(true, false, true) != WorkerCandidateAction::RefreshImeWindow)
    {
        return 15;
    }
    if (ResolveWorkerCandidateAction(true, true, false) != WorkerCandidateAction::RefreshImeWindow)
    {
        return 16;
    }
    if (ResolveWorkerCandidateAction(true, true, true) != WorkerCandidateAction::RefreshImeWindow)
    {
        return 17;
    }

    // UI-less hosts apply a synchronous UiLessComposition payload when present.
    if (ResolveWorkerCandidateAction(false, true, false) != WorkerCandidateAction::ApplyUiLessPayload)
    {
        return 18;
    }
    if (ResolveWorkerCandidateAction(false, true, true) != WorkerCandidateAction::ApplyUiLessPayload)
    {
        return 19;
    }

    // UI-less hosts with no synchronous page defer only when a worker push is
    // expected (NeedToCreateWord, open-list CompositionRestored, remainder
    // rebuild, or first-key BeginUIElement discovery).
    if (ResolveWorkerCandidateAction(false, false, true) != WorkerCandidateAction::DeferToWorkerPush)
    {
        return 20;
    }

    // Without a synchronous page or an expected worker push (reply timeout,
    // non-UiLessComposition frame, or Zhuyin candidate list closed), clear the
    // presenter and notify the host so stale candidates do not linger on screen.
    if (ResolveWorkerCandidateAction(false, false, false) != WorkerCandidateAction::ClearUiLessHost)
    {
        return 21;
    }

    return 0;
}
