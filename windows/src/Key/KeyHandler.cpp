#include "Private.h"
#include "../../../engine/contracts/jis_kana.h"
#include "../../../engine/contracts/japanese_bracket_candidates.h"
#include "Globals.h"
#include "EditSession.h"
#include "MetasequoiaIME.h"
#include "CandidateListUIPresenter.h"
#include "CandidateUiLessPolicy.h"
#include "CompositionProcessorEngine.h"
#include "MetasequoiaIMEBaseStructure.h"
#include <debugapi.h>
#include <minwindef.h>
#include <string>
#include <fmt/xchar.h>
#include "FanyUtils.h"
#include "Ipc.h"
#include "../IPC/ServerReplyAction.h"
#include "CommitCandidateAndContinuePayload.h"
#include "JapanesePairPunctuation.h"
#include "MultilineCommit.h"
#include "OfflineCommitPolicy.h"
#include "PunctuationCommitText.h"
#include "FanyDefines.h"
#include "../../../engine/contracts/preedit_caret_map.h"
#include "../../../engine/contracts/romaji_preedit.h"
#include "../../../engine/contracts/character_width.h"
#include "../../../engine/contracts/zhuyin_key_policy.h"

namespace
{
thread_local std::wstring g_toggleImeFallbackBuffer;

// The closing half the pressed key would step over, or 0 when the key cannot
// close a tracked pair. Quotes are keyed symmetrically: '"' resolves to either
// half depending on the legacy left/right toggle, so the resolved character
// says nothing about intent and the key itself has to answer.
bool IsPairedPunctuationClosing(WCHAR ch)
{
    // Only a real closing half can close a tracked pair. ASCII halves
    // (direct-mode ',' '.' ':' or the numpad dot) and unrelated marks
    // ('。' ':' ';' ...) must return 0: _TryStepOverPairedPunctuation clears
    // the whole stack on mismatch, so feeding it anything but a real closing
    // half silently degrades the step-over convenience for the pair the user
    // is still inside.
    return FanyPairedPunctuation::IsClosing(ch);
}

WCHAR GetPairedPunctuationStepOverCandidate(WCHAR wch, const std::wstring &resolved)
{
    if (resolved.size() != 1)
    {
        return 0;
    }
    if (wch == L'"')
    {
        return L'”';
    }
    if (wch == L'\'')
    {
        return L'’';
    }
    return IsPairedPunctuationClosing(resolved[0]) ? resolved[0] : 0;
}

} // namespace

//////////////////////////////////////////////////////////////////////
//
// CMetasequoiaIME class
//
//////////////////////////////////////////////////////////////////////

//+---------------------------------------------------------------------------
//
// _IsRangeCovered
//
// Returns TRUE if pRangeTest is entirely contained within pRangeCover.
//
//----------------------------------------------------------------------------

BOOL CMetasequoiaIME::_IsRangeCovered(TfEditCookie ec, _In_ ITfRange *pRangeTest, _In_ ITfRange *pRangeCover)
{
    LONG lResult = 0;
    ;

    if (FAILED(pRangeCover->CompareStart(ec, pRangeTest, TF_ANCHOR_START, &lResult)) || (lResult > 0))
    {
        return FALSE;
    }

    if (FAILED(pRangeCover->CompareEnd(ec, pRangeTest, TF_ANCHOR_END, &lResult)) || (lResult < 0))
    {
        return FALSE;
    }

    return TRUE;
}

//+---------------------------------------------------------------------------
//
// _DeleteCandidateList
//
//----------------------------------------------------------------------------

VOID CMetasequoiaIME::_DeleteCandidateList(BOOL isForce, _In_opt_ ITfContext *pContext)
{
    pContext;

    CCompositionProcessorEngine *pCompositionProcessorEngine = nullptr;
    pCompositionProcessorEngine = _pCompositionProcessorEngine;
    if (pCompositionProcessorEngine)
    {
        pCompositionProcessorEngine->PurgeVirtualKey();
    }

    if (_pCandidateListUIPresenter)
    {
        CCandidateListUIPresenter *pPresenter = _pCandidateListUIPresenter;
        _pCandidateListUIPresenter = nullptr;
        if (isForce || _msgWndHandle == nullptr)
        {
            delete pPresenter; // destructor calls _EndCandidateList() once
        }
        else
        {
            _ScheduleCandidatePresenterCleanup(pPresenter);
        }

        _candidateMode = CANDIDATE_NONE;
        _isCandidateWithWildcard = FALSE;
    }
}

//+---------------------------------------------------------------------------
//
// _HandleComplete
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleComplete(TfEditCookie ec, _In_ ITfContext *pContext)
{
    g_toggleImeFallbackBuffer.clear();
    // The composition ends here, so the creating-word prefix must not survive
    // into the next one: a leftover word would be prepended to its preedit.
    GlobalIme::word_for_creating_word.clear();
    GlobalIme::pending_create_word_preedit.clear();
    Global::ZhuyinCandidateListOpen.store(false, std::memory_order_relaxed);
    _DeleteCandidateList(FALSE, pContext);

    // just terminate the composition
    _TerminateComposition(ec, pContext);

    return S_OK;
}

HRESULT CMetasequoiaIME::_HandleCompleteCommitFirst(TfEditCookie ec, _In_ ITfContext *pContext,
                                                    bool requireSuccessfulEnd)
{
    g_toggleImeFallbackBuffer.clear();
    // Same terminal cleanup as _HandleComplete: the accumulated word belongs to
    // the composition being finished, never to the next one.
    GlobalIme::word_for_creating_word.clear();
    GlobalIme::pending_create_word_preedit.clear();
    Global::ZhuyinCandidateListOpen.store(false, std::memory_order_relaxed);

    _DeleteCandidateList(FALSE, pContext);

    HRESULT endResult = S_OK;
    _TerminateComposition(ec, pContext, FALSE, requireSuccessfulEnd ? &endResult : nullptr);

    return endResult;
}

