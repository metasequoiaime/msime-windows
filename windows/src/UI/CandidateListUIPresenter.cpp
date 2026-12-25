#include "FanyDefines.h"
#include "Globals.h"
#include "Private.h"
#include "MetasequoiaIME.h"
#include "CandidateListUIPresenter.h"
#include "CandidateUiLessPolicy.h"
#include "CompositionProcessorEngine.h"
#include "MetasequoiaIMEBaseStructure.h"
#include "define.h"
#include <algorithm>
#include <cwchar>
#include <string>
#include <debugapi.h>
#include <intsafe.h>
#include <minwindef.h>
#include <winuser.h>
#include "Ipc.h"
#include "MultilineCommit.h"
#include "fmt/xchar.h"
#include "FanyUtils.h"
#include "../../../engine/contracts/romaji_preedit.h"
#include "../../../engine/contracts/temporary_japanese_input.h"
#include "../../../engine/contracts/japanese_bracket_candidates.h"

//////////////////////////////////////////////////////////////////////
//
// CMetasequoiaIME candidate key handler methods
//
//////////////////////////////////////////////////////////////////////

const int MOVEUP_ONE = -1;
const int MOVEDOWN_ONE = 1;
const int MOVETO_TOP = 0;
const int MOVETO_BOTTOM = -1;

//+---------------------------------------------------------------------------
//
// _HandleCandidateFinalize
//
// 候选上屏的唯一入口：空格、数字键、鼠标点选都经 CKeyStateCandidate 的
// HandleKeyFinalizeCandidatelist / HandleKeyConvert 走到这里。文本按下面的顺序落盘：
//   组合存在     → _InsertTextToComposition（整段写进预编辑，_HandleCompleteCommitFirst 结束组合）
//   组合不存在   → _AddComposingAndChar
//   含换行的候选 → _CommitMultilineCandidate（清空并结束组合后逐行写文档）
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCandidateFinalize(TfEditCookie ec, _In_ ITfContext *pContext, uint64_t requestId,
                                                  const std::wstring &prefetchedText)
{
    HRESULT hr = S_OK;

    CStringRange keyStrokebuffer = _pCompositionProcessorEngine->GetKeystrokeBuffer();
    DWORD_PTR keystrokeBufLen = keyStrokebuffer.GetLength();
    DWORD_PTR candidateLen = keystrokeBufLen;
    CStringRange candidateString(keyStrokebuffer);
    const std::wstring pendingCommitCandidate =
        prefetchedText.empty() ? std::wstring{} : _ApplyCharacterWidthForCommit(prefetchedText);
    const bool japaneseBracketCandidateContext =
        Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed) && keystrokeBufLen == 1 &&
        FanyImeJapaneseBrackets::IsCandidateKey(static_cast<unsigned char>(keyStrokebuffer.Get()[0]));
    const bool pairedPunctuationEnabled = Global::PairedPunctuationEnabled.load(std::memory_order_relaxed) &&
                                          !Global::IsPairedPunctuationExcludedProcess(Global::current_process_name);
    const auto commitJapaneseBracketCandidate = [&](const std::wstring &commitText) -> HRESULT {
        const HRESULT cancelResult = _HandleCancel(ec, pContext);
        if (FAILED(cancelResult))
            return cancelResult;
        // The bracket candidate is selected text from the Server, not a typed
        // punctuation key. End the raw-sentinel composition first, then reuse
        // the normal commit path so the existing pair stack, document
        // lookahead, smart-punctuation state and caret move stay in one place.
        return _HandleCompositionPunctuation(ec, pContext, 0, 0, requestId, commitText);
    };

    // _pCandidateListUIPresenter is null in uwp/metro apps; the commit path below does not
    // need it, so there is nothing to branch on here.

    if (candidateLen)
    {
        if (!pendingCommitCandidate.empty())
        {
            if (japaneseBracketCandidateContext && pairedPunctuationEnabled && pendingCommitCandidate.size() == 1)
            {
                return commitJapaneseBracketCandidate(pendingCommitCandidate);
            }
            if (CommitsOutsideComposition(pendingCommitCandidate))
            {
                // 多行快捷短语：整段塞进组合后 Chromium 系宿主（QQ、Electron）会重排内容。
                return _CommitMultilineCandidate(ec, pContext, pendingCommitCandidate);
            }
            candidateString.Set(pendingCommitCandidate.c_str(), pendingCommitCandidate.length());
            hr = _InsertTextToComposition(ec, pContext, &candidateString);
            if (FAILED(hr))
            {
                hr = _AddComposingAndChar(ec, pContext, &candidateString);
            }
            if (FAILED(hr))
            {
                return hr;
            }

            _HandleCompleteCommitFirst(ec, pContext);
            return hr;
        }

        UINT serverMsgType = Global::DataFromServerMsgType::OutofRange;
        std::wstring serverCandidateString;
        const bool hasPrefetchedServerCandidate = _TakePendingServerCandidate(&serverMsgType, &serverCandidateString);
        if (!hasPrefetchedServerCandidate)
        {
            struct FanyImeNamedpipeDataToTsf *receivedData = nullptr;
            const CommitReplyWaitStatus replyStatus =
                TryReadCommitReplyFromServerPipe(requestId, _commitReplyPoller.SessionWaitMs(), &receivedData);
            if (replyStatus == CommitReplyWaitStatus::NotReady)
            {
                // The transport is healthy and the reply is simply not here yet.
                // Apply nothing; the edit session's completion hook hands this
                // request back to the cooperative poll. The Server may still be
                // answering it, so tearing the session down would drop a key it
                // is about to commit.
                return FANY_S_COMMIT_REPLY_NOT_READY;
            }
            ServerReplyContent reply = ResolveServerReply(*receivedData);
            serverMsgType = reply.msgType;
            serverCandidateString = std::move(reply.text);
        }

        if (serverMsgType == Global::DataFromServerMsgType::TransportUnavailable)
        {
            // Transport state is never candidate text. Either way the key is
            // dropped with the composition and the transport is reset. One
            // that was delivered may already have committed on the Server, so
            // it is reported as ambiguous and is never sent again.
            return IsDeliveredServerRequestId(requestId) ? FANY_E_COMMIT_REPLY_AMBIGUOUS
                                                         : HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE);
        }
        if (serverMsgType == Global::DataFromServerMsgType::OutofRange) // Candidate index out of range
        {
            return hr;
        }
        else if (japaneseBracketCandidateContext && pairedPunctuationEnabled && serverCandidateString.size() == 1 &&
                 (serverMsgType == Global::DataFromServerMsgType::CommitExactText ||
                  serverMsgType == Global::DataFromServerMsgType::Normal))
        {
            return commitJapaneseBracketCandidate(serverCandidateString);
        }
        else if (serverMsgType == Global::DataFromServerMsgType::CompositionRestored)
        {
            // The Server kept the composition alive (a pinned segment, a closed
            // list, a retracted syllable) and answered with its own copy. Rebuild
            // TSF's state from that payload -- finalizing here would end the whole
            // composition while the Server is still composing.
            return _HandleApplyCompositionRestore(ec, pContext, serverCandidateString);
        }
        else if (serverMsgType == Global::DataFromServerMsgType::Preedit)
        {
            // Same rule for a Preedit answer: it describes an ongoing composition,
            // never a commit. Hand it to the input worker instead of finalizing.
            GlobalIme::pending_create_word_preedit = serverCandidateString;
            return _HandleCompositionInputWorker(_pCompositionProcessorEngine, ec, pContext, FANY_IME_NO_REQUEST_ID);
        }
        else if (serverMsgType == Global::DataFromServerMsgType::CommitExactText)
        {
            // The Server named the exact text to commit: insert that, never the
            // local keystroke buffer, then let the common finalize below finish.
            std::wstring commitText = _ApplyCharacterWidthForCommit(serverCandidateString);
            GlobalIme::word_for_creating_word = L"";
            GlobalIme::pending_create_word_preedit.clear();
            if (CommitsOutsideComposition(commitText))
            {
                return _CommitMultilineCandidate(ec, pContext, commitText);
            }
            candidateString.Set(commitText.c_str(), commitText.length());
            hr = _InsertTextToComposition(ec, pContext, &candidateString);
            if (FAILED(hr))
            {
                hr = _AddComposingAndChar(ec, pContext, &candidateString);
            }
            if (FAILED(hr))
            {
                return hr;
            }
        }
        else if (serverMsgType == Global::DataFromServerMsgType::Normal ||
                 serverMsgType == Global::DataFromServerMsgType::NormalVerbatim)
        {
            // NormalVerbatim is Normal candidate text the user authored verbatim
            // (quick phrases): commit it without character-width conversion.
            const bool verbatim = serverMsgType == Global::DataFromServerMsgType::NormalVerbatim;
            std::wstring commitText =
                verbatim ? serverCandidateString : _ApplyCharacterWidthForCommit(serverCandidateString);
            if (!verbatim && commitText.empty() && keystrokeBufLen > 0 && _IsComposing())
            {
                // The Server cleared its composition but named no text. Commit
                // the local preedit so both sides end the composition with the
                // same content; an empty commit would delete the typed letters.
                DebugTsfIssue47(L"commit-empty-candidate-guard", requestId, 0, L'\0', CATEGORY_CANDIDATE,
                                FUNCTION_FINALIZE_CANDIDATELIST, 1, TRUE,
                                _pCompositionProcessorEngine->GetVirtualKeyLength(), S_FALSE);
                commitText =
                    _ApplyCharacterWidthForCommit(GlobalIme::word_for_creating_word + keyStrokebuffer.ToWString());
            }
            GlobalIme::word_for_creating_word = L"";
            GlobalIme::pending_create_word_preedit.clear();
            if (CommitsOutsideComposition(commitText))
            {
                return _CommitMultilineCandidate(ec, pContext, commitText);
            }
            candidateString.Set(commitText.c_str(), commitText.length());
            hr = _InsertTextToComposition(ec, pContext, &candidateString);
            if (FAILED(hr))
            {
                hr = _AddComposingAndChar(ec, pContext, &candidateString);
            }
            if (FAILED(hr))
            {
                return hr;
            }
        }
        /* 处理造词的逻辑 */
        else if (serverMsgType == Global::DataFromServerMsgType::NeedToCreateWord)
        {
            FanyImeCreatingWord::Payload payload;
            if (FanyImeCreatingWord::Parse(serverCandidateString, payload))
            {
                (void)_ApplyCreatingWordPayload(ec, pContext, payload);
            }
            return hr;
        }
    }

    _HandleCompleteCommitFirst(ec, pContext);

    return hr;
}

