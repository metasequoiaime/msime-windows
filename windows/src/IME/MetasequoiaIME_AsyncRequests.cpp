// Edit sessions requested from the key path (direct punctuation, smart punctuation, deferred
// application text), the pending Server candidate slot, and the async key request table.

#include "Private.h"
#include "Globals.h"
#include "MetasequoiaIME.h"
#include "CandidateListUIPresenter.h"
#include "CompositionProcessorEngine.h"
#include "Compartment.h"
#include "define.h"
#include <debugapi.h>
#include <namedpipeapi.h>
#include <winnt.h>
#include <winuser.h>
#include <Windows.h>
#include <shellapi.h>
#include <algorithm>
#include <atomic>
#include <string>
#include <vector>
#include "FanyLog.h"
#include "Ipc.h"
#include "CommonUtils.h"
#include "Global/FanyDefines.h"
#include "Utils/FanyUtils.h"
#include "../Utils/PerfTimer.h"
#include "MetasequoiaIMEInternal.h"
#include "../Key/DeferredReplayCompletion.h"

using namespace metasequoia_ime_detail;

namespace
{
class CPunctuationCommitEditSession : public CEditSessionBase
{
  public:
    CPunctuationCommitEditSession(CMetasequoiaIME *pTextService, ITfContext *pContext, UINT code, WCHAR wch,
                                  uint64_t requestId, LARGE_INTEGER requestStartQpc, std::wstring prefetchedText,
                                  uint64_t focusToken, uint64_t compositionEpoch, uint64_t deferredReplayToken,
                                  UINT commitReplyMessage, ULONGLONG commitReplyDeadlineTick)
        : CEditSessionBase(pTextService, pContext), _code(code), _wch(wch), _requestId(requestId),
          _requestStartQpc(requestStartQpc), _prefetchedText(std::move(prefetchedText)), _focusToken(focusToken),
          _compositionEpoch(compositionEpoch), _deferredReplayToken(deferredReplayToken),
          _commitReplyMessage(commitReplyMessage), _commitReplyDeadlineTick(commitReplyDeadlineTick)
    {
        if (_requestStartQpc.QuadPart == 0)
        {
            QueryPerformanceCounter(&_requestStartQpc);
        }
    }

    STDMETHODIMP DoEditSession(TfEditCookie ec) override
    {
        const auto sessionScope = _pTextService->_EnterEditSession();
        DeferredReplayCompletion<CMetasequoiaIME> completion{_pTextService, _deferredReplayToken};

        if (!_pTextService->_IsFocusSessionCurrent(_focusToken, _pContext) ||
            !_pTextService->_IsCompositionEpochCurrent(_compositionEpoch))
        {
            return S_FALSE;
        }
        completion.superseded = false;
        const UINT outerCommitReplyMessage =
            _pTextService->_CommitReplyPoller().ExchangeSessionMessage(_commitReplyMessage);
        HRESULT hr =
            _pTextService->_HandleCompositionPunctuation(ec, _pContext, _code, _wch, _requestId, _prefetchedText);
        _pTextService->_CommitReplyPoller().ExchangeSessionMessage(outerCommitReplyMessage);
        completion.Record(hr);
        if (hr == FANY_S_COMMIT_REPLY_NOT_READY)
        {
            // Same rule as CKeyHandlerEditSession: only the session itself runs
            // both when the manager granted it synchronously and when it did not,
            // so the hand-off has to happen here. Suppressing the failure above
            // without handing off would leave the deferred token in flight for
            // good and gate every later key. _HandleCompositionPunctuation only
            // reports not-ready from the highlighted-candidate branch, which this
            // session reaches only if the candidate state changed between the
            // dispatch and this run.
            _pTextService->_CommitReplyPoller().HandOff(_requestId, _deferredReplayToken, _commitReplyMessage,
                                                        _commitReplyDeadlineTick, _code, _wch, FUNCTION_PUNCTUATION,
                                                        _prefetchedText, _focusToken, _compositionEpoch);
        }
        return hr;
    }

  private:
    UINT _code;
    WCHAR _wch;
    uint64_t _requestId;
    LARGE_INTEGER _requestStartQpc;
    std::wstring _prefetchedText;
    uint64_t _focusToken;
    uint64_t _compositionEpoch;
    uint64_t _deferredReplayToken;
    // The asynchronous key request this session is applying, when there is one:
    // the message that owns the cooperative reply poll and the end of the window
    // that poll must keep using. Needed to hand the request back when the commit
    // reply has not arrived.
    UINT _commitReplyMessage;
    ULONGLONG _commitReplyDeadlineTick;
};

class CSmartPunctuationEditSession : public CEditSessionBase
{
  public:
    CSmartPunctuationEditSession(CMetasequoiaIME *pTextService, ITfContext *pContext, WCHAR wch,
                                 KEYSTROKE_FUNCTION function, uint64_t focusToken)
        : CEditSessionBase(pTextService, pContext), _wch(wch), _function(function), _focusToken(focusToken)
    {
    }

