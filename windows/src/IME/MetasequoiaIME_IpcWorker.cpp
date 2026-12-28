// Worker pipe side: IpcWorkerThread, which validates and dispatches Server frames, and the
// token tables that hand its commits, voice snapshots and compartment switches to the TSF thread.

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
#include "IPC/HostSettingFrames.h"
#include "../../../engine/contracts/voice_insert_receipt.h"
#include "CommonUtils.h"
#include "Global/FanyDefines.h"
#include "Utils/FanyUtils.h"
#include "../Utils/PerfTimer.h"
#include "MetasequoiaIMEInternal.h"

using namespace metasequoia_ime_detail;

bool CMetasequoiaIME::_PostServerCandidateCommit(_In_z_ const WCHAR *candidateText)
{
    return _PostServerTextDelivery(WM_CommitCandidate, candidateText);
}

bool CMetasequoiaIME::_PostServerCandidateCommitAndContinue(_In_z_ const WCHAR *payload)
{
    return _PostServerTextDelivery(WM_CommitCandidateAndContinue, payload);
}

bool CMetasequoiaIME::_PostServerInsertText(_In_z_ const WCHAR *text)
{
    return _PostServerTextDelivery(WM_InsertText, text);
}

void CMetasequoiaIME::_ResetVoiceCompositionAssemble()
{
    _voiceCompositionAssemble.clear();
    _voiceCompositionAssembleMsg = 0;
    _voiceCompositionAssembleGeneration = 0;
    _voiceCompositionAssembleActive = false;
}

void CMetasequoiaIME::_AssembleVoiceCompositionFrame(const FanyImeNamedpipeDataToTsfWorkerThread &buf)
{
    const FanyImeVoiceCompositionPipe::Frame frame = FanyImeVoiceCompositionPipe::ParseFrame(buf.data);
    if (!frame.valid)
    {
        _ResetVoiceCompositionAssemble();
        return;
    }

    if (frame.first)
    {
        _voiceCompositionAssemble.clear();
        _voiceCompositionAssembleMsg = buf.msg_type;
        _voiceCompositionAssembleGeneration = frame.generation;
        _voiceCompositionAssembleActive = true;
    }
    else if (!_voiceCompositionAssembleActive || frame.generation != _voiceCompositionAssembleGeneration ||
             buf.msg_type != _voiceCompositionAssembleMsg)
    {
        _ResetVoiceCompositionAssemble();
        return;
    }

    if (_voiceCompositionAssemble.size() + frame.chunk.size() > FanyImeVoiceCompositionPipe::kMaxSnapshotChars)
    {
        _ResetVoiceCompositionAssemble();
        return;
    }
    _voiceCompositionAssemble.append(frame.chunk);

    if (!frame.last)
    {
        return;
    }

    const UINT windowMessage = buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CommitVoiceComposition
                                   ? WM_CommitVoiceComposition
                                   : WM_UpdateVoiceComposition;
    const std::wstring snapshot = std::move(_voiceCompositionAssemble);
    _ResetVoiceCompositionAssemble();
    _PostServerTextDelivery(windowMessage, snapshot.c_str());
}

void CMetasequoiaIME::_DispatchUnsolicitedVoiceText(WPARAM wParam, KEYSTROKE_FUNCTION function)
{
    WorkerCandidateCommit request;
    if (!_TakeServerCandidateCommit(static_cast<UINT>(wParam), request))
    {
        return;
    }
    if (!_IsFocusSessionCurrent(request.focusToken) || !_IsCompositionEpochCurrent(request.compositionEpoch))
    {
        return;
    }
    ITfDocumentMgr *pDocMgrFocus = nullptr;
    ITfContext *pContext = nullptr;
    if (SUCCEEDED(_GetThreadMgr()->GetFocus(&pDocMgrFocus)) && pDocMgrFocus)
    {
        if (SUCCEEDED(pDocMgrFocus->GetTop(&pContext)) && pContext)
        {
            _KEYSTROKE_STATE KeystrokeState;
            KeystrokeState.Category = CATEGORY_COMPOSING;
            KeystrokeState.Function = function;
            _InvokeKeyHandler(pContext, 0, 0, 0, KeystrokeState, FANY_IME_UNSOLICITED_REQUEST_ID,
                              std::move(request.text), 0, request.compositionEpoch, request.focusToken);
            pContext->Release();
        }
        pDocMgrFocus->Release();
    }
}