//+---------------------------------------------------------------------------
//
// _HandleCandidateFinalizeForVKReturn
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCandidateFinalizeForVKReturn(TfEditCookie ec, _In_ ITfContext *pContext)
{
    HRESULT hr = S_OK;
    WCHAR committedLastChar = 0;

    CStringRange keyStrokebuffer = _pCompositionProcessorEngine->GetKeystrokeBuffer();

    // While a word is being created the preedit is 已选汉字 + 剩余原始输入 (see
    // _HandleCompositionInputWorker); the keystroke buffer only holds the
    // remaining raw part. Enter commits what the preedit shows, so the
    // already selected prefix has to be committed with it. Clearing here
    // matches the Normal branch of _HandleCandidateFinalize and mirrors the
    // Server, which drops its own creating_word state when the candidate
    // presenter teardown below sends HideCandidateWnd.
    const std::wstring rawBuffer = keyStrokebuffer.ToWString();
    const bool fullJapanese = Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed);
    const auto japanesePolicy = GetTemporaryJapanesePolicy();
    std::wstring commitSource = GlobalIme::word_for_creating_word + rawBuffer;
    if (FanyImeTemporaryJapanese::KanaEnterCommit(fullJapanese, japanesePolicy, rawBuffer.data(), rawBuffer.size()))
    {
        // The inline preedit displays kana while the keystroke buffer keeps the
        // romaji spelling. Commit the displayed reading, including the already
        // selected prefix, rather than the raw English-looking buffer.
        commitSource = japanese::FormatKanaCommit(FanyUtils::wstring_to_string(rawBuffer), !fullJapanese,
                                                  GlobalIme::word_for_creating_word);
    }
    const std::wstring commitText = _ApplyCharacterWidthForCommit(commitSource);
    GlobalIme::word_for_creating_word.clear();
    GlobalIme::pending_create_word_preedit.clear();

    DWORD_PTR candidateLen = commitText.length();
    CStringRange candidateString;
    candidateString.Set(commitText.c_str(), candidateLen);

    if (candidateLen)
    {
        hr = _AddComposingAndChar(ec, pContext, &candidateString);

        if (FAILED(hr))
        {
            return hr;
        }

        committedLastChar = candidateString.Get()[candidateLen - 1];
    }

    _HandleComplete(ec, pContext);

    // 中英文间加空格可能在上屏的原文后面补了一个空格（光标右边紧挨着汉字时），那时光标左边是空格。
    if (committedLastChar != 0 && _chineseAsciiSpacingMemory.valid && _chineseAsciiSpacingMemory.lastUnit != 0)
    {
        committedLastChar = _chineseAsciiSpacingMemory.lastUnit;
    }

    // OnTestKeyDown invalidates the shadow for VK_RETURN because Enter usually
    // moves the caret or changes the host document. This Enter was consumed by
    // the IME, however, and committed the raw composition without moving the
    // caret. Preserve the actual last committed character for shallow text
    // stores, which cannot reliably expose it via GetText when the next smart
    // punctuation edit session runs.
    if (committedLastChar != 0)
    {
        _smartPunctuationShadowChar = committedLastChar;
        _smartPunctuationShadowValid = true;
    }

    return hr;
}