//+---------------------------------------------------------------------------
//
// _HandleCancel
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCancel(TfEditCookie ec, _In_ ITfContext *pContext)
{
    g_toggleImeFallbackBuffer.clear();
    GlobalIme::word_for_creating_word = L"";
    GlobalIme::pending_create_word_preedit.clear();
    Global::ZhuyinCandidateListOpen.store(false, std::memory_order_relaxed);
    _RemoveDummyCompositionForComposing(ec, _pComposition);

    _DeleteCandidateList(FALSE, pContext);

    // A cancel commits nothing: do not sample the composition range (a host
    // may still expose the surrounding draft through it).
    _TerminateComposition(ec, pContext, FALSE, nullptr, false);

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _HandleEscapeCancel
//
// Esc inside a live creating-word state lets the Server decide the outcome
// (input.escape_keeps_selected_word): drop only the unselected spelling and
// keep the selected word (Rime's ClearNonConfirmedComposition), or cancel the
// whole composition. The Server answers this shape with a CompositionRestored
// frame in both outcomes -- an empty payload for the full cancel -- so the
// hold applies whatever the payload describes. Anything else falls back to
// the local cancel.
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleEscapeCancel(TfEditCookie ec, _In_ ITfContext *pContext, uint64_t requestId)
{
    if (!GlobalIme::word_for_creating_word.empty() && SupportsCompositionRestore() && !Global::IsUiLessMode() &&
        requestId != FANY_IME_NO_REQUEST_ID)
    {
        struct FanyImeNamedpipeDataToTsf *receivedData =
            TryReadDataFromServerPipeWithTimeout(requestId, /*abortTransportOnTimeout=*/false);
        const auto decision = FanyImeServerReply::Interpret(FanyImeServerReply::Awaiting::EscapeKeepingWord,
                                                            receivedData->msg_type, receivedData->candidate_string);
        if (decision.action == FanyImeServerReply::Action::RestoreComposition)
        {
            return _ApplyCreatingWordPayload(ec, pContext, decision.payload);
        }
    }
    return _HandleCancel(ec, pContext);
}

// Drops the selected-word prefix and the toggle fallback spelling. Exits that
// end the composition without going through _HandleComplete / _HandleCancel
// (a host-forced termination) must call this, or the next mode toggle would
// commit the stale word and spelling at the new caret.
void CMetasequoiaIME::_ClearCreatingWordState()
{
    g_toggleImeFallbackBuffer.clear();
    GlobalIme::word_for_creating_word.clear();
    GlobalIme::pending_create_word_preedit.clear();
    Global::ZhuyinCandidateListOpen.store(false, std::memory_order_relaxed);
}

HRESULT CMetasequoiaIME::_HandleOfflineCommit(TfEditCookie ec, _In_ ITfContext *pContext, UINT code, WCHAR wch)
{
    const bool punctuation = wch != L'\0' && code != VK_DIVIDE && code != VK_DECIMAL &&
                             _pCompositionProcessorEngine->IsPunctuation(wch) &&
                             _pCompositionProcessorEngine->GetPunctuationMode(_GetThreadMgr(), _GetClientId()) != FALSE;
    const std::wstring text = BuildOfflineCommitText(GlobalIme::word_for_creating_word,
                                                     _pCompositionProcessorEngine->GetKeystrokeBuffer().ToWString(),
                                                     punctuation ? L'\0' : wch);
    if (!text.empty())
    {
        const std::wstring committed = _ApplyCharacterWidthForCommit(text);
        CStringRange committedRange;
        committedRange.Set(committed.c_str(), committed.length());
        // A refused composition write must never fall back to the current
        // selection, which may no longer cover the same text.
        const HRESULT hr = _pComposition ? _SetCompositionTextAndSelection(ec, pContext, &committedRange)
                                         : _AddCharAndFinalize(ec, pContext, &committedRange, true);
        if (hr != S_OK)
        {
            return hr;
        }
        _HandleComplete(ec, pContext);
    }
    else if (_IsComposing())
    {
        _HandleCancel(ec, pContext);
    }
    return punctuation ? _HandleCompositionPunctuation(ec, pContext, code, wch, FANY_IME_NO_REQUEST_ID, {}) : S_OK;
}

HRESULT CMetasequoiaIME::_HandleToogleIMEMode(TfEditCookie ec, _In_ ITfContext *pContext)
{
    const std::wstring keystrokes = _pCompositionProcessorEngine->GetKeystrokeBuffer().ToWString();
    std::wstring commitString = GlobalIme::word_for_creating_word;

    if (!keystrokes.empty())
    {
        commitString += keystrokes;
    }
    else if (!g_toggleImeFallbackBuffer.empty())
    {
        commitString += g_toggleImeFallbackBuffer;
    }

    // Claim the selected word and reading string before ending composition so a
    // second toggle edit session cannot commit the same text again
    GlobalIme::word_for_creating_word.clear();
    _pCompositionProcessorEngine->PurgeVirtualKey();
    g_toggleImeFallbackBuffer.clear();

    if (!commitString.empty())
    {
        // Keyboard OPENCLOSE is still open here when Shift deferred the close.
        // Finalize in place; closing first makes CUAS/Win32 EDIT double-insert.
        commitString = _ApplyCharacterWidthForCommit(commitString);
        CStringRange commitStringRange;
        commitStringRange.Set(commitString.c_str(), commitString.length());
        const HRESULT hr = _AddCharAndFinalize(ec, pContext, &commitStringRange);
        if (SUCCEEDED(hr))
        {
            _HandleComplete(ec, pContext);
        }
        else
        {
            _HandleCancel(ec, pContext);
            FanyUtils::SendKeys(commitString);
        }
    }
    else
    {
        _HandleComplete(ec, pContext);
    }

    _pCompositionProcessorEngine->ApplyPendingImeModeAfterCompositionCommit(_GetThreadMgr(), _GetClientId());
    return S_OK;
}

HRESULT CMetasequoiaIME::_HandleInsertText(TfEditCookie ec, _In_ ITfContext *pContext, std::wstring_view text,
                                           bool requireConfirmedWrite, _Out_opt_ bool *written)
{
    if (written)
    {
        *written = false;
    }
    if (text.empty())
    {
        return S_OK;
    }

    CStringRange insertString;
    insertString.Set(text.data(), text.length());
    HRESULT hr = _AddCharAndFinalize(ec, pContext, &insertString, requireConfirmedWrite);
    if (FAILED(hr) || (requireConfirmedWrite && hr != S_OK))
    {
        return hr;
    }
    // The text is in the document now. A composition that then fails to end
    // still holds it, so the write itself is what the caller reports.
    if (written)
    {
        *written = true;
    }
    return _HandleCompleteCommitFirst(ec, pContext, requireConfirmedWrite);
}

HRESULT CMetasequoiaIME::_HandleLanguageSwitchMode(TfEditCookie ec, _In_ ITfContext *pContext, UINT code,
                                                   const std::wstring &payload)
{
    FanyImeMultilingualInput::Mode destination;
    std::wstring commitText;
    if (!_pCompositionProcessorEngine || !FanyImeMultilingualInput::ParsePayload(payload, destination, commitText))
    {
        return E_INVALIDARG;
    }

    const bool imeOpen = _pCompositionProcessorEngine->GetIMEMode(_GetThreadMgr(), _GetClientId()) != FALSE;
    const bool japanese = Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed);
    const auto target = GetEffectiveLanguageSwitchTarget();
    const auto expectedDestination =
        code == 'R' ? (japanese ? FanyImeMultilingualInput::Mode::Chinese : FanyImeMultilingualInput::Mode::Japanese)
                    : FanyImeMultilingualInput::DestinationForTarget(imeOpen, japanese, target, false);
    // Keep KEYBOARD_OPENCLOSE unchanged while writing and ending composition.
    // Closing it before the commit can make Win32 EDIT/CUAS commit twice.
    if (!commitText.empty())
    {
        commitText = _ApplyCharacterWidthForCommit(commitText);
        CStringRange commitString;
        commitString.Set(commitText.c_str(), commitText.length());
        // A refused composition write must never fall back to the current
        // selection, which may no longer cover the same text.
        const HRESULT result = _pComposition ? _SetCompositionTextAndSelection(ec, pContext, &commitString)
                                             : _AddCharAndFinalize(ec, pContext, &commitString, true);
        if (result != S_OK)
        {
            return result;
        }
    }
    HRESULT result = _HandleCompleteCommitFirst(ec, pContext, true);
    if (result != S_OK)
    {
        return result;
    }
    result = _pCompositionProcessorEngine->SetIMEModeForLanguageSwitch(
        _GetThreadMgr(), _GetClientId(), destination != FanyImeMultilingualInput::Mode::English);
    if (result != S_OK)
    {
        return result;
    }
    if (destination != FanyImeMultilingualInput::Mode::English)
    {
        Global::JapaneseInputModeEnabled.store(destination == FanyImeMultilingualInput::Mode::Japanese,
                                               std::memory_order_relaxed);
        _pCompositionProcessorEngine->SyncPunctuationWithLanguage(_GetThreadMgr(), _GetClientId());
    }
    _pCompositionProcessorEngine->SyncCharacterWidthWithImeMode(_GetThreadMgr(), _GetClientId(),
                                                                destination != FanyImeMultilingualInput::Mode::English);
    _ClearPairedPunctuationStack();
    // CN <-> JP leaves OPENCLOSE alone, so no compartment callback announces
    // it. Badge every switch like the binary toggle does; the Server already
    // switched its language and picks the Japanese/Chinese label itself.
    _pCompositionProcessorEngine->SendCaretStateSwitchEvent(FanyImePipeEventType::IMESwitch,
                                                            destination != FanyImeMultilingualInput::Mode::English);
    if (_msgWndHandle && IsWindow(_msgWndHandle))
    {
        PostMessage(_msgWndHandle, WM_RefreshLanguageBarTheme, 0, 0);
        PostMessage(_msgWndHandle, WM_UpdateIMEStatus, 0, 0);
    }
    // The Server answers as the binary toggle when the switch was turned off
    // while this request was queued. Both sides now agree on the destination,
    // but the keys queued behind it were classified for the switch's: drop them
    // without reconnecting.
    return destination == expectedDestination ? S_OK : FANY_S_PROJECTION_INVALIDATED;
}

HRESULT CMetasequoiaIME::_HandleCommitCandidateAndContinue(TfEditCookie ec, _In_ ITfContext *pContext,
                                                           const std::wstring &payload)
{
    std::size_t consumed = 0;
    std::wstring commitText;
    if (!ParseCommitCandidateAndContinuePayload(payload, consumed, commitText))
    {
        return E_INVALIDARG;
    }
    const std::wstring sourceText = commitText;
    commitText = _ApplyCharacterWidthForCommit(commitText);

    CCompositionProcessorEngine *pCompositionProcessorEngine = _pCompositionProcessorEngine;
    const std::wstring buffer =
        pCompositionProcessorEngine ? pCompositionProcessorEngine->GetKeystrokeBuffer().ToWString() : std::wstring{};

    // No composition (UILess host, or the user already cancelled it): there is nothing to trim or
    // finalize, so the delivery degrades to the direct no-composition write that _AddCharAndFinalize
    // already owns (which also counts the text in the statistics). An existing composition with an
    // empty buffer still goes through the commit path below (consume clamps to 0).
    if (_pComposition == nullptr)
    {
        if (commitText.empty())
        {
            return S_OK;
        }
        CStringRange commitRange;
        commitRange.Set(commitText.c_str(), commitText.length());
        return _AddCharAndFinalize(ec, pContext, &commitRange);
    }

    // Trim with the count from the Server, clamped to what this process actually holds. The Server
    // may have seen four letters while the user has already typed a fifth; the count lets this side
    // keep that fifth letter rather than applying a remainder the Server computed from a stale view.
    const std::size_t consume = (std::min)(consumed, buffer.size());
    const std::wstring remainder = buffer.substr(consume);

    if (!commitText.empty() && consume == 1 && _IsPairedJapaneseBracketComposition())
    {
        // A letter typed over the open bracket list: the bracket completes or
        // steps over its pair exactly as if it had been selected.
        const HRESULT hr = _CommitBracketTextWithPairs(ec, pContext, sourceText, !remainder.empty());
        if (FAILED(hr))
        {
            return hr;
        }
    }
    else if (!commitText.empty())
    {
        CStringRange commitRange;
        commitRange.Set(commitText.c_str(), commitText.length());
        HRESULT hr = _InsertTextToComposition(ec, pContext, &commitRange);
        if (FAILED(hr))
        {
            hr = _AddComposingAndChar(ec, pContext, &commitRange);
        }
        if (FAILED(hr))
        {
            return hr;
        }
    }

    _HandleCompleteCommitFirst(ec, pContext);

    if (remainder.empty() || pCompositionProcessorEngine == nullptr)
    {
        return S_OK;
    }

    // Rebuild the composition from the letters the user typed past the committed code. The Server
    // already holds this same composition, so the replay must not send another request
    // (FANY_IME_NO_REQUEST_ID): it only re-renders the local preedit and candidate list. Purge the
    // engine's buffer first so the committed code does not survive into the new preedit.
    _StartComposition(pContext);
    if (_pComposition == nullptr)
    {
        // The host refused the nested composition start: keep the letters as direct text rather
        // than dropping input the user typed.
        const std::wstring remainderText = _ApplyCharacterWidthForCommit(remainder);
        CStringRange remainderRange;
        remainderRange.Set(remainderText.c_str(), remainderText.length());
        return _AddCharAndFinalize(ec, pContext, &remainderRange);
    }
    pCompositionProcessorEngine->PurgeVirtualKey();
    for (const wchar_t ch : remainder)
    {
        pCompositionProcessorEngine->AddVirtualKey(ch);
    }
    const bool wasUiLess = Global::IsUiLessMode();
    const HRESULT hr = _HandleCompositionInputWorker(pCompositionProcessorEngine, ec, pContext, FANY_IME_NO_REQUEST_ID,
                                                     /*expectWorkerUiLessPush=*/true);
    if (SUCCEEDED(hr) && _pCandidateListUIPresenter)
    {
        const bool imeDrawsElement = _pCandidateListUIPresenter->_IsShowMode() != FALSE;
        if (CandidateUiLessPolicy::ShouldRequestPageAfterCommitContinue(wasUiLess, imeDrawsElement))
        {
            _pCandidateListUIPresenter->_RequestUiLessCandidatePage();
        }
    }
    return hr;
}

HRESULT CMetasequoiaIME::_HandleUpdateVoiceComposition(TfEditCookie ec, _In_ ITfContext *pContext,
                                                       const std::wstring &text)
{
    if (_pComposition != nullptr && _inlinePreview != InlinePreview::Voice)
    {
        return S_OK; // Keyboard input owns this composition now.
    }
    if (text.empty())
    {
        return S_OK;
    }

    if (_inlinePreview != InlinePreview::Voice)
    {
        if (_pCompositionProcessorEngine)
        {
            _pCompositionProcessorEngine->PurgeVirtualKey();
        }
        GlobalIme::word_for_creating_word.clear();
        GlobalIme::pending_create_word_preedit.clear();
        _DeleteCandidateList(FALSE, pContext);
        _inlinePreview = InlinePreview::Voice;
    }

    if (_pComposition == nullptr)
    {
        _StartComposition(pContext);
    }

    CStringRange voiceString;
    voiceString.Set(text.c_str(), text.length());
    return _AddComposingAndChar(ec, pContext, &voiceString, InlinePreview::Voice);
}

