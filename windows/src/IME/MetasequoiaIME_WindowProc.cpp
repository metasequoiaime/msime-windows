// The hidden message window: CMetasequoiaIME_WindowProc and its handlers, plus the theme registry
// watcher and language-bar icon refresh that post to it.

#include "Private.h"
#include "Globals.h"
#include "MetasequoiaIME.h"
#include "CandidateListUIPresenter.h"
#include "CompositionProcessorEngine.h"
#include "Compartment.h"
#include "LanguageBar.h"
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
#include "../IPC/FocusRecovery.h"
#include "../../../engine/contracts/voice_insert_receipt.h"
#include "../../../engine/contracts/temporary_japanese_input.h"
#include "../../../engine/contracts/zhuyin_key_policy.h"
#include "CommonUtils.h"
#include "Global/FanyDefines.h"
#include "Utils/FanyUtils.h"
#include "Config/HostSettings.h"
#include "../Utils/PerfTimer.h"
#include "MetasequoiaIMEInternal.h"
#include "KeyEventSinkInternal.h"

using namespace metasequoia_ime_detail;

namespace
{
constexpr UINT REFRESH_LANG_BAR_THEME_DELAY_MS = 150;
constexpr UINT CONNECT_NAMEDPIPE_MAX_RETRY_INTERVAL_MS = 2000;
constexpr FanyImeFocusRecovery::RetryDelays kReconnectRetryDelays{CONNECT_NAMEDPIPE_RETRY_INTERVAL_MS,
                                                                  CONNECT_NAMEDPIPE_MAX_RETRY_INTERVAL_MS};

void SendCurrentImeStatusSnapshot(CMetasequoiaIME *pIME, bool assertsFocusOwnership = false)
{
    if (!Global::g_connected || !pIME || !pIME->GetCompositionProcessorEngine() || !pIME->_GetThreadMgr())
    {
        // Distinct from the drop inside the pipe layer: the compartments are
        // never even read here, so no value was available to resend later.
        return;
    }

    if (assertsFocusOwnership)
    {
        // The claim makes the Server re-route to this client, so it must be
        // backed by the one authority that cannot be held by two threads at
        // once. Document focus alone is not enough: an app may call SetFocus
        // on a background thread manager.
        BOOL hasThreadFocus = FALSE;
        if (FAILED(pIME->_GetThreadMgr()->IsThreadFocus(&hasThreadFocus)) || !hasThreadFocus)
        {
            return;
        }
    }

    CCompositionProcessorEngine *engine = pIME->GetCompositionProcessorEngine();
    SendIMEStatusSnapshotToUIProcessViaNamedPipe(
        engine->GetIMEMode(pIME->_GetThreadMgr(), pIME->_GetClientId()),
        engine->GetDoubleSingleByteMode(pIME->_GetThreadMgr(), pIME->_GetClientId()),
        engine->GetPunctuationMode(pIME->_GetThreadMgr(), pIME->_GetClientId()), assertsFocusOwnership);
}

// Applies a Server-pushed "commit this text, then keep the letters the user typed past it"
// delivery (CommitCandidateAndContinue). The Server decides when to send it; this session owns
// the edit-session and focus/epoch validation, delegating the actual composition surgery to
// CMetasequoiaIME::_HandleCommitCandidateAndContinue.
class CCommitCandidateAndContinueEditSession : public CEditSessionBase
{
  public:
    CCommitCandidateAndContinueEditSession(CMetasequoiaIME *pTextService, ITfContext *pContext, std::wstring payload,
                                           uint64_t focusToken, uint64_t compositionEpoch)
        : CEditSessionBase(pTextService, pContext), _payload(std::move(payload)), _focusToken(focusToken),
          _compositionEpoch(compositionEpoch)
    {
    }

    STDMETHODIMP DoEditSession(TfEditCookie ec) override
    {
        const auto sessionScope = _pTextService->_EnterEditSession();
        // Focus or composition may have moved between the posted message and this grant; the
        // delivery belongs to whichever session scheduled it and must not land in the next one.
        if (!_pTextService->_IsFocusSessionCurrent(_focusToken, _pContext) ||
            !_pTextService->_IsCompositionEpochCurrent(_compositionEpoch))
        {
            return S_FALSE;
        }
        return _pTextService->_HandleCommitCandidateAndContinue(ec, _pContext, _payload);
    }

  private:
    std::wstring _payload;
    uint64_t _focusToken;
    uint64_t _compositionEpoch;
};

} // namespace

//+---------------------------------------------------------------------------
//
// Theme registry watcher / language bar icon refresh
//
//----------------------------------------------------------------------------

void CMetasequoiaIME::_RefreshLanguageBarThemeIcons()
{
    InvalidateTaskbarThemeCache();
    CCompositionProcessorEngine *pEngine = GetCompositionProcessorEngine();
    if (pEngine)
    {
        pEngine->RefreshLanguageBarIcons();
    }
}

void CMetasequoiaIME::_RequestLanguageBarCapsIconRefresh()
{
    if (_msgWndHandle && IsWindow(_msgWndHandle))
    {
        PostMessage(_msgWndHandle, WM_RefreshLanguageBarTheme, 1, 0);
    }
}

void CMetasequoiaIME::_StartThemeRegistryWatcher()
{
    if (_pThemeWatcherThread)
    {
        return;
    }

    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegKeyPersonalizeTheme, 0, KEY_NOTIFY, &_themeRegKey) != ERROR_SUCCESS)
    {
        return;
    }

    _themeRegEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!_themeRegEvent)
    {
        RegCloseKey(_themeRegKey);
        _themeRegKey = nullptr;
        return;
    }

    if (RegNotifyChangeKeyValue(_themeRegKey, FALSE, REG_NOTIFY_CHANGE_LAST_SET, _themeRegEvent, TRUE) != ERROR_SUCCESS)
    {
        CloseHandle(_themeRegEvent);
        _themeRegEvent = nullptr;
        RegCloseKey(_themeRegKey);
        _themeRegKey = nullptr;
        return;
    }

    // Accent color changes do not touch Personalize: the taskbar palette step
    // lives in AccentColorMenu under Explorer\Accent, with DWM\AccentColor as
    // the fallback IsTaskbarDark reads. Both keys are watched. Optional:
    // failure here leaves the theme-only watch running, same coverage as
    // before.
    auto startOptionalKeyWatch = [](LPCWSTR subKey, HKEY *keyOut, HANDLE *eventOut) {
        if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_NOTIFY, keyOut) != ERROR_SUCCESS)
        {
            return;
        }
        *eventOut = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!*eventOut ||
            RegNotifyChangeKeyValue(*keyOut, FALSE, REG_NOTIFY_CHANGE_LAST_SET, *eventOut, TRUE) != ERROR_SUCCESS)
        {
            if (*eventOut)
            {
                CloseHandle(*eventOut);
                *eventOut = nullptr;
            }
            RegCloseKey(*keyOut);
            *keyOut = nullptr;
        }
    };
    startOptionalKeyWatch(kRegKeyDwm, &_dwmRegKey, &_dwmRegEvent);
    startOptionalKeyWatch(kRegKeyExplorerAccent, &_accentRegKey, &_accentRegEvent);

    _stopThemeWatcher.store(false);
    _pThemeWatcherThread = new (std::nothrow) std::thread([this]() {
        while (!_stopThemeWatcher.load(std::memory_order_acquire))
        {
            HANDLE events[3] = {_themeRegEvent, nullptr, nullptr};
            HKEY keys[3] = {_themeRegKey, nullptr, nullptr};
            DWORD count = 1;
            if (_dwmRegEvent)
            {
                events[count] = _dwmRegEvent;
                keys[count] = _dwmRegKey;
                ++count;
            }
            if (_accentRegEvent)
            {
                events[count] = _accentRegEvent;
                keys[count] = _accentRegKey;
                ++count;
            }
            const DWORD wait = WaitForMultipleObjects(count, events, FALSE, INFINITE);
            if (_stopThemeWatcher.load(std::memory_order_acquire))
            {
                break;
            }
            if (wait == WAIT_FAILED || wait >= WAIT_OBJECT_0 + count)
            {
                continue;
            }

            const DWORD fired = wait - WAIT_OBJECT_0;
            ResetEvent(events[fired]);
            RegNotifyChangeKeyValue(keys[fired], FALSE, REG_NOTIFY_CHANGE_LAST_SET, events[fired], TRUE);

            const HWND ownerWindow = _msgWndHandle;
            if (ownerWindow && IsWindow(ownerWindow))
            {
                PostMessage(ownerWindow, WM_RefreshLanguageBarTheme, 0, 0);
            }
        }
    });

    if (!_pThemeWatcherThread)
    {
        if (_dwmRegEvent)
        {
            CloseHandle(_dwmRegEvent);
            _dwmRegEvent = nullptr;
        }
        if (_dwmRegKey)
        {
            RegCloseKey(_dwmRegKey);
            _dwmRegKey = nullptr;
        }
        if (_accentRegEvent)
        {
            CloseHandle(_accentRegEvent);
            _accentRegEvent = nullptr;
        }
        if (_accentRegKey)
        {
            RegCloseKey(_accentRegKey);
            _accentRegKey = nullptr;
        }
        CloseHandle(_themeRegEvent);
        _themeRegEvent = nullptr;
        RegCloseKey(_themeRegKey);
        _themeRegKey = nullptr;
    }
}

