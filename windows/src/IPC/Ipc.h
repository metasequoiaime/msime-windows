#pragma once

#include "KeyEventSendResult.h"
#include "CapsLockPunctuationPolicy.h"
#include "VoiceCompositionPipe.h"
#include "HostSettingsChannel.h"
#include "FocusSession.h"
#include "CommitReplyWait.h"
#include "../Key/DateTimeKeyPolicy.h"
#include "../Global/HostState.h"
#include <Windows.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "../../../engine/contracts/windows_ipc.h"
#include "../../../engine/contracts/candidate_select_keys.h"
#include "../../../engine/contracts/direct_helpcode.h"
#include "../../../engine/contracts/enumeration_comma.h"
#include "../../../engine/contracts/mid_sentence_helpcode.h"
#include "../../../engine/contracts/paging_helpcode.h"
#include "../../../engine/contracts/v_mode_input.h"
#include "../../../engine/contracts/temporary_japanese_input.h"
#include "../../../engine/contracts/multilingual_input.h"
#include "../../../engine/contracts/manual_punctuation.h"

class CMetasequoiaIME;

int ConnectToAllNamedpipe();
int ConnectToTsfNamedpipe();
void CloseIpc();
int CloseNamedpipe();
void ResetNamedpipeReplyState();
HANDLE GetToTsfWorkerThreadNamedpipe();
void BindNamedpipeFocusState(_In_ CMetasequoiaIME *owner, _In_opt_ FocusSession *focusSession,
                             _In_opt_ std::atomic<HANDLE> *workerPipeHandle,
                             _In_opt_ std::atomic<UINT> *workerPipeGeneration,
                             _In_opt_ std::atomic<FanyImeTemporaryJapanese::Policy> *temporaryJapanesePolicy,
                             _In_opt_ std::atomic_bool *serverStripsSensitiveFlag,
                             _In_opt_ const HostSettingsChannel::Link *hostSettings);
FanyImeTemporaryJapanese::Policy GetTemporaryJapanesePolicy();
// workerPipePublishedEvent is signalled when a worker pipe handle is published, so the IPC worker blocks instead of
// polling. Null falls back to polling. Only the current owner may bind; UnbindNamedpipeFocusState clears it, and the
// owner must rebind null before closing the handle.
void BindNamedpipeWakeEvents(_In_ const void *owner, _In_opt_ HANDLE workerPipePublishedEvent);
void UnbindNamedpipeFocusState(_In_ const void *owner);
bool IsNamedpipeFocusStateOwner(_In_ const void *owner);
bool IsCurrentThreadForegroundInput();
bool IsNamedpipeThreadFocused();
void QueueNamedpipeFocusGateDiagnostic(bool allowed);
UINT BeginNamedpipeLocalSessionReset(LocalResetText text);
void InvalidateNamedpipeWorkerGeneration();
void MarkNamedpipeFocusLost();
void RequireNamedpipeFocusActivation();
bool NamedpipeSessionTakenByAnotherThread();
void MarkNamedpipeSessionDirty(LocalResetText text);
bool MarkNamedpipeSessionDirtyForOwner(_In_ const void *owner, LocalResetText text);
bool EnsureNamedpipeFocusSessionActivated();
bool SupportsCharacterSetShortcut();
bool SupportsCompositionRestore();
bool SupportsJapaneseCandidateKeys();
bool SupportsJapaneseStandaloneMarks();
bool SupportsJapaneseScriptKeys();
bool SupportsJapaneseScriptComposition();
bool SupportsJapaneseModeShortcut();
bool SupportsReverseTemporaryInput();
// 候选态下的普通左右键交给 Server 决定移高亮还是移光标：Server 打开了横排左右键选词、协商过 CompositionRestore
// （光标移动要靠它的回复落地），且不是 UILess 宿主。
bool UsesHorizontalArrowSelection();
// 直接辅助码下用引导键进入末尾辅助码：Server 发来了生效的引导键（DirectHelpcodeEndTriggerChanged）、协商过
// CompositionRestore（改写后的输入串要靠它的回复落地），且不是 UILess 宿主。
bool UsesDirectHelpcodeEndTrigger();
// 翻页键触发辅助码：Server 发来了生效的翻页键分组（PagingHelpcodeKeysChanged）、协商过 CompositionRestore（字母和退格的
// 结果要靠它的回复落地），且不是 UILess 宿主。
bool UsesPagingHelpcodeTrigger();
bool SupportsCaretStateIndicator();
bool SupportsLanguageSwitchTarget();
// Configured pair for the language-switch hotkeys. New Servers announce
// LanguageSwitchTarget; without it the default-language/English toggle wins.
FanyImeMultilingualInput::Target GetEffectiveLanguageSwitchTarget();
bool SupportsInputStateShortcuts();
// The Server negotiated FanyImeProtocol::FocusFieldAttestation.
bool SupportsFocusFieldAttestation();
void SendVoiceInsertReceipt(std::uint64_t receipt, bool accepted);
// Records this thread's focused TSF document: whether it takes text and whether
// it is another field than the last one reported (a new serial). Sends
// FocusFieldState when it changed and the focus session is already fenced;
// otherwise the next activation sends it. No-op without the capability.
void UpdateNamedpipeFocusField(bool editable, bool newField);
// Sends the recorded state if the current fenced focus token has not seen it.
void FlushNamedpipeFocusField();
bool FlushNamedpipeFocusSessionReset();
bool FlushNamedpipeImeDeactivation(uint64_t focusToken = 0);