    STDMETHODIMP DoEditSession(TfEditCookie ec) override
    {
        const auto sessionScope = _pTextService->_EnterEditSession();
        // The document/state may already belong to another focus session by
        // the time the request is serviced; the key was claimed synchronously,
        // so there is nothing to hand back to the host here.
        if (!_pTextService->_IsFocusSessionCurrent(_focusToken, _pContext))
        {
            return S_FALSE;
        }
        return _pTextService->_ExecuteSmartPunctuationAction(ec, _pContext, _wch, _function);
    }

  private:
    WCHAR _wch;
    KEYSTROKE_FUNCTION _function;
    uint64_t _focusToken;
};

// Secondary session for the case where CSmartPunctuationEditSession could not
// be serviced at all. It only writes the key's own character (space or Chinese
// punctuation) so a synchronously claimed key is not silently lost, and it
// validates the focus session itself instead of reusing the primary request
// path (which would recurse into the same failure).
class CSmartPunctuationFallbackEditSession : public CEditSessionBase
{
  public:
    CSmartPunctuationFallbackEditSession(CMetasequoiaIME *pTextService, ITfContext *pContext, WCHAR wch,
                                         KEYSTROKE_FUNCTION function, uint64_t focusToken)
        : CEditSessionBase(pTextService, pContext), _wch(wch), _function(function), _focusToken(focusToken)
    {
    }

    STDMETHODIMP DoEditSession(TfEditCookie ec) override
    {
        const auto sessionScope = _pTextService->_EnterEditSession();
        if (!_pTextService->_IsFocusSessionCurrent(_focusToken, _pContext))
        {
            return S_FALSE;
        }
        return _pTextService->_ExecuteSmartPunctuationFallback(ec, _pContext, _wch, _function);
    }

  private:
    WCHAR _wch;
    KEYSTROKE_FUNCTION _function;
    uint64_t _focusToken;
};

class CJapaneseSelectionScriptEditSession : public CEditSessionBase
{
  public:
    CJapaneseSelectionScriptEditSession(CMetasequoiaIME *pTextService, ITfContext *pContext, UINT keycode,
                                        uint64_t focusToken)
        : CEditSessionBase(pTextService, pContext), _keycode(keycode), _focusToken(focusToken)
    {
    }

    STDMETHODIMP DoEditSession(TfEditCookie ec) override
    {
        if (!_pTextService->_IsFocusSessionCurrent(_focusToken, _pContext))
        {
            return S_FALSE;
        }
        return _pTextService->_ExecuteJapaneseSelectionScript(ec, _pContext, _keycode);
    }

  private:
    UINT _keycode;
    uint64_t _focusToken;
};

class CDeferredApplicationTextEditSession : public CEditSessionBase
{
  public:
    CDeferredApplicationTextEditSession(CMetasequoiaIME *pTextService, ITfContext *pContext, WCHAR wch,
                                        uint64_t focusToken, uint64_t focusGeneration, uint64_t replayToken)
        : CEditSessionBase(pTextService, pContext), _wch(wch), _focusToken(focusToken),
          _focusGeneration(focusGeneration), _replayToken(replayToken)
    {
    }

    STDMETHODIMP DoEditSession(TfEditCookie ec) override
    {
        const auto sessionScope = _pTextService->_EnterEditSession();
        const bool replayCurrent =
            _pTextService->_IsDeferredKeyReplayCurrent(_replayToken, _focusGeneration, _pContext);
        const bool fallbackActive = _pTextService->_IsServerUnavailableFallbackActive();
        const bool focusCurrent = _pTextService->_IsFocusSessionCurrent(_focusToken, _pContext);
        if (!replayCurrent || (!fallbackActive && !focusCurrent))
        {
            _pTextService->_FailDeferredKey(_replayToken, DeferredKeyFailureReason::Superseded);
            return S_FALSE;
        }

        TF_SELECTION selection = {};
        ULONG fetched = 0;
        bool textApplied = false;
        HRESULT hr = _pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched);
        if (SUCCEEDED(hr) && fetched == 1 && selection.range)
        {
            hr = selection.range->SetText(ec, 0, &_wch, 1);
            if (SUCCEEDED(hr))
            {
                // SetText is the irreversible operation.  A subsequent
                // selection-placement failure must not retry the character,
                // otherwise the application receives it twice.
                textApplied = true;
                selection.range->Collapse(ec, TF_ANCHOR_END);
                hr = _pContext->SetSelection(ec, 1, &selection);
            }
            selection.range->Release();
        }
        else if (SUCCEEDED(hr))
        {
            hr = E_FAIL;
        }