void CMetasequoiaIME::_StopThemeRegistryWatcher()
{
    _stopThemeWatcher.store(true, std::memory_order_release);
    if (_themeRegEvent)
    {
        SetEvent(_themeRegEvent);
    }
    if (_dwmRegEvent)
    {
        SetEvent(_dwmRegEvent);
    }
    if (_accentRegEvent)
    {
        SetEvent(_accentRegEvent);
    }

    if (_pThemeWatcherThread)
    {
        if (_pThemeWatcherThread->joinable())
        {
            _pThemeWatcherThread->join();
        }
        delete _pThemeWatcherThread;
        _pThemeWatcherThread = nullptr;
    }

    if (_dwmRegEvent)
    {
        CloseHandle(_dwmRegEvent);
        _dwmRegEvent = nullptr;
    }

    if (_dwmRegKey)
    {
        RegCloseKey(_dwmRegKey);
        _dwmRegKey = nullptr;
    }

    if (_accentRegEvent)
    {
        CloseHandle(_accentRegEvent);
        _accentRegEvent = nullptr;
    }

    if (_accentRegKey)
    {
        RegCloseKey(_accentRegKey);
        _accentRegKey = nullptr;
    }

    if (_themeRegEvent)
    {
        CloseHandle(_themeRegEvent);
        _themeRegEvent = nullptr;
    }

    if (_themeRegKey)
    {
        RegCloseKey(_themeRegKey);
        _themeRegKey = nullptr;
    }

    _stopThemeWatcher.store(false, std::memory_order_release);
}

struct CMetasequoiaIME::FocusRecoveryHost
{
    CMetasequoiaIME &ime;
    HWND window;

    bool IsConnected()
    {
        return Global::g_connected;
    }
    void MarkConnected()
    {
        Global::g_connected = true;
    }
    bool IsThreadFocused()
    {
        return IsNamedpipeThreadFocused();
    }
    bool IsFocusStateOwner()
    {
        return IsNamedpipeFocusStateOwner(&ime);
    }
    bool HasFocusedDocument()
    {
        ITfDocumentMgr *document = nullptr;
        const bool focused = SUCCEEDED(ime._GetThreadMgr()->GetFocus(&document)) && document;
        if (focused)
            document->Release();
        return focused;
    }
    bool WasFocusLostToTextInputHost()
    {
        return ime._focusLostToWindowsTextInputHost;
    }
    void ForgetTextInputHostFocusLoss()
    {
        ime._focusLostToWindowsTextInputHost = false;
    }
    void RequireFocusActivation()
    {
        RequireNamedpipeFocusActivation();
        ime._EndCompositionBeforeSessionRestart();
    }
    bool ActivateFocusSession()
    {
        return EnsureNamedpipeFocusSessionActivated();
    }
    bool IsLocalSessionResetPending()
    {
        return ime._focus.IsLocalResetPending();
    }
    UINT LocalSessionResetToken()
    {
        return ime._focus.LocalResetToken();
    }
    void RequestLocalSessionReset(UINT resetToken)
    {
        ime._RequestLocalSessionReset(nullptr, resetToken);
    }
    uint32_t RetryDelayMs()
    {
        return ime._ipcReconnectDelayMs;
    }
    void SetRetryDelayMs(uint32_t delayMs)
    {
        ime._ipcReconnectDelayMs = delayMs;
    }
    void ArmRetryTimer()
    {
        SetTimer(window, TIMER_CONNECT_ALL_NAMEDPIPE, ime._ipcReconnectDelayMs, nullptr);
    }
    void StopRetryTimer()
    {
        KillTimer(window, TIMER_CONNECT_ALL_NAMEDPIPE);
    }
    void ForgetFailures()
    {
        ime._ipcConsecutiveFailures = 0;
    }
    void LeaveServerUnavailableFallback()
    {
        ime._TryLeaveServerUnavailableFallback();
    }
    void DrainDeferredKeys()
    {
        ime._ScheduleDeferredKeyDownDrain();
    }
    void SendStatusSnapshot()
    {
        SendCurrentImeStatusSnapshot(&ime);
    }
    void PostReconnect()
    {
        PostMessage(window, WM_IpcReconnect, 0, 0);
    }
    void ClearSmartPunctuationAction()
    {
        ime._ClearSmartPunctuationAction();
    }
    void RefreshLanguageBarThemeIcons()
    {
        ime._RefreshLanguageBarThemeIcons();
    }
};