HRESULT CMetasequoiaIME::_HandleCommitVoiceComposition(TfEditCookie ec, _In_ ITfContext *pContext,
                                                       const std::wstring &text)
{
    if (_pComposition != nullptr && _inlinePreview != InlinePreview::Voice)
    {
        return S_OK; // A late final result must not replace keyboard preedit.
    }
    _inlinePreview = InlinePreview::None;
    if (_pCompositionProcessorEngine)
    {
        _pCompositionProcessorEngine->PurgeVirtualKey();
    }
    GlobalIme::word_for_creating_word.clear();
    GlobalIme::pending_create_word_preedit.clear();

    if (text.empty())
    {
        if (_pComposition == nullptr)
        {
            return S_OK;
        }
        return _HandleCompleteCommitFirst(ec, pContext);
    }

    CStringRange commitString;
    commitString.Set(text.c_str(), text.length());
    HRESULT hr = _AddCharAndFinalize(ec, pContext, &commitString);
    if (FAILED(hr))
    {
        return hr;
    }
    return _HandleCompleteCommitFirst(ec, pContext);
}

HRESULT CMetasequoiaIME::_HandleCancelVoiceComposition(TfEditCookie ec, _In_ ITfContext *pContext)
{
    if (_inlinePreview != InlinePreview::Voice)
    {
        return S_OK;
    }
    _inlinePreview = InlinePreview::None;
    if (_pCompositionProcessorEngine)
    {
        _pCompositionProcessorEngine->PurgeVirtualKey();
    }
    return _HandleCancel(ec, pContext);
}

//+---------------------------------------------------------------------------
//
// _HandleCompositionInput
//
// If the keystroke happens within a composition, eat the key and return S_OK.
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCompositionInput(TfEditCookie ec, _In_ ITfContext *pContext, WCHAR wch,
                                                 uint64_t requestId)
{
    HRESULT workerResult = S_OK;
    ITfRange *pRangeComposition = nullptr;
    TF_SELECTION tfSelection;
    ULONG fetched = 0;
    BOOL isCovered = TRUE;

    CCompositionProcessorEngine *pCompositionProcessorEngine = nullptr;
    pCompositionProcessorEngine = _pCompositionProcessorEngine;

    if ((_pCandidateListUIPresenter != nullptr) && (_candidateMode != CANDIDATE_INCREMENTAL))
    {
        _HandleCompositionFinalize(ec, pContext, FALSE);
    }

    // Start the new (std::nothrow) compositon if there is no composition.
    if (!_IsComposing())
    {
        _StartComposition(pContext);
        if (!_IsComposing())
        {
            DebugTsfIssue47(L"composition-start-missing", requestId, 0, wch, CATEGORY_COMPOSING, FUNCTION_INPUT, 1,
                            FALSE, pCompositionProcessorEngine ? pCompositionProcessorEngine->GetVirtualKeyLength() : 0,
                            E_FAIL);
            return E_FAIL;
        }
    }

    // first, test where a keystroke would go in the document if we did an insert
    if (pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &tfSelection, &fetched) != S_OK || fetched != 1)
    {
        DebugTsfIssue47(L"composition-selection-failed", requestId, 0, wch, CATEGORY_COMPOSING, FUNCTION_INPUT, 1,
                        _IsComposing(),
                        pCompositionProcessorEngine ? pCompositionProcessorEngine->GetVirtualKeyLength() : 0, E_FAIL);
        return S_FALSE;
    }

    // is the insertion point covered by a composition?
    if (SUCCEEDED(_pComposition->GetRange(&pRangeComposition)))
    {
        isCovered = _IsRangeCovered(ec, tfSelection.range, pRangeComposition);

        pRangeComposition->Release();

        if (!isCovered && !_focus.LocalResetWaitsForQueuedSessions())
        {
            DebugTsfIssue47(L"composition-selection-outside", requestId, 0, wch, CATEGORY_COMPOSING, FUNCTION_INPUT, 1,
                            _IsComposing(), pCompositionProcessorEngine->GetVirtualKeyLength(), S_FALSE);
            goto Exit;
        }
    }

    // Add virtual key to composition processor engine
    wch = pCompositionProcessorEngine->NormalizeMidSentenceHelpcodeTrigger(wch);
    const DWORD_PTR previousLength = pCompositionProcessorEngine->GetVirtualKeyLength();
    if (pCompositionProcessorEngine->AddVirtualKey(wch) &&
        pCompositionProcessorEngine->GetVirtualKeyLength() > previousLength)
    {
        g_toggleImeFallbackBuffer.push_back(wch);
    }

    workerResult = _HandleCompositionInputWorker(pCompositionProcessorEngine, ec, pContext, requestId);

    DebugTsfIssue47(L"composition-input-complete", requestId, 0, wch, CATEGORY_COMPOSING, FUNCTION_INPUT, 1,
                    _IsComposing(), pCompositionProcessorEngine->GetVirtualKeyLength(), workerResult,
                    static_cast<uint64_t>(previousLength));

Exit:
    if (!isCovered && _focus.LocalResetWaitsForQueuedSessions())
    {
        pContext->SetSelection(ec, 1, &tfSelection);
    }
    tfSelection.range->Release();
    return workerResult;
}