bool CMetasequoiaIME::_PostServerTextDelivery(UINT windowMessage, _In_z_ const WCHAR *text, uint64_t requiredFocusToken)
{
    constexpr size_t maxPendingServerCommits = 64;
    if (!_focus.AcceptsDeliveries())
    {
        return false;
    }
    const HWND ownerWindow = _msgWndHandle;
    if (!ownerWindow || !IsWindow(ownerWindow))
    {
        return false;
    }

    UINT token = 0;
    const uint64_t focusToken = _focus.ExpectedToken();
    const uint64_t compositionEpoch = _CaptureCompositionEpoch();
    {
        std::lock_guard<std::mutex> lock(_pendingCommitCandidateMutex);
        if (!_focus.IsOpenFor(focusToken) || (requiredFocusToken != 0 && focusToken != requiredFocusToken) ||
            _pendingServerCommitMessages.size() >= maxPendingServerCommits)
        {
            return false;
        }
        do
        {
            token = NextWindowMessageToken();
        } while (token == 0 || _pendingServerCommitMessages.count(token) != 0);
        _pendingServerCommitMessages.emplace(token,
                                             WorkerCandidateCommit{text ? text : L"", focusToken, compositionEpoch});
    }

    if (!PostMessage(ownerWindow, windowMessage, static_cast<WPARAM>(token), 0))
    {
        std::lock_guard<std::mutex> lock(_pendingCommitCandidateMutex);
        _pendingServerCommitMessages.erase(token);
        // The delivery was lost locally; the pipes are fine. Resync the
        // composition on the owner thread instead of rotating the transport.
        PostMessage(ownerWindow, WM_IpcSessionDirty, 0, IPC_SESSION_DIRTY_RESYNC);
        return false;
    }
    return true;
}

void CMetasequoiaIME::_PostVoiceInsertRejection(uint64_t receipt)
{
    // Best effort: when even this post fails, the Server's receipt timeout
    // still keeps the result on the card.
    const HWND ownerWindow = _msgWndHandle;
    if (receipt == 0 || !ownerWindow || !IsWindow(ownerWindow))
    {
        return;
    }
    PostMessage(ownerWindow, WM_RejectVoiceInsert, static_cast<WPARAM>(static_cast<uint32_t>(receipt)),
                static_cast<LPARAM>(static_cast<uint32_t>(receipt >> 32)));
}

bool CMetasequoiaIME::_TakeServerCandidateCommit(UINT token, _Out_ WorkerCandidateCommit &request)
{
    std::lock_guard<std::mutex> lock(_pendingCommitCandidateMutex);
    const auto entry = _pendingServerCommitMessages.find(token);
    if (entry == _pendingServerCommitMessages.end())
    {
        return false;
    }
    request = std::move(entry->second);
    _pendingServerCommitMessages.erase(entry);
    return true;
}

bool CMetasequoiaIME::_PostWorkerCompartmentSwitch(UINT messageType, uint64_t focusToken)
{
    constexpr size_t maxPendingSwitches = 64;
    if (messageType < Global::DataToTsfWorkerThreadMsgType::SwitchToEnglish ||
        messageType > Global::DataToTsfWorkerThreadMsgType::SwitchToHalfwidth || !_focus.AcceptsDeliveries() ||
        !_focus.IsOpenFor(focusToken))
    {
        return false;
    }

    const HWND ownerWindow = _msgWndHandle;
    if (!ownerWindow || !IsWindow(ownerWindow))
    {
        return false;
    }

    UINT token = 0;
    {
        std::lock_guard<std::mutex> lock(_pendingCommitCandidateMutex);
        if (!_focus.IsOpenFor(focusToken) || _pendingWorkerSwitchMessages.size() >= maxPendingSwitches)
        {
            return false;
        }
        do
        {
            token = NextWindowMessageToken();
        } while (token == 0 || _pendingWorkerSwitchMessages.count(token) != 0);
        _pendingWorkerSwitchMessages.emplace(
            token, WorkerCompartmentSwitch{messageType, focusToken, _CaptureCompositionEpoch()});
    }

    if (!PostMessage(ownerWindow, WM_CheckGlobalCompartment, static_cast<WPARAM>(token), 0))
    {
        std::lock_guard<std::mutex> lock(_pendingCommitCandidateMutex);
        _pendingWorkerSwitchMessages.erase(token);
        return false;
    }
    return true;
}