//+---------------------------------------------------------------------------
//
// CMetasequoiaIME_WindowProc
//
//----------------------------------------------------------------------------
LRESULT CALLBACK CMetasequoiaIME_WindowProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    CMetasequoiaIME *pIME = (CMetasequoiaIME *)GetWindowLongPtr(hWnd, GWLP_USERDATA);
    if (!pIME)
    {
        return DefWindowProc(hWnd, message, wParam, lParam);
    }

    switch (message)
    {
    case WM_BareShiftRelease:
        pIME->_HandleHookedBareShiftRelease(static_cast<UINT>(wParam), lParam != 0);
        return 0;

    case WM_CheckGlobalCompartment: {
        CMetasequoiaIME::WorkerCompartmentSwitch request;
        if (!pIME->_TakeWorkerCompartmentSwitch(static_cast<UINT>(wParam), request))
        {
            break;
        }
        if (!pIME->_IsFocusSessionCurrent(request.focusToken))
        {
            // The Server already moved the toolbar to the value it asked for,
            // so a rejection here leaves the two indicators disagreeing.
            break;
        }

        if (request.messageType == Global::DataToTsfWorkerThreadMsgType::SwitchToEnglish)
        {
            if (pIME->_IsComposing() || pIME->_pCandidateListUIPresenter != nullptr)
            {
                ITfDocumentMgr *documentMgr = nullptr;
                ITfContext *context = nullptr;
                if (SUCCEEDED(pIME->_GetThreadMgr()->GetFocus(&documentMgr)) && documentMgr)
                {
                    if (SUCCEEDED(documentMgr->GetTop(&context)) && context)
                    {
                        _KEYSTROKE_STATE keyState = {};
                        keyState.Category = CATEGORY_COMPOSING;
                        keyState.Function = FUNCTION_TOGGLE_IME_MODE;
                        if (FAILED(pIME->_InvokeKeyHandler(context, 0, L'\0', 0, keyState, FANY_IME_NO_REQUEST_ID, {},
                                                           0, request.compositionEpoch, request.focusToken)))
                        {
                            // The host refused the commit; the pipes are fine.
                            pIME->_ResetSessionAfterFailure(DeferredKeyFailureKind::Resync);
                        }
                        context->Release();
                    }
                    documentMgr->Release();
                }
            }
            pIME->GetCompositionProcessorEngine()->SetIMEMode(pIME->_GetThreadMgr(), pIME->_GetClientId(), FALSE);
        }
        else if (request.messageType == Global::DataToTsfWorkerThreadMsgType::SwitchToChinese)
        {
            pIME->GetCompositionProcessorEngine()->SetIMEMode(pIME->_GetThreadMgr(), pIME->_GetClientId(), TRUE);
        }
        else if (request.messageType == Global::DataToTsfWorkerThreadMsgType::SwitchToPuncEn ||
                 request.messageType == Global::DataToTsfWorkerThreadMsgType::SwitchToPuncCn)
        {
            const BOOL chinese = request.messageType == Global::DataToTsfWorkerThreadMsgType::SwitchToPuncCn;
            pIME->GetCompositionProcessorEngine()->SetPunctuationMode(pIME->_GetThreadMgr(), pIME->_GetClientId(),
                                                                      chinese);
            pIME->GetCompositionProcessorEngine()->RememberManualPunctuation(pIME->_GetThreadMgr(),
                                                                             pIME->_GetClientId(), chinese);
        }
        else if (request.messageType == Global::DataToTsfWorkerThreadMsgType::SwitchToFullwidth)
        {
            pIME->GetCompositionProcessorEngine()->SetDoubleSingleByteMode(pIME->_GetThreadMgr(), pIME->_GetClientId(),
                                                                           TRUE);
        }
        else if (request.messageType == Global::DataToTsfWorkerThreadMsgType::SwitchToHalfwidth)
        {
            pIME->GetCompositionProcessorEngine()->SetDoubleSingleByteMode(pIME->_GetThreadMgr(), pIME->_GetClientId(),
                                                                           FALSE);
        }
        // Read all three compartments after applying the exact worker command.
        // Sending a complete ordered snapshot prevents two queued status WMs
        // from each observing/overwriting a different partial state.
        SendCurrentImeStatusSnapshot(pIME);
        break;
    }
    case WM_ConnectNamedpipe: {
        if (Global::g_connected)
        {
            PostMessage(hWnd, WM_IpcReconnect, 0, 0);
        }
        break;
    }
    case WM_DisconnectNamedpipe: {
        if (Global::g_connected)
        {
            // A newer OnSetThreadFocus already superseded this queued kill.
            // Never let a stale focus-loss message deactivate the recovered
            // client (the Win+. round-trip can produce exactly this ordering).
            break;
        }
        KillTimer(hWnd, TIMER_CONNECT_ALL_NAMEDPIPE);
        KillTimer(hWnd, TIMER_CONNECT_TO_TSF_NAMEDPIPE);
        FlushNamedpipeFocusSessionReset();
        pIME->_ipcReconnectDelayMs = CONNECT_NAMEDPIPE_RETRY_INTERVAL_MS;
        pIME->_ipcConsecutiveFailures = 0;
        break;
    }
    case WM_ConnectToTsfNamedpipe: {
        SetTimer(hWnd, TIMER_CONNECT_TO_TSF_NAMEDPIPE, CONNECT_NAMEDPIPE_RETRY_INTERVAL_MS, nullptr);
        break;
    }
    case WM_IpcWorkerDisconnected: {
        // The worker posts this only after its OVERLAPPED read has completed,
        // so it is now safe for the UI thread to close and recreate all pipes.
        const HANDLE disconnectedPipe = reinterpret_cast<HANDLE>(wParam);
        const UINT disconnectedGeneration = static_cast<UINT>(lParam);
        if (!disconnectedPipe || disconnectedGeneration == 0 ||
            disconnectedGeneration != pIME->_workerPipeGeneration.load(std::memory_order_acquire) ||
            disconnectedPipe != GetToTsfWorkerThreadNamedpipe() ||
            pIME->_hToTsfWorkerThreadPipe.load(std::memory_order_acquire) != nullptr)
        {
            // A delayed notification from an older registration must not tear
            // down handles opened by a newer reconnect attempt.
            break;
        }
        pIME->_focus.ForgetAcknowledgement();
        // The Server side of this composition is gone. End the local one (typed text stays)
        // and swallow the keys queued against it; the user starts from empty.
        pIME->_ResetSessionAfterFailure(DeferredKeyFailureKind::Transport);
        CloseNamedpipe();
        if (Global::g_connected)
        {
            pIME->_ipcReconnectDelayMs = CONNECT_NAMEDPIPE_RETRY_INTERVAL_MS;
            SetTimer(hWnd, TIMER_CONNECT_ALL_NAMEDPIPE, pIME->_ipcReconnectDelayMs, nullptr);
        }
        break;
    }
    case WM_IpcSessionDirty: {
        const UINT resetToken = static_cast<UINT>(wParam);
        if (resetToken == 0)
        {
            // Worker-thread callbacks cannot access the UI thread's TLS IPC
            // binding.  Let the owner thread allocate and post an exact reset
            // token here.
            pIME->_ResetSessionAfterFailure(lParam == IPC_SESSION_DIRTY_RESYNC ? DeferredKeyFailureKind::Resync
                                                                               : DeferredKeyFailureKind::Transport);
        }
        else
        {
            pIME->_RequestLocalSessionReset(nullptr, resetToken);
        }
        break;
    }
    case WM_IpcReconnect: {
        CMetasequoiaIME::FocusRecoveryHost host{*pIME, hWnd};
        FanyImeFocusRecovery::HandleReconnectMessage(host, kReconnectRetryDelays);
        break;
    }
    case WM_TIMER: {
        if (wParam == TIMER_COMMIT_REPLY_POLL)
        {
            // A committing key could not settle its reply in the last slice, so
            // the poll re-armed here. WM_TIMER is lower priority than WM_PAINT,
            // which is exactly the point: the host repaints while this key
            // waits, instead of after it.
            pIME->_commitReplyPoller.Dispatch();
            break;
        }
        if (wParam == TIMER_DEFERRED_FOCUS_LOSS)
        {
            KillTimer(hWnd, TIMER_DEFERRED_FOCUS_LOSS);
            pIME->_focusLossDeferPending = false;
            if (Global::g_connected)
            {
                // The document focus did not return within the deferral
                // window, so this is a real focus loss (app switch), not a
                // transient in-app route change (Excel cell-edit entry).
                MarkNamedpipeFocusLost();
                Global::g_connected = false;
                PostMessage(hWnd, WM_DisconnectNamedpipe, 0, 0);
            }
            break;
        }
        if (wParam == TIMER_FOCUS_CARET_STATE)
        {
            KillTimer(hWnd, TIMER_FOCUS_CARET_STATE);
            pIME->_AnnounceFocusedInputMode();
            break;
        }
        if (wParam == TIMER_FOCUS_STATUS_RESEND)
        {
            KillTimer(hWnd, TIMER_FOCUS_STATUS_RESEND);
            SendCurrentImeStatusSnapshot(pIME, true);
            break;
        }
        if (wParam == TIMER_PAIRED_PUNCTUATION_CARET)
        {
            // _RunPairedPunctuationCaretMove kills this timer itself once the
            // modifier chord is released, the deadline passes, or focus moves.
            pIME->_RunPairedPunctuationCaretMove();
            break;
        }
        if (wParam == TIMER_CONNECT_ALL_NAMEDPIPE)
        {
            CMetasequoiaIME::FocusRecoveryHost host{*pIME, hWnd};
            FanyImeFocusRecovery::HandleRetryTimer(host, kReconnectRetryDelays);
            break;
        }

        if (wParam == TIMER_CONNECT_TO_TSF_NAMEDPIPE)
        {
            if (ConnectToTsfNamedpipe())
            {
                KillTimer(hWnd, TIMER_CONNECT_TO_TSF_NAMEDPIPE);
                break;
            }
            break;
        }

        if (wParam == TIMER_REFRESH_LANG_BAR_THEME)
        {
            KillTimer(hWnd, TIMER_REFRESH_LANG_BAR_THEME);
            pIME->_RefreshLanguageBarThemeIcons();
            break;
        }
        break;
    }
    case WM_IMEActivation: {
        // Retained only for message-number compatibility.  Main-pipe lifecycle
        // messages no longer control floating-toolbar visibility.
        break;
    }
    case WM_ThreadFocus: {
        CMetasequoiaIME::FocusRecoveryHost host{*pIME, hWnd};
        FanyImeFocusRecovery::HandleThreadFocusReturn(host);
        break;
    }
    case WM_DrainDeferredKeyDown: {
        pIME->_DrainOneDeferredKeyDown();
        break;
    }
    case WM_UpdateIMEStatus: {
        SendCurrentImeStatusSnapshot(pIME);
        break;
    }
    case WM_UpdateDoubleSingleByte: {
        SendCurrentImeStatusSnapshot(pIME);
        break;
    }
    case WM_UpdatePuncMode: {
        SendCurrentImeStatusSnapshot(pIME);
        break;
    }
    case WM_CommitCandidate: {
        CMetasequoiaIME::WorkerCandidateCommit request;
        if (!pIME->_TakeServerCandidateCommit(static_cast<UINT>(wParam), request))
        {
            break;
        }
        if (!pIME->_IsFocusSessionCurrent(request.focusToken) ||
            !pIME->_IsCompositionEpochCurrent(request.compositionEpoch))
        {
            break;
        }
        ITfDocumentMgr *pDocMgrFocus = nullptr;
        ITfContext *pContext = nullptr;

        if (SUCCEEDED(pIME->_GetThreadMgr()->GetFocus(&pDocMgrFocus)) && pDocMgrFocus)
        {
            if (SUCCEEDED(pDocMgrFocus->GetTop(&pContext)) && pContext)
            {
                _KEYSTROKE_STATE KeystrokeState;
                KeystrokeState.Category = CATEGORY_CANDIDATE;
                KeystrokeState.Function = FUNCTION_FINALIZE_CANDIDATELIST;
                pIME->_InvokeKeyHandler(pContext, 0, 0, 0, KeystrokeState, FANY_IME_UNSOLICITED_REQUEST_ID,
                                        std::move(request.text), 0, request.compositionEpoch, request.focusToken);
                pContext->Release();
            }
            pDocMgrFocus->Release();
        }
        break;
    }
    case WM_CancelServerComposition: {
        // Worker CancelComposition: the Server caught a shortcut in its keyboard hook (the DR Dict preedit
        // lookup) and already dropped its own composition. Drop ours the way Esc does, but only for the focus
        // session and composition epoch the worker saw: a composition started since then is the user's new
        // input and must survive. There is no reply to read, hence FANY_IME_NO_REQUEST_ID.
        CMetasequoiaIME::WorkerCandidateCommit request;
        if (!pIME->_TakeServerCandidateCommit(static_cast<UINT>(wParam), request))
        {
            break;
        }
        // The Server only sends this after it asked DR Dict to open its popup. This host is the foreground
        // process and the Server is not, so let the popup take the foreground from here, as the TSF-side
        // lookup chord does when it sends its key.
        key_event_sink_detail::AllowDictionaryPopupForeground();
        if (!pIME->_IsFocusSessionCurrent(request.focusToken) ||
            !pIME->_IsCompositionEpochCurrent(request.compositionEpoch))
        {
            break;
        }
        ITfDocumentMgr *pDocMgrFocus = nullptr;
        ITfContext *pContext = nullptr;
        if (SUCCEEDED(pIME->_GetThreadMgr()->GetFocus(&pDocMgrFocus)) && pDocMgrFocus)
        {
            if (SUCCEEDED(pDocMgrFocus->GetTop(&pContext)) && pContext)
            {
                _KEYSTROKE_STATE KeystrokeState;
                KeystrokeState.Category = CATEGORY_COMPOSING;
                KeystrokeState.Function = FUNCTION_CANCEL;
                pIME->_InvokeKeyHandler(pContext, 0, 0, 0, KeystrokeState, FANY_IME_NO_REQUEST_ID, std::wstring(), 0,
                                        request.compositionEpoch, request.focusToken);
                pContext->Release();
            }
            pDocMgrFocus->Release();
        }
        break;
    }
    case WM_SwitchLanguageByServerHotkey: {
        CMetasequoiaIME::WorkerCandidateCommit request;
        if (!pIME->_TakeServerCandidateCommit(static_cast<UINT>(wParam), request) ||
            !pIME->_IsFocusSessionCurrent(request.focusToken))
        {
            break;
        }
        ITfDocumentMgr *pDocMgrFocus = nullptr;
        ITfContext *pContext = nullptr;
        if (SUCCEEDED(pIME->_GetThreadMgr()->GetFocus(&pDocMgrFocus)) && pDocMgrFocus)
        {
            if (SUCCEEDED(pDocMgrFocus->GetTop(&pContext)) && pContext)
            {
                pIME->_HandleServerLanguageSwitchHotkey(pContext);
                pContext->Release();
            }
            pDocMgrFocus->Release();
        }
        break;
    }
    case WM_CommitCandidateAndContinue: {
        CMetasequoiaIME::WorkerCandidateCommit request;
        if (!pIME->_TakeServerCandidateCommit(static_cast<UINT>(wParam), request))
        {
            break;
        }
        if (!pIME->_IsFocusSessionCurrent(request.focusToken) ||
            !pIME->_IsCompositionEpochCurrent(request.compositionEpoch))
        {
            break;
        }
        ITfDocumentMgr *pDocMgrFocus = nullptr;
        ITfContext *pContext = nullptr;

        if (SUCCEEDED(pIME->_GetThreadMgr()->GetFocus(&pDocMgrFocus)) && pDocMgrFocus)
        {
            if (SUCCEEDED(pDocMgrFocus->GetTop(&pContext)) && pContext)
            {
                auto *pEditSession = new (std::nothrow) CCommitCandidateAndContinueEditSession(
                    pIME, pContext, std::move(request.text), request.focusToken, request.compositionEpoch);
                if (pEditSession)
                {
                    HRESULT editSessionHr = E_FAIL;
                    pContext->RequestEditSession(pIME->_tfClientId, pEditSession, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE,
                                                 &editSessionHr);
                    pEditSession->Release();
                }
                pContext->Release();
            }
            pDocMgrFocus->Release();
        }
        break;
    }
    case WM_InsertText:
    case WM_InsertVoiceText: {
        CMetasequoiaIME::WorkerCandidateCommit request;
        if (!pIME->_TakeServerCandidateCommit(static_cast<UINT>(wParam), request))
        {
            break;
        }
        // Every exit below that never gets the edit session to run answers a
        // voice insert with "not written", so the Server shows its card now
        // rather than after the receipt timeout. A session that did run has
        // already answered; an extra rejection after its accept is ignored.
        const uint64_t voiceReceipt =
            message == WM_InsertVoiceText ? FanyImeVoiceInsert::Decode(request.text).receipt : 0;
        bool sessionRequested = false;
        if (pIME->_IsFocusSessionCurrent(request.focusToken) &&
            pIME->_IsCompositionEpochCurrent(request.compositionEpoch))
        {
            ITfDocumentMgr *pDocMgrFocus = nullptr;
            ITfContext *pContext = nullptr;

            if (SUCCEEDED(pIME->_GetThreadMgr()->GetFocus(&pDocMgrFocus)) && pDocMgrFocus)
            {
                if (SUCCEEDED(pDocMgrFocus->GetTop(&pContext)) && pContext)
                {
                    _KEYSTROKE_STATE KeystrokeState;
                    KeystrokeState.Category = CATEGORY_COMPOSING;
                    KeystrokeState.Function =
                        message == WM_InsertVoiceText ? FUNCTION_INSERT_VOICE_TEXT : FUNCTION_INSERT_TEXT;
                    sessionRequested = SUCCEEDED(pIME->_InvokeKeyHandler(
                        pContext, 0, 0, 0, KeystrokeState, FANY_IME_UNSOLICITED_REQUEST_ID, std::move(request.text), 0,
                        request.compositionEpoch, request.focusToken));
                    pContext->Release();
                }
                pDocMgrFocus->Release();
            }
        }
        if (voiceReceipt != 0 && !sessionRequested)
        {
            SendVoiceInsertReceipt(voiceReceipt, false);
        }
        break;
    }
    case WM_RejectVoiceInsert:
        SendVoiceInsertReceipt(static_cast<uint64_t>(static_cast<uint32_t>(wParam)) |
                                   (static_cast<uint64_t>(static_cast<uint32_t>(lParam)) << 32),
                               false);
        break;
    case WM_UpdateVoiceComposition:
        pIME->_DispatchUnsolicitedVoiceText(wParam, FUNCTION_UPDATE_VOICE_COMPOSITION);
        break;
    case WM_CommitVoiceComposition:
        pIME->_DispatchUnsolicitedVoiceText(wParam, FUNCTION_COMMIT_VOICE_COMPOSITION);
        break;
    case WM_CancelVoiceComposition:
        pIME->_DispatchUnsolicitedVoiceText(wParam, FUNCTION_CANCEL_VOICE_COMPOSITION);
        break;
    case WM_ApplyUiLessCandidates: {
        CMetasequoiaIME::WorkerCandidateCommit request;
        if (!pIME->_TakeServerCandidateCommit(static_cast<UINT>(wParam), request))
        {
            break;
        }
        CCandidateListUIPresenter *presenter = pIME->_pCandidateListUIPresenter;
        if (!pIME->_IsFocusSessionCurrent(request.focusToken) ||
            !pIME->_IsCompositionEpochCurrent(request.compositionEpoch) || !Global::IsUiLessMode() || !presenter ||
            presenter->_IsAsyncCleanupPending())
        {
            break;
        }
        if (presenter->_ApplyUiLessPayload(FanyImeUiLessPage::Parse(request.text)))
        {
            presenter->_NotifyUiLessHost();
        }
        break;
    }
    case WM_AsyncFinalizeCandidate: {
        AsyncKeyRequest request;
        if (!pIME->_commitReplyPoller.Take(WM_AsyncFinalizeCandidate, static_cast<UINT>(wParam), request))
        {
            break;
        }
        if (!pIME->_IsFocusSessionCurrent(request.focusToken) ||
            !pIME->_IsCompositionEpochCurrent(request.compositionEpoch))
        {
            pIME->_commitReplyPoller.FailSuperseded(request);
            break;
        }
        // Fetch the committing reply here, where the message pump can be
        // yielded, and leave it for the edit session below. Otherwise the
        // session would block the host UI thread waiting for the same reply.
        if (!pIME->_commitReplyPoller.FetchForSession(WM_AsyncFinalizeCandidate, static_cast<UINT>(wParam), request))
        {
            break;
        }
        PerfTimer timer;
        ITfDocumentMgr *pDocMgrFocus = nullptr;
        ITfContext *pContext = nullptr;

        bool handedOffReplay = false;
        if (SUCCEEDED(pIME->_GetThreadMgr()->GetFocus(&pDocMgrFocus)) && pDocMgrFocus)
        {
            if (SUCCEEDED(pDocMgrFocus->GetTop(&pContext)) && pContext)
            {
                _KEYSTROKE_STATE KeystrokeState;
                KeystrokeState.Category = CATEGORY_CANDIDATE;
                KeystrokeState.Function = request.keystrokeFunction;
                // A session that finds its committing reply missing hands the
                // request back to CommitReplyPoller::Poll from its own completion hook,
                // which is also the only code that runs when the TSF manager
                // grants the session asynchronously (this call then cannot see
                // the session's result at all). Either way the key is neither
                // applied nor dropped here.
                pIME->_InvokeKeyHandler(pContext, request.code, request.wch, 0, KeystrokeState, request.requestId, {},
                                        0, request.compositionEpoch, request.focusToken, request.deferredReplayToken,
                                        request.message, request.commitReplyDeadlineTick);
                handedOffReplay = true;
                pContext->Release();
            }
            pDocMgrFocus->Release();
        }
        if (!handedOffReplay)
        {
            pIME->_FailDeferredKey(request.deferredReplayToken, DeferredKeyFailureReason::AsyncPostFailed);
        }
        break;
    }
    case WM_AsyncPunctuationCommit: {
        AsyncKeyRequest request;
        if (!pIME->_commitReplyPoller.Take(WM_AsyncPunctuationCommit, static_cast<UINT>(wParam), request))
        {
            break;
        }
        if (!pIME->_IsFocusSessionCurrent(request.focusToken) ||
            !pIME->_IsCompositionEpochCurrent(request.compositionEpoch))
        {
            pIME->_commitReplyPoller.FailSuperseded(request);
            break;
        }
        // With no prefetched text, punctuation that commits the highlighted
        // candidate reads that candidate's reply in the edit session
        // (_HandleCompositionPunctuation). Fetch it here, where the message
        // pump can be yielded, under the same condition the session uses; a
        // wait that already started keeps going even if that state changed.
        const bool commitsHighlightedCandidate =
            request.prefetchedText.empty() && pIME->_candidateMode != CANDIDATE_NONE &&
            pIME->_pCandidateListUIPresenter && Global::CommitWithHighlightedCandPunc.count(request.wch) > 0;
        if ((request.commitReplyDeadlineTick != 0 || commitsHighlightedCandidate) &&
            !pIME->_commitReplyPoller.FetchForSession(WM_AsyncPunctuationCommit, static_cast<UINT>(wParam), request))
        {
            break;
        }
        PerfTimer timer;
        ITfDocumentMgr *pDocMgrFocus = nullptr;
        ITfContext *pContext = nullptr;
        const UINT code = request.code;
        const WCHAR wch = request.wch;

        bool handedOffReplay = false;
        if (SUCCEEDED(pIME->_GetThreadMgr()->GetFocus(&pDocMgrFocus)) && pDocMgrFocus)
        {
            if (SUCCEEDED(pDocMgrFocus->GetTop(&pContext)) && pContext)
            {
                // The Japanese function keys carry the entire conversion, including any
                // selected prefix. Insert it without punctuation processing; unfinished
                // romaji kept as ASCII still follows the character-width switch.
                const bool scriptCommit =
                    FanyImeTemporaryJapanese::IsScriptKey(code) && !request.prefetchedText.empty();
                if (scriptCommit)
                {
                    request.prefetchedText = pIME->_ApplyCharacterWidthForCommit(request.prefetchedText);
                }
                const bool prefetchedVerbatim = request.keystrokeFunction == FUNCTION_PUNCTUATION_VERBATIM;
                const bool useDirectPunctuationSession = !scriptCommit && !prefetchedVerbatim &&
                                                         pIME->_candidateMode == CANDIDATE_NONE &&
                                                         !pIME->_IsComposing();
                if (useDirectPunctuationSession)
                {
                    pIME->_RequestDirectPunctuationEditSession(pContext, code, wch, request.requestId,
                                                               std::move(request.prefetchedText), request.focusToken,
                                                               request.compositionEpoch, request.deferredReplayToken,
                                                               request.message, request.commitReplyDeadlineTick);
                    handedOffReplay = true;
                }
                else
                {
                    _KEYSTROKE_STATE KeystrokeState;
                    KeystrokeState.Category = CATEGORY_COMPOSING;
                    KeystrokeState.Function =
                        scriptCommit ? FUNCTION_INSERT_TEXT
                                     : (prefetchedVerbatim ? FUNCTION_PUNCTUATION_VERBATIM : FUNCTION_PUNCTUATION);
                    // No prefetched text and a highlighted candidate is exactly
                    // the condition under which the session reads the commit
                    // reply itself, so this is also the only case where it can
                    // come back not-ready. Its copy of the (empty) prefetched
                    // text moving away leaves the request itself intact.
                    const UINT commitReplyMessage = request.message;
                    const ULONGLONG commitReplyDeadlineTick = request.commitReplyDeadlineTick;
                    pIME->_InvokeKeyHandler(pContext, code, wch, 0, KeystrokeState, request.requestId,
                                            std::move(request.prefetchedText), 0, request.compositionEpoch,
                                            request.focusToken, request.deferredReplayToken, commitReplyMessage,
                                            commitReplyDeadlineTick);
                    handedOffReplay = true;
                }
                pContext->Release();
            }
            pDocMgrFocus->Release();
        }
        if (!handedOffReplay)
        {
            pIME->_FailDeferredKey(request.deferredReplayToken, DeferredKeyFailureReason::AsyncPostFailed);
        }
        break;
    }
    case WM_AsyncLanguageSwitchMode: {
        AsyncKeyRequest request;
        if (!pIME->_commitReplyPoller.Take(WM_AsyncLanguageSwitchMode, static_cast<UINT>(wParam), request))
        {
            break;
        }
        if (!pIME->_IsFocusSessionCurrent(request.focusToken) ||
            !pIME->_IsCompositionEpochCurrent(request.compositionEpoch))
        {
            pIME->_commitReplyPoller.FailSuperseded(request);
            break;
        }
        FanyImeNamedpipeDataToTsf *receivedData = nullptr;
        if (!pIME->_commitReplyPoller.Poll(WM_AsyncLanguageSwitchMode, static_cast<UINT>(wParam), request,
                                           &receivedData))
        {
            // The request was re-queued and re-posted (or already failed): the
            // handler yields the message pump without settling.
            break;
        }
        // The edit handler parses the payload once and rejects malformed text
        // through the same deferred language-switch failure policy.
        if (receivedData->msg_type != Global::DataFromServerMsgType::LanguageSwitchDestination)
        {
            const DeferredKeyFailureReason reason = IsDeliveredServerRequestId(request.requestId)
                                                        ? DeferredKeyFailureReason::DeliveryAmbiguous
                                                        : DeferredKeyFailureReason::TransportBroken;
            if (request.deferredReplayToken != 0)
            {
                pIME->_FailDeferredKey(request.deferredReplayToken, reason);
            }
            else
            {
                pIME->_ResetSessionAfterFailure(DeferredKeyFailureKind::Transport);
            }
            break;
        }

        ITfDocumentMgr *documentMgr = nullptr;
        ITfContext *context = nullptr;
        bool handedOffReplay = false;
        if (SUCCEEDED(pIME->_GetThreadMgr()->GetFocus(&documentMgr)) && documentMgr)
        {
            if (SUCCEEDED(documentMgr->GetTop(&context)) && context)
            {
                _KEYSTROKE_STATE keyState = {};
                keyState.Category = CATEGORY_COMPOSING;
                keyState.Function = FUNCTION_LANGUAGE_SWITCH_MODE;
                pIME->_InvokeKeyHandler(context, request.code, request.wch, 0, keyState, request.requestId,
                                        receivedData->candidate_string, 0, request.compositionEpoch, request.focusToken,
                                        request.deferredReplayToken);
                handedOffReplay = true;
                context->Release();
            }
            documentMgr->Release();
        }
        if (!handedOffReplay)
        {
            pIME->_FailDeferredKey(request.deferredReplayToken, DeferredKeyFailureReason::AsyncPostFailed);
        }
        break;
    }
    case WM_AsyncServerCandidateKey: {
        AsyncKeyRequest request;
        if (!pIME->_commitReplyPoller.Take(WM_AsyncServerCandidateKey, static_cast<UINT>(wParam), request))
        {
            break;
        }
        if (!pIME->_IsFocusSessionCurrent(request.focusToken) ||
            !pIME->_IsCompositionEpochCurrent(request.compositionEpoch))
        {
            pIME->_commitReplyPoller.FailSuperseded(request);
            break;
        }
        const UINT code = request.code;
        const WCHAR wch = request.wch;
        // Paging and highlight moves only need an acknowledgement: wait the
        // ordinary budget and treat a missing reply as a soft miss, with no
        // teardown and no queue clear (a late reply is cached by request id).
        // Every other candidate key may commit the highlighted candidate, so
        // it gets the commit reply budget and is never resent once delivered.
        // Under Zhuyin, VK_DOWN while the candidate list is closed opens the
        // list and waits for CompositionRestored carrying the new list state.
        const bool zhuyinOpeningList = Global::hostState.ZhuyinSchemeEnabled.load(std::memory_order_relaxed) &&
                                       !Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed) &&
                                       code == VK_DOWN &&
                                       !Global::ZhuyinCandidateListOpen.load(std::memory_order_relaxed);
        const bool navigationOnly = IsCandidateNavigationOnlyKey(code) && !zhuyinOpeningList;
        FanyImeNamedpipeDataToTsf *receivedData = nullptr;
        if (navigationOnly)
        {
            receivedData = TryReadDataFromServerPipeWithTimeout(request.requestId, /*abortTransportOnTimeout=*/false);
        }
        else if (!pIME->_commitReplyPoller.Poll(WM_AsyncServerCandidateKey, static_cast<UINT>(wParam), request,
                                                &receivedData))
        {
            // The request was re-queued and re-posted (or already failed): the
            // handler yields the message pump without settling.
            break;
        }
        if (receivedData->msg_type == Global::DataFromServerMsgType::TransportUnavailable)
        {
            // A transport failure is not text and must never be committed to
            // the application. A delivered key may already have committed on
            // the Server: it is dropped with the composition, never resent.
            const DeferredKeyFailureReason reason = IsDeliveredServerRequestId(request.requestId)
                                                        ? DeferredKeyFailureReason::DeliveryAmbiguous
                                                        : DeferredKeyFailureReason::TransportBroken;
            if (request.deferredReplayToken != 0)
            {
                pIME->_FailDeferredKey(request.deferredReplayToken, reason);
            }
            else
            {
                pIME->_ResetSessionAfterFailure(DeferredKeyFailureKind::Transport);
            }
            break;
        }
        if (receivedData->msg_type == Global::DataFromServerMsgType::UiLessComposition)
        {
            // For a host that draws the candidates, the reply to a paging or highlight key is the new page: without
            // it the host keeps showing page one while Space commits from the page the Server turned to.
            auto parsedUiLess = FanyImeUiLessPage::Parse(receivedData->candidate_string);
            if (const auto listOpen = FanyImeZhuyin::DecodePreeditListOpen(parsedUiLess.preedit))
            {
                Global::ZhuyinCandidateListOpen.store(*listOpen, std::memory_order_relaxed);
            }
            CCandidateListUIPresenter *presenter = pIME->_pCandidateListUIPresenter;
            if (Global::IsUiLessMode() && presenter && !presenter->_IsAsyncCleanupPending() &&
                presenter->_ApplyUiLessPayload(parsedUiLess))
            {
                presenter->_NotifyUiLessHost();
            }
            pIME->_CompleteDeferredKeyReplay(request.deferredReplayToken);
            break;
        }
        if (receivedData->msg_type == Global::DataFromServerMsgType::CompositionRestored)
        {
            // A page-boundary minus turned into a literal character in the raw
            // spelling. The Server owns the new composition; TSF rebuilds its
            // keystroke buffer from the payload instead of guessing the edit.
            ITfDocumentMgr *pDocMgrFocus = nullptr;
            ITfContext *pContext = nullptr;
            if (SUCCEEDED(pIME->_GetThreadMgr()->GetFocus(&pDocMgrFocus)) && pDocMgrFocus &&
                SUCCEEDED(pDocMgrFocus->GetTop(&pContext)) && pContext)
            {
                _KEYSTROKE_STATE state = {};
                state.Category = CATEGORY_COMPOSING;
                state.Function = FUNCTION_APPLY_COMPOSITION_RESTORE;
                pIME->_InvokeKeyHandler(pContext, code, wch, 0, state, request.requestId,
                                        std::wstring(receivedData->candidate_string), 0, request.compositionEpoch,
                                        request.focusToken, request.deferredReplayToken);
                pContext->Release();
            }
            if (pDocMgrFocus != nullptr)
            {
                pDocMgrFocus->Release();
            }
            break;
        }
        if (navigationOnly)
        {
            // The Server never commits for these keys, so the reply (or the
            // soft miss standing in for it) carries nothing to apply.
            pIME->_CompleteDeferredKeyReplay(request.deferredReplayToken);
            break;
        }
        if (code >= 'A' && code <= 'Z' && wch < 0x80)
        {
            // A Latin letter only takes this path as the paging helpcode trigger, and the Server answers it with
            // CompositionRestored alone. Anything else means the two sides no longer agree on the composition:
            // never commit it as text, resync instead.
            pIME->_FailDeferredKey(request.deferredReplayToken, DeferredKeyFailureReason::HostEditRejected);
            break;
        }

        // A long quick phrase arrives reassembled; resolve it to its type and text.
        ServerReplyContent reply = ResolveServerReply(*receivedData);
        if (reply.msgType == Global::DataFromServerMsgType::CommitExactText)
        {
            pIME->_PostAsyncKeyRequest(WM_AsyncPunctuationCommit, code, wch, request.requestId, std::move(reply.text),
                                       request.focusToken, request.compositionEpoch, request.deferredReplayToken);
        }
        else if (reply.msgType == Global::DataFromServerMsgType::Normal ||
                 reply.msgType == Global::DataFromServerMsgType::NormalVerbatim)
        {
            if (wch == 0)
            {
                pIME->_CompleteDeferredKeyReplay(request.deferredReplayToken);
                break;
            }
            // 《 or 〈 depends on the text before the caret, which only the edit session reads. The candidate takes
            // the verbatim route there, so its width is applied here.
            const bool verbatim = reply.msgType == Global::DataFromServerMsgType::NormalVerbatim;
            if (verbatim || ((wch == L'<' || wch == L'>') && !reply.text.empty()))
            {
                // Pass the candidate alone: the punctuation handler appends this
                // key's punctuation and keeps the candidate width untouched.
                pIME->_PostAsyncKeyRequest(WM_AsyncPunctuationCommit, code, wch, request.requestId,
                                           verbatim ? std::move(reply.text)
                                                    : pIME->_ApplyCharacterWidthForCommit(reply.text),
                                           request.focusToken, request.compositionEpoch, request.deferredReplayToken,
                                           FUNCTION_PUNCTUATION_VERBATIM);
                break;
            }
            std::wstring commitText = std::move(reply.text);
            if (code == VK_DECIMAL)
            {
                commitText.append(L".");
            }
            else if (pIME->_pCompositionProcessorEngine)
            {
                const WCHAR preceding = commitText.empty() ? 0 : commitText.back();
                commitText.append(pIME->_ResolveSmartPunctuation(wch, preceding));
            }
            pIME->_PostAsyncKeyRequest(WM_AsyncPunctuationCommit, code, wch, request.requestId, std::move(commitText),
                                       request.focusToken, request.compositionEpoch, request.deferredReplayToken);
        }
        else
        {
            pIME->_CompleteDeferredKeyReplay(request.deferredReplayToken);
        }
        // Navigation responses are acknowledgements only. The Server owns and
        // refreshes candidate paging/selection state, so TSF must not apply the
        // same movement to its presenter a second time.
        break;
    }
    case WM_AsyncNumberCandidateCommit: {
        AsyncKeyRequest request;
        if (!pIME->_commitReplyPoller.Take(WM_AsyncNumberCandidateCommit, static_cast<UINT>(wParam), request))
        {
            break;
        }
        if (!pIME->_IsFocusSessionCurrent(request.focusToken) ||
            !pIME->_IsCompositionEpochCurrent(request.compositionEpoch))
        {
            pIME->_commitReplyPoller.FailSuperseded(request);
            break;
        }
        // Fetch the committing reply here, where the message pump can be
        // yielded; the edit session below then consumes it without blocking.
        if (!pIME->_commitReplyPoller.FetchForSession(WM_AsyncNumberCandidateCommit, static_cast<UINT>(wParam),
                                                      request))
        {
            break;
        }
        PerfTimer timer;
        ITfDocumentMgr *pDocMgrFocus = nullptr;
        ITfContext *pContext = nullptr;

        bool handedOffReplay = false;
        if (SUCCEEDED(pIME->_GetThreadMgr()->GetFocus(&pDocMgrFocus)) && pDocMgrFocus)
        {
            if (SUCCEEDED(pDocMgrFocus->GetTop(&pContext)) && pContext)
            {
                _KEYSTROKE_STATE KeystrokeState;
                KeystrokeState.Category = CATEGORY_CANDIDATE;
                KeystrokeState.Function = FUNCTION_SELECT_BY_NUMBER;
                // Same as the other committing keys: a reply that has not
                // arrived is handed back to CommitReplyPoller::Poll by the session's own
                // completion hook, so nothing is applied or dropped here.
                pIME->_InvokeKeyHandler(pContext, request.code, request.wch, 0, KeystrokeState, request.requestId, {},
                                        0, request.compositionEpoch, request.focusToken, request.deferredReplayToken,
                                        request.message, request.commitReplyDeadlineTick);
                handedOffReplay = true;
                pContext->Release();
            }
            pDocMgrFocus->Release();
        }
        if (!handedOffReplay)
        {
            pIME->_FailDeferredKey(request.deferredReplayToken, DeferredKeyFailureReason::AsyncPostFailed);
        }
        break;
    }
    case WM_ReleasePoppedContext: {
        pIME->_DrainPoppedContexts(true);
        break;
    }
    case WM_CleanupCandidatePresenter: {
        pIME->_DrainPendingCandidatePresenterCleanup();
        break;
    }
    case WM_RefreshLanguageBarTheme: {
        if (wParam != 0)
        {
            pIME->_RefreshLanguageBarThemeIcons();
            break;
        }
        SetTimer(hWnd, TIMER_REFRESH_LANG_BAR_THEME, REFRESH_LANG_BAR_THEME_DELAY_MS, nullptr);
        break;
    }
    case WM_ApplyManualPunctuation: {
        if (CCompositionProcessorEngine *engine = pIME->GetCompositionProcessorEngine())
        {
            if (wParam)
            {
                if (!engine->SyncPunctuationWithLanguage(pIME->_GetThreadMgr(), pIME->_GetClientId()))
                    break;
            }
            else
                engine->ApplyAdoptedPunctuation(pIME->_GetThreadMgr(), pIME->_GetClientId());
        }
        SendCurrentImeStatusSnapshot(pIME);
        break;
    }
    case WM_ApplyPunctuationLock: {
        CCompositionProcessorEngine *engine = pIME->GetCompositionProcessorEngine();
        if (engine)
        {
            engine->ApplyPunctuationLock(pIME->_GetThreadMgr(), pIME->_GetClientId());
        }
        SendCurrentImeStatusSnapshot(pIME);
        break;
    }
    case WM_ApplyCapsLockEdge:
        pIME->_ApplyCapsLockKeyDownSideEffects((GetKeyState(VK_CAPITAL) & 0x0001) != 0);
        break;
    case WM_ApplyHostSettings: {
        CCompositionProcessorEngine *engine = pIME->GetCompositionProcessorEngine();
        ITfThreadMgr *threadMgr = pIME->_GetThreadMgr();
        if (HostSettings::Apply(pIME->_hostSettings) && engine && threadMgr)
        {
            pIME->AddRef();
            threadMgr->AddRef();
            engine->ApplyHostSettings(threadMgr, pIME->_GetClientId());
            threadMgr->Release();
            pIME->Release();
        }
        break;
    }
    case WM_SyncEnglishCandidatesPunctuation: {
        CCompositionProcessorEngine *engine = pIME->GetCompositionProcessorEngine();
        if (engine && pIME->_GetThreadMgr())
        {
            engine->SyncPunctuationWithEnglishCandidates(pIME->_GetThreadMgr(), pIME->_GetClientId(), wParam != 0);
        }
        break;
    }
    case WM_SyncCharacterWidthFollowsLanguage: {
        CCompositionProcessorEngine *engine = pIME->GetCompositionProcessorEngine();
        if (engine && pIME->_GetThreadMgr())
        {
            engine->SyncCharacterWidthWithImeMode(pIME->_GetThreadMgr(), pIME->_GetClientId(),
                                                  engine->GetIMEMode(pIME->_GetThreadMgr(), pIME->_GetClientId()) !=
                                                      FALSE);
        }
        break;
    }
    case WM_NotifyFullwidthPreference:
        SendFullwidthPreferenceEventToUIProcessViaNamedPipe(wParam != 0, lParam != 0);
        break;
    case WM_SyncCapsLockPunctuation: {
        CCompositionProcessorEngine *engine = pIME->GetCompositionProcessorEngine();
        if (engine)
        {
            engine->SyncPunctuationWithCapsLock(pIME->_GetThreadMgr(), pIME->_GetClientId(), wParam != 0);
        }
        break;
    }
    case WM_PairedPunctuationCaretMove: {
        const uint64_t focusToken = static_cast<uint64_t>(static_cast<uint32_t>(wParam)) |
                                    (static_cast<uint64_t>(static_cast<uint32_t>(lParam)) << 32);
        if (focusToken == 0 || focusToken != pIME->_pendingPairedCaretFocusToken)
        {
            // A newer request already superseded this one, or the move was
            // cancelled between the post and the dispatch.
            break;
        }

        pIME->_RunPairedPunctuationCaretMove();
        break;
    }
    case WM_RewriteSmartPunctuationViaSendInput: {
        const uint64_t focusToken = static_cast<uint64_t>(static_cast<uint32_t>(wParam)) |
                                    (static_cast<uint64_t>(static_cast<uint32_t>(lParam)) << 32);
        if (focusToken == 0 || focusToken != pIME->_pendingSmartPunctuationRewriteFocusToken)
        {
            // A newer request already superseded this one, or the rewrite was
            // cancelled between the post and the dispatch.
            break;
        }

        pIME->_RunSmartPunctuationSendInputRewrite();
        break;
    }
    case WM_SETTINGCHANGE: {
        // Registry may not be flushed yet when the broadcast arrives.
        if (lParam && _wcsicmp(reinterpret_cast<LPCWSTR>(lParam), L"ImmersiveColorSet") == 0)
        {
            SetTimer(hWnd, TIMER_REFRESH_LANG_BAR_THEME, REFRESH_LANG_BAR_THEME_DELAY_MS, nullptr);
        }
        break;
    }
    default:
        return DefWindowProc(hWnd, message, wParam, lParam);
    }
    return 0;
}