//+---------------------------------------------------------------------------
//
// _HandleCompositionInputWorker
//
// If the keystroke happens within a composition, eat the key and return S_OK.
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCompositionInputWorker(_In_ CCompositionProcessorEngine *pCompositionProcessorEngine,
                                                       TfEditCookie ec, _In_ ITfContext *pContext, uint64_t requestId,
                                                       bool expectWorkerUiLessPush)
{
    HRESULT hr = S_OK;
    const bool wasUiLessBeforeCandidateStart = Global::IsUiLessMode();
    CMetasequoiaImeArray<CStringRange> readingStrings;
    BOOL isWildcardIncluded = FALSE;

    //
    // Get reading string from composition processor engine
    //
    pCompositionProcessorEngine->GetReadingStrings(&readingStrings, &isWildcardIncluded);

    if (readingStrings.Count())
    {
    }

    std::wstring uiLessPreedit;
    FanyImeUiLessPage::Payload uiLessPage;
    bool gotUiLessComposition = false;
    bool gotUiLessPage = false;

    /* 一般来说，readingStrings 数组中只有一个元素，这个元素就是当前输入的拼音 */

    // UILess hosts need a synchronous candidate page before UpdateUIElement.
    if (Global::IsUiLessMode() && requestId != FANY_IME_NO_REQUEST_ID)
    {
        struct FanyImeNamedpipeDataToTsf *receivedData =
            TryReadDataFromServerPipeWithTimeout(requestId, /*abortTransportOnTimeout=*/false);
        const auto action = FanyImeServerReply::Interpret(FanyImeServerReply::Awaiting::UiLessPage,
                                                          receivedData->msg_type, receivedData->candidate_string)
                                .action;
        if (action == FanyImeServerReply::Action::TransportFailed)
        {
            return HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE);
        }
        if (action == FanyImeServerReply::Action::ApplyUiLessPage)
        {
            uiLessPage = FanyImeUiLessPage::Parse(receivedData->candidate_string);
            if (const auto listOpen = FanyImeZhuyin::DecodePreeditListOpen(uiLessPage.preedit))
            {
                Global::ZhuyinCandidateListOpen.store(*listOpen, std::memory_order_relaxed);
            }
            uiLessPreedit = uiLessPage.preedit;
            gotUiLessComposition = true;
            gotUiLessPage = true;
        }
        else if (action == FanyImeServerReply::Action::ApplyPreedit)
        {
            uiLessPreedit.assign(receivedData->candidate_string, wcslen(receivedData->candidate_string));
            if (const auto listOpen = FanyImeZhuyin::DecodePreeditListOpen(uiLessPreedit))
            {
                Global::ZhuyinCandidateListOpen.store(*listOpen, std::memory_order_relaxed);
            }
            gotUiLessComposition = true;
        }
    }

    for (UINT index = 0; index < readingStrings.Count(); index++)
    {
        CStringRange curReadingStr;
        std::wstring readingStr = readingStrings.GetAt(0)->ToWString();
        std::vector<size_t> preeditCaretMap;
        const auto &preeditStyle = GlobalSettings::getTsfPreeditStyle();
        const auto raw = pCompositionProcessorEngine->GetKeystrokeBuffer().ToWString();
        const bool fullJapanese = Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed);
        const bool reverseR = fullJapanese && !FanyImeTemporaryJapanese::IsMode(true, GetTemporaryJapanesePolicy(),
                                                                                raw.data(), raw.size());

        if (preeditStyle == GlobalSettings::TsfPreeditStyle::Empty)
        {
            // Inline preedit hidden; composition/candidates still run as usual.
            GlobalIme::pending_create_word_preedit.clear();
            readingStr.clear();
            curReadingStr.Set(readingStr.c_str(), readingStr.length());
        }
        else if (preeditStyle == GlobalSettings::TsfPreeditStyle::Pinyin || reverseR)
        {
            bool gotServerPreedit = false;
            if (!GlobalIme::pending_create_word_preedit.empty())
            {
                readingStr = std::move(GlobalIme::pending_create_word_preedit);
                GlobalIme::pending_create_word_preedit.clear();
                gotServerPreedit = true;
            }
            else if (gotUiLessComposition)
            {
                readingStr = uiLessPreedit;
                gotServerPreedit = true;
            }
            else if (requestId != FANY_IME_NO_REQUEST_ID)
            {
                struct FanyImeNamedpipeDataToTsf *receivedData =
                    TryReadDataFromServerPipeWithTimeout(requestId, /*abortTransportOnTimeout=*/false);
                const auto action =
                    FanyImeServerReply::Interpret(FanyImeServerReply::Awaiting::Preedit, receivedData->msg_type,
                                                  receivedData->candidate_string)
                        .action;
                if (action == FanyImeServerReply::Action::TransportFailed)
                {
                    return HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE);
                }
                if (action == FanyImeServerReply::Action::ApplyPreedit)
                {
                    readingStr.assign(receivedData->candidate_string, wcslen(receivedData->candidate_string));
                    gotServerPreedit = true;
                }
            }

            if (gotServerPreedit)
            {
                // Strip Zhuyin synchronous candidate-list open/closed marker before caret-map decoding.
                if (const auto listOpen = FanyImeZhuyin::DecodePreeditListOpen(readingStr))
                {
                    Global::ZhuyinCandidateListOpen.store(*listOpen, std::memory_order_relaxed);
                }
                // 双拼显示全拼时预编辑和按键缓冲不再是同一串字母，Server 把光标映射附在末尾。
                FanyImePreeditCaretMap::Decode(readingStr, preeditCaretMap);
            }
            else if (!GlobalIme::word_for_creating_word.empty())
            {
                // Fallback when Preedit is missing: keep 汉字 + remaining raw,
                // matching raw create-word structure until the next Preedit.
                readingStr = GlobalIme::word_for_creating_word + readingStr;
            }
            curReadingStr.Set(readingStr.c_str(), readingStr.length());
        }
        else
        {
            // raw (default)
            GlobalIme::pending_create_word_preedit.clear();
            if (!GlobalIme::word_for_creating_word.empty())
            { /* 造词过程中 */
                readingStr = GlobalIme::word_for_creating_word + readingStr;
            }
            curReadingStr.Set(readingStr.c_str(), readingStr.length());
        }

        japanese::PreeditRange confirmed;
        const bool japanesePreedit =
            preeditStyle != GlobalSettings::TsfPreeditStyle::Empty &&
            FanyImeTemporaryJapanese::IsMode(fullJapanese, GetTemporaryJapanesePolicy(), raw.data(), raw.size());
        if (japanesePreedit)
        {
            const auto policy = GetTemporaryJapanesePolicy();
            auto formatted = japanese::FormatJapanesePreedit(
                std::string(raw.begin(), raw.end()), !fullJapanese, GlobalIme::word_for_creating_word,
                FanyImeTemporaryJapanese::InlineStyle(policy), (policy & FanyImeTemporaryJapanese::JisKana) != 0,
                (policy & FanyImeTemporaryJapanese::EditByKana) != 0);
            confirmed = formatted.confirmed;
            readingStr = std::move(formatted.text);
            preeditCaretMap = std::move(formatted.caret);
            curReadingStr.Set(readingStr.c_str(), readingStr.length());
        }

        const size_t preeditPrefixLength =
            preeditStyle == GlobalSettings::TsfPreeditStyle::Empty ? 0 : GlobalIme::word_for_creating_word.size();
        pCompositionProcessorEngine->SetRenderedPreedit(curReadingStr.ToWString(), preeditPrefixLength,
                                                        std::move(preeditCaretMap));
        const DWORD_PTR displayCaret = pCompositionProcessorEngine->GetRenderedCaretPosition();

        // A partially selected word already owns part of the range. With the setting off (the default)
        // unselected spelling stays in the document when the user leaves, as most input methods do.
        const bool discardSpelling = Global::DiscardSpellingOnBlurEnabled.load(std::memory_order_relaxed);
        const auto preview = discardSpelling && GlobalIme::word_for_creating_word.empty() ? InlinePreview::Spelling
                                                                                          : InlinePreview::None;
        hr = _AddComposingAndChar(ec, pContext, &curReadingStr, preview);

        if (FAILED(hr))
        {
            return hr;
        }

        if (_pComposition)
        {
            ITfRange *caretRange = nullptr;
            if (SUCCEEDED(_pComposition->GetRange(&caretRange)) && caretRange)
            {
                if (japanesePreedit)
                {
                    // Reset the entire range on each update, including after undo and shortening.
                    _SetCompositionDisplayAttributesForRange(ec, pContext, caretRange,
                                                             _gaDisplayAttributeJapanesePending);
                    ITfRange *selectedRange = nullptr;
                    if (confirmed.length && SUCCEEDED(caretRange->Clone(&selectedRange)))
                    {
                        // Trim inward so neither anchor can escape the composition.
                        LONG moved = 0;
                        const LONG tail = static_cast<LONG>(readingStr.size() - confirmed.start - confirmed.length);
                        if (SUCCEEDED(selectedRange->ShiftEnd(ec, -tail, &moved, nullptr)) && moved == -tail &&
                            SUCCEEDED(
                                selectedRange->ShiftStart(ec, static_cast<LONG>(confirmed.start), &moved, nullptr)) &&
                            moved == static_cast<LONG>(confirmed.start))
                            _SetCompositionDisplayAttributesForRange(ec, pContext, selectedRange,
                                                                     _gaDisplayAttributeConverted);
                        selectedRange->Release();
                    }
                }
                caretRange->Collapse(ec, TF_ANCHOR_START);
                LONG shifted = 0;
                caretRange->ShiftEnd(ec, static_cast<LONG>(displayCaret), &shifted, nullptr);
                caretRange->Collapse(ec, TF_ANCHOR_END);
                TF_SELECTION caretSelection = {};
                caretSelection.range = caretRange;
                caretSelection.style.ase = TF_AE_NONE;
                caretSelection.style.fInterimChar = FALSE;
                pContext->SetSelection(ec, 1, &caretSelection);
                caretRange->Release();
            }
        }
    }

    //
    // Get candidate string from composition processor engine
    //
    CMetasequoiaImeArray<CCandidateListItem> candidateList;

    //
    // Important: Generate candidate list here
    //
    // There is no need to use neither IncrementalWordSearch nor WildcardSearch, so we set them both FALSE
    pCompositionProcessorEngine->GetCandidateList(&candidateList, FALSE, FALSE);

    if ((candidateList.Count()))
    {
        hr = _CreateAndStartCandidate(pCompositionProcessorEngine, ec, pContext);
        if (SUCCEEDED(hr) && _pCandidateListUIPresenter)
        {
            const bool imeDrawsElement = _pCandidateListUIPresenter->_IsShowMode() != FALSE;
            const bool effectiveExpectWorkerPush =
                expectWorkerUiLessPush ||
                CandidateUiLessPolicy::ShouldRequestPageAfterBegin(wasUiLessBeforeCandidateStart, imeDrawsElement);
            switch (CandidateUiLessPolicy::ResolveWorkerCandidateAction(imeDrawsElement, gotUiLessPage,
                                                                        effectiveExpectWorkerPush))
            {
            case CandidateUiLessPolicy::WorkerCandidateAction::RefreshImeWindow:
                _pCandidateListUIPresenter->_ClearList();
                _pCandidateListUIPresenter->_SetText(&candidateList, TRUE);
                break;
            case CandidateUiLessPolicy::WorkerCandidateAction::ApplyUiLessPayload:
                // A refusal means a newer page already arrived through the worker push; keep that one.
                if (_pCandidateListUIPresenter->_ApplyUiLessPayload(uiLessPage))
                {
                    _pCandidateListUIPresenter->_NotifyUiLessHost();
                }
                break;
            case CandidateUiLessPolicy::WorkerCandidateAction::DeferToWorkerPush:
                break;
            case CandidateUiLessPolicy::WorkerCandidateAction::ClearUiLessHost:
                _pCandidateListUIPresenter->_ClearList();
                _pCandidateListUIPresenter->_NotifyUiLessHost();
                break;
            }
        }
    }
    else if (_pCandidateListUIPresenter)
    {
        const bool imeDrawsElement = _pCandidateListUIPresenter->_IsShowMode() != FALSE;
        switch (
            CandidateUiLessPolicy::ResolveWorkerCandidateAction(imeDrawsElement, gotUiLessPage, expectWorkerUiLessPush))
        {
        case CandidateUiLessPolicy::WorkerCandidateAction::RefreshImeWindow:
            _pCandidateListUIPresenter->_ClearList();
            break;
        case CandidateUiLessPolicy::WorkerCandidateAction::ApplyUiLessPayload:
            // A refusal means a newer page already arrived through the worker push; keep that one.
            if (_pCandidateListUIPresenter->_ApplyUiLessPayload(uiLessPage))
            {
                _pCandidateListUIPresenter->_NotifyUiLessHost();
            }
            break;
        case CandidateUiLessPolicy::WorkerCandidateAction::DeferToWorkerPush:
            break;
        case CandidateUiLessPolicy::WorkerCandidateAction::ClearUiLessHost:
            _pCandidateListUIPresenter->_ClearList();
            _pCandidateListUIPresenter->_NotifyUiLessHost();
            break;
        }
    }
    else if (readingStrings.Count() && isWildcardIncluded)
    {
        hr = _CreateAndStartCandidate(pCompositionProcessorEngine, ec, pContext);
        if (SUCCEEDED(hr))
        {
            _pCandidateListUIPresenter->_ClearList();
        }
    }
    return hr;
}
//+---------------------------------------------------------------------------
//
// _CreateAndStartCandidate
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_CreateAndStartCandidate(_In_ CCompositionProcessorEngine *pCompositionProcessorEngine,
                                                  TfEditCookie ec, _In_ ITfContext *pContext)
{
    HRESULT hr = S_OK;

    if ((_candidateMode == CANDIDATE_NONE) && (_pCandidateListUIPresenter))
    {
        // Recreate candidate list — dtor handles _EndCandidateList()
        delete _pCandidateListUIPresenter;
        _pCandidateListUIPresenter = nullptr;

        _candidateMode = CANDIDATE_NONE;
        _isCandidateWithWildcard = FALSE;
    }

    if (_pCandidateListUIPresenter == nullptr)
    {
        _pCandidateListUIPresenter = new (std::nothrow) CCandidateListUIPresenter(
            this, CATEGORY_CANDIDATE, pCompositionProcessorEngine->GetCandidateListIndexRange(), FALSE);
        if (!_pCandidateListUIPresenter)
        {
            return E_OUTOFMEMORY;
        }

        _candidateMode = CANDIDATE_INCREMENTAL;
        _isCandidateWithWildcard = FALSE;

        // we don't cache the document manager object. So get it from pContext.
        ITfDocumentMgr *pDocumentMgr = nullptr;
        if (SUCCEEDED(pContext->GetDocumentMgr(&pDocumentMgr)))
        {
            // get the composition range.
            ITfRange *pRange = nullptr;
            if (SUCCEEDED(_pComposition->GetRange(&pRange)))
            {
                hr = _pCandidateListUIPresenter->_StartCandidateList(
                    _tfClientId, pDocumentMgr, pContext, ec, pRange,
                    pCompositionProcessorEngine->GetCandidateWindowWidth());
                pRange->Release();
            }
            pDocumentMgr->Release();
        }
    }

    return hr;
}