        if (textApplied)
        {
            _pTextService->_CompleteDeferredKeyReplay(_replayToken);
        }
        else
        {
            _pTextService->_FailDeferredKey(_replayToken, DeferredKeyFailureReason::HostEditRejected);
        }
        return hr;
    }

  private:
    WCHAR _wch;
    uint64_t _focusToken;
    uint64_t _focusGeneration;
    uint64_t _replayToken;
};

} // namespace

HRESULT CMetasequoiaIME::_RequestDeferredApplicationTextEditSession(_In_ ITfContext *pContext, WCHAR wch,
                                                                    uint64_t expectedFocusToken,
                                                                    uint64_t expectedFocusGeneration,
                                                                    uint64_t deferredReplayToken)
{
    if (pContext == nullptr || wch == L'\0' || deferredReplayToken == 0)
    {
        _CompleteDeferredKeyReplay(deferredReplayToken);
        return E_INVALIDARG;
    }

    CDeferredApplicationTextEditSession *editSession = new (std::nothrow) CDeferredApplicationTextEditSession(
        this, pContext, wch, expectedFocusToken, expectedFocusGeneration, deferredReplayToken);
    if (editSession == nullptr)
    {
        _FailDeferredKey(deferredReplayToken, DeferredKeyFailureReason::EditSessionRequestFailed);
        return E_OUTOFMEMORY;
    }

    HRESULT editSessionHr = E_FAIL;
    const HRESULT requestHr =
        pContext->RequestEditSession(_tfClientId, editSession, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &editSessionHr);
    editSession->Release();
    if (FAILED(requestHr) || FAILED(editSessionHr))
    {
        _FailDeferredKey(deferredReplayToken, DeferredKeyFailureReason::EditSessionRequestFailed);
    }
    return FAILED(requestHr) ? requestHr : editSessionHr;
}

HRESULT CMetasequoiaIME::_RequestDirectPunctuationEditSession(_In_ ITfContext *pContext, UINT code, WCHAR wch,
                                                              uint64_t requestId, std::wstring prefetchedText,
                                                              uint64_t expectedFocusToken,
                                                              uint64_t expectedCompositionEpoch,
                                                              uint64_t deferredReplayToken, UINT commitReplyMessage,
                                                              ULONGLONG commitReplyDeadlineTick)
{
    if (pContext == nullptr)
    {
        return E_INVALIDARG;
    }

    LARGE_INTEGER requestStartQpc = {};
    QueryPerformanceCounter(&requestStartQpc);

    CPunctuationCommitEditSession *pEditSession = new (std::nothrow) CPunctuationCommitEditSession(
        this, pContext, code, wch, requestId, requestStartQpc, std::move(prefetchedText),
        expectedFocusToken != 0 ? expectedFocusToken : _CaptureFocusSessionToken(),
        expectedCompositionEpoch != 0 ? expectedCompositionEpoch : _CaptureCompositionEpoch(), deferredReplayToken,
        commitReplyMessage, commitReplyDeadlineTick);
    if (pEditSession == nullptr)
    {
        _FailDeferredKey(deferredReplayToken, DeferredKeyFailureReason::EditSessionRequestFailed);
        return E_OUTOFMEMORY;
    }

    HRESULT editSessionHr = E_FAIL;
    PerfTimer requestTimer;
    HRESULT requestHr =
        pContext->RequestEditSession(_tfClientId, pEditSession, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &editSessionHr);
    pEditSession->Release();
    if (FAILED(requestHr) || FAILED(editSessionHr))
    {
        _FailDeferredKey(deferredReplayToken, DeferredKeyFailureReason::EditSessionRequestFailed);
    }
    return FAILED(requestHr) ? requestHr : editSessionHr;
}