//+---------------------------------------------------------------------------
//
// _HandleCandidateConvert
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCandidateConvert(TfEditCookie ec, _In_ ITfContext *pContext, uint64_t requestId,
                                                 const std::wstring &prefetchedText)
{
    return _HandleCandidateWorker(ec, pContext, requestId, prefetchedText);
}

//+---------------------------------------------------------------------------
//
// _HandleCandidateWorker
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCandidateWorker(TfEditCookie ec, _In_ ITfContext *pContext, uint64_t requestId,
                                                const std::wstring &prefetchedText)
{
    HRESULT hrReturn = E_FAIL;
    DWORD_PTR candidateLen = 0;
    const WCHAR *pCandidateString = nullptr;
    CStringRange candidateString;

    if (nullptr == _pCandidateListUIPresenter)
    {
        hrReturn = S_OK;
        goto Exit;
    }

    candidateLen = _pCandidateListUIPresenter->_GetSelectedCandidateString(&pCandidateString);
    if (0 == candidateLen)
    {
        hrReturn = S_FALSE;
        goto Exit;
    }

    candidateString.Set(pCandidateString, candidateLen);
    hrReturn = _HandleCandidateFinalize(ec, pContext, requestId, prefetchedText);

Exit:
    return hrReturn;
}

//+---------------------------------------------------------------------------
//
// _HandleCandidateArrowKey
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCandidateArrowKey( //
    TfEditCookie ec,                               //
    _In_ ITfContext *pContext,                     //
    _In_ KEYSTROKE_FUNCTION keyFunction,           //
    uint64_t requestId                             //
)
{
    ec;
    pContext;

    if (_pCandidateListUIPresenter == nullptr)
    {
        return S_OK;
    }

    if (Global::IsUiLessMode() && _pCandidateListUIPresenter->_ConsumeUiLessCompositionReply(requestId))
    {
        return S_OK;
    }

    if ((keyFunction == FUNCTION_MOVE_PAGE_UP) || (keyFunction == FUNCTION_MOVE_PAGE_DOWN) ||
        (keyFunction == FUNCTION_MOVE_PAGE_TOP) || (keyFunction == FUNCTION_MOVE_PAGE_BOTTOM))
    {
        if (_pCandidateListUIPresenter->_GetCount() <= 1)
        {
            return S_OK;
        }
    }

    _pCandidateListUIPresenter->AdviseUIChangedByArrowKey(keyFunction);

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _HandleCandidateSelectByNumber
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_HandleCandidateSelectByNumber(TfEditCookie ec, _In_ ITfContext *pContext, _In_ UINT uCode,
                                                        uint64_t requestId, const std::wstring &prefetchedText)
{
    int iSelectAsNumber = _pCompositionProcessorEngine->GetCandidateListIndexRange()->GetIndex(uCode);
    if (iSelectAsNumber == -1)
    {
        return S_FALSE;
    }

    if (_pCandidateListUIPresenter)
    {
        if (_pCandidateListUIPresenter->_SetSelectionInPage(iSelectAsNumber))
        {
            return _HandleCandidateConvert(ec, pContext, requestId, prefetchedText);
        }
    }

    return S_FALSE;
}

//////////////////////////////////////////////////////////////////////
//
// CCandidateListUIPresenter class
//
//////////////////////////////////////////////////////////////////////

//+---------------------------------------------------------------------------
//
// ctor
//
//----------------------------------------------------------------------------

CCandidateListUIPresenter::CCandidateListUIPresenter(_In_ CMetasequoiaIME *pTextService, KEYSTROKE_CATEGORY Category,
                                                     _In_ CCandidateRange *pIndexRange, BOOL hideWindow)
    : CTfTextLayoutSink(pTextService), _candidateState(pIndexRange)
{
    _pIndexRange = pIndexRange;

    _Category = Category;

    _updatedFlags = 0;

    _uiElementId = (DWORD)-1;
    _isShowMode = TRUE;       // store return value from BeginUIElement
    _hideWindow = hideWindow; // Hide window flag from [Configuration] CandidateList.Phrase.HideWindow

    _pTextService = pTextService;
    _pTextService->AddRef();

    _refCount = 1;
    _candidateUiSessionActive = FALSE;
    _candidateWindowVisible = FALSE;
    _asyncCleanupPending = FALSE;
    _lastUiLessCandidatePage.clear();
}

//+---------------------------------------------------------------------------
//
// dtor
//
//----------------------------------------------------------------------------

CCandidateListUIPresenter::~CCandidateListUIPresenter()
{
    _EndCandidateList();
    _pTextService->Release();
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::IUnknown::QueryInterface
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::QueryInterface(REFIID riid, _Outptr_ void **ppvObj)
{
    if (CTfTextLayoutSink::QueryInterface(riid, ppvObj) == S_OK)
    {
        return S_OK;
    }

    if (ppvObj == nullptr)
    {
        return E_INVALIDARG;
    }

    *ppvObj = nullptr;

    if (IsEqualIID(riid, IID_ITfUIElement) || IsEqualIID(riid, IID_ITfCandidateListUIElement))
    {
        *ppvObj = (ITfCandidateListUIElement *)this;
    }
    else if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfCandidateListUIElementBehavior))
    {
        *ppvObj = (ITfCandidateListUIElementBehavior *)this;
    }
    else if (IsEqualIID(riid, __uuidof(ITfIntegratableCandidateListUIElement)))
    {
        *ppvObj = (ITfIntegratableCandidateListUIElement *)this;
    }

    if (*ppvObj)
    {
        AddRef();
        return S_OK;
    }

    return E_NOINTERFACE;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::IUnknown::AddRef
//
//----------------------------------------------------------------------------

STDAPI_(ULONG) CCandidateListUIPresenter::AddRef()
{
    CTfTextLayoutSink::AddRef();
    return ++_refCount;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::IUnknown::Release
//
//----------------------------------------------------------------------------

STDAPI_(ULONG) CCandidateListUIPresenter::Release()
{
    CTfTextLayoutSink::Release();

    LONG cr = --_refCount;

    assert(_refCount >= 0);

    if (_refCount == 0)
    {
        delete this;
    }

    return cr;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::ITfUIElement::GetDescription
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetDescription(BSTR *pbstr)
{
    if (pbstr)
    {
        *pbstr = SysAllocString(L"Cand");
    }
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::ITfUIElement::GetGUID
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetGUID(GUID *pguid)
{
    *pguid = Global::MetasequoiaIMEGuidCandUIElement;
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::ITfUIElement::Show
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::Show(BOOL showCandidateWindow)
{
    if (showCandidateWindow)
    {
        if (_hideWindow || !_isShowMode)
        {
            _candidateWindowVisible = FALSE;
        }
        else
        {
            _MoveWindowToTextExt();
            if (_candidateUiSessionActive)
            {
                UpdateCandidateUiSession();
            }
            else
            {
                BeginCandidateUiSession();
            }
            _candidateWindowVisible = TRUE;
        }
    }
    else
    {
        _candidateWindowVisible = FALSE;
        _updatedFlags = TF_CLUIE_SELECTION | TF_CLUIE_CURRENTPAGE;
        _UpdateUIElement();
    }
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::ITfUIElement::IsShown
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::IsShown(BOOL *pIsShow)
{
    if (_isShowMode)
    {
        *pIsShow = _candidateWindowVisible;
    }
    else
    {
        // Host-drawn: report visible while the UI element is alive and has data.
        *pIsShow = (_uiElementId != static_cast<DWORD>(-1)) && (_candidateState.GetCount() > 0);
    }
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::GetUpdatedFlags
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetUpdatedFlags(DWORD *pdwFlags)
{
    *pdwFlags = _updatedFlags;
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::GetDocumentMgr
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetDocumentMgr(ITfDocumentMgr **ppdim)
{
    *ppdim = nullptr;

    if (_pTextService == nullptr)
    {
        return E_FAIL;
    }

    ITfThreadMgr *pThreadMgr = _pTextService->_GetThreadMgr();
    if (pThreadMgr == nullptr)
    {
        return E_FAIL;
    }

    if (FAILED(pThreadMgr->GetFocus(ppdim)) || (*ppdim == nullptr))
    {
        return E_FAIL;
    }
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::GetCount
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetCount(UINT *pCandidateCount)
{
    if (!_isShowMode)
    {
        _LoadUiLessCandidatesFromSharedMemory();
    }
    *pCandidateCount = _candidateState.GetCount();
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::GetSelection
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetSelection(UINT *pSelectedCandidateIndex)
{
    if (!_isShowMode)
    {
        _LoadUiLessCandidatesFromSharedMemory();
    }
    *pSelectedCandidateIndex = _candidateState.GetSelection();
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::GetString
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetString(UINT uIndex, BSTR *pbstr)
{
    if (!_isShowMode)
    {
        _LoadUiLessCandidatesFromSharedMemory();
    }
    if (uIndex >= _candidateState.GetCount())
    {
        return E_FAIL;
    }

    DWORD candidateLen = 0;
    const WCHAR *pCandidateString = nullptr;

    candidateLen = _candidateState.GetCandidateString(static_cast<int>(uIndex), &pCandidateString);

    *pbstr = (candidateLen == 0) ? nullptr : SysAllocStringLen(pCandidateString, candidateLen);

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::GetPageIndex
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetPageIndex(UINT *pIndex, UINT uSize, UINT *puPageCnt)
{
    return _candidateState.GetPageIndex(pIndex, uSize, puPageCnt);
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::SetPageIndex
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::SetPageIndex(UINT *pIndex, UINT uPageCnt)
{
    return _candidateState.SetPageIndex(pIndex, uPageCnt);
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElement::GetCurrentPage
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetCurrentPage(UINT *puPage)
{
    return _candidateState.GetCurrentPage(puPage);
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElementBehavior::SetSelection
// It is related of the mouse clicking behavior upon the suggestion window
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::SetSelection(UINT nIndex)
{
    _candidateState.SetSelectionSilently(nIndex);

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElementBehavior::Finalize
// It is related of the mouse clicking behavior upon the suggestion window
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::Finalize(void)
{
    _CandidateChangeNotification(CAND_ITEM_SELECT);
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfCandidateListUIElementBehavior::Abort
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::Abort(void)
{
    _RequestCancelComposition();
    _EndCandidateList();
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfIntegratableCandidateListUIElement::SetIntegrationStyle
// To show candidateNumbers on the suggestion window
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::SetIntegrationStyle(GUID guidIntegrationStyle)
{
    return (guidIntegrationStyle == GUID_INTEGRATIONSTYLE_SEARCHBOX) ? S_OK : E_NOTIMPL;
}

//+---------------------------------------------------------------------------
//
// ITfIntegratableCandidateListUIElement::GetSelectionStyle
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::GetSelectionStyle(_Out_ TfIntegratableCandidateListSelectionStyle *ptfSelectionStyle)
{
    *ptfSelectionStyle = STYLE_ACTIVE_SELECTION;
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfIntegratableCandidateListUIElement::OnKeyDown
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::OnKeyDown(_In_ WPARAM wParam, _In_ LPARAM lParam, _Out_ BOOL *pIsEaten)
{
    wParam;
    lParam;

    *pIsEaten = TRUE;
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfIntegratableCandidateListUIElement::ShowCandidateNumbers
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::ShowCandidateNumbers(_Out_ BOOL *pIsShow)
{
    *pIsShow = TRUE;
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// ITfIntegratableCandidateListUIElement::FinalizeExactCompositionString
//
//----------------------------------------------------------------------------

STDAPI CCandidateListUIPresenter::FinalizeExactCompositionString()
{
    return E_NOTIMPL;
}

//+---------------------------------------------------------------------------
//
// _StartCandidateList
//
//----------------------------------------------------------------------------

HRESULT CCandidateListUIPresenter::_StartCandidateList(TfClientId tfClientId, _In_ ITfDocumentMgr *pDocumentMgr,
                                                       _In_ ITfContext *pContextDocument, TfEditCookie ec,
                                                       _In_ ITfRange *pRangeComposition, UINT wndWidth)
{
    pDocumentMgr;
    tfClientId;
    pContextDocument;
    wndWidth;

    HRESULT hr = E_FAIL;

    // A failed previous start may have left the one-shot request armed.
    _requestUiLessPageOnStart = FALSE;

    if (FAILED(_StartLayout(pContextDocument, ec, pRangeComposition)))
    {
        goto Exit;
    }

    BeginUIElement();
    _candidateWindowVisible = FALSE;

    RECT rcTextExt;
    POINT anchor;
    if (SUCCEEDED(_GetTextExt(&rcTextExt, &anchor)))
    {
        Global::Point[0] = anchor.x;
        Global::Point[1] = anchor.y;
        _LayoutChangeNotification(&rcTextExt);
    }

    // BeginUIElement has just learned that this host draws candidates itself,
    // but the key that started the composition went out before that answer was
    // known. Ask the Server for this composition's page now; without it the
    // first character sits in the preedit with no candidate list.
    if (_requestUiLessPageOnStart)
    {
        _requestUiLessPageOnStart = FALSE;
        _RequestUiLessCandidatePage();
    }

    hr = S_OK;

Exit:
    if (FAILED(hr))
    {
        _EndCandidateList();
    }
    return hr;
}

//+---------------------------------------------------------------------------
//
// _EndCandidateList
//
//----------------------------------------------------------------------------

void CCandidateListUIPresenter::_EndCandidateList()
{
    EndUIElement();

    EndCandidateUiSession();

    _candidateState.Clear();
    _candidateWindowVisible = FALSE;
    _lastUiLessCandidatePage.clear();

    _EndLayout();
}

void CCandidateListUIPresenter::_PrepareForAsyncCleanup()
{
    _asyncCleanupPending = TRUE;
    EndUIElement();
    // Hide and clear the exact Server-side candidate session now. Deferring
    // this until the presenter destructor lets an old cleanup message race a
    // newly started composition and clear its candidates.
    EndCandidateUiSession();
}

void CCandidateListUIPresenter::_NotifyUI()
{
    if (!_isShowMode)
    {
        // UILess: host draws via ITfUIElementSink — never raise an IME HWND.
        return;
    }
    if (_candidateUiSessionActive)
    {
        UpdateCandidateUiSession();
    }
    else
    {
        BeginCandidateUiSession();
    }
}

//+---------------------------------------------------------------------------
//
// _SetText
//
//----------------------------------------------------------------------------

void CCandidateListUIPresenter::_SetText(_In_ CMetasequoiaImeArray<CCandidateListItem> *pCandidateList,
                                         BOOL isAddFindKeyCode)
{
    if (!_isShowMode)
    {
        // Prefer the synchronous UiLessComposition pipe payload (already applied
        // via _ApplyUiLessCandidatePage). Fall back to shared memory if needed.
        // Never to pCandidateList: that is the local engine's placeholder, not the Server's candidates, and a host
        // draws it as one garbled entry.
        if (_candidateState.GetCount() == 0)
        {
            _LoadUiLessCandidatesFromSharedMemory();
        }
        _NotifyUiLessHost();
        return;
    }

    AddCandidateToCandidateListUI(pCandidateList, isAddFindKeyCode);

    SetPageIndexWithScrollInfo(pCandidateList);

    _NotifyUI();
}

void CCandidateListUIPresenter::AddCandidateToCandidateListUI(     //
    _In_ CMetasequoiaImeArray<CCandidateListItem> *pCandidateList, //
    BOOL isAddFindKeyCode                                          //
)
{
    for (UINT index = 0; index < pCandidateList->Count(); index++)
    {
        _candidateState.AddCandidate(pCandidateList->GetAt(index), isAddFindKeyCode);
    }
}

void CCandidateListUIPresenter::SetPageIndexWithScrollInfo(       //
    _In_ CMetasequoiaImeArray<CCandidateListItem> *pCandidateList //
)
{
    if ((pCandidateList == nullptr) || (_pIndexRange == nullptr))
    {
        return;
    }

    const UINT candCntInPage = _pIndexRange->Count();
    if (candCntInPage == 0)
    {
        return;
    }

    const UINT candidateCount = pCandidateList->Count();
    const UINT bufferSize = (candidateCount == 0) ? 0 : ((candidateCount - 1) / candCntInPage + 1);
    UINT *puPageIndex = new (std::nothrow) UINT[bufferSize];
    if (puPageIndex != nullptr)
    {
        for (UINT i = 0; i < bufferSize; i++)
        {
            puPageIndex[i] = i * candCntInPage;
        }

        _candidateState.SetPageIndex(puPageIndex, bufferSize);
        delete[] puPageIndex;
    }
    else if (bufferSize == 0)
    {
        _candidateState.SetPageIndex(nullptr, 0);
    }

    _candidateState.SetScrollInfo(candidateCount,
                                  candCntInPage); // nMax:range of max, nPage:number of items in page
}
//+---------------------------------------------------------------------------
//
// _ClearList
//
//----------------------------------------------------------------------------

void CCandidateListUIPresenter::_ClearList()
{
    _candidateState.Clear();
    // An emptied list must reload even when the Server's page text is unchanged.
    _lastUiLessCandidatePage.clear();
}

//+---------------------------------------------------------------------------
//
// _GetSelectedCandidateString
//
//----------------------------------------------------------------------------

DWORD_PTR CCandidateListUIPresenter::_GetSelectedCandidateString(
    _Outptr_result_maybenull_ const WCHAR **ppwchCandidateString)
{
    return _candidateState.GetSelectedCandidateString(ppwchCandidateString);
}

//+---------------------------------------------------------------------------
//
// _MoveSelection
//
//----------------------------------------------------------------------------

BOOL CCandidateListUIPresenter::_MoveSelection(_In_ int offSet)
{
    BOOL ret = _candidateState.MoveSelection(offSet);
    if (ret)
    {
        if (_isShowMode)
        {
            _NotifyUI();
        }
        else
        {
            _updatedFlags = TF_CLUIE_SELECTION;
            _UpdateUIElement();
        }
    }
    return ret;
}

//+---------------------------------------------------------------------------
//
// _SetSelection
//
//----------------------------------------------------------------------------

BOOL CCandidateListUIPresenter::_SetSelection(_In_ int selectedIndex)
{
    BOOL ret = _candidateState.SetSelection(selectedIndex);
    if (ret)
    {
        if (_isShowMode)
        {
            _NotifyUI();
        }
        else
        {
            _updatedFlags = TF_CLUIE_SELECTION | TF_CLUIE_CURRENTPAGE;
            _UpdateUIElement();
        }
    }
    return ret;
}

//+---------------------------------------------------------------------------
//
// _MovePage
//
//----------------------------------------------------------------------------

BOOL CCandidateListUIPresenter::_MovePage(_In_ int offSet)
{
    BOOL ret = _candidateState.MovePage(offSet);
    if (ret)
    {
        if (_isShowMode)
        {
            _NotifyUI();
        }
        else
        {
            _updatedFlags = TF_CLUIE_SELECTION | TF_CLUIE_CURRENTPAGE;
            _UpdateUIElement();
        }
    }
    return ret;
}

//+---------------------------------------------------------------------------
//
// _MoveWindowToTextExt
//
//----------------------------------------------------------------------------

void CCandidateListUIPresenter::_MoveWindowToTextExt()
{
    RECT rc;
    POINT anchor;

    if (FAILED(_GetTextExt(&rc, &anchor)))
    {
        return;
    }

    Global::Point[0] = anchor.x;
    Global::Point[1] = anchor.y;
}
//+---------------------------------------------------------------------------
//
// _LayoutChangeNotification
//
//----------------------------------------------------------------------------

VOID CCandidateListUIPresenter::_LayoutChangeNotification(_In_ RECT *lpRect)
{
    lpRect;
    if (_asyncCleanupPending || !_candidateUiSessionActive)
    {
        // In UWP, layout updates can still arrive after candidate UI teardown; ignore them so the window stays hidden.
        return;
    }
    MoveCandidateUiSession();
}

//+---------------------------------------------------------------------------
//
// _LayoutDestroyNotification
//
//----------------------------------------------------------------------------

VOID CCandidateListUIPresenter::_LayoutDestroyNotification()
{
    if (_asyncCleanupPending)
    {
        return;
    }

    // Some hosts transiently destroy and recreate their TSF context view while
    // the same composition is still active — Telegram always did, and every
    // Chromium-based host (Electron apps such as VS Code / Cursor, browsers)
    // does it too once the machine is busy enough for the renderer to fall
    // behind. Treating that as candidate-session teardown sends HideCandidate
    // between ordinary keystrokes, so Server clears the live composition and the
    // HWND visibly disappears/reappears, and the pending candidate can no longer
    // be committed. A live composition is the reliable signal that this is not a
    // real teardown, so gate on that instead of on a process-name allowlist:
    // real commit, cancel, focus loss, and presenter cleanup all end the
    // composition first and still terminate the session through those paths.
    if (_pTextService != nullptr && _pTextService->_IsComposing())
    {
        if (Global::TsfDiagnosticLogEnabled.load(std::memory_order_relaxed))
        {
            QueueTsfDiagnosticLog(L"[candidate-layout] ignored transient TF_LC_DESTROY while composing process=" +
                                  Global::current_process_name);
        }
        return;
    }

    EndUIElement();
    EndCandidateUiSession();
    _candidateState.Clear();
    _candidateWindowVisible = FALSE;
    _EndLayout();
}

//+---------------------------------------------------------------------------
//
// _CandidateChangeNotifiction
//
//----------------------------------------------------------------------------

HRESULT CCandidateListUIPresenter::_CandidateChangeNotification(_In_ enum CANDWND_ACTION action)
{
    if (_pTextService == nullptr)
    {
        return E_FAIL;
    }

    HRESULT hr = E_FAIL;

    TfClientId tfClientId = _pTextService->_GetClientId();
    ITfThreadMgr *pThreadMgr = nullptr;
    ITfDocumentMgr *pDocumentMgr = nullptr;
    ITfContext *pContext = nullptr;

    _KEYSTROKE_STATE KeyState;
    KeyState.Category = _Category;
    KeyState.Function = FUNCTION_FINALIZE_CANDIDATELIST;

    if (CAND_ITEM_SELECT != action)
    {
        goto Exit;
    }

    pThreadMgr = _pTextService->_GetThreadMgr();
    if (nullptr == pThreadMgr)
    {
        goto Exit;
    }

    hr = pThreadMgr->GetFocus(&pDocumentMgr);
    if (FAILED(hr))
    {
        goto Exit;
    }
    if (nullptr == pDocumentMgr)
    {
        // GetFocus reports S_OK with a null document manager when no document has focus.
        hr = E_FAIL;
        goto Exit;
    }

    hr = pDocumentMgr->GetTop(&pContext);
    if (FAILED(hr))
    {
        pDocumentMgr->Release();
        goto Exit;
    }
    if (nullptr == pContext)
    {
        // GetTop reports S_OK with a null context when the document stack is empty.
        pDocumentMgr->Release();
        hr = E_FAIL;
        goto Exit;
    }

    CKeyHandlerEditSession *pEditSession = new (std::nothrow) CKeyHandlerEditSession(
        _pTextService, pContext, 0, 0, KeyState, FANY_IME_NO_REQUEST_ID, {}, {},
        _pTextService->_CaptureFocusSessionToken(), 0, _pTextService->_CaptureCompositionEpoch());
    if (nullptr != pEditSession)
    {
        HRESULT hrSession = S_OK;
        hr = pContext->RequestEditSession(tfClientId, pEditSession, TF_ES_SYNC | TF_ES_READWRITE, &hrSession);
        if (hrSession == TF_E_SYNCHRONOUS || hrSession == TS_E_READONLY)
        {
            hr = pContext->RequestEditSession(tfClientId, pEditSession, TF_ES_ASYNC | TF_ES_READWRITE, &hrSession);
        }
        pEditSession->Release();
    }

    pContext->Release();
    pDocumentMgr->Release();

Exit:
    return hr;
}

//+---------------------------------------------------------------------------
//
// _CandWndCallback
//
//----------------------------------------------------------------------------

HRESULT CCandidateListUIPresenter::_UpdateUIElement()
{
    HRESULT hr = S_OK;

    ITfThreadMgr *pThreadMgr = _pTextService->_GetThreadMgr();
    if (nullptr == pThreadMgr)
    {
        return S_OK;
    }

    ITfUIElementMgr *pUIElementMgr = nullptr;

    hr = pThreadMgr->QueryInterface(IID_ITfUIElementMgr, (void **)&pUIElementMgr);
    if (hr == S_OK)
    {
        pUIElementMgr->UpdateUIElement(_uiElementId);
        pUIElementMgr->Release();
    }

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// OnSetThreadFocus
//
//----------------------------------------------------------------------------

HRESULT CCandidateListUIPresenter::OnSetThreadFocus()
{
    if (_isShowMode)
    {
        Show(TRUE);
    }
    return S_OK;
}

//+---------------------------------------------------------------------------
//
// OnKillThreadFocus
//
//----------------------------------------------------------------------------

HRESULT CCandidateListUIPresenter::OnKillThreadFocus()
{
    if (_isShowMode)
    {
        Show(FALSE);
    }
    return S_OK;
}

void CCandidateListUIPresenter::AdviseUIChangedByArrowKey(_In_ KEYSTROKE_FUNCTION arrowKey)
{
    switch (arrowKey)
    {
    case FUNCTION_MOVE_UP: {
        _MoveSelection(MOVEUP_ONE);
        break;
    }
    case FUNCTION_MOVE_DOWN: {
        _MoveSelection(MOVEDOWN_ONE);
        break;
    }
    case FUNCTION_MOVE_PAGE_UP: {
        // Page prev
        _MovePage(MOVEUP_ONE);
        break;
    }
    case FUNCTION_MOVE_PAGE_DOWN: {
        // Page next
        _MovePage(MOVEDOWN_ONE);
        break;
    }
    case FUNCTION_MOVE_PAGE_TOP: {
        _SetSelection(MOVETO_TOP);
        break;
    }
    case FUNCTION_MOVE_PAGE_BOTTOM: {
        _SetSelection(MOVETO_BOTTOM);
        break;
    }
    default:
        break;
    }
}

HRESULT CCandidateListUIPresenter::BeginUIElement()
{
    HRESULT hr = S_OK;

    ITfThreadMgr *pThreadMgr = _pTextService->_GetThreadMgr();
    if (nullptr == pThreadMgr)
    {
        hr = E_FAIL;
        goto Exit;
    }

    ITfUIElementMgr *pUIElementMgr = nullptr;
    hr = pThreadMgr->QueryInterface(IID_ITfUIElementMgr, (void **)&pUIElementMgr);
    HRESULT beginHr = E_NOINTERFACE;
    if (hr == S_OK)
    {
        beginHr = pUIElementMgr->BeginUIElement(this, &_isShowMode, &_uiElementId);
        pUIElementMgr->Release();
    }
    const BOOL hostShow = _isShowMode;

    // The first key of this composition was already sent to the Server before
    // this callback could report who draws the candidate UI. Remember whether
    // the session was already known to be UI-less, so the caller can fetch the
    // page that the skipped key never built.
    const bool wasUiLess = Global::IsUiLessMode();

    // Hosts that activate with TF_TMF_UIELEMENTENABLEDONLY (typical for games)
    // must never get an IME-owned candidate HWND, even if BeginUIElement left
    // pbShow TRUE. A host that answers pbShow=FALSE also owns its rendering,
    // whatever the activation flags said: that answer is per composition and
    // is the one that describes the text the user is typing now.
    const bool imeDrawsElement = CandidateUiLessPolicy::ImeDrawsElement(hostShow != FALSE, Global::IgnoreHostUiLess,
                                                                        _pTextService->_IsUiLessMode() != FALSE);
    _isShowMode = imeDrawsElement ? TRUE : FALSE;
    Global::CandidateUiLessMode = (imeDrawsElement == false);
    _requestUiLessPageOnStart =
        CandidateUiLessPolicy::ShouldRequestPageAfterBegin(wasUiLess, imeDrawsElement) ? TRUE : FALSE;
    QueueTsfHostWindowDiagnostic(
        L"begin-ui-element",
        fmt::format(L"hr={:#x} host_pbShow={} element_id={} activate_flags={:#x} uielement_enabled_only={} "
                    L"uiless_ignored={} final_show={} host_uiless={}",
                    static_cast<unsigned>(beginHr), hostShow, _uiElementId, _pTextService->_dwActivateFlags,
                    _pTextService->_IsUiLessMode(), Global::IgnoreHostUiLess, _isShowMode, Global::HostUiLessMode));

Exit:
    return hr;
}

HRESULT CCandidateListUIPresenter::EndUIElement()
{
    HRESULT hr = S_OK;

    ITfThreadMgr *pThreadMgr = _pTextService->_GetThreadMgr();
    if ((nullptr == pThreadMgr) || (-1 == _uiElementId))
    {
        hr = E_FAIL;
        goto Exit;
    }

    ITfUIElementMgr *pUIElementMgr = nullptr;
    hr = pThreadMgr->QueryInterface(IID_ITfUIElementMgr, (void **)&pUIElementMgr);
    if (hr == S_OK)
    {
        pUIElementMgr->EndUIElement(_uiElementId);
        pUIElementMgr->Release();
        _uiElementId = static_cast<DWORD>(-1);
    }

    // Cleared here on purpose: the next composition's first key is sent before
    // its BeginUIElement can report who draws the candidates, so the key must
    // not inherit the previous composition's answer. BeginUIElement re-arms it
    // and _StartCandidateList requests the page the key could not build.
    Global::CandidateUiLessMode = false;
    // The next candidate session may talk to a restarted Server, whose generations start over.
    _lastUiLessGeneration = 0;
    _serverUiLessPageSeen = false;
    QueueTsfHostWindowDiagnostic(L"end-ui-element", fmt::format(L"hr={:#x}", static_cast<unsigned>(hr)));

Exit:
    return hr;
}

void CCandidateListUIPresenter::WriteCandidateUiPayload(_In_ UINT writeFlag)
{
    CStringRange keyStringBuffer = _pTextService->GetCompositionProcessorEngine()->GetKeystrokeBuffer();
    std::wstring pinyinString(keyStringBuffer.Get(), keyStringBuffer.GetLength());
    Global::PinyinLength = static_cast<int>(pinyinString.length());

    WriteDataToSharedMemory(   //
        Global::Keycode,       //
        Global::wch,           //
        Global::ModifiersDown, //
        Global::Point,         //
        Global::PinyinLength,  //
        pinyinString,          //
        writeFlag              //
    );
}

void CCandidateListUIPresenter::BeginCandidateUiSession()
{
    if (!_isShowMode)
    {
        return;
    }
    WriteCandidateUiPayload(0b111111);
    _RecordSentCaretPoint(SendShowCandidateWndEventToUIProcess() == 0);
    _candidateUiSessionActive = TRUE;
}

void CCandidateListUIPresenter::UpdateCandidateUiSession()
{
    if (!_isShowMode)
    {
        return;
    }
    WriteCandidateUiPayload(0b111111);
    _RecordSentCaretPoint(SendShowCandidateWndEventToUIProcess() == 0);
}

void CCandidateListUIPresenter::MoveCandidateUiSession()
{
    if (_asyncCleanupPending || !_candidateUiSessionActive || !_isShowMode)
    {
        // UILess hosts draw candidates themselves; never chase an IME HWND.
        return;
    }
    if (_hasSentCaretPoint && _sentCaretPoint[0] == Global::Point[0] && _sentCaretPoint[1] == Global::Point[1])
    {
        // Server already holds this caret; a Move would only be coalesced there.
        return;
    }
    WriteCandidateUiPayload(0b001000);
    _RecordSentCaretPoint(SendMoveCandidateWndEventToUIProcess() == 0);
}

void CCandidateListUIPresenter::_RecordSentCaretPoint(bool sent)
{
    // A frame that did not reach Server must not suppress the next attempt.
    _hasSentCaretPoint = sent;
    _sentCaretPoint[0] = Global::Point[0];
    _sentCaretPoint[1] = Global::Point[1];
}

void CCandidateListUIPresenter::_ReplaceCandidateListFromPage(_In_ const std::wstring &page)
{
    _candidateState.Clear();
    _lastUiLessCandidatePage = page;

    size_t start = 0;
    while (start <= page.size())
    {
        const size_t comma = page.find(L',', start);
        const size_t end = (comma == std::wstring::npos) ? page.size() : comma;
        const std::wstring item = page.substr(start, end - start);
        if (!item.empty())
        {
            CCandidateListItem candidate;
            candidate._ItemString.Set(item.c_str(), item.size());
            _candidateState.AddCandidate(&candidate, FALSE);
        }
        if (comma == std::wstring::npos)
        {
            break;
        }
        start = comma + 1;
    }

    const UINT count = _candidateState.GetCount();
    if (count == 0)
    {
        return;
    }

    CMetasequoiaImeArray<CCandidateListItem> pageIndexSource;
    for (UINT i = 0; i < count; ++i)
    {
        pageIndexSource.Append();
    }
    SetPageIndexWithScrollInfo(&pageIndexSource);
    // A different page means the Server rebuilt it, and every rebuild highlights the first item. Keeping the old
    // index would show the host one highlight while Space commits another.
    _candidateState.SetSelectionSilently(0);
}

void CCandidateListUIPresenter::_ApplyUiLessCandidatePage(_In_ const std::wstring &page, int selectedIndex)
{
    _ReplaceCandidateListFromPage(page);
    if (_candidateState.GetCount() != 0)
    {
        const int clamped = (std::max)(0, (std::min)(selectedIndex, static_cast<int>(_candidateState.GetCount()) - 1));
        _candidateState.SetSelectionSilently(clamped);
    }
}

bool CCandidateListUIPresenter::_ConsumeUiLessCompositionReply(uint64_t requestId)
{
    if (requestId == FANY_IME_NO_REQUEST_ID)
    {
        return false;
    }
    struct FanyImeNamedpipeDataToTsf *receivedData =
        TryReadDataFromServerPipeWithTimeout(requestId, /*abortTransportOnTimeout=*/false);
    if (receivedData == nullptr || receivedData->msg_type != Global::DataFromServerMsgType::UiLessComposition)
    {
        return false;
    }

    if (_ApplyUiLessPayload(FanyImeUiLessPage::Parse(receivedData->candidate_string)))
    {
        _NotifyUiLessHost();
    }
    return true;
}

bool CCandidateListUIPresenter::_ApplyUiLessPayload(_In_ const FanyImeUiLessPage::Payload &payload)
{
    if (!FanyImeUiLessPage::IsCurrent(payload.generation, _lastUiLessGeneration))
    {
        return false;
    }
    if (payload.generation != 0)
    {
        _lastUiLessGeneration = payload.generation;
    }
    _serverUiLessPageSeen = _serverUiLessPageSeen || payload.hasPage;
    _ApplyUiLessCandidatePage(payload.page, payload.selection);
    return true;
}

void CCandidateListUIPresenter::_NotifyUiLessHost()
{
    _updatedFlags = TF_CLUIE_DOCUMENTMGR | TF_CLUIE_COUNT | TF_CLUIE_SELECTION | TF_CLUIE_STRING | TF_CLUIE_PAGEINDEX |
                    TF_CLUIE_CURRENTPAGE;
    _UpdateUIElement();
}

void CCandidateListUIPresenter::_RequestUiLessCandidatePage()
{
    CCompositionProcessorEngine *pEngine = _pTextService ? _pTextService->GetCompositionProcessorEngine() : nullptr;
    if (!_isShowMode && pEngine && pEngine->GetVirtualKeyLength() > 0)
    {
        WriteCandidateUiPayload(0b111111);
        SendShowCandidateWndEventToUIProcess();
    }
}

void CCandidateListUIPresenter::_LoadUiLessCandidatesFromSharedMemory()
{
    std::wstring page;
    if (!_serverUiLessPageSeen || !TryReadCandidatePageFromSharedMemory(&page) || page == _lastUiLessCandidatePage)
    {
        return;
    }
    _ReplaceCandidateListFromPage(page);
}

void CCandidateListUIPresenter::_RequestCancelComposition()
{
    if (_pTextService == nullptr)
    {
        return;
    }

    TfClientId tfClientId = _pTextService->_GetClientId();
    ITfThreadMgr *pThreadMgr = _pTextService->_GetThreadMgr();
    ITfDocumentMgr *pDocumentMgr = nullptr;
    ITfContext *pContext = nullptr;

    _KEYSTROKE_STATE KeyState;
    KeyState.Category = CATEGORY_COMPOSING;
    KeyState.Function = FUNCTION_CANCEL;

    if (nullptr == pThreadMgr)
    {
        return;
    }

    if (FAILED(pThreadMgr->GetFocus(&pDocumentMgr)) || pDocumentMgr == nullptr)
    {
        return;
    }

    if (FAILED(pDocumentMgr->GetTop(&pContext)) || pContext == nullptr)
    {
        pDocumentMgr->Release();
        return;
    }

    CKeyHandlerEditSession *pEditSession = new (std::nothrow) CKeyHandlerEditSession(
        _pTextService, pContext, 0, 0, KeyState, FANY_IME_NO_REQUEST_ID, {}, {},
        _pTextService->_CaptureFocusSessionToken(), 0, _pTextService->_CaptureCompositionEpoch());
    if (nullptr != pEditSession)
    {
        HRESULT hrSession = S_OK;
        HRESULT hr = pContext->RequestEditSession(tfClientId, pEditSession, TF_ES_SYNC | TF_ES_READWRITE, &hrSession);
        if (hrSession == TF_E_SYNCHRONOUS || hrSession == TS_E_READONLY)
        {
            hr = pContext->RequestEditSession(tfClientId, pEditSession, TF_ES_ASYNC | TF_ES_READWRITE, &hrSession);
        }
        UNREFERENCED_PARAMETER(hr);
        pEditSession->Release();
    }

    pContext->Release();
    pDocumentMgr->Release();
}

void CCandidateListUIPresenter::EndCandidateUiSession()
{
    if (!_candidateUiSessionActive)
    {
        return;
    }

    SendHideCandidateWndEventToUIProcess();
    _candidateUiSessionActive = FALSE;
    _hasSentCaretPoint = false;
}