//+---------------------------------------------------------------------------
//
// _HandleCompositionFinalize
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCompositionFinalize(TfEditCookie ec, _In_ ITfContext *pContext, BOOL isCandidateList)
{
    HRESULT hr = S_OK;

    if (isCandidateList && _pCandidateListUIPresenter)
    {
        // Finalize selected candidate string from CCandidateListUIPresenter
        DWORD_PTR candidateLen = 0;
        const WCHAR *pCandidateString = nullptr;

        candidateLen = _pCandidateListUIPresenter->_GetSelectedCandidateString(&pCandidateString);

        if (candidateLen)
        {
            // Finalize character
            const std::wstring candidateText =
                _ApplyCharacterWidthForCommit(std::wstring(pCandidateString, candidateLen));
            CStringRange candidateString;
            candidateString.Set(candidateText.c_str(), static_cast<LONG>(candidateText.size()));
            hr = _AddCharAndFinalize(ec, pContext, &candidateString);
            if (FAILED(hr))
            {
                return hr;
            }
        }
    }
    // For the non-candidate path, the current composition text is already in
    // the text store. _HandleCancel below owns the exact write cookie and
    // terminates it synchronously; requesting a nested edit session here can
    // legitimately fail with TF_E_SYNCHRONOUS and is redundant.
    (void)_ApplyCharacterWidthToComposition(ec, pContext);

    _HandleCancel(ec, pContext);

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _HandleCompositionConvert
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCompositionConvert(TfEditCookie ec, _In_ ITfContext *pContext, BOOL isWildcardSearch)
{
    HRESULT hr = S_OK;

    CMetasequoiaImeArray<CCandidateListItem> candidateList;

    //
    // Get candidate string from composition processor engine
    //
    CCompositionProcessorEngine *pCompositionProcessorEngine = nullptr;
    pCompositionProcessorEngine = _pCompositionProcessorEngine;
    pCompositionProcessorEngine->GetCandidateList(&candidateList, FALSE, isWildcardSearch);

    // If there is no candlidate listin the current reading string, we don't do anything. Just wait for
    // next char to be ready for the conversion with it.
    int nCount = candidateList.Count();
    if (nCount)
    {
        if (_pCandidateListUIPresenter)
        {
            delete _pCandidateListUIPresenter; // dtor handles _EndCandidateList()
            _pCandidateListUIPresenter = nullptr;

            _candidateMode = CANDIDATE_NONE;
            _isCandidateWithWildcard = FALSE;
        }

        //
        // create an instance of the candidate list class.
        //
        if (_pCandidateListUIPresenter == nullptr)
        {
            _pCandidateListUIPresenter = new (std::nothrow) CCandidateListUIPresenter(
                this, CATEGORY_CANDIDATE, pCompositionProcessorEngine->GetCandidateListIndexRange(), FALSE);
            if (!_pCandidateListUIPresenter)
            {
                return E_OUTOFMEMORY;
            }

            _candidateMode = CANDIDATE_ORIGINAL;
        }

        _isCandidateWithWildcard = isWildcardSearch;

        // we don't cache the document manager object. So get it from pContext.
        ITfDocumentMgr *pDocumentMgr = nullptr;
        if (SUCCEEDED(pContext->GetDocumentMgr(&pDocumentMgr)))
        {
            // get the composition range.
            ITfRange *pRange = nullptr;
            if (SUCCEEDED(_pComposition->GetRange(&pRange)))
            {
                hr = _pCandidateListUIPresenter->_StartCandidateList(
                    _tfClientId, pDocumentMgr, pContext, ec, pRange,
                    pCompositionProcessorEngine->GetCandidateWindowWidth());
                pRange->Release();
            }
            pDocumentMgr->Release();
        }
        if (SUCCEEDED(hr))
        {
            _pCandidateListUIPresenter->_SetText(&candidateList, FALSE);
        }
    }

    return hr;
}

//+---------------------------------------------------------------------------
//
// _ApplyCreatingWordPayload
//
// TSF keeps its own copy of an in-progress word (keystroke buffer + committed
// word), so any Server-side change to that word must be applied here from the
// authoritative payload instead of being reproduced by deleting virtual keys.
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_ApplyCreatingWordPayload(TfEditCookie ec, _In_ ITfContext *pContext,
                                                   const FanyImeCreatingWord::Payload &payload)
{
    std::wstring displayPreedit = payload.display_preedit;
    const auto zhuyinListOpen = FanyImeZhuyin::DecodePreeditListOpen(displayPreedit);
    if (zhuyinListOpen)
    {
        Global::ZhuyinCandidateListOpen.store(*zhuyinListOpen, std::memory_order_relaxed);
    }

    GlobalIme::word_for_creating_word = payload.word;
    g_toggleImeFallbackBuffer = payload.remaining_raw;
    GlobalIme::pending_create_word_preedit.clear();
    const bool reverseR = Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed) &&
                          !FanyImeTemporaryJapanese::IsMode(true, GetTemporaryJapanesePolicy(),
                                                            payload.remaining_raw.data(), payload.remaining_raw.size());
    if (GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Pinyin || reverseR)
    {
        // The payload preedit is authoritative (汉字 + remaining raw). Handing it
        // to the worker also keeps it from reading the pipe again for a reply
        // this caller already consumed.
        GlobalIme::pending_create_word_preedit = std::move(displayPreedit);
    }

    CCompositionProcessorEngine *pCompositionProcessorEngine = _pCompositionProcessorEngine;
    pCompositionProcessorEngine->PurgeVirtualKey();
    for (const wchar_t ch : payload.remaining_raw)
    {
        pCompositionProcessorEngine->AddVirtualKey(ch);
    }

    if (payload.caret)
    {
        const LONGLONG target = static_cast<LONGLONG>(*payload.caret);
        const LONGLONG caret = static_cast<LONGLONG>(pCompositionProcessorEngine->GetCaretPosition());
        const LONGLONG length = static_cast<LONGLONG>(pCompositionProcessorEngine->GetVirtualKeyLength());
        if (target >= 0 && target <= length && target != caret)
        {
            pCompositionProcessorEngine->MoveCaret(static_cast<int>(target - caret));
        }
    }

    if (pCompositionProcessorEngine->GetVirtualKeyLength() == 0)
    {
        GlobalIme::pending_create_word_preedit.clear();
        if (payload.word.empty())
        {
            // Nothing left to compose: the payload retracted the last state
            // there was. Same terminal behavior as the NeedToCreateWord
            // empty-input path.
            _HandleCancel(ec, pContext);
            return S_OK;
        }
        // The raw spelling is gone but the accumulated word is still part of the
        // composition (Ctrl+Backspace deleted the last unit): show the word
        // alone. Only the stale local candidate list is dropped -- ending the
        // presenter here would send HideCandidateWnd, which resets the very
        // Server composition this payload preserves; the Server owns its window
        // (taken down after a deletion, kept with the word alone after Esc).
        if (_pCandidateListUIPresenter)
        {
            _pCandidateListUIPresenter->_ClearList();
        }
        if (GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Empty)
        {
            // This style renders no inline preedit, so the word stays hidden
            // exactly as it does while raw spelling remains.
            pCompositionProcessorEngine->SetRenderedPreedit(std::wstring{}, 0);
            return S_OK;
        }
        // Keep the rendered preedit in step with the composition text: the arrow
        // keys map the raw caret through it, and the value from before the
        // deletion would point past the shorter word.
        pCompositionProcessorEngine->SetRenderedPreedit(payload.word, payload.word.size());
        CStringRange wordString;
        wordString.Set(payload.word.c_str(), payload.word.length());
        const HRESULT result = _AddComposingAndChar(ec, pContext, &wordString);
        if (SUCCEEDED(result) && Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed) && !reverseR)
            _SetCompositionDisplayAttributes(ec, pContext, _gaDisplayAttributeConverted);
        return result;
    }
    // Server pushes a follow-up UI-less candidate page for NeedToCreateWord and
    // CompositionRestored unless the payload explicitly reports that the Zhuyin
    // candidate list closed (no push follows; TSF must clear the host list).
    const bool expectWorkerUiLessPush = !zhuyinListOpen.has_value() || *zhuyinListOpen;
    return _HandleCompositionInputWorker(pCompositionProcessorEngine, ec, pContext, FANY_IME_NO_REQUEST_ID,
                                         expectWorkerUiLessPush);
}

//+---------------------------------------------------------------------------
//
// _HandleApplyCompositionRestore
//
// Applies a Server-authored composition rebuild that arrived as the answer to a
// candidate key. The creating-word frame is the same one Backspace and Escape
// already consume, so the keystroke buffer, accumulated word, preedit and caret
// all follow the Server's copy instead of being reproduced locally.
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleApplyCompositionRestore(TfEditCookie ec, _In_ ITfContext *pContext,
                                                        const std::wstring &payload)
{
    FanyImeCreatingWord::Payload parsed;
    if (!FanyImeCreatingWord::Parse(payload, parsed))
    {
        return S_OK;
    }
    const bool startsJapaneseBracketCandidate = !_IsComposing() && parsed.remaining_raw.size() == 1 &&
                                                parsed.word.empty() &&
                                                FanyImeJapaneseBrackets::IsCandidateKey(parsed.remaining_raw.front()) &&
                                                Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed);
    if (!_IsComposing() && !parsed.remaining_raw.empty() &&
        ((GetTemporaryJapanesePolicy() & FanyImeTemporaryJapanese::JisKana) || startsJapaneseBracketCandidate))
    {
        _StartComposition(pContext);
        if (!_IsComposing())
            return E_FAIL;
    }
    return _ApplyCreatingWordPayload(ec, pContext, parsed);
}

