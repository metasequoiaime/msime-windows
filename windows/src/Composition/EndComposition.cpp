#include "Private.h"
#include "Globals.h"
#include "EditSession.h"
#include "MetasequoiaIME.h"
#include "stats_collector.h"
#include "CompositionProcessorEngine.h"
#include "FanyDefines.h"
#include "OfflineCommitPolicy.h"
#include <debugapi.h>
#include <fmt/xchar.h>

namespace
{
HRESULT SafeEndComposition(_In_ ITfComposition *composition, TfEditCookie ec)
{
    if (composition == nullptr)
    {
        return E_INVALIDARG;
    }

    __try
    {
        return composition->EndComposition(ec);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return E_FAIL;
    }
}
} // namespace

//////////////////////////////////////////////////////////////////////
//
//    ITfEditSession
//        CEditSessionBase
// CEndCompositionEditSession class
//
//////////////////////////////////////////////////////////////////////

//+---------------------------------------------------------------------------
//
// CEndCompositionEditSession
//
//----------------------------------------------------------------------------

class CEndCompositionEditSession : public CEditSessionBase
{
  public:
    CEndCompositionEditSession(_In_ CMetasequoiaIME *pTextService, _In_ ITfContext *pContext,
                               _In_ ITfComposition *expectedComposition, uint64_t focusToken,
                               bool bypassFocusValidation)
        : CEditSessionBase(pTextService, pContext), _expectedComposition(expectedComposition), _focusToken(focusToken),
          _bypassFocusValidation(bypassFocusValidation)
    {
        _expectedComposition->AddRef();
    }

    ~CEndCompositionEditSession() override
    {
        _expectedComposition->Release();
    }

    // ITfEditSession
    STDMETHODIMP DoEditSession(TfEditCookie ec)
    {
        const auto sessionScope = _pTextService->_EnterEditSession();
        if (!_pTextService->_IsCompositionCurrent(_expectedComposition) ||
            (!_bypassFocusValidation && !_pTextService->_IsFocusSessionCurrent(_focusToken, _pContext)))
        {
            return S_FALSE;
        }
        _pTextService->_TerminateComposition(ec, _pContext, TRUE);
        return S_OK;
    }

  private:
    ITfComposition *_expectedComposition;
    uint64_t _focusToken;
    bool _bypassFocusValidation;
};

class CKeepTypedTextEditSession : public CEditSessionBase
{
  public:
    CKeepTypedTextEditSession(_In_ CMetasequoiaIME *pTextService, _In_ ITfContext *pContext, UINT resetToken)
        : CEditSessionBase(pTextService, pContext), _resetToken(resetToken)
    {
    }

    STDMETHODIMP DoEditSession(TfEditCookie ec)
    {
        const auto sessionScope = _pTextService->_EnterEditSession();
        if (_pTextService->_IsLocalSessionResetCurrent(_resetToken))
        {
            _pTextService->_HandleKeepTypedTextAndEndComposition(ec, _pContext);
        }
        _pTextService->_CompleteLocalSessionReset(_resetToken);
        return S_OK;
    }

  private:
    UINT _resetToken;
};

//////////////////////////////////////////////////////////////////////
//
// CMetasequoiaIME class
//
//////////////////////////////////////////////////////////////////////

CMetasequoiaIME::KeptTextCaret CMetasequoiaIME::_CaptureKeptTextCaret(TfEditCookie ec, _In_ ITfContext *pContext)
{
    KeptTextCaret caret;
    TF_SELECTION selection = {};
    ULONG fetched = 0;
    if (FAILED(pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched)) || fetched != 1)
    {
        return caret;
    }
    caret.selection = selection.range;
    ITfRange *composition = nullptr;
    if (_pComposition && SUCCEEDED(_pComposition->GetRange(&composition)) && composition)
    {
        caret.inComposition = _IsRangeCovered(ec, caret.selection, composition) != FALSE;
        composition->Release();
    }
    return caret;
}