bool CMetasequoiaIME::_TakeWorkerCompartmentSwitch(UINT token, _Out_ WorkerCompartmentSwitch &request)
{
    std::lock_guard<std::mutex> lock(_pendingCommitCandidateMutex);
    const auto entry = _pendingWorkerSwitchMessages.find(token);
    if (entry == _pendingWorkerSwitchMessages.end())
    {
        return false;
    }
    request = entry->second;
    _pendingWorkerSwitchMessages.erase(entry);
    return true;
}

//+---------------------------------------------------------------------------
//
// IpcWorkerThread
// 从 Server 端接收消息
//
//----------------------------------------------------------------------------
void CMetasequoiaIME::IpcWorkerThread(CMetasequoiaIME *pIME)
{
    const auto notifyDisconnected = [pIME](HANDLE disconnectedPipe, UINT disconnectedGeneration) {
        if (disconnectedGeneration == 0 ||
            pIME->_workerPipeGeneration.load(std::memory_order_acquire) != disconnectedGeneration)
        {
            return;
        }
        // Close the first-key window immediately on the reader thread.  The UI
        // message may be delayed, fail to post, or race a replacement handle.
        pIME->_temporaryJapanesePolicy.store(0, std::memory_order_relaxed);
        pIME->_serverStripsSensitiveFlag.store(false, std::memory_order_relaxed);
        pIME->_focus.ForgetAcknowledgement();
        pIME->_ResetVoiceCompositionAssemble();
        HANDLE expected = disconnectedPipe;
        if (pIME->_hToTsfWorkerThreadPipe.compare_exchange_strong(expected, nullptr))
        {
            const HWND ownerWindow = pIME->_msgWndHandle;
            if (ownerWindow && IsWindow(ownerWindow))
            {
                PostMessage(ownerWindow, WM_IpcWorkerDisconnected, reinterpret_cast<WPARAM>(disconnectedPipe),
                            static_cast<LPARAM>(disconnectedGeneration));
            }
        }
    };

    while (!pIME->_shouldStopIpcThread.load())
    {
        HANDLE workerPipe = pIME->_hToTsfWorkerThreadPipe.load(std::memory_order_acquire);
        const UINT workerGeneration = pIME->_workerPipeGeneration.load(std::memory_order_acquire);
        if (!workerPipe || workerPipe == INVALID_HANDLE_VALUE)
        {
            // Wake as soon as the UI thread publishes a pipe instead of on the
            // next 50 ms tick; the timeout stays as a fallback. Stop is index 0
            // so it wins when both are signalled.
            HANDLE waitHandles[] = {pIME->_ipcStopEvent, pIME->_workerPipePublishedEvent};
            const DWORD waitCount = pIME->_workerPipePublishedEvent ? 2 : 1;
            if (pIME->_ipcStopEvent && WaitForMultipleObjects(waitCount, waitHandles, FALSE, 50) == WAIT_OBJECT_0)
            {
                return;
            }
            continue;
        }

        DWORD bytesRead = 0;
        FanyImeNamedpipeDataToTsfWorkerThread buf = {};
        OVERLAPPED overlapped = {};
        overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!overlapped.hEvent)
        {
            notifyDisconnected(workerPipe, workerGeneration);
            continue;
        }

        BOOL readResult = ReadFile(workerPipe, &buf, sizeof(buf), &bytesRead, &overlapped);
        if (!readResult && GetLastError() == ERROR_IO_PENDING)
        {
            HANDLE waitHandles[] = {pIME->_ipcStopEvent, overlapped.hEvent};
            const DWORD waitResult = WaitForMultipleObjects(2, waitHandles, FALSE, INFINITE);
            if (waitResult == WAIT_OBJECT_0)
            {
                CancelIoEx(workerPipe, &overlapped);
                GetOverlappedResult(workerPipe, &overlapped, &bytesRead, TRUE);
                CloseHandle(overlapped.hEvent);
                return;
            }
            if (waitResult == WAIT_OBJECT_0 + 1)
            {
                readResult = GetOverlappedResult(workerPipe, &overlapped, &bytesRead, FALSE);
            }
            else
            {
                // WAIT_FAILED and every unexpected result must drain the
                // pending operation before this stack OVERLAPPED is destroyed.
                CancelIoEx(workerPipe, &overlapped);
                GetOverlappedResult(workerPipe, &overlapped, &bytesRead, TRUE);
                readResult = FALSE;
            }
        }
        CloseHandle(overlapped.hEvent);

        // Transport errors tear down the pipe. Unknown future opcodes and
        // soft-invalid config payloads are ignored so protocol additions cannot
        // freeze every host process that loads this TIP.
        if (!readResult || bytesRead != sizeof(buf))
        {
            if (pIME->_shouldStopIpcThread.load())
            {
                return;
            }
            notifyDisconnected(workerPipe, workerGeneration);
            continue;
        }
        if (buf.msg_type > Global::DataToTsfWorkerThreadMsgType::MaxKnown)
        {
            continue;
        }

        const HostSettingFrames::Rule *setting = HostSettingFrames::Find(buf.msg_type);
        bool validFrame = !setting || setting->valid(buf.data);
        if (buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CommitCurCandidate ||
            buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CommitCandidateAndContinue ||
            buf.msg_type == Global::DataToTsfWorkerThreadMsgType::InsertText ||
            buf.msg_type == Global::DataToTsfWorkerThreadMsgType::InsertVoiceText ||
            buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CancelVoiceComposition ||
            buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CancelComposition ||
            buf.msg_type == Global::DataToTsfWorkerThreadMsgType::UiLessCandidatesChanged)
        {
            bool hasTerminator = false;
            for (const wchar_t ch : buf.data)
            {
                if (ch == L'\0')
                {
                    hasTerminator = true;
                    break;
                }
            }
            validFrame = hasTerminator;
        }
        if (validFrame && buf.msg_type == Global::DataToTsfWorkerThreadMsgType::InsertVoiceText)
            validFrame = FanyImeVoiceInsert::Decode(buf.data).receipt != 0;
        if (validFrame && (buf.msg_type == Global::DataToTsfWorkerThreadMsgType::UpdateVoiceComposition ||
                           buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CommitVoiceComposition))
        {
            validFrame = FanyImeVoiceCompositionPipe::ParseFrame(buf.data).valid;
        }
        if (validFrame && buf.msg_type == Global::DataToTsfWorkerThreadMsgType::PipeReady)
        {
            // The registration ACK is normally consumed before this handle is
            // published. Ignore a defensive duplicate only when well formed.
            validFrame = buf.data[0] == L'\0';
        }
        uint64_t focusToken = 0;
        if (validFrame && buf.msg_type == Global::DataToTsfWorkerThreadMsgType::FocusSessionReady)
        {
            bool hasTerminator = false;
            for (const wchar_t ch : buf.data)
            {
                if (ch == L'\0')
                {
                    hasTerminator = true;
                    break;
                }
            }
            wchar_t *end = nullptr;
            if (hasTerminator && buf.data[0] != L'\0')
            {
                focusToken = _wcstoui64(buf.data, &end, 10);
            }
            // Token 0 is a syntactically valid legacy/dummy activation marker,
            // but it can never satisfy the nonzero focus barrier below. Treat
            // it as a harmless stale frame instead of tearing down the healthy
            // worker pipe.
            validFrame = hasTerminator && buf.data[0] != L'\0' && end && *end == L'\0';
        }
        if (buf.msg_type == Global::DataToTsfWorkerThreadMsgType::UpdateInstallerReady)
        {
            // Retired opcode: the DLL never prompts inside the host while the user is typing.
            // An older Server may still send it; drop it below as a soft frame without
            // touching the pipe.
            validFrame = false;
        }

        if (!validFrame)
        {
            if (buf.msg_type == Global::DataToTsfWorkerThreadMsgType::UpdateVoiceComposition ||
                buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CommitVoiceComposition ||
                buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CancelVoiceComposition)
            {
                pIME->_ResetVoiceCompositionAssemble();
            }
            // Soft config/control frames: drop without killing the worker pipe.
            if ((setting && !setting->invalidDisconnects) ||
                buf.msg_type == Global::DataToTsfWorkerThreadMsgType::PipeReady ||
                buf.msg_type == Global::DataToTsfWorkerThreadMsgType::FocusSessionReady ||
                buf.msg_type == Global::DataToTsfWorkerThreadMsgType::UpdateVoiceComposition ||
                buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CommitVoiceComposition ||
                buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CancelVoiceComposition ||
                buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CancelComposition ||
                buf.msg_type == Global::DataToTsfWorkerThreadMsgType::UiLessCandidatesChanged ||
                buf.msg_type == Global::DataToTsfWorkerThreadMsgType::UpdateInstallerReady ||
                buf.msg_type == FanyImeWorkerReplyType::HostSettingsSnapshot)
            {
                continue;
            }
            if (pIME->_shouldStopIpcThread.load())
            {
                return;
            }
            notifyDisconnected(workerPipe, workerGeneration);
            continue;
        }

        const bool isVoiceSnapshot = buf.msg_type == Global::DataToTsfWorkerThreadMsgType::UpdateVoiceComposition ||
                                     buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CommitVoiceComposition;
        if (!isVoiceSnapshot)
        {
            pIME->_ResetVoiceCompositionAssemble();
        }

        if (buf.msg_type == Global::DataToTsfWorkerThreadMsgType::FocusSessionReady)
        {
            pIME->_focus.AcknowledgeFocus(focusToken);
        }
        else if (buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CommitCurCandidate)
        {
            pIME->_PostServerCandidateCommit(buf.data);
        }
        else if (buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CommitCandidateAndContinue)
        {
            pIME->_PostServerCandidateCommitAndContinue(buf.data);
        }
        else if (buf.msg_type == Global::DataToTsfWorkerThreadMsgType::InsertText)
        {
            pIME->_PostServerInsertText(buf.data);
        }
        else if (buf.msg_type == Global::DataToTsfWorkerThreadMsgType::InsertVoiceText)
        {
            const auto payload = FanyImeVoiceInsert::Decode(buf.data);
            // A stale focus, a pending reset or a full queue drops the insert
            // here; say so now instead of letting the Server run out its wait.
            if (!pIME->_PostServerTextDelivery(WM_InsertVoiceText, buf.data, payload.focus))
            {
                pIME->_PostVoiceInsertRejection(payload.receipt);
            }
        }
        else if (buf.msg_type == Global::DataToTsfWorkerThreadMsgType::UpdateVoiceComposition ||
                 buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CommitVoiceComposition)
        {
            pIME->_AssembleVoiceCompositionFrame(buf);
        }
        else if (buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CancelVoiceComposition)
        {
            pIME->_PostServerTextDelivery(WM_CancelVoiceComposition, L"");
        }
        else if (buf.msg_type == Global::DataToTsfWorkerThreadMsgType::CancelComposition)
        {
            // The Server already dropped its composition (it caught a shortcut in its keyboard hook); the
            // UI thread drops ours if the focus session and composition epoch are still the ones it saw.
            pIME->_PostServerTextDelivery(WM_CancelServerComposition, L"");
        }
        else if (buf.msg_type == Global::DataToTsfWorkerThreadMsgType::SwitchLanguageByHotkey)
        {
            pIME->_PostServerTextDelivery(WM_SwitchLanguageByServerHotkey, L"");
        }
        else if (buf.msg_type == Global::DataToTsfWorkerThreadMsgType::UiLessCandidatesChanged)
        {
            // Whether this thread is UI-less is only known on the TSF thread; the handler checks.
            pIME->_PostServerTextDelivery(WM_ApplyUiLessCandidates, buf.data);
        }
        else if (buf.msg_type >= Global::DataToTsfWorkerThreadMsgType::SwitchToEnglish &&
                 buf.msg_type <= Global::DataToTsfWorkerThreadMsgType::SwitchToHalfwidth)
        {
            const uint64_t expectedFocusToken = pIME->_focus.ExpectedToken();
            pIME->_PostWorkerCompartmentSwitch(buf.msg_type, expectedFocusToken);
        }
        else if (setting)
        {
            if (setting->currentConnectionOnly &&
                pIME->_workerPipeGeneration.load(std::memory_order_acquire) != workerGeneration)
                continue;
            if (setting->apply)
            {
                setting->apply(buf.data, {pIME->_serverStripsSensitiveFlag, pIME->_temporaryJapanesePolicy,
                                          [pIME](UINT message, WPARAM wparam) {
                                              const HWND ownerWindow = pIME->_msgWndHandle;
                                              if (ownerWindow && IsWindow(ownerWindow))
                                              {
                                                  PostMessage(ownerWindow, message, wparam, 0);
                                              }
                                          }});
            }
        }
        else if (buf.msg_type == FanyImeWorkerReplyType::HostSettingsSnapshot)
        {
            const HWND ownerWindow = pIME->_msgWndHandle;
            if (pIME->_hostSettings.Receive(buf.data, workerGeneration) && ownerWindow && IsWindow(ownerWindow))
            {
                PostMessage(ownerWindow, WM_ApplyHostSettings, 0, 0);
            }
        }
    }
}