//+---------------------------------------------------------------------------
//
// _HandleCompositionBackspace
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCompositionBackspace(TfEditCookie ec, _In_ ITfContext *pContext, uint64_t requestId)
{
    HRESULT workerResult = S_OK;
    ITfRange *pRangeComposition = nullptr;
    TF_SELECTION tfSelection;
    ULONG fetched = 0;
    BOOL isCovered = TRUE;

    // Start the new (std::nothrow) compositon if there is no composition.
    if (!_IsComposing())
    {
        return S_OK;
    }

    // first, test where a keystroke would go in the document if we did an insert
    if (FAILED(pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &tfSelection, &fetched)) || fetched != 1)
    {
        return S_FALSE;
    }

    // is the insertion point covered by a composition?
    if (SUCCEEDED(_pComposition->GetRange(&pRangeComposition)))
    {
        isCovered = _IsRangeCovered(ec, tfSelection.range, pRangeComposition);

        pRangeComposition->Release();

        if (!isCovered)
        {
            goto Exit;
        }
    }

    //
    // Add virtual key to composition processor engine
    //
    CCompositionProcessorEngine *pCompositionProcessorEngine = nullptr;
    pCompositionProcessorEngine = _pCompositionProcessorEngine;

    DWORD_PTR vKeyLen = pCompositionProcessorEngine->GetVirtualKeyLength();

    if (!g_toggleImeFallbackBuffer.empty())
    {
        g_toggleImeFallbackBuffer.pop_back();
    }

    // Backspace inside a live creating-word state asks the Server which of the
    // two Rime-style outcomes applies: retract the newest selection, or -- when
    // a character typed after that selection locked it (selected_before_editing)
    // -- delete one character normally. The hold therefore arms from the only
    // part of the Server's shape predicate visible here, the creating-word
    // mirror word_for_creating_word; caret position and raw length no longer
    // qualify it. The Server answers this exact shape in both outcomes, so the
    // payload below describes whatever state the key left behind -- restored,
    // unchanged, or one character shorter -- which is what the hold applies.
    const auto retreatCaret = pCompositionProcessorEngine->GetCaretPosition();
    if (!GlobalIme::word_for_creating_word.empty() && SupportsCompositionRestore() && !Global::IsUiLessMode() &&
        requestId != FANY_IME_NO_REQUEST_ID)
    {
        struct FanyImeNamedpipeDataToTsf *receivedData =
            TryReadDataFromServerPipeWithTimeout(requestId, /*abortTransportOnTimeout=*/false);
        const auto decision =
            FanyImeServerReply::Interpret(FanyImeServerReply::Awaiting::RetreatBackspace, receivedData->msg_type,
                                          receivedData->candidate_string, {retreatCaret == 0, false});
        if (decision.action == FanyImeServerReply::Action::RestoreComposition)
        {
            workerResult = _ApplyCreatingWordPayload(ec, pContext, decision.payload);
            if (!_IsComposing())
            {
                // The retraction consumed the last state: the composition
                // ends inside this hold, so its auto-repeats must stay with
                // the guard instead of deleting document text (#347).
                _backspaceHoldArmed = true;
            }
            tfSelection.range->Release();
            return workerResult;
        }
        if (decision.action == FanyImeServerReply::Action::FallBackDroppingRequest)
        {
            // TransportUnavailable consumed no slot (the pipe is down) and a
            // plain Normal answer while a character still stands before the
            // caret may be a 50 ms soft miss whose authoritative frame is still
            // in flight -- the worker below may keep waiting for both. Every
            // other answer here consumed the slot already (a restored payload
            // that failed to parse, or another real frame), so drop the
            // request id: the worker must fall back to its local reading
            // instead of burning a second timeout on a slot that is gone (same
            // reasoning as the segment handler's FANY_IME_NO_REQUEST_ID
            // retry). At caret 0 nothing precedes the caret to delete locally,
            // which is why even a Normal answer drops the id there.
            requestId = FANY_IME_NO_REQUEST_ID;
        }
    }

    if (vKeyLen)
    {
        pCompositionProcessorEngine->RemoveVirtualKeyBeforeCaret();

        if (pCompositionProcessorEngine->GetVirtualKeyLength())
        {
            workerResult = _HandleCompositionInputWorker(pCompositionProcessorEngine, ec, pContext, requestId);
        }
        else
        {
            // The composition ends inside this hold: arm the repeat guard so
            // its auto-repeats cannot fall through to the host (#347).
            _backspaceHoldArmed = true;
            _HandleCancel(ec, pContext);
        }
    }

Exit:
    tfSelection.range->Release();
    return workerResult;
}

//+---------------------------------------------------------------------------
//
// _HandleCompositionBackspaceSegment
//
// Ctrl+Backspace deletes one input unit. The Server owns the unit boundaries and
// answers with the authoritative remaining spelling, so TSF rebuilds from that
// payload instead of deleting a locally guessed amount. Hosts that cannot apply
// the payload (UILess, an older Server without the negotiated capability, or a
// missing reply) fall back to the plain single-character Backspace.
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCompositionBackspaceSegment(TfEditCookie ec, _In_ ITfContext *pContext,
                                                            uint64_t requestId)
{
    if (!_IsComposing())
    {
        // The composition disappeared between classifying the key and running
        // this session; there is nothing to rebuild from the payload.
        return S_OK;
    }

    if (!Global::IsUiLessMode() && SupportsCompositionRestore() && requestId != FANY_IME_NO_REQUEST_ID)
    {
        struct FanyImeNamedpipeDataToTsf *receivedData =
            TryReadDataFromServerPipeWithTimeout(requestId, /*abortTransportOnTimeout=*/false);
        const auto decision = FanyImeServerReply::Interpret(FanyImeServerReply::Awaiting::SegmentBackspace,
                                                            receivedData->msg_type, receivedData->candidate_string);
        if (decision.action == FanyImeServerReply::Action::RestoreComposition)
        {
            const HRESULT workerResult = _ApplyCreatingWordPayload(ec, pContext, decision.payload);
            if (!_IsComposing())
            {
                // The deletion consumed the last remaining state: the
                // composition ends inside this hold, so its auto-repeats
                // must stay with the guard instead of deleting document
                // text (#347).
                _backspaceHoldArmed = true;
            }
            return workerResult;
        }
        // The Server answered with something other than the restored spelling,
        // or with nothing at all. This request's reply slot is already consumed
        // (or was empty), so the fallback must not wait for it again.
        return _HandleCompositionBackspace(ec, pContext, FANY_IME_NO_REQUEST_ID);
    }

    // UILess hosts and unnegotiated clients keep the ordinary reply pipe: the
    // single-character fallback consumes the UiLess composition frame.
    return _HandleCompositionBackspace(ec, pContext, requestId);
}

//+---------------------------------------------------------------------------
//
// _HandleCompositionDelete
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCompositionDelete(TfEditCookie ec, _In_ ITfContext *pContext, uint64_t requestId)
{
    HRESULT workerResult = S_OK;
    ITfRange *pRangeComposition = nullptr;
    TF_SELECTION tfSelection = {};
    ULONG fetched = 0;

    if (!_IsComposing())
    {
        return S_OK;
    }

    if (FAILED(pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &tfSelection, &fetched)) || fetched != 1)
    {
        return S_FALSE;
    }

    BOOL isCovered = TRUE;
    if (SUCCEEDED(_pComposition->GetRange(&pRangeComposition)))
    {
        isCovered = _IsRangeCovered(ec, tfSelection.range, pRangeComposition);
        pRangeComposition->Release();
    }

    if (isCovered)
    {
        CCompositionProcessorEngine *pCompositionProcessorEngine = _pCompositionProcessorEngine;
        const DWORD_PTR caret = pCompositionProcessorEngine->GetCaretPosition();
        const BOOL removed = pCompositionProcessorEngine->RemoveVirtualKeyAtCaret();

        if (removed && caret < g_toggleImeFallbackBuffer.size())
        {
            g_toggleImeFallbackBuffer.erase(static_cast<size_t>(caret), 1);
        }

        if (removed)
        {
            if (pCompositionProcessorEngine->GetVirtualKeyLength())
            {
                workerResult = _HandleCompositionInputWorker(pCompositionProcessorEngine, ec, pContext, requestId);
            }
            else
            {
                _HandleCancel(ec, pContext);
            }
        }
    }

    tfSelection.range->Release();
    return workerResult;
}

//+---------------------------------------------------------------------------
//
// _HandleCompositionArrowKey
//
// Update the selection within a composition.
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCompositionArrowKey(TfEditCookie ec, _In_ ITfContext *pContext,
                                                    KEYSTROKE_FUNCTION keyFunction, uint64_t requestId)
{
    if (keyFunction == FUNCTION_MOVE_LEFT || keyFunction == FUNCTION_MOVE_RIGHT || keyFunction == FUNCTION_MOVE_HOME ||
        keyFunction == FUNCTION_MOVE_END)
    {
        if (keyFunction == FUNCTION_MOVE_HOME || keyFunction == FUNCTION_MOVE_END)
        {
            _pCompositionProcessorEngine->MoveCaretToEdge(keyFunction == FUNCTION_MOVE_END);
        }
        else
        {
            _pCompositionProcessorEngine->MoveCaret(keyFunction == FUNCTION_MOVE_LEFT ? -1 : 1);
        }
        (void)_SetCompositionCaretSelection(ec, pContext);
        if (Global::IsUiLessMode() && _pCandidateListUIPresenter)
        {
            _pCandidateListUIPresenter->_ConsumeUiLessCompositionReply(requestId);
        }
        return S_OK;
    }

    if ((keyFunction == FUNCTION_MOVE_PAGE_UP) || (keyFunction == FUNCTION_MOVE_PAGE_DOWN) ||
        (keyFunction == FUNCTION_MOVE_PAGE_TOP) || (keyFunction == FUNCTION_MOVE_PAGE_BOTTOM))
    {
        if ((_pCandidateListUIPresenter == nullptr) || (_pCandidateListUIPresenter->_GetCount() <= 1))
        {
            if (Global::IsUiLessMode() && _pCandidateListUIPresenter)
            {
                _pCandidateListUIPresenter->_ConsumeUiLessCompositionReply(requestId);
            }
            return S_OK;
        }
    }

    ITfRange *pRangeComposition = nullptr;
    TF_SELECTION tfSelection;
    ULONG fetched = 0;

    // get the selection
    if (FAILED(pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &tfSelection, &fetched)) || fetched != 1)
    {
        // no selection, eat the keystroke
        return S_OK;
    }

    // get the composition range
    if ((_pComposition == nullptr) || FAILED(_pComposition->GetRange(&pRangeComposition)))
    {
        goto Exit;
    }

    // For incremental candidate list
    if (_pCandidateListUIPresenter)
    {
        if (Global::IsUiLessMode())
        {
            _pCandidateListUIPresenter->_ConsumeUiLessCompositionReply(requestId);
        }
        else
        {
            _pCandidateListUIPresenter->AdviseUIChangedByArrowKey(keyFunction);
        }
    }

    pContext->SetSelection(ec, 1, &tfSelection);

    pRangeComposition->Release();