// A caret left inside the composition goes to its end, so the next letters do not
// split the kept text. A caret the user put elsewhere stays there.
void CMetasequoiaIME::_PlaceKeptTextCaret(TfEditCookie ec, _In_ ITfContext *pContext, KeptTextCaret caret)
{
    if (!caret.selection)
    {
        return;
    }
    ITfRange *end = nullptr;
    if (caret.inComposition && _pComposition && SUCCEEDED(_pComposition->GetRange(&end)) && end)
    {
        end->Collapse(ec, TF_ANCHOR_END);
    }
    TF_SELECTION selection = {};
    selection.range = end ? end : caret.selection;
    selection.style.ase = TF_AE_NONE;
    selection.style.fInterimChar = FALSE;
    pContext->SetSelection(ec, 1, &selection);
    if (end)
    {
        end->Release();
    }
    caret.selection->Release();
}

void CMetasequoiaIME::_HandleKeepTypedTextAndEndComposition(TfEditCookie ec, _In_ ITfContext *pContext)
{
    const KeptTextCaret caret = _CaptureKeptTextCaret(ec, pContext);
    if (GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Empty &&
        !(_focus.LocalResetWaitsForQueuedSessions() && _inlinePreview == InlinePreview::Spelling))
    {
        const std::wstring typed = _ApplyCharacterWidthForCommit(BuildOfflineCommitText(
            GlobalIme::word_for_creating_word, _pCompositionProcessorEngine->GetKeystrokeBuffer().ToWString(), L'\0'));
        CStringRange typedRange;
        typedRange.Set(typed.c_str(), typed.length());
        const HRESULT hr = _SetCompositionTextAndSelection(ec, pContext, &typedRange);
        if (FAILED(hr))
        {
            _DebugCompositionRecovery(L"keep-typed-text", hr);
        }
    }
    _PlaceKeptTextCaret(ec, pContext, caret);
    if (!_focus.LocalResetWaitsForQueuedSessions())
    {
        _inlinePreview = InlinePreview::None;
    }
    _DeleteCandidateList(FALSE, pContext);
    _ClearCreatingWordState();
    _TerminateComposition(ec, pContext, TRUE);
}