//
// For shared memory
//
int WriteDataToSharedMemory(           //
    UINT keycode,                      // VkCode
    WCHAR wch,                         // Unicode character converted from vkcode
    UINT modifiers_down,               //
    const int point[2],                //
    int pinyin_length,                 //
    const std::wstring &pinyin_string, //
    UINT write_flag                    //
);
KeyEventSendResult SendKeyEventToUIProcess(_Out_opt_ uint64_t *requestId = nullptr, unsigned inputStateAction = 0);
void DebugTsfKeyLatency(_In_z_ const wchar_t *stage, uint64_t requestId, double elapsedMs, HRESULT result);
void DebugTsfIssue47(_In_z_ const wchar_t *stage, uint64_t requestId, UINT code, WCHAR wch, UINT category,
                     UINT function, int eaten, BOOL composing, size_t virtualKeyLength, HRESULT result,
                     uint64_t correlationToken = 0);
void QueueTsfDiagnosticLog(const std::wstring &line);
// Game-host troubleshooting: `event` plus the host process and the calling GUI thread's
// foreground/focus/caret windows. Window state only, never text. No-op while TSF diagnostics are off.
void QueueTsfHostWindowDiagnostic(_In_z_ const wchar_t *event, const std::wstring &detail);
int SendHideCandidateWndEventToUIProcess();
int SendShowCandidateWndEventToUIProcess();
int SendMoveCandidateWndEventToUIProcess();
int SendLangbarRightClickEventToUIProcess(const RECT *prcArea);
int SendIMEActivationEventToUIProcessViaNamedPipe();
int SendIMEDeactivationEventToUIProcessViaNamedPipe();
int SendClientActivatedEventToServerViaNamedPipe(uint64_t focusToken);
int SendClientDeactivatedEventToServerViaNamedPipe(uint64_t focusToken = 0);
int SendClientSuspendedEventToServerViaNamedPipe();
int SendIMEStatusSnapshotToUIProcessViaNamedPipe(bool kbdIsOpen, bool fullwidthIsOpen, bool puncIsOpen,
                                                 bool assertsFocusOwnership = false);
int SendIMEStatusEventToUIProcessViaNamedPipe(bool kbdIsOpen, bool fullwidthIsOpen, bool puncIsOpen);
// Explicit user width toggle for the active language: keycode is the resulting
// width, wch is 1 for Japanese / 0 for Chinese. Never used for automatic syncs.
int SendFullwidthPreferenceEventToUIProcessViaNamedPipe(bool fullwidth, bool japanese);
// eventType is IMESwitch, PuncSwitch or DoubleSingleByteSwitch. No-op unless
// the Server negotiated FanyImeProtocol::CaretStateIndicator.
int SendCaretStateSwitchEventToUIProcessViaNamedPipe(UINT eventType, bool enabled, POINT anchor, UINT trigger,
                                                     bool capsLockEnabled, bool imeOpen);