Exit:
    tfSelection.range->Release();
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _SetCompositionCaretSelection
//
// Place the TSF selection at the engine's rendered caret without changing the
// composition text.
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_SetCompositionCaretSelection(TfEditCookie ec, _In_ ITfContext *pContext)
{
    if (_pComposition == nullptr)
    {
        return S_OK;
    }

    ITfRange *caretRange = nullptr;
    if (FAILED(_pComposition->GetRange(&caretRange)) || caretRange == nullptr)
    {
        return S_OK;
    }
    caretRange->Collapse(ec, TF_ANCHOR_START);
    LONG shifted = 0;
    caretRange->ShiftEnd(ec, static_cast<LONG>(_pCompositionProcessorEngine->GetRenderedCaretPosition()), &shifted,
                         nullptr);
    caretRange->Collapse(ec, TF_ANCHOR_END);
    TF_SELECTION caretSelection = {};
    caretSelection.range = caretRange;
    caretSelection.style.ase = TF_AE_NONE;
    caretSelection.style.fInterimChar = FALSE;
    pContext->SetSelection(ec, 1, &caretSelection);
    caretRange->Release();
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _HandleCompositionArrowKeySegment
//
// Ctrl+Left / Ctrl+Right move the caret by one input unit. The Server owns the
// unit boundaries and answers with the authoritative caret, so TSF applies only
// the offset it reports and then redraws the composition selection. Hosts that
// cannot apply that reply (UILess, an older Server without the negotiated
// capability, or a missing reply) fall back to the plain single-character move.
//
// Plain Left / Right on a horizontal candidate window (FUNCTION_MOVE_*_CANDIDATE)
// share the reply: the Server either moved the caret (CompositionRestored) or
// moved the highlight it draws itself, in which case the caret stays put.
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCompositionArrowKeySegment(TfEditCookie ec, _In_ ITfContext *pContext,
                                                           KEYSTROKE_FUNCTION keyFunction, uint64_t requestId)
{
    if (!_IsComposing())
    {
        // The composition disappeared between classifying the key and running
        // this session; there is neither a caret to move nor a reply to apply.
        return S_OK;
    }

    const bool candidateArrow =
        keyFunction == FUNCTION_MOVE_LEFT_CANDIDATE || keyFunction == FUNCTION_MOVE_RIGHT_CANDIDATE;
    const KEYSTROKE_FUNCTION singleStepFunction =
        keyFunction == FUNCTION_MOVE_LEFT_SEGMENT || keyFunction == FUNCTION_MOVE_LEFT_CANDIDATE ? FUNCTION_MOVE_LEFT
                                                                                                 : FUNCTION_MOVE_RIGHT;

    if (!Global::IsUiLessMode() && SupportsCompositionRestore() && requestId != FANY_IME_NO_REQUEST_ID)
    {
        struct FanyImeNamedpipeDataToTsf *receivedData =
            TryReadDataFromServerPipeWithTimeout(requestId, /*abortTransportOnTimeout=*/false);
        const auto decision =
            FanyImeServerReply::Interpret(candidateArrow ? FanyImeServerReply::Awaiting::HighlightOrCaret
                                                         : FanyImeServerReply::Awaiting::SegmentCaret,
                                          receivedData->msg_type, receivedData->candidate_string);
        if (decision.action == FanyImeServerReply::Action::MoveCaret)
        {
            CCompositionProcessorEngine *pCompositionProcessorEngine = _pCompositionProcessorEngine;
            const LONGLONG length = static_cast<LONGLONG>(pCompositionProcessorEngine->GetVirtualKeyLength());
            // The raw spelling is unchanged, so only the caret part of the
            // payload is applied: rebuilding the keystroke buffer from the
            // same text would flash the preedit. A payload without a caret
            // means "at the end", the default an omitted field carries.
            const LONGLONG target = decision.payload.caret ? static_cast<LONGLONG>(*decision.payload.caret) : length;
            const LONGLONG caret = static_cast<LONGLONG>(pCompositionProcessorEngine->GetCaretPosition());
            if (target >= 0 && target <= length && target != caret)
            {
                pCompositionProcessorEngine->MoveCaret(static_cast<int>(target - caret));
            }
            return _SetCompositionCaretSelection(ec, pContext);
        }
        if (decision.action == FanyImeServerReply::Action::Nothing)
        {
            // A highlight move (MoveSelection*) only needs the acknowledgement:
            // the Server redraws its own candidate window. A missing reply is a
            // soft miss as for Up / Down -- guessing a caret step here could put
            // TSF one character away from the Server, which may have moved the
            // highlight instead.
            return S_OK;
        }
        // The Server answered with something other than the restored composition,
        // or with nothing at all. This request's reply slot is already consumed
        // (or was empty), so the fallback must not wait for it again.
        return _HandleCompositionArrowKey(ec, pContext, singleStepFunction, FANY_IME_NO_REQUEST_ID);
    }

    // UILess hosts and unnegotiated clients keep the ordinary reply pipe: the
    // single-character fallback consumes the UiLess composition frame.
    return _HandleCompositionArrowKey(ec, pContext, singleStepFunction, requestId);
}

//+---------------------------------------------------------------------------
//
// _HandleCompositionPunctuation
// 处理标点的上屏：
//   1. 没有候选词的情况下，纯标点的上屏
//   2. 有候选词的情况下，候选词和标点的一并上屏
//
// 标点这里不会触发造词行为。
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCompositionPunctuation(TfEditCookie ec, _In_ ITfContext *pContext, UINT code, WCHAR wch,
                                                       uint64_t requestId, const std::wstring &prefetchedText,
                                                       bool prefetchedVerbatim)
{
    HRESULT hr = S_OK;

    //
    // Get punctuation char from composition processor engine
    //
    CCompositionProcessorEngine *pCompositionProcessorEngine = nullptr;
    pCompositionProcessorEngine = _pCompositionProcessorEngine;

    std::wstring pendingPunctuationCommitText = prefetchedText;
    const bool hasPrefetchedPunctuationText = !pendingPunctuationCommitText.empty();
    const bool hasPendingPunctuationCommitText = hasPrefetchedPunctuationText && !prefetchedVerbatim;
    std::wstring punctuationStr;
    std::wstring verbatimCandidateText;
    if (hasPendingPunctuationCommitText)
    {
        // Prefetch already contains the fully resolved commit text (candidate
        // plus punctuation, or a pure punctuation string resolved upstream).
        punctuationStr = std::move(pendingPunctuationCommitText);
    }
    else if (prefetchedVerbatim && hasPrefetchedPunctuationText)
    {
        // WM_AsyncServerCandidateKey forwards a quick-phrase candidate from a
        // NormalVerbatim reply. Resolve the key's punctuation the same way its
        // Normal branch did, but keep the candidate text verbatim.
        std::wstring candidate = std::move(pendingPunctuationCommitText);
        verbatimCandidateText = candidate;
        if (code == VK_DECIMAL)
        {
            punctuationStr = candidate + L".";
        }
        else if (pCompositionProcessorEngine)
        {
            const WCHAR preceding = candidate.empty() ? 0 : candidate.back();
            _PrepareNestPunctuation(pContext, wch, &ec, candidate);
            punctuationStr = candidate + _ResolveSmartPunctuation(wch, preceding);
        }
        else
        {
            punctuationStr = std::move(candidate);
        }
    }
    else if (code == VK_DECIMAL)
    {
        // Numpad decimal should always commit ASCII '.' even in Chinese
        // punctuation mode (main-keyboard '.' still maps to '。').
        punctuationStr = L".";
    }

    if (!hasPrefetchedPunctuationText && _candidateMode != CANDIDATE_NONE && _pCandidateListUIPresenter)
    {
        //
        // 请求当前高亮候选词；服务端也可能返回以词定字的精确提交文本。
        //
        if (Global::CommitWithHighlightedCandPunc.count(wch) > 0)
        {
            struct FanyImeNamedpipeDataToTsf *receivedData = nullptr;
            const CommitReplyWaitStatus replyStatus =
                TryReadCommitReplyFromServerPipe(requestId, _commitReplyPoller.SessionWaitMs(), &receivedData);
            if (replyStatus == CommitReplyWaitStatus::NotReady)
            {
                // Healthy transport, reply not here yet: apply nothing; the edit
                // session's completion hook hands this request back to the
                // cooperative poll. A destructive timeout here would drop a
                // commit the Server may still be answering.
                return FANY_S_COMMIT_REPLY_NOT_READY;
            }

            // A long quick phrase arrives reassembled; resolve it to its type and text.
            ServerReplyContent reply = ResolveServerReply(*receivedData);
            const bool transportDown = reply.msgType == Global::DataFromServerMsgType::TransportUnavailable;
            const auto action = FanyImeServerReply::Interpret(
                                    FanyImeServerReply::Awaiting::PunctuationCommit, reply.msgType, reply.text.c_str(),
                                    {false, transportDown && IsDeliveredServerRequestId(requestId)})
                                    .action;
            // Same rule as _HandleCandidateFinalize: a delivered commit
            // must not be replayed against a rebuilt candidate page.
            if (action == FanyImeServerReply::Action::DeliveryAmbiguous)
            {
                return FANY_E_COMMIT_REPLY_AMBIGUOUS;
            }
            if (action == FanyImeServerReply::Action::TransportFailed)
            {
                return HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE);
            }

            // The Server is authoritative for configurable candidate-navigation
            // keys. The local paging snapshot can briefly lag behind while a TSF
            // client connects or a setting changes, so a comma/period may have
            // entered this punctuation path while the Server already treated it
            // as navigation. Never turn such a response into committed text.
            if (action == FanyImeServerReply::Action::CommitExactText)
            {
                punctuationStr = std::move(reply.text);
            }
            else if (action == FanyImeServerReply::Action::Nothing)
            {
                // The Server already updated the authoritative candidate state.
                // Consuming the response is sufficient; advancing the TSF-side
                // presenter here would apply the same navigation a second time.
                return S_OK;
            }
            else
            {
                std::wstring candidate = std::move(reply.text);
                if (candidate.empty() && _IsComposing() && pCompositionProcessorEngine &&
                    pCompositionProcessorEngine->GetVirtualKeyLength() > 0)
                {
                    // The Server cleared its composition but named no candidate.
                    // Commit the local preedit with the punctuation so both
                    // sides end with the same content; leaving the punctuation
                    // alone would delete the typed characters.
                    DebugTsfIssue47(L"punctuation-empty-candidate-guard", requestId, code, wch, CATEGORY_COMPOSING,
                                    FUNCTION_PUNCTUATION, 1, TRUE, pCompositionProcessorEngine->GetVirtualKeyLength(),
                                    S_FALSE);
                    candidate = pCompositionProcessorEngine->GetKeystrokeBuffer().ToWString();
                }
                const WCHAR preceding =
                    candidate.empty() ? _GetPrecedingCharForSmartPunctuation(ec, pContext) : candidate.back();
                if (code == VK_DECIMAL || code == VK_DIVIDE || wch == L'-' || wch == L'+')
                {
                    punctuationStr = candidate + (code == VK_DECIMAL ? L'.' : wch);
                }
                else
                {
                    // A key that is not Chinese punctuation (e.g. '/' or '\' not configured for 、)
                    // still commits itself after the candidate.
                    _PrepareNestPunctuation(pContext, wch, &ec, candidate);
                    const std::wstring resolved = _ResolveSmartPunctuation(wch, preceding);
                    punctuationStr = candidate + (resolved.empty() ? std::wstring(1, wch) : resolved);
                }
                if (action == FanyImeServerReply::Action::CommitVerbatimCandidate)
                {
                    verbatimCandidateText = candidate;
                }
            }
        }
    }

    if (!hasPrefetchedPunctuationText && punctuationStr.empty() && code != VK_DECIMAL)
    {
        // Pure punctuation (no candidate prefix): choose ASCII vs Chinese from
        // the character immediately before the caret / composition.
        const WCHAR preceding = _GetPrecedingCharForSmartPunctuation(ec, pContext);
        _PrepareNestPunctuation(pContext, wch, &ec, {});
        punctuationStr = _ResolveSmartPunctuation(wch, preceding);
    }

    // 宿主级排除优先于开关：被排除的宿主里既不补全右半边，也不做跨越式闭合，
    // 标点回落到原有的左右轮换行为。
    const bool pairedPunctuationEnabled = Global::PairedPunctuationEnabled.load(std::memory_order_relaxed) &&
                                          !Global::IsPairedPunctuationExcludedProcess(Global::current_process_name);
    if (pairedPunctuationEnabled && !_IsComposing() && _candidateMode == CANDIDATE_NONE)
    {
        // A pair whose closing half is still waiting on the right of the caret
        // is closed by stepping over it. Without this the closing key inserts a
        // second one （内容）） and, because of the pinning below, the right
        // quote could never be typed at all.
        const WCHAR stepOver = GetPairedPunctuationStepOverCandidate(wch, punctuationStr);
        if (_TryStepOverPairedPunctuation(ec, pContext, stepOver))
        {
            return S_OK;
        }
    }

    if (pairedPunctuationEnabled && !punctuationStr.empty())
    {
        // Quotes share one physical key for both sides. In paired mode every
        // press starts a fresh pair instead of following the legacy left/right
        // toggle maintained by GetPunctuation().
        if (wch == L'"' && punctuationStr.back() == L'”')
        {
            punctuationStr.back() = L'“';
        }
        else if (wch == L'\'' && punctuationStr.back() == L'’')
        {
            punctuationStr.back() = L'‘';
        }
    }

    if (punctuationStr.size() >= 2 && verbatimCandidateText.empty() && _IsPairedJapaneseBracketComposition())
    {
        // Punctuation typed over the open bracket list commits the highlighted
        // bracket with it. That bracket owns a pair of its own, which the
        // single-character handling below would miss.
        const bool lastOpensPair = _GetPairedPunctuationClosingFor(punctuationStr.back()) != 0;
        const WCHAR beforeLast =
            !lastOpensPair && CCompositionProcessorEngine::IsSmartPunctuationChinese(punctuationStr.back())
                ? punctuationStr[punctuationStr.size() - 2]
                : 0;
        hr = _CommitBracketTextWithPairs(ec, pContext, punctuationStr, /*compositionFollows=*/false);
        if (FAILED(hr))
        {
            return hr;
        }
        if (lastOpensPair)
        {
            pCompositionProcessorEngine->BalanceNestPairAfterAutoClose(wch);
        }
        _NoteCommittedChinesePunctuation(punctuationStr, lastOpensPair, beforeLast, wch);
        return S_OK;
    }

    const WCHAR pairedOpening = punctuationStr.empty() ? 0 : punctuationStr.back();
    const WCHAR pairedClosing = pairedPunctuationEnabled ? _GetPairedPunctuationClosingFor(pairedOpening) : 0;
    if (pairedClosing != 0)
    {
        punctuationStr.push_back(pairedClosing);
    }

    // Fingerprint for the reversible space conversion: the character that will
    // sit immediately before the committed punctuation. A commit text that
    // already carries a prefix (candidate or composition) answers directly;
    // otherwise read the document before it changes. ASCII commits are
    // skipped because _ResolveSmartPunctuation already recorded their state.
    // An auto-completed pair answers nothing: it never arms a conversion.
    WCHAR beforeChar = 0;
    if (pairedClosing == 0 && !punctuationStr.empty() &&
        CCompositionProcessorEngine::IsSmartPunctuationChinese(punctuationStr.back()))
    {
        const size_t punctuationIndex = punctuationStr.size() - 1;
        beforeChar =
            punctuationIndex >= 1 ? punctuationStr[punctuationIndex - 1] : _GetPrecedingDocumentChar(ec, pContext);
    }

    const bool hasActiveComposition = _IsComposing() ? true : false;

    // The create-word selection sits inside the range this replaces but is not
    // part of punctuationStr, so it has to be carried in by hand.
    std::wstring punctuationCommitText;
    if (!verbatimCandidateText.empty())
    {
        // Quick phrases are user-authored verbatim text and keep their ASCII
        // width. Only the create-word prefix and the appended punctuation are
        // part of the current keyboard commit and follow the width switch.
        const std::wstring punctuationSuffix = punctuationStr.substr(verbatimCandidateText.size());
        const std::wstring creatingWordPrefix =
            hasActiveComposition ? GlobalIme::word_for_creating_word : std::wstring{};
        punctuationCommitText = _ApplyCharacterWidthForCommit(creatingWordPrefix) + verbatimCandidateText +
                                _ApplyCharacterWidthForCommit(punctuationSuffix);
    }
    else
    {
        punctuationCommitText = _ApplyCharacterWidthForCommit(
            hasActiveComposition ? BuildPunctuationCommitText(GlobalIme::word_for_creating_word, punctuationStr)
                                 : punctuationStr);
    }
    GlobalIme::word_for_creating_word.clear();
    GlobalIme::pending_create_word_preedit.clear();

    CStringRange punctuationString;
    punctuationString.Set(punctuationCommitText.c_str(), punctuationCommitText.length());

    if (hasActiveComposition && CommitsOutsideComposition(punctuationCommitText))
    {
        // 多行或长快捷短语带标点：和 _HandleCandidateFinalize 一样结束组合后直接写进文档。
        hr = _CommitMultilineCandidate(ec, pContext, punctuationCommitText);
        if (FAILED(hr))
        {
            return hr;
        }
    }
    else if (hasActiveComposition)
    {
        hr = _InsertTextToComposition(ec, pContext, &punctuationString);
        if (FAILED(hr))
        {
            hr = _AddComposingAndChar(ec, pContext, &punctuationString);
        }
        if (FAILED(hr))
        {
            return hr;
        }
    }
    else
    {
        hr = _AddCharAndFinalize(ec, pContext, &punctuationString);
        if (FAILED(hr))
        {
            return hr;
        }
    }

    if (hasActiveComposition)
    {
        _HandleCompleteCommitFirst(ec, pContext);
    }
    else
    {
        _HandleComplete(ec, pContext);
    }
    if (pairedClosing != 0)
    {
        // The closing half was emitted here, not by a closing keystroke, so the
        // nest-pair depth that resolving the opening advanced would never be
        // paid back (the '>' is consumed by step-over). Balance it now, or the
        // next 《》 degrades into 〈〉.
        pCompositionProcessorEngine->BalanceNestPairAfterAutoClose(wch);
        _InvalidateSmartPunctuationShadow();
        _PushPairedPunctuation(pairedOpening, pairedClosing);
        _QueuePairedPunctuationCaretMove(-1);
    }

    // Remember what reached the document: the next space may convert the
    // Chinese punctuation, and the key that produced a direct ASCII output may
    // revert it. An auto-completed pair does not arm it -- only a symbol that
    // reached the document on its own converts.
    _NoteCommittedChinesePunctuation(punctuationStr, pairedClosing != 0, beforeChar, wch);

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _HandleCompositionDoubleSingleByte
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCompositionDoubleSingleByte(TfEditCookie ec, _In_ ITfContext *pContext, WCHAR wch)
{
    HRESULT hr = S_OK;

    const WCHAR fullWidth = FanyImeCharacterWidth::FullWidth(wch);

    CStringRange fullWidthString;
    fullWidthString.Set(&fullWidth, 1);

    // Finalize character
    hr = _AddCharAndFinalize(ec, pContext, &fullWidthString);
    if (FAILED(hr))
    {
        return hr;
    }

    _HandleCancel(ec, pContext);

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _InvokeKeyHandler
//
// This text service is interested in handling keystrokes to demonstrate the
// use the compositions. Some apps will cancel compositions if they receive
// keystrokes while a compositions is ongoing.
//
// param
//    [in] uCode - virtual key code of WM_KEYDOWN wParam
//    [in] dwFlags - WM_KEYDOWN lParam
//    [in] dwKeyFunction - Function regarding virtual key
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_InvokeKeyHandler(_In_ ITfContext *pContext, UINT code, WCHAR wch, DWORD flags,
                                           _KEYSTROKE_STATE keyState, uint64_t requestId, std::wstring prefetchedText,
                                           UINT localResetToken, uint64_t expectedCompositionEpoch,
                                           uint64_t expectedFocusToken, uint64_t deferredReplayToken,
                                           UINT commitReplyMessage, ULONGLONG commitReplyDeadlineTick)
{
    flags;

    CKeyHandlerEditSession *pEditSession = nullptr;
    HRESULT hr = E_FAIL;

    // we'll insert a char ourselves in place of this keystroke
    LARGE_INTEGER requestStartQpc;
    QueryPerformanceCounter(&requestStartQpc);
    pEditSession = new (std::nothrow) CKeyHandlerEditSession(
        this, pContext, code, wch, keyState, requestId, requestStartQpc, std::move(prefetchedText),
        localResetToken == 0 ? (expectedFocusToken != 0 ? expectedFocusToken : _CaptureFocusSessionToken()) : 0,
        localResetToken, expectedCompositionEpoch, deferredReplayToken, commitReplyMessage, commitReplyDeadlineTick);
    if (pEditSession == nullptr)
    {
        if (deferredReplayToken != 0)
        {
            _FailDeferredKey(deferredReplayToken, DeferredKeyFailureReason::EditSessionRequestFailed);
        }
        goto Exit;
    }

    //
    // Call CKeyHandlerEditSession::DoEditSession().
    //
    // Do not specify TF_ES_SYNC so edit session is not invoked on WinWord.
    // That also means the manager may grant this session asynchronously, so
    // editSessionHr carries the session's own result only in the synchronous
    // case: a session that did not apply its key settles that itself, from
    // inside DoEditSession (the commit-reply hand-off and the deferred-key
    // completion hook). Never move such bookkeeping to this return value.
    //
    HRESULT editSessionHr = E_FAIL;
    HRESULT requestHr =
        pContext->RequestEditSession(_tfClientId, pEditSession, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &editSessionHr);
    hr = FAILED(requestHr) ? requestHr : editSessionHr;
    DebugTsfIssue47(L"edit-session-request", requestId, code, wch, keyState.Category, keyState.Function, 1,
                    _IsComposing(),
                    _pCompositionProcessorEngine ? _pCompositionProcessorEngine->GetVirtualKeyLength() : 0, hr,
                    deferredReplayToken);
    if ((FAILED(requestHr) || FAILED(editSessionHr)) && deferredReplayToken != 0)
    {
        // A session that already ran has retired its own token; this only
        // drops a key whose session was never granted.
        _FailDeferredKey(deferredReplayToken, DeferredKeyFailureReason::EditSessionRequestFailed);
    }

    pEditSession->Release();

Exit:
    return hr;
}