HRESULT CMetasequoiaIME::_RequestSmartPunctuationEditSession(_In_ ITfContext *pContext, WCHAR wch,
                                                             KEYSTROKE_FUNCTION function,
                                                             uint64_t expectedFocusGeneration)
{
    if (pContext == nullptr)
    {
        return E_INVALIDARG;
    }
    // The key belongs to a focus topology that is already gone. It was claimed
    // by the Test sink, so drop it rather than edit the new topology.
    if (expectedFocusGeneration == 0 || expectedFocusGeneration != _deferredKeyFocusGeneration)
    {
        return S_FALSE;
    }

    CSmartPunctuationEditSession *pEditSession =
        new (std::nothrow) CSmartPunctuationEditSession(this, pContext, wch, function, _CaptureFocusSessionToken());
    if (pEditSession == nullptr)
    {
        return E_OUTOFMEMORY;
    }

    HRESULT editSessionHr = E_FAIL;
    const HRESULT requestHr =
        pContext->RequestEditSession(_tfClientId, pEditSession, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &editSessionHr);
    pEditSession->Release();
    const HRESULT hr = FAILED(requestHr) ? requestHr : editSessionHr;
    if (FAILED(hr))
    {
        // The key was claimed synchronously and can no longer be handed back to
        // the host, so run a minimal second session that writes the key's own
        // character. If even that fails the key is visibly lost — a host that
        // refuses every write leaves no other option.
        HRESULT fallbackHr = E_OUTOFMEMORY;
        CSmartPunctuationFallbackEditSession *pFallbackSession = new (std::nothrow)
            CSmartPunctuationFallbackEditSession(this, pContext, wch, function, _CaptureFocusSessionToken());
        if (pFallbackSession != nullptr)
        {
            HRESULT fallbackEditSessionHr = E_FAIL;
            const HRESULT fallbackRequestHr = pContext->RequestEditSession(
                _tfClientId, pFallbackSession, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &fallbackEditSessionHr);
            pFallbackSession->Release();
            fallbackHr = FAILED(fallbackRequestHr) ? fallbackRequestHr : fallbackEditSessionHr;
        }
        if (FAILED(fallbackHr))
        {
            DebugTsfIssue47(L"smart-punctuation-fallback", FANY_IME_NO_REQUEST_ID, 0, wch, 0,
                            static_cast<UINT>(function), 1, _IsComposing(),
                            _pCompositionProcessorEngine ? _pCompositionProcessorEngine->GetVirtualKeyLength() : 0,
                            fallbackHr);
        }
    }
    return hr;
}

HRESULT CMetasequoiaIME::_RequestJapaneseSelectionScriptEditSession(_In_ ITfContext *pContext, UINT keycode,
                                                                    uint64_t expectedFocusGeneration)
{
    if (pContext == nullptr)
    {
        return E_INVALIDARG;
    }
    if (expectedFocusGeneration == 0 || expectedFocusGeneration != _deferredKeyFocusGeneration)
    {
        return S_FALSE;
    }

    CJapaneseSelectionScriptEditSession *pEditSession =
        new (std::nothrow) CJapaneseSelectionScriptEditSession(this, pContext, keycode, _CaptureFocusSessionToken());
    if (pEditSession == nullptr)
    {
        return E_OUTOFMEMORY;
    }

    HRESULT editSessionHr = E_FAIL;
    const HRESULT requestHr =
        pContext->RequestEditSession(_tfClientId, pEditSession, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &editSessionHr);
    pEditSession->Release();
    return FAILED(requestHr) ? requestHr : editSessionHr;
}

void CMetasequoiaIME::_QueuePendingServerCandidate(UINT msgType, _In_z_ const WCHAR *pCandidateString)
{
    std::lock_guard<std::mutex> lock(_pendingCommitCandidateMutex);
    _hasPendingServerCandidate = true;
    _pendingServerCandidateMsgType = msgType;
    _pendingServerCandidateString = pCandidateString ? pCandidateString : L"";
}

bool CMetasequoiaIME::_TakePendingServerCandidate(_Out_ UINT *pMsgType, _Out_ std::wstring *pCandidateString)
{
    if (pMsgType == nullptr || pCandidateString == nullptr)
    {
        return false;
    }

    std::lock_guard<std::mutex> lock(_pendingCommitCandidateMutex);
    if (!_hasPendingServerCandidate)
    {
        return false;
    }

    *pMsgType = _pendingServerCandidateMsgType;
    pCandidateString->swap(_pendingServerCandidateString);
    _hasPendingServerCandidate = false;
    _pendingServerCandidateMsgType = Global::DataFromServerMsgType::OutofRange;
    return true;
}