bool SendToAuxNamedpipe(const std::wstring &pipeData, bool waitForAcknowledgement = false);
bool VerifyPipeServerIdentity(HANDLE pipe);

//
// For named pipe
//
int WriteDataToNamedPipe(              //
    UINT keycode,                      //
    WCHAR wch,                         //
    UINT modifiers_down,               //
    const int point[2],                //
    int pinyin_length,                 //
    const std::wstring &pinyin_string, //
    UINT write_flag                    //
);
KeyEventSendResult SendKeyEventToUIProcessViaNamedPipe(_Out_opt_ uint64_t *requestId = nullptr,
                                                       unsigned inputStateAction = 0);
int SendHideCandidateWndEventToUIProcessViaNamedPipe();
int SendHideCaretStateEventToUIProcessViaNamedPipe();
int SendShowCandidateWndEventToUIProcessViaNamedPipe();
int SendMoveCandidateWndEventToUIProcessViaNamedPipe();
int SendLangbarRightClickEventToUIProcessViaNamedPipe(const RECT *prcArea);
// When abortTransportOnTimeout is false, a missed reply leaves the pipe up and
// returns a non-TransportUnavailable empty frame for the caller to fall back.
struct FanyImeNamedpipeDataToTsf *TryReadDataFromServerPipeWithTimeout(uint64_t expectedRequestId,
                                                                       bool abortTransportOnTimeout);
// A reply as a commit consumer sees it. A text longer than one packet arrives as
// a CommitLongText reply (engine/contracts/long_commit_text.h) that the read
// path has already reassembled; this maps it back to the reply type it stands
// for (Normal, CommitExactText or NormalVerbatim) and its full text. Any other
// reply is its own msg_type and candidate_string. Call it on the thread that
// read the reply.
struct ServerReplyContent
{
    UINT msgType;
    std::wstring text;
};
ServerReplyContent ResolveServerReply(const struct FanyImeNamedpipeDataToTsf &reply);
// Polls the commit reply for expectedRequestId once without blocking: it only
// consumes frames already in the pipe, and reports the window over once
// deadlineTick (GetTickCount64 domain) has passed. *reply is set for Ready and
// Transport.
CommitReplyWaitStatus TryReadCommitReplySlice(uint64_t expectedRequestId, ULONGLONG deadlineTick,
                                              _Out_ struct FanyImeNamedpipeDataToTsf **reply);
// The committing reply an edit session reads for itself, with the same three
// outcomes as a slice: Ready (a frame waiting in the pipe, or the one a message
// handler fetched), NotReady (nothing yet, pipe healthy) and Transport (a real
// transfer failure, or a request id that can never be answered). It never
// blocks and never waits: the session runs on the host UI thread, so on NotReady
// it returns FANY_S_COMMIT_REPLY_NOT_READY and hands its request back to
// CommitReplyPoller::Poll from its own completion hook, which is what owns the total
// window above. A timeout is deliberately not a transport failure here: the
// request was delivered and the Server may still be answering it.
// blockingWaitMs is 0 for every session the poll owns. A session with no poll
// request to hand back to (a key that reached its session without the message
// window) cannot yield, so it passes FANY_IME_COMMIT_REPLY_SESSION_WAIT_MS and
// keeps the pre-existing bounded single-shot wait, whose timeout is a transport
// failure: never NotReady, because nothing would ever re-run it.
CommitReplyWaitStatus TryReadCommitReplyFromServerPipe(uint64_t expectedRequestId, DWORD blockingWaitMs,
                                                       _Out_ struct FanyImeNamedpipeDataToTsf **reply);
// Puts a reply a message handler already fetched back into the pending-reply
// cache, keyed by the request the edit session will look up. The session that
// applies the key then consumes it without waiting again. Transport failures
// are not cached: the handler settles those itself.
void CacheCommitReplyForEditSession(uint64_t expectedRequestId, const struct FanyImeNamedpipeDataToTsf &reply);

