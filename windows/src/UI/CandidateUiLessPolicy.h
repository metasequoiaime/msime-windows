#pragma once

// The TSF host has two ways to tell the IME who draws the candidate UI:
// the activation flags, sampled once in ActivateEx, and the per-composition
// answer to ITfUIElementMgr::BeginUIElement. Games often activate the TIP
// without TF_TMF_UIELEMENTENABLEDONLY and still return pbShow=FALSE for every
// composition. The BeginUIElement answer is the one that describes the
// composition in front of the user, so it must win.
namespace CandidateUiLessPolicy
{
// Mirrors the _isShowMode decision in CCandidateListUIPresenter::BeginUIElement.
// true means the IME draws the candidate UI; false means the host does.
constexpr bool ImeDrawsElement(bool host_show, bool ignore_host_ui_less, bool activate_ui_less)
{
    if (ignore_host_ui_less)
    {
        return true;
    }
    if (activate_ui_less)
    {
        return false;
    }
    return host_show;
}

// The first key of a composition is sent before that composition's
// BeginUIElement can run. When the host turns out to draw candidates itself,
// that key went to the Server without the UI-less flag and the Server skipped
// the candidate page. Ask for the page once the answer is known, so the first
// character is not left without a candidate list.
constexpr bool ShouldRequestPageAfterBegin(bool was_ui_less, bool ime_draws_element)
{
    return !was_ui_less && !ime_draws_element;
}

// CommitCandidateAndContinue ends the old composition (and deletes its
// presenter, which already consumed the 5th-key UiLessComposition reply)
// before starting a new composition for the remaining keystrokes.
// When BeginUIElement just discovered UI-less mode (was_ui_less == false),
// ShouldRequestPageAfterBegin already requests the page; when the session
// was already known to be UI-less (e.g. TF_TMF_UIELEMENTENABLEDONLY hosts
// like FF14), BeginUIElement skips that request and this path must ask
// the Server for the remainder's candidate page once the new composition
// is live.
constexpr bool ShouldRequestPageAfterCommitContinue(bool was_ui_less, bool ime_draws_element)
{
    return was_ui_less && !ime_draws_element;
}

// How _HandleCompositionInputWorker updates the candidate presenter after
// rewriting the composition text.
enum class WorkerCandidateAction
{
    // IME draws its own candidate window: replace local placeholder and notify
    // the Server candidate UI session.
    RefreshImeWindow,
    // Host draws candidates and this edit session received a synchronous
    // UiLessComposition page: apply it and notify the host when current.
    ApplyUiLessPayload,
    // Host draws candidates, no synchronous UI-less page arrived, and a worker
    // push is expected to supply the authoritative page (e.g. NeedToCreateWord,
    // CompositionRestored with open candidates, CommitCandidateAndContinue
    // remainder rebuild, or first-key BeginUIElement discovery): leave the
    // presenter alone so a page already pushed via UiLessCandidatesChanged is
    // not wiped out and no empty UpdateUIElement is sent.
    DeferToWorkerPush,
    // Host draws candidates, no synchronous UI-less page arrived, and no worker
    // push is expected (e.g. reply timeout, non-UiLessComposition frame, or
    // Zhuyin candidate list closed): clear the presenter and notify the host
    // with an empty list so stale candidates are not left on screen.
    ClearUiLessHost,
};

constexpr WorkerCandidateAction ResolveWorkerCandidateAction(bool ime_draws_element, bool got_ui_less_page,
                                                             bool expect_worker_push)
{
    if (ime_draws_element)
    {
        return WorkerCandidateAction::RefreshImeWindow;
    }
    if (got_ui_less_page)
    {
        return WorkerCandidateAction::ApplyUiLessPayload;
    }
    return expect_worker_push ? WorkerCandidateAction::DeferToWorkerPush : WorkerCandidateAction::ClearUiLessHost;
}
} // namespace CandidateUiLessPolicy