bool CMetasequoiaIME::_PostAsyncKeyRequest(UINT message, UINT code, WCHAR wch, uint64_t requestId,
                                           std::wstring prefetchedText, uint64_t expectedFocusToken,
                                           uint64_t expectedCompositionEpoch, uint64_t deferredReplayToken,
                                           KEYSTROKE_FUNCTION keystrokeFunction)
{
    switch (message)
    {
    case WM_AsyncServerCandidateKey:
    case WM_AsyncLanguageSwitchMode:
    case WM_AsyncFinalizeCandidate:
    case WM_AsyncPunctuationCommit:
    case WM_AsyncNumberCandidateCommit:
        break;
    default:
        _FailDeferredKey(deferredReplayToken, DeferredKeyFailureReason::AsyncPostFailed);
        return false;
    }

    const uint64_t focusToken = expectedFocusToken != 0 ? expectedFocusToken : _CaptureFocusSessionToken();
    const uint64_t compositionEpoch =
        expectedCompositionEpoch != 0 ? expectedCompositionEpoch : _CaptureCompositionEpoch();
    return _commitReplyPoller.Submit(AsyncKeyRequest{message, code, wch, requestId, focusToken, compositionEpoch,
                                                     deferredReplayToken, keystrokeFunction,
                                                     std::move(prefetchedText)});
}

CommitReplyWaitStatus CMetasequoiaIME::CommitReplyHost::ReadSlice(uint64_t requestId, ULONGLONG deadlineTick,
                                                                  FanyImeNamedpipeDataToTsf **reply)
{
    return TryReadCommitReplySlice(requestId, deadlineTick, reply);
}

void CMetasequoiaIME::CommitReplyHost::Cache(uint64_t requestId, const FanyImeNamedpipeDataToTsf &reply)
{
    CacheCommitReplyForEditSession(requestId, reply);
}

ULONGLONG CMetasequoiaIME::CommitReplyHost::NowMs()
{
    return GetTickCount64();
}

bool CMetasequoiaIME::CommitReplyHost::IsUsable()
{
    const HWND ownerWindow = service->_msgWndHandle;
    return ownerWindow && IsWindow(ownerWindow);
}

UINT CMetasequoiaIME::CommitReplyHost::NextToken()
{
    return NextWindowMessageToken();
}

bool CMetasequoiaIME::CommitReplyHost::StartPollTimer()
{
    return SetTimer(service->_msgWndHandle, TIMER_COMMIT_REPLY_POLL, COMMIT_REPLY_POLL_INTERVAL_MS, nullptr) != 0;
}

void CMetasequoiaIME::CommitReplyHost::StopPollTimer()
{
    // Teardown during a dispatch leaves no window, and KillTimer(nullptr) would
    // reach a thread timer of the host.
    if (service->_msgWndHandle)
    {
        KillTimer(service->_msgWndHandle, TIMER_COMMIT_REPLY_POLL);
    }
}

bool CMetasequoiaIME::CommitReplyHost::Post(UINT message, UINT token)
{
    return PostMessage(service->_msgWndHandle, message, static_cast<WPARAM>(token), 0) != FALSE;
}

void CMetasequoiaIME::CommitReplyHost::Send(UINT message, UINT token)
{
    SendMessage(service->_msgWndHandle, message, static_cast<WPARAM>(token), 0);
}

bool CMetasequoiaIME::CommitReplyHost::IsFocusSessionCurrent(uint64_t focusToken)
{
    return service->_IsFocusSessionCurrent(focusToken);
}

void CMetasequoiaIME::CommitReplyHost::FailDeferredKey(uint64_t replayToken, DeferredKeyFailureReason reason)
{
    service->_FailDeferredKey(replayToken, reason);
}

void CMetasequoiaIME::CommitReplyHost::ResetSession(DeferredKeyFailureKind kind)
{
    service->_ResetSessionAfterFailure(kind);
}

void CMetasequoiaIME::CommitReplyHost::ReportNotReady(uint64_t requestId, double waitedMs)
{
    DebugTsfKeyLatency(L"reply-not-ready", requestId, waitedMs, S_OK);
}

void CMetasequoiaIME::_ClearPendingIpcRequests()
{
    _commitReplyPoller.Clear();
    ResetNamedpipeReplyState();

    std::lock_guard<std::mutex> lock(_pendingCommitCandidateMutex);
    _pendingServerCommitMessages.clear();
    _pendingWorkerSwitchMessages.clear();
    _pendingServerCandidateString.clear();
    _hasPendingServerCandidate = false;
    _pendingServerCandidateMsgType = Global::DataFromServerMsgType::OutofRange;
}