HRESULT CMetasequoiaIME::_RequestKeepTypedTextEditSession(_In_ ITfContext *pContext, UINT resetToken)
{
    CKeepTypedTextEditSession *pEditSession = new (std::nothrow) CKeepTypedTextEditSession(this, pContext, resetToken);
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

//+---------------------------------------------------------------------------
//
// _TerminateComposition
//
//----------------------------------------------------------------------------

void CMetasequoiaIME::_TerminateComposition(TfEditCookie ec, _In_ ITfContext *pContext, BOOL discardPreview,
                                            _Out_opt_ HRESULT *result, bool countStatistics)
{
    if (result)
    {
        *result = S_OK;
    }

    if (_pComposition != nullptr)
    {
        // Every operation below crosses COM and can re-enter
        // OnCompositionTerminated. Hold exact local references and only clear
        // service ownership if the same composition is still current after
        // the call returns.
        ITfComposition *terminatingComposition = _pComposition;
        terminatingComposition->AddRef();
        ITfContext *ownerContext = _pContext;
        if (ownerContext)
        {
            ownerContext->AddRef();
        }

        // Selection leaving the range or TIP deactivation can end it on behalf of
        // the host. An explicit completion (including Enter on raw spelling) keeps it.
        const bool removeText = discardPreview && _inlinePreview != InlinePreview::None;
        _inlinePreview = InlinePreview::None;
        if (removeText)
        {
            const HRESULT removeHr = _RemoveDummyCompositionForComposing(ec, terminatingComposition);
            if (FAILED(removeHr))
                _DebugCompositionRecovery(L"end-composition-preview", removeHr);
            if (!_IsCompositionCurrent(terminatingComposition))
            {
                // SetText itself ended the old composition. Its callback owns cleanup.
                if (ownerContext)
                    ownerContext->Release();
                terminatingComposition->Release();
                return;
            }
        }

        // 中英文间加空格：只在主动上屏时补（候选、回车上屏原文、切换中英文）。discardPreview 表示宿主或
        // 光标离开替用户结束了组合，那不是用户要上屏的时刻，文字原样留下，后备记录也不再可信。
        if (!discardPreview)
        {
            if (!_ApplyChineseAsciiSpacingBeforeCommit(ec, pContext, terminatingComposition))
            {
                // The spacing SetText ended the composition re-entrantly; its callback owns cleanup.
                if (ownerContext)
                    ownerContext->Release();
                terminatingComposition->Release();
                return;
            }
        }
        else
        {
            _ForgetChineseAsciiSpacingMemory();
        }

        // Read the committed text before any COM call below can change or end
        // the composition. Only an explicit commit counts. A cancel commits
        // nothing, and a discard (selection leaving the range, deactivation)
        // is not a user commit even when the text stays in the document. Both
        // are skipped explicitly: hosts such as Chromium can keep the
        // surrounding draft inside the composition range, so sampling it there
        // would count existing document text as fresh input. The strict path
        // counts only once the host has accepted the end: a refused end is
        // cancelled by the failure reset and never reaches the document.
        const bool captureStats = MsimeStats::ShouldCaptureCompositionStats(!discardPreview && countStatistics);
        if (!captureStats)
        {
            // Claim the first-observer slot, so a re-entrant
            // OnCompositionTerminated for this composition cannot sample it.
            _compositionStatsCaptured.store(true, std::memory_order_release);
        }
        MsimeStats::CharClassCounts deferredStats;
        const bool statsDeferred =
            captureStats && _CaptureCompositionStats(ec, terminatingComposition, result ? &deferredStats : nullptr);

        // remove the display attribute from the composition range.
        _ClearCompositionDisplayAttributes(ec, pContext, terminatingComposition);

        const HRESULT endResult = SafeEndComposition(terminatingComposition, ec);
        if (result)
        {
            *result = endResult;
            if (endResult != S_OK)
            {
                // A language switch must not change modes after a refused end. Keep the
                // current composition owned so the normal failure reset can
                // cancel it; a re-entrant termination already owns its cleanup.
                if (ownerContext)
                {
                    ownerContext->Release();
                }
                terminatingComposition->Release();
                return;
            }
            if (statsDeferred)
            {
                MsimeStats::QueueStatisticsEvent(deferredStats);
            }
        }
        if (FAILED(endResult) && _pComposition == terminatingComposition)
        {
            // if we fail to EndComposition, then we need to close the reverse reading window.
            _DeleteCandidateList(TRUE, pContext);
        }

        if (_pComposition == terminatingComposition)
        {
            _pComposition->Release();
            _pComposition = nullptr;
            _inlinePreview = InlinePreview::None;
            uint64_t nextEpoch = _compositionEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;
            if (nextEpoch == 0)
            {
                _compositionEpoch.fetch_add(1, std::memory_order_acq_rel);
            }

            // Clear the context only as part of releasing this exact
            // composition. A re-entrant callback may already have installed a
            // newer composition on the same ITfContext pointer.
            if (_pContext == ownerContext && _pContext)
            {
                _pContext->Release();
                _pContext = nullptr;
            }
        }

        if (ownerContext)
        {
            ownerContext->Release();
        }
        terminatingComposition->Release();
    }
}

//+---------------------------------------------------------------------------
//
// _EndComposition
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_EndComposition(_In_opt_ ITfContext *pContext, _In_opt_ ITfComposition *expectedComposition,
                                         bool bypassFocusValidation)
{
    ITfComposition *target = expectedComposition ? expectedComposition : _pComposition;
    if (pContext == nullptr || target == nullptr)
    {
        return S_FALSE;
    }
    CEndCompositionEditSession *pEditSession = new (std::nothrow)
        CEndCompositionEditSession(this, pContext, target, _CaptureFocusSessionToken(), bypassFocusValidation);
    HRESULT hr = S_OK;

    if (nullptr != pEditSession)
    {
        HRESULT editSessionHr = E_FAIL;
        const HRESULT requestHr = pContext->RequestEditSession(_tfClientId, pEditSession,
                                                               TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &editSessionHr);
        hr = FAILED(requestHr) ? requestHr : editSessionHr;
        pEditSession->Release();
    }
    else
    {
        hr = E_OUTOFMEMORY;
    }
    return hr;
}