//
// Modifiers:
//     0b00000001: Shift
//     0b00000010: Control
//     0b00000100: Alt
// TODO: Make it able to denote explicit modifiers, e.g. LShift, RShift, we could use left keys
//
namespace Global
{
inline thread_local UINT Keycode = 0;
inline thread_local WCHAR wch = L'\0';
inline thread_local UINT ModifiersDown = 0;
inline thread_local int Point[2] = {100, 100};
inline thread_local int PinyinLength = 0;

// TF_TMF_UIELEMENTENABLEDONLY at ActivateEx, and/or BeginUIElement pbShow=FALSE.
inline thread_local bool HostUiLessMode = false;
inline thread_local bool CandidateUiLessMode = false;
// The host claims to draw candidates but will not (Valve games without the compatibility name), so the
// UI-less declaration is ignored and the Server's candidate window shows. Decided at ActivateEx.
inline thread_local bool IgnoreHostUiLess = false;
inline bool IsUiLessMode()
{
    return HostUiLessMode || CandidateUiLessMode;
}

inline thread_local int firefox_like_cnt = 0; // Apps like firefox, e.g. firefox, zen...
inline thread_local std::wstring current_process_name = L"";

namespace DataFromServerMsgType = FanyImeReplyType;

namespace DataToTsfWorkerThreadMsgType = FanyImeWorkerReplyType;

inline BOOL ResolvePunctuationOpen(BOOL followImeOpen)
{
    switch (hostState.PunctuationLockMode.load(std::memory_order_relaxed))
    {
    case PunctuationLock::AlwaysChinese:
        return TRUE;
    case PunctuationLock::AlwaysEnglish:
        return FALSE;
    default:
        return followImeOpen;
    }
}

inline bool IsPunctuationLocked()
{
    return hostState.PunctuationLockMode.load(std::memory_order_relaxed) != PunctuationLock::Follow;
}

// The compartment only decides whether an idle key is claimed; a key that commits a candidate is
// converted regardless, so the English lock has to be applied to the text as well.
inline bool LockKeepsAsciiPunctuation()
{
    return hostState.PunctuationLockMode.load(std::memory_order_relaxed) == PunctuationLock::AlwaysEnglish;
}

// The Server has no translation to commit for a Japanese composition or in a UI-less host, whatever the switches say.
template <typename Char>
inline bool ServerTakesTranslationKeys(bool japaneseMode, FanyImeTemporaryJapanese::Policy policy, const Char *raw,
                                       std::size_t length)
{
    return !FanyImeTemporaryJapanese::IsMode(japaneseMode, policy, raw, length) && !IsUiLessMode();
}
inline std::atomic_bool ZhuyinCandidateListOpen{false};

// The Server's English-candidates mode as last received by this client.
inline bool EnglishCandidatesActive()
{
    return (::GetTemporaryJapanesePolicy() & FanyImeTemporaryJapanese::EnglishCandidates) != 0;
}

inline BOOL PreferredPunctuationOpen(BOOL imeOpen, bool capsLockEnabled, bool englishCandidates, bool japanese,
                                     bool prefersChinese)
{
    return FollowedPunctuationOpen(imeOpen != FALSE, capsLockEnabled, englishCandidates) && (japanese || prefersChinese)
               ? TRUE
               : FALSE;
}

inline BOOL PreferredPunctuationOpen(BOOL imeOpen, bool capsLockEnabled, bool englishCandidates)
{
    return PreferredPunctuationOpen(imeOpen, capsLockEnabled, englishCandidates,
                                    hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed),
                                    hostState.ManualPunctuation.PrefersChinese());
}

// The punctuation the mode-following paths select; a configured lock still wins. englishCandidates is
// passed explicitly where the caller knows a newer value than the one last received from the Server.
inline BOOL ResolveFollowedPunctuationOpen(BOOL imeOpen, bool englishCandidates)
{
    return ResolvePunctuationOpen(PreferredPunctuationOpen(
        imeOpen, hostState.CapsLockEnabled.load(std::memory_order_relaxed), englishCandidates));
}

inline BOOL ResolveFollowedPunctuationOpen(BOOL imeOpen)
{
    return ResolveFollowedPunctuationOpen(imeOpen, EnglishCandidatesActive());
}
// The field this thread last checked declares a password or PIN input scope.
// Rechecked on the key that starts a composition; KeyEvent packets carry it as
// FanyImePipeFlags::SensitiveField.
inline thread_local bool SensitiveInputField = false;
inline thread_local bool g_connected = false;

} // namespace Global
