#pragma once

#include "InlinePreview.h"
#include "../../../engine/contracts/chinese_ascii_spacing.h"
#include "KeyHandlerEditSession.h"
#include "MetasequoiaIMEBaseStructure.h"
#include "Ipc.h"
#include "DeferredKeyFailurePolicy.h"
#include "ModifierClickWatch.h"
#include "char_classify.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

class CLangBarItemButton;
class CCandidateListUIPresenter;
class CCompositionProcessorEngine;

const DWORD WM_CheckGlobalCompartment = WM_USER;
const DWORD WM_ConnectNamedpipe = WM_USER + 1;
const DWORD WM_DisconnectNamedpipe = WM_USER + 2;
const DWORD WM_ConnectToTsfNamedpipe = WM_USER + 3;
const DWORD WM_IMEActivation = WM_USER + 4;
const DWORD WM_ThreadFocus = WM_USER + 5;
const DWORD WM_UpdateIMEStatus = WM_USER + 6;
const DWORD WM_UpdateDoubleSingleByte = WM_USER + 7;
const DWORD WM_UpdatePuncMode = WM_USER + 8;
const DWORD WM_CommitCandidate = WM_USER + 9;
const DWORD WM_CleanupCandidatePresenter = WM_USER + 10;
const DWORD WM_AsyncFinalizeCandidate = WM_USER + 11;
const DWORD WM_AsyncPunctuationCommit = WM_USER + 12;
const DWORD WM_AsyncNumberCandidateCommit = WM_USER + 13;
const DWORD WM_AsyncServerCandidateKey = WM_USER + 14;
const DWORD WM_IpcWorkerDisconnected = WM_USER + 15;
const DWORD WM_IpcReconnect = WM_USER + 16;
const DWORD WM_IpcSessionDirty = WM_USER + 17;
// lParam of a WM_IpcSessionDirty posted with reset token 0 from another thread:
// resync the composition instead of running the full transport reset.
constexpr LPARAM IPC_SESSION_DIRTY_RESYNC = 1;
const DWORD WM_DrainDeferredKeyDown = WM_USER + 18;
const DWORD WM_InsertText = WM_USER + 19;
const DWORD WM_RefreshLanguageBarTheme = WM_USER + 20;
const DWORD WM_PairedPunctuationCaretMove = WM_USER + 21;
const DWORD WM_RewriteSmartPunctuationViaSendInput = WM_USER + 22;
const DWORD WM_BareShiftRelease = WM_USER + 23;
const DWORD WM_UpdateVoiceComposition = WM_USER + 24;
const DWORD WM_CommitVoiceComposition = WM_USER + 25;
const DWORD WM_CancelVoiceComposition = WM_USER + 26;
const DWORD WM_ApplyPunctuationLock = WM_USER + 27;
const DWORD WM_CommitCandidateAndContinue = WM_USER + 28;
const DWORD WM_AsyncLanguageSwitchMode = WM_USER + 29;
const DWORD WM_SyncCapsLockPunctuation = WM_USER + 30;
const DWORD WM_ApplyUiLessCandidates = WM_USER + 31;
const DWORD WM_ApplyCapsLockEdge = WM_USER + 32;
// Worker CancelComposition: drop the composition without committing, as Esc does.
const DWORD WM_CancelServerComposition = WM_USER + 33;
const DWORD WM_InsertVoiceText = WM_USER + 34;
// The worker dropped a voice insert before it reached the owner thread; the
// receipt (low 32 bits in wParam, high in lParam) is answered "not written"
// from the owner thread, which holds the Main pipe.
const DWORD WM_RejectVoiceInsert = WM_USER + 35;
// The Server's English-candidates mode changed (wParam 1 = on): re-sync the followed punctuation.
const DWORD WM_SyncEnglishCandidatesPunctuation = WM_USER + 36;
// 全半角跟随语言开关变化：按当前 IME 开关同步全角/半角 compartment。
const DWORD WM_SyncCharacterWidthFollowsLanguage = WM_USER + 37;
// A genuine user width toggle was observed; notify the Server so it can update
// the remembered per-language preference (wParam: fullwidth, lParam: Japanese).
const DWORD WM_NotifyFullwidthPreference = WM_USER + 38;
const DWORD WM_ApplyManualPunctuation = WM_USER + 39;
constexpr ULONG_PTR SMART_PUNCTUATION_SENDINPUT_EXTRA_INFO = 0x4D535050u;
constexpr ULONG_PTR PAIRED_PUNCTUATION_SENDINPUT_EXTRA_INFO = 0x4D535051u;
// Synthetic input that this tip generates carries a marker meaning "this tip
// generated the event": the key sinks and the bare-Shift hook must pass it
// straight through, or the synthetic arrow re-enters our own direction-key
// handling instead of reaching the application. Two things are synthesized:
// the paired-punctuation caret move, and the smart-punctuation rewrite in
// hosts whose text store cannot be edited in place.
constexpr bool IsSelfGeneratedSendInputExtraInfo(ULONG_PTR extraInfo)
{
    return extraInfo == SMART_PUNCTUATION_SENDINPUT_EXTRA_INFO || extraInfo == PAIRED_PUNCTUATION_SENDINPUT_EXTRA_INFO;
}
// Payload shared by the NeedToCreateWord and CompositionRestored replies:
//   remaining_raw \t committed_word \t display_preedit [\t caret]
// The caret is an optional decimal offset into remaining_raw; omitting it means
// "caret at the end", which is what a legacy three-field payload meant.
struct CreatingWordPayload
{
    std::wstring remaining_raw;
    std::wstring word;
    std::wstring display_preedit;
    bool has_caret = false;
    size_t caret = 0;
};

inline bool ParseCreatingWordPayload(const std::wstring &data, CreatingWordPayload &payload)
{
    const size_t separator = data.find(L'\t');
    if (separator == std::wstring::npos)
    {
        return false;
    }
    payload.remaining_raw = data.substr(0, separator);
    const std::wstring rest = data.substr(separator + 1);
    const size_t second_separator = rest.find(L'\t');
    if (second_separator == std::wstring::npos)
    {
        payload.word = rest;
        return true;
    }
    payload.word = rest.substr(0, second_separator);
    const std::wstring tail = rest.substr(second_separator + 1);
    const size_t third_separator = tail.find(L'\t');
    if (third_separator == std::wstring::npos)
    {
        payload.display_preedit = tail;
        return true;
    }
    payload.display_preedit = tail.substr(0, third_separator);
    const std::wstring caret_text = tail.substr(third_separator + 1);
    if (caret_text.empty())
    {
        return true;
    }
    // A raw pinyin offset fits easily in nine digits; anything longer is a
    // malformed frame rather than a caret to obey.
    if (caret_text.size() > 9)
    {
        return false;
    }
    size_t caret = 0;
    for (const wchar_t ch : caret_text)
    {
        if (ch < L'0' || ch > L'9')
        {
            return false;
        }
        caret = caret * 10 + static_cast<size_t>(ch - L'0');
    }
    payload.has_caret = true;
    payload.caret = caret;
    return true;
}
constexpr ULONGLONG SMART_PUNCTUATION_REPEAT_INTERVAL_MS = 2000;
// The SendInput rewrite is posted from inside the edit session and normally
// runs on the very next pass through the message loop. Anything slower than
// this means other input has had time to move the caret, and the synthetic
// Backspace would land on text the user typed since.
constexpr ULONGLONG SMART_PUNCTUATION_SENDINPUT_TIMEOUT_MS = 500;
constexpr UINT_PTR TIMER_CONNECT_ALL_NAMEDPIPE = 1;
constexpr UINT_PTR TIMER_CONNECT_TO_TSF_NAMEDPIPE = 2;
constexpr UINT_PTR TIMER_REFRESH_LANG_BAR_THEME = 3;
constexpr UINT_PTR TIMER_DEFERRED_FOCUS_LOSS = 4;
constexpr UINT_PTR TIMER_FOCUS_STATUS_RESEND = 5;
constexpr UINT_PTR TIMER_PAIRED_PUNCTUATION_CARET = 6;
constexpr UINT_PTR TIMER_FOCUS_CARET_STATE = 7;
// Re-arms a committing key's reply poll between slices. The wake-up must be a
// timer, not a message posted to self: GetMessage only generates WM_PAINT and
// WM_TIMER while the thread queue is empty, so a self-posted re-dispatch keeps
// the queue non-empty for the whole window and defers every paint the host is
// waiting on (measured: zero WM_PAINT and zero WM_TIMER during a one-second
// re-post loop, all of them delivered the moment it drained). WM_TIMER ranks
// below WM_PAINT, so with a timer the host repaints between slices.
// The id must not collide with the constants above.
constexpr UINT_PTR TIMER_COMMIT_REPLY_POLL = 8;
constexpr UINT COMMIT_REPLY_POLL_INTERVAL_MS = 1;
// Runs after the focus status resend and the reconnect it may trigger, so the
// Server has activated this client before the badge request arrives.
constexpr UINT FOCUS_CARET_STATE_DELAY_MS = 120;
// （〈《“‘ and their closing halves are all Shift chords. An arrow key that
// arrives while Shift is still physically down reads as Shift+Arrow, so the
// host extends the selection over the closing punctuation instead of stepping
// past it. The move waits for the chord to be released, re-checking this often.
constexpr UINT PAIRED_PUNCTUATION_CARET_RETRY_MS = 15;
// A key held down forever must not leave a timer running or fire a caret move
// into text the user has since typed by other means.
constexpr ULONGLONG PAIRED_PUNCTUATION_CARET_TIMEOUT_MS = 2000;
// Bounds the burst emitted after a long deferral.
constexpr int PAIRED_PUNCTUATION_CARET_MAX_STEPS = 8;
constexpr size_t PAIRED_PUNCTUATION_MAX_DEPTH = 16;
constexpr UINT FOCUS_LOSS_DEFER_MS = 300;
// Chromium hosts fire a burst of OnSetFocus per window switch; coalesce them
// into one resend instead of one packet per callback.
constexpr UINT FOCUS_STATUS_RESEND_DELAY_MS = 50;
LRESULT CALLBACK CMetasequoiaIME_WindowProc(HWND wndHandle, UINT uMsg, WPARAM wParam, LPARAM lParam);

class CMetasequoiaIME : public ITfTextInputProcessorEx,
                        public ITfThreadMgrEventSink,
                        public ITfTextEditSink,
                        public ITfKeyEventSink,
                        public ITfCompositionSink,
                        public ITfDisplayAttributeProvider,
                        public ITfActiveLanguageProfileNotifySink,
                        public ITfThreadFocusSink,
                        public ITfFunctionProvider,
                        public ITfFnGetPreferredTouchKeyboardLayout
{
    friend class CCompositionProcessorEngine;
    friend class CKeyHandlerEditSession;
    // Needs _IsComposing() to tell a host's transient context-view teardown apart
    // from a real end of composition.
    friend class CCandidateListUIPresenter;

  public:
    CMetasequoiaIME();
    ~CMetasequoiaIME();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, _Outptr_ void **ppvObj);
    STDMETHODIMP_(ULONG) AddRef(void);
    STDMETHODIMP_(ULONG) Release(void);

    // ITfTextInputProcessor
    STDMETHODIMP Activate(ITfThreadMgr *pThreadMgr, TfClientId tfClientId)
    {
        return ActivateEx(pThreadMgr, tfClientId, 0);
    }
    // ITfTextInputProcessorEx
    STDMETHODIMP ActivateEx(ITfThreadMgr *pThreadMgr, TfClientId tfClientId, DWORD dwFlags);
    STDMETHODIMP Deactivate();

    // ITfThreadMgrEventSink
    STDMETHODIMP OnInitDocumentMgr(_In_ ITfDocumentMgr *pDocMgr);
    STDMETHODIMP OnUninitDocumentMgr(_In_ ITfDocumentMgr *pDocMgr);
    STDMETHODIMP OnSetFocus(_In_ ITfDocumentMgr *pDocMgrFocus, _In_ ITfDocumentMgr *pDocMgrPrevFocus);
    STDMETHODIMP OnPushContext(_In_ ITfContext *pContext);
    STDMETHODIMP OnPopContext(_In_ ITfContext *pContext);

    // ITfTextEditSink
    STDMETHODIMP OnEndEdit(__RPC__in_opt ITfContext *pContext, TfEditCookie ecReadOnly,
                           __RPC__in_opt ITfEditRecord *pEditRecord);

    // ITfKeyEventSink
    STDMETHODIMP OnSetFocus(BOOL fForeground);
    STDMETHODIMP OnTestKeyDown(ITfContext *pContext, WPARAM wParam, LPARAM lParam, BOOL *pIsEaten);
    STDMETHODIMP OnKeyDown(ITfContext *pContext, WPARAM wParam, LPARAM lParam, BOOL *pIsEaten);
    STDMETHODIMP OnTestKeyUp(ITfContext *pContext, WPARAM wParam, LPARAM lParam, BOOL *pIsEaten);
    STDMETHODIMP OnKeyUp(ITfContext *pContext, WPARAM wParam, LPARAM lParam, BOOL *pIsEaten);
    STDMETHODIMP OnPreservedKey(ITfContext *pContext, REFGUID rguid, BOOL *pIsEaten);

    // ITfCompositionSink
    STDMETHODIMP OnCompositionTerminated(TfEditCookie ecWrite, _In_ ITfComposition *pComposition);

    // ITfDisplayAttributeProvider
    STDMETHODIMP EnumDisplayAttributeInfo(__RPC__deref_out_opt IEnumTfDisplayAttributeInfo **ppEnum);
    STDMETHODIMP GetDisplayAttributeInfo(__RPC__in REFGUID guidInfo,
                                         __RPC__deref_out_opt ITfDisplayAttributeInfo **ppInfo);

    // ITfActiveLanguageProfileNotifySink
    STDMETHODIMP OnActivated(_In_ REFCLSID clsid, _In_ REFGUID guidProfile, _In_ BOOL isActivated);

    // ITfThreadFocusSink
    STDMETHODIMP OnSetThreadFocus();
    STDMETHODIMP OnKillThreadFocus();

    // ITfFunctionProvider
    STDMETHODIMP GetType(__RPC__out GUID *pguid);
    STDMETHODIMP GetDescription(__RPC__deref_out_opt BSTR *pbstrDesc);
    STDMETHODIMP GetFunction(__RPC__in REFGUID rguid, __RPC__in REFIID riid, __RPC__deref_out_opt IUnknown **ppunk);

    // ITfFunction
    STDMETHODIMP GetDisplayName(_Out_ BSTR *pbstrDisplayName);

    // ITfFnGetPreferredTouchKeyboardLayout, it is the Optimized layout feature.
    STDMETHODIMP GetLayout(_Out_ TKBLayoutType *ptkblayoutType, _Out_ WORD *pwPreferredLayoutId);

    // CClassFactory factory callback
    static HRESULT CreateInstance(_In_ IUnknown *pUnkOuter, REFIID riid, _Outptr_ void **ppvObj);

    // utility function for thread manager.
    ITfThreadMgr *_GetThreadMgr()
    {
        return _pThreadMgr;
    }
    TfClientId _GetClientId()
    {
        return _tfClientId;
    }
    bool _IsServerUnavailableFallbackActive() const;

    // functions for the composition object.
    void _SetComposition(_In_ ITfComposition *pComposition);
    // A result output requests strict language-switch handling: retain a refused composition
    // for the existing failure reset instead of relinquishing its ownership.
    // countStatistics is false on the cancel exit, which commits nothing; a
    // discardPreview exit is never counted either. In both cases the composition
    // range may still cover host text outside the preedit.
    void _TerminateComposition(TfEditCookie ec, _In_ ITfContext *pContext, BOOL discardPreview = FALSE,
                               _Out_opt_ HRESULT *endResult = nullptr, bool countStatistics = true);
    void _SaveCompositionContext(_In_ ITfContext *pContext);
    // Reads the committed text of a terminating composition and queues one
    // statistics event for it. Safe to call from both composition exits; only
    // the first observer captures, and any failure is silent. With deferredCounts
    // the event is not queued: the caller queues it once the end succeeded, and
    // the return value says whether anything was captured.
    bool _CaptureCompositionStats(TfEditCookie ec, _In_ ITfComposition *pComposition,
                                  _Out_opt_ MsimeStats::CharClassCounts *deferredCounts = nullptr);

    // key event handlers for composition/candidate/phrase common objects.
    HRESULT _HandleComplete(TfEditCookie ec, _In_ ITfContext *pContext);
    HRESULT _HandleCompleteCommitFirst(TfEditCookie ec, _In_ ITfContext *pContext, bool requireSuccessfulEnd = false);
    HRESULT _HandleCancel(TfEditCookie ec, _In_ ITfContext *pContext);
    HRESULT _HandleEscapeCancel(TfEditCookie ec, _In_ ITfContext *pContext, uint64_t requestId);
    // 多行候选（多行快捷短语）不借组合提交：先结束组合，再按行写进文档。
    HRESULT _CommitMultilineCandidate(TfEditCookie ec, _In_ ITfContext *pContext, const std::wstring &text);
    HRESULT _WriteTextAtSelection(TfEditCookie ec, _In_ ITfContext *pContext, const std::wstring &text);
    HRESULT _HandleToogleIMEMode(TfEditCookie ec, _In_ ITfContext *pContext);
    void _ClearCreatingWordState();
    HRESULT _HandleInsertText(TfEditCookie ec, _In_ ITfContext *pContext, std::wstring_view text,
                              bool requireConfirmedWrite = false, _Out_opt_ bool *written = nullptr);
    HRESULT _HandleLanguageSwitchMode(TfEditCookie ec, _In_ ITfContext *pContext, UINT code,
                                      const std::wstring &payload);
    HRESULT _HandleCommitCandidateAndContinue(TfEditCookie ec, _In_ ITfContext *pContext, const std::wstring &payload);
    HRESULT _HandleUpdateVoiceComposition(TfEditCookie ec, _In_ ITfContext *pContext, const std::wstring &text);
    HRESULT _HandleCommitVoiceComposition(TfEditCookie ec, _In_ ITfContext *pContext, const std::wstring &text);
    HRESULT _HandleCancelVoiceComposition(TfEditCookie ec, _In_ ITfContext *pContext);

    // key event handlers for composition object.
    HRESULT _HandleCompositionInput(TfEditCookie ec, _In_ ITfContext *pContext, WCHAR wch, uint64_t requestId);
    HRESULT _HandleCompositionFinalize(TfEditCookie ec, _In_ ITfContext *pContext, BOOL fCandidateList);
    HRESULT _HandleCompositionConvert(TfEditCookie ec, _In_ ITfContext *pContext, BOOL isWildcardSearch);
    HRESULT _HandleCompositionBackspace(TfEditCookie ec, _In_ ITfContext *pContext, uint64_t requestId);
    // Ctrl+Backspace: the Server deletes one input unit and the composition is
    // rebuilt from its authoritative CompositionRestored payload. Hosts that
    // cannot apply that payload fall back to the single-character deletion.
    HRESULT _HandleCompositionBackspaceSegment(TfEditCookie ec, _In_ ITfContext *pContext, uint64_t requestId);
    // Rebuild the composition from a creating-word payload: keystroke buffer,
    // accumulated word, preedit and caret. Used both when a selection continues a
    // word (NeedToCreateWord) and when the Server retracts it
    // (CompositionRestored).
    HRESULT _ApplyCreatingWordPayload(TfEditCookie ec, _In_ ITfContext *pContext, const CreatingWordPayload &payload);
    // Applies a Server-driven composition rebuild carried by an asynchronous
    // candidate-key request. The payload is the ordinary creating-word frame.
    HRESULT _HandleApplyCompositionRestore(TfEditCookie ec, _In_ ITfContext *pContext, const std::wstring &payload);
    HRESULT _HandleCompositionDelete(TfEditCookie ec, _In_ ITfContext *pContext, uint64_t requestId);
    HRESULT _HandleCompositionArrowKey(TfEditCookie ec, _In_ ITfContext *pContext, KEYSTROKE_FUNCTION keyFunction,
                                       uint64_t requestId = FANY_IME_NO_REQUEST_ID);
    // Ctrl+Left / Ctrl+Right: the Server moves the caret by one input unit and
    // answers with the authoritative caret. Hosts that cannot apply that reply
    // fall back to the single-character move.
    HRESULT _HandleCompositionArrowKeySegment(TfEditCookie ec, _In_ ITfContext *pContext,
                                              KEYSTROKE_FUNCTION keyFunction, uint64_t requestId);
    // Place the TSF selection at the engine's rendered caret. Shared by the
    // plain arrow move and the Server-driven unit jump.
    HRESULT _SetCompositionCaretSelection(TfEditCookie ec, _In_ ITfContext *pContext);
    HRESULT _HandleCompositionPunctuation(TfEditCookie ec, _In_ ITfContext *pContext, UINT code, WCHAR wch,
                                          uint64_t requestId, const std::wstring &prefetchedText,
                                          bool prefetchedVerbatim = false);
    // Character immediately before the caret / composition start (0 if unavailable).
    WCHAR _GetPrecedingDocumentChar(TfEditCookie ec, _In_ ITfContext *pContext);
    // The characters immediately before the caret / composition start, oldest
    // first, up to `count`. Returns how many were actually read; a shallow text
    // store accepts the shift but exposes nothing, which reads back as 0.
    int _GetPrecedingDocumentChars(TfEditCookie ec, _In_ ITfContext *pContext, _Out_writes_(count) WCHAR *buffer,
                                   int count);
    // Character immediately after the caret (0 if unavailable). Only meaningful
    // outside a composition.
    WCHAR _GetFollowingDocumentChar(TfEditCookie ec, _In_ ITfContext *pContext);
    // Shadow first, document read as the fallback. See _smartPunctuationShadowChar.
    WCHAR _GetPrecedingCharForSmartPunctuation(TfEditCookie ec, _In_ ITfContext *pContext);

    // Paired punctuation: the closing half is committed together with the
    // opening half and the caret then steps back between them, so every pair
    // still waiting to be closed is tracked. Pressing the closing half steps
    // over the existing one instead of typing a second.
    static WCHAR _GetPairedPunctuationClosingFor(WCHAR opening);
    void _PushPairedPunctuation(WCHAR opening, WCHAR closing, bool requiresReadback = false);
    void _ClearPairedPunctuationStack();
    bool _TryStepOverPairedPunctuation(TfEditCookie ec, _In_ ITfContext *pContext, WCHAR closing);
    // True while the composition is a single Japanese bracket key with its
    // candidate list open and paired punctuation applies to this host.
    bool _IsPairedJapaneseBracketComposition();
    // Replaces that composition with `text` (the chosen bracket plus whatever
    // was committed with it), completing or stepping over pairs. The caret has
    // to be right before anything else is written, so it moves inside this edit
    // session; only a pair that ends the commit uses the deferred arrow key.
    HRESULT _CommitBracketTextWithPairs(TfEditCookie ec, _In_ ITfContext *pContext, const std::wstring &text,
                                        bool compositionFollows);
    bool _TryOpenPairInSession(TfEditCookie ec, _In_ ITfContext *pContext, WCHAR opening, WCHAR closing);
    bool _TryStepOverPairInSession(TfEditCookie ec, _In_ ITfContext *pContext);
    void _NoteKeyForPairedPunctuation(UINT code);
    void _QueuePairedPunctuationCaretMove(int delta);
    void _RunPairedPunctuationCaretMove();
    void _CancelPairedPunctuationCaretMove();

    // Smart punctuation: backspacing the ASCII punctuation we just committed
    // means that form was unwanted, so the spot stays on Chinese punctuation.
    std::wstring _ResolveSmartPunctuation(WCHAR wch, WCHAR precedingChar);
    // Reversible conversion: a space after the just-committed Chinese
    // punctuation converts it to ASCII, and the same punctuation key right
    // after the conversion reverts it. Both run inside an edit session; the
    // key sinks only consult this state to decide whether to claim the key.
    // Key-claim predicates. These answer "may this key be eaten?", never
    // "may the pending state survive?" — the latter must use the key's
    // classification result, so an unclaimed passthrough key still clears it.
    bool _CanInterceptSmartPunctuationConvert();
    bool _CanInterceptSmartPunctuationRevert(WCHAR wch);
    void _ClearSmartPunctuationAction();
    void _NoteCommittedChinesePunctuation(const std::wstring &committedText, bool autoClosedPair, WCHAR beforeChar,
                                          WCHAR key);
    void _WriteDirectSmartPunctuationState(WCHAR triggerKey, WCHAR chinese, WCHAR ascii, WCHAR beforeChar);
    HRESULT _RequestSmartPunctuationEditSession(_In_ ITfContext *pContext, WCHAR wch, KEYSTROKE_FUNCTION function,
                                                uint64_t expectedFocusGeneration);
    HRESULT _ExecuteSmartPunctuationAction(TfEditCookie ec, _In_ ITfContext *pContext, WCHAR wch,
                                           KEYSTROKE_FUNCTION function);
    // Replaces the character immediately left of the caret inside the document.
    // The range must read back as `expected` first: a host whose text store
    // holds no committed text (terminals, proxy stores) accepts the shift but
    // exposes nothing, and there SetText would report success while the screen
    // keeps the old character. Returns false in that case, document untouched.
    bool _RewritePrecedingCharInPlace(TfEditCookie ec, _In_ ITfContext *pContext, WCHAR expected, WCHAR replacement);
    // Host-agnostic fallback for those stores: one synthetic Backspace plus the
    // replacement character, posted so it runs after the current key finishes.
    // This is how the feature worked before the edit session existed; it is the
    // only thing that reaches what a terminal has already written to its pty.
    bool _QueueSmartPunctuationSendInputRewrite(WCHAR replacement);
    void _RunSmartPunctuationSendInputRewrite();
    void _CancelSmartPunctuationSendInputRewrite();
    // Terminal fallback when the smart-punctuation edit session could not be
    // requested at all: write the key's own character back so it is not lost.
    HRESULT _ExecuteSmartPunctuationFallback(TfEditCookie ec, _In_ ITfContext *pContext, WCHAR wch,
                                             KEYSTROKE_FUNCTION function);
    // Commit-time fingerprint: the character that preceded the punctuation. A
    // mismatch means the caret was moved onto historical text that looks the
    // same as the spot just committed.
    bool _SmartPunctuationFingerprintMatches(TfEditCookie ec, _In_ ITfContext *pContext, WCHAR beforeChar);
    void _NoteKeyForSmartPunctuation(UINT code, WCHAR wch, bool isEaten, KEYSTROKE_FUNCTION function);
    void _UpdateSmartPunctuationShadow(UINT code, WCHAR wch, bool isEaten);
    void _InvalidateSmartPunctuationShadow();
    HRESULT _HandleCompositionDoubleSingleByte(TfEditCookie ec, _In_ ITfContext *pContext, WCHAR wch);

    // 中英文间加空格（ChineseAsciiSpacingChanged）：上屏文字与文档前后文字的交界在这里补。规则在
    // engine/contracts/chinese_ascii_spacing.h；Server 只管同一次上屏内部。
    bool _IsChineseAsciiSpacingActive() const;
    // 读 anchor 一侧（before 为真是起点之前，否则是终点之后）紧挨着的字符。只动 anchor 的副本。
    FanyImeChineseAsciiSpacing::Neighbor _ReadChineseAsciiSpacingNeighbor(TfEditCookie ec, _In_ ITfContext *pContext,
                                                                          _In_ ITfRange *anchor, bool before);
    // 要写在 target（选区或组合）位置的 text 首尾各补不补空格，左边读不到时用 _chineseAsciiSpacingMemory。
    FanyImeChineseAsciiSpacing::Padding _DecideChineseAsciiSpacing(TfEditCookie ec, _In_ ITfContext *pContext,
                                                                   _In_ ITfRange *target, std::wstring_view text);
    // 组合正常结束（候选上屏、回车上屏原文、切换中英文上屏）之前，按两侧文字给组合文字补空格并记下结果。
    // 返回 false 表示补空格的 SetText 让宿主重入结束了这个组合，调用方不能再碰它。
    bool _ApplyChineseAsciiSpacingBeforeCommit(TfEditCookie ec, _In_ ITfContext *pContext,
                                               _In_ ITfComposition *composition);
    // 记下刚写进文档的文字的最后一个字符，供读不到文档的宿主下次上屏时判断左边。
    void _RememberChineseAsciiSpacingText(std::wstring_view written);
    void _ForgetChineseAsciiSpacingMemory();
    // 每个按键都过一遍：透传给宿主的可打印字符记下它的类别，光标键、删除、回车与其他控制键作废记录。
    void _NoteKeyForChineseAsciiSpacing(UINT code, WCHAR wch, bool isEaten);

    // key event handlers for candidate object.
    HRESULT _HandleCandidateFinalize(TfEditCookie ec, _In_ ITfContext *pContext, uint64_t requestId,
                                     const std::wstring &prefetchedText);
    HRESULT _HandleCandidateFinalizeForVKReturn(TfEditCookie ec, _In_ ITfContext *pContext);
    HRESULT _HandleCandidateConvert(TfEditCookie ec, _In_ ITfContext *pContext, uint64_t requestId,
                                    const std::wstring &prefetchedText);
    HRESULT _HandleCandidateArrowKey(TfEditCookie ec, _In_ ITfContext *pContext, _In_ KEYSTROKE_FUNCTION keyFunction,
                                     uint64_t requestId = FANY_IME_NO_REQUEST_ID);
    HRESULT _HandleCandidateSelectByNumber(TfEditCookie ec, _In_ ITfContext *pContext, _In_ UINT uCode,
                                           uint64_t requestId, const std::wstring &prefetchedText);

    BOOL _IsSecureMode(void)
    {
        return (_dwActivateFlags & TF_TMAE_SECUREMODE) ? TRUE : FALSE;
    }
    BOOL _IsComLess(void)
    {
        return (_dwActivateFlags & TF_TMAE_COMLESS) ? TRUE : FALSE;
    }
    BOOL _IsStoreAppMode(void)
    {
        return (_dwActivateFlags & TF_TMF_IMMERSIVEMODE) ? TRUE : FALSE;
    }
    // Host requested UILess (games / fullscreen / console): only ITfUIElement
    // data is allowed — never an IME-owned HWND.
    BOOL _IsUiLessMode(void)
    {
        return (_dwActivateFlags & TF_TMF_UIELEMENTENABLEDONLY) ? TRUE : FALSE;
    }

    CCompositionProcessorEngine *GetCompositionProcessorEngine()
    {
        return (_pCompositionProcessorEngine);
    };

    // Async TSF edit sessions may be granted after a focus transition. Bind
    // every text-producing session to the exact focus token that scheduled it
    // so an old worker/key message cannot commit into the next document.
    uint64_t _CaptureFocusSessionToken() const;
    bool _IsFocusSessionCurrent(uint64_t focusToken, _In_opt_ ITfContext *expectedContext = nullptr) const;
    uint64_t _CaptureCompositionEpoch() const;
    bool _IsCompositionEpochCurrent(uint64_t compositionEpoch) const;
    bool _IsCompositionCurrent(_In_opt_ ITfComposition *expectedComposition) const;
    static bool _IsSameComObject(_In_opt_ IUnknown *left, _In_opt_ IUnknown *right);
    void _DebugCompositionRecovery(_In_z_ const WCHAR *reason, HRESULT hr) const;
    bool _IsLocalSessionResetCurrent(UINT resetToken) const;
    void _CompleteLocalSessionReset(UINT resetToken);
    // Discards the queued keys and the composition after a failure: Resync
    // cancels locally and clears the Server composition on the current focus
    // token, Transport runs the full reset, Offline keeps the local composition.
    void _ResetSessionAfterFailure(DeferredKeyFailureKind kind);
    bool _IsDeferredKeyReplayCurrent(uint64_t replayToken, uint64_t focusGeneration,
                                     _In_opt_ ITfContext *expectedContext) const;
    void _CompleteDeferredKeyReplay(uint64_t replayToken);
    // The in-flight key could not be applied: drop it (never hand it back or
    // resend it) and discard what DeferredKeyFailurePolicy.h says the reason
    // costs.
    void _FailDeferredKey(uint64_t replayToken, DeferredKeyFailureReason reason);
    // Hands a committing key whose reply has not arrived back to
    // _PollCommitReply, resuming the window the request already started so
    // TIMER_COMMIT_REPLY_POLL picks it up again. Called from the edit session
    // itself, because that is the only place that runs both when the session is
    // granted synchronously and when it is granted asynchronously. A request
    // that cannot be kept alive is dropped as unanswered, the same cost the
    // poll's own end-of-window failure takes.
    // Public, unlike the rest of the reply-poll internals: one of its callers,
    // CPunctuationCommitEditSession, is defined in an anonymous namespace in
    // MetasequoiaIME_AsyncRequests.cpp, so a friend declaration here could not
    // name it.
    void _HandOffUnreadyCommitReply(uint64_t requestId, uint64_t deferredReplayToken, UINT message,
                                    ULONGLONG commitReplyDeadlineTick, UINT code, WCHAR wch,
                                    KEYSTROKE_FUNCTION keystrokeFunction, const std::wstring &prefetchedText,
                                    uint64_t focusToken, uint64_t compositionEpoch);
    // The committing sessions record, for the length of their key handler, which
    // poll message owns the request they apply (0 when none does), so the reply
    // read inside the handler knows whether a not-ready reply can be handed back.
    // Returns the previous value for the caller to restore.
    UINT _ExchangeSessionCommitReplyMessage(UINT commitReplyMessage)
    {
        const UINT previous = _sessionCommitReplyMessage;
        _sessionCommitReplyMessage = commitReplyMessage;
        return previous;
    }
    // How long the running session's own commit-reply read may block: 0 when its
    // request can be handed back to _PollCommitReply, otherwise the bounded
    // single-shot wait (FANY_IME_COMMIT_REPLY_SESSION_WAIT_MS) a session with
    // nothing to hand back to has always had.
    DWORD _SessionCommitReplyWaitMs() const;

    // comless helpers
    static HRESULT CMetasequoiaIME::CreateInstance(REFCLSID rclsid, REFIID riid, _Outptr_result_maybenull_ LPVOID *ppv,
                                                   _Out_opt_ HINSTANCE *phInst, BOOL isComLessMode);
    static HRESULT CMetasequoiaIME::ComLessCreateInstance(REFGUID rclsid, REFIID riid,
                                                          _Outptr_result_maybenull_ void **ppv,
                                                          _Out_opt_ HINSTANCE *phInst);
    static HRESULT CMetasequoiaIME::GetComModuleName(REFGUID rclsid, _Out_writes_(cchPath) WCHAR *wchPath,
                                                     DWORD cchPath);

    static void IpcWorkerThread(CMetasequoiaIME *pIME);
    void _QueuePendingServerCandidate(UINT msgType, _In_z_ const WCHAR *pCandidateString);
    bool _TakePendingServerCandidate(_Out_ UINT *pMsgType, _Out_ std::wstring *pCandidateString);
    void _ScheduleCandidatePresenterCleanup(_In_ CCandidateListUIPresenter *pPresenter);
    void _DrainPendingCandidatePresenterCleanup();

  private:
    // functions for the composition object.
    HRESULT _HandleCompositionInputWorker(_In_ CCompositionProcessorEngine *pCompositionProcessorEngine,
                                          TfEditCookie ec, _In_ ITfContext *pContext, uint64_t requestId,
                                          bool expectWorkerUiLessPush = false);
    HRESULT _CreateAndStartCandidate(_In_ CCompositionProcessorEngine *pCompositionProcessorEngine, TfEditCookie ec,
                                     _In_ ITfContext *pContext);
    HRESULT _HandleCandidateWorker(TfEditCookie ec, _In_ ITfContext *pContext, uint64_t requestId,
                                   const std::wstring &prefetchedText);

    struct AsyncKeyRequest
    {
        UINT message = 0;
        UINT code = 0;
        WCHAR wch = L'\0';
        uint64_t requestId = UINT64_MAX;
        uint64_t focusToken = 0;
        uint64_t compositionEpoch = 0;
        uint64_t deferredReplayToken = 0;
        // Which key function the edit session must run. WM_AsyncFinalizeCandidate
        // carries the two finalize variants as well as the bare convert it was
        // built for, so the classification travels with the request instead of
        // being re-derived from the key.
        KEYSTROKE_FUNCTION keystrokeFunction = FUNCTION_FINALIZE_CANDIDATELIST;
        std::wstring prefetchedText;
        // End of the cooperative commit-reply window (GetTickCount64 domain),
        // 0 until the first slice starts it. Kept on the request so a re-posted
        // slice resumes the same window instead of restarting it.
        ULONGLONG commitReplyDeadlineTick = 0;
    };
    // Bound on _pendingAsyncKeyMessages. Every path that takes a fresh slot,
    // posting a key or a session handing its request back, checks it.
    static constexpr size_t kMaxPendingAsyncKeys = 64;
    bool _PostAsyncKeyRequest(UINT message, UINT code, WCHAR wch, uint64_t requestId, std::wstring prefetchedText = {},
                              uint64_t expectedFocusToken = 0, uint64_t expectedCompositionEpoch = 0,
                              uint64_t deferredReplayToken = 0,
                              KEYSTROKE_FUNCTION keystrokeFunction = FUNCTION_FINALIZE_CANDIDATELIST);
    bool _TakeAsyncKeyRequest(UINT message, UINT token, _Out_ AsyncKeyRequest &request);
    // One slice of a committing key's reply wait. The wait runs on the host UI
    // thread, so instead of blocking for the whole window this polls without
    // blocking, re-queues the request on "not ready", and returns false so the
    // handler yields the message pump. A request that is behind an older
    // waiting commit yields without reading, so commits settle in send order.
    // Returns true with *receivedData set to the reply or to a
    // TransportUnavailable frame.
    bool _PollCommitReply(UINT message, UINT token, _Inout_ AsyncKeyRequest &request,
                          _Outptr_result_maybenull_ FanyImeNamedpipeDataToTsf **receivedData);
    // Puts a request back in the table and wakes the poll timer.
    // token == 0 means the caller never held a slot of its own (an edit session
    // handing a request back): a free slot is taken instead.
    bool _RequeueAsyncKeyRequest(UINT token, UINT message, AsyncKeyRequest request);
    // Runs on TIMER_COMMIT_REPLY_POLL: re-dispatches, oldest request first, the
    // requests that yielded waiting for their committing reply, and stops the
    // timer once none is left.
    void _DispatchPendingCommitReplyPolls();
    // Fetches the reply a commit key's edit session would otherwise wait for and
    // caches it by request id, so the session consumes it at once. Returns false
    // when the caller must not invoke the session: it yielded, or the reply was
    // a transport failure that has already been settled here.
    bool _FetchCommitReplyForEditSession(UINT message, UINT token, AsyncKeyRequest &request);
    // A delivered commit key whose reply is lost: the Server may already have
    // committed, so it is dropped and never resent, with a transport reset.
    void _FailUnansweredCommitKey(uint64_t requestId, uint64_t deferredReplayToken);
    // The request's focus token or composition epoch was replaced. A commit
    // key that already yielded waiting for its reply was delivered, so on the
    // same focus it fails as unanswered instead of being dropped as stale.
    void _FailSupersededAsyncKeyRequest(const AsyncKeyRequest &request);
    struct WorkerCandidateCommit
    {
        std::wstring text;
        uint64_t focusToken = 0;
        uint64_t compositionEpoch = 0;
    };
    bool _PostServerCandidateCommit(_In_z_ const WCHAR *candidateText);
    bool _PostServerCandidateCommitAndContinue(_In_z_ const WCHAR *payload);
    bool _PostServerInsertText(_In_z_ const WCHAR *text);
    bool _PostServerTextDelivery(UINT windowMessage, _In_z_ const WCHAR *text, uint64_t requiredFocusToken = 0);
    void _PostVoiceInsertRejection(uint64_t receipt);
    bool _TakeServerCandidateCommit(UINT token, _Out_ WorkerCandidateCommit &request);
    void _ResetVoiceCompositionAssemble();
    void _AssembleVoiceCompositionFrame(const FanyImeNamedpipeDataToTsfWorkerThread &buf);
    void _DispatchUnsolicitedVoiceText(WPARAM wParam, KEYSTROKE_FUNCTION function);
    struct WorkerCompartmentSwitch
    {
        UINT messageType = 0;
        uint64_t focusToken = 0;
        uint64_t compositionEpoch = 0;
    };
    bool _PostWorkerCompartmentSwitch(UINT messageType, uint64_t focusToken);
    bool _TakeWorkerCompartmentSwitch(UINT token, _Out_ WorkerCompartmentSwitch &request);
    void _ClearAsyncKeyRequests();
    void _ClearPendingIpcRequests();
    void _RequestLocalSessionReset(_In_opt_ ITfContext *preferredContext, UINT resetToken);
    // Opens the local reset gate without rotating the focus token or closing a
    // pipe. When the gate closes again, HideCandidateWnd clears the Server
    // composition on the same token.
    bool _RequestLocalResync();
    void _OnLocalSessionResetReleased(UINT resetToken);
    void _ArmEmptyDeferredProjection();
    void _ReleaseIdleDeferredProjection();
    bool _CaptureWindowsTextInputHostFocusLoss();
    // Caret badge on moving focus into another text field: callbacks only
    // schedule; the timer announces once focus has settled.
    void _ScheduleFocusedInputModeAnnouncement();
    void _AnnounceFocusedInputMode();

    struct DeferredKeyDown
    {
        enum class Kind
        {
            KeyDown,
            PreservedKey,
            ApplicationText
        };

        Kind kind = Kind::KeyDown;
        ITfContext *context = nullptr;
        WPARAM wParam = 0;
        LPARAM lParam = 0;
        WCHAR translatedWch = L'\0';
        UINT modifiersDown = 0;
        _KEYSTROKE_STATE keyState = {};
        GUID preservedKey = {};
        uint64_t focusGeneration = 0;
        std::chrono::steady_clock::time_point queuedAt{};
    };
    enum class KeyDownDispatchResult
    {
        Complete,
        // A reset opened while the key was being dispatched.
        Superseded,
        // The key could not be written, or its delivery is ambiguous.
        TransportFailed,
        AwaitingCompletion
    };
    bool _HasDeferredKeyBarrier() const;
    bool _DeferredKeyQueueHasCapacity() const;
    void _EnsureDeferredKeyProjection();
    void _ApplyDeferredKeyProjection(const _KEYSTROKE_STATE &keyState, WCHAR wch, UINT code = 0);
    // 翻页键触发辅助码：按投影出的缓冲把翻页后紧跟的字母、删短末尾段的退格改成交给 Server 改写的键
    // （FUNCTION_SERVER_COMPOSITION_REWRITE），并按这颗键更新 _pagingHelpcodeHint。每颗进队列的键调一次。
    _KEYSTROKE_STATE _ResolvePagingHelpcodeKeyState(UINT code, WCHAR wch, const _KEYSTROKE_STATE &keyState);
    void _ApplyDeferredPreservedKeyProjection(REFGUID preservedKey);
    bool _ClassifyDeferredKeyDown(_In_ ITfContext *pContext, WPARAM wParam, LPARAM lParam,
                                  _In_opt_ const WCHAR *translatedWch, _In_opt_ const UINT *modifiersDown,
                                  _Out_ WCHAR *classifiedWch, _Out_ UINT *classifiedCode,
                                  _Out_ _KEYSTROKE_STATE *keyState);
    // Counts one printable character handed back to the application
    // (Statistics/stats_passthrough.h). keyboardKnownEnabled is true when the
    // caller already proved the keyboard is live through a non-zero
    // _IsKeyEaten out-char; otherwise the disabled compartment is queried here.
    void _NotePassthroughStatistics(UINT virtualKey, WCHAR wch, bool keyboardKnownEnabled);
    // scheduleDrain is false only when the caller drains synchronously right
    // after queueing and schedules a drain itself if the key stays queued.
    bool _QueueDeferredKeyDown(_In_ ITfContext *pContext, WPARAM wParam, LPARAM lParam, WCHAR translatedWch,
                               UINT modifiersDown, const _KEYSTROKE_STATE &keyState, bool scheduleDrain = true);
    bool _QueueDeferredPreservedKey(_In_ ITfContext *pContext, REFGUID preservedKey);
    void _ClearDeferredKeyDowns();
    void _ScheduleDeferredKeyDownDrain();
    void _DrainOneDeferredKeyDown();
    void _TryLeaveServerUnavailableFallback();
    void _WakeServerIfNeeded();
    void _NoteKeyEventIpcFailure();
    HRESULT _RequestDeferredApplicationTextEditSession(_In_ ITfContext *pContext, WCHAR wch,
                                                       uint64_t expectedFocusToken, uint64_t expectedFocusGeneration,
                                                       uint64_t deferredReplayToken);
    KeyDownDispatchResult _DispatchKeyDown(_In_ ITfContext *pContext, WPARAM wParam, LPARAM lParam,
                                           _Out_ BOOL *pIsEaten, _In_opt_ const WCHAR *translatedWch,
                                           _In_opt_ const UINT *modifiersDown,
                                           _In_opt_ const _KEYSTROKE_STATE *prevalidatedKeyState, bool canDefer,
                                           uint64_t expectedFocusGeneration, uint64_t deferredReplayToken = 0);
    void _DispatchPreservedKey(_In_ ITfContext *pContext, REFGUID preservedKey, _Out_ BOOL *pIsEaten,
                               uint64_t expectedFocusGeneration, bool isPrevalidated, uint64_t deferredReplayToken = 0);

    // Input-mode hotkeys (Shift/Ctrl toggle, Ctrl+Alt+Space, Ctrl+Shift+Space,
    // Ctrl+., Ctrl+Shift+E) are detected from ITfKeyEventSink like
    // Weasel/Rime ascii_composer, not via TSF PreserveKey. Global/admin
    // shortcuts stay on the Server LL hook.
    void _TrackModifierHotkeyArming(WPARAM wParam, LPARAM lParam, bool isKeyUp);
    void _DisarmModifierHotkeyAfterMouseClick(WPARAM wParam);
    bool _MatchChordInputHotkey(WPARAM wParam, _Out_ GUID *hotkeyGuid) const;
    bool _MatchModifierReleaseHotkey(WPARAM wParam, _Out_ GUID *hotkeyGuid);
    bool _QueueInputHotkey(_In_ ITfContext *pContext, REFGUID hotkeyGuid, _Out_ BOOL *pIsEaten);
    // 二三候选键里的左右 Shift / Ctrl（engine/contracts/candidate_select_keys.h）：沿用切换中英文的单按判定（中间
    // 没按过别的键和鼠标键、500 ms 内松开），有输入时把这次松开排成一颗选词键（VK_LSHIFT / VK_RCONTROL 等，
    // Server 改写成数字 2 / 3），并解除判定，这次松开就不再切换中英文。左右按 lParam 的扫描码（右 Shift 0x36）/
    // 扩展位（右 Ctrl）区分。mintty 的键盘钩子自己做过单按判定，传 hookVerified 跳过 sink 的那份。
    bool _TryQueueCandidateSlotRelease(_In_ ITfContext *pContext, WPARAM wParam, LPARAM lParam,
                                       bool hookVerified = false);

    // mintty routes composition over the legacy IMM bridge and never offers a
    // bare modifier key-up to ITfKeyEventSink, so there is no sink event to
    // hang the toggle on. Observe only this host thread and feed the missed
    // bare-Shift release back into the normal deferred hotkey path.
    // _MarkBareShiftHandled() latches the presses the key-event sink already
    // toggled, so a host that does deliver the release never toggles twice.
    // Keep this mintty-only: hosts whose problem is a stale GetKeyState()
    // rather than a missing callback are handled in the sink, and windows/
    // AGENTS.md asks that hooks in the injected DLL stay the exception.
    void _InitBareShiftKeyboardHook();
    void _UninitBareShiftKeyboardHook();
    void _HandleHookedBareShiftRelease(UINT sequence, bool right);
    void _MarkBareShiftHandled();
    static LRESULT CALLBACK _BareShiftKeyboardHookProc(int code, WPARAM wParam, LPARAM lParam);
    static thread_local CMetasequoiaIME *_bareShiftHookOwner;

    void _StartComposition(_In_ ITfContext *pContext);
    HRESULT _EndComposition(_In_opt_ ITfContext *pContext, _In_opt_ ITfComposition *expectedComposition = nullptr,
                            bool bypassFocusValidation = false);
    BOOL _IsComposing();
    BOOL _IsKeyboardDisabled();

    HRESULT _AddComposingAndChar(TfEditCookie ec, _In_ ITfContext *pContext, _In_ CStringRange *pstrAddString,
                                 InlinePreview preview = InlinePreview::None);
    HRESULT _AddCharAndFinalize(TfEditCookie ec, _In_ ITfContext *pContext, _In_ CStringRange *pstrAddString,
                                bool requireSelection = false);
    HRESULT _InsertTextToComposition(TfEditCookie ec, _In_ ITfContext *pContext, _In_ CStringRange *pstrAddString);
    HRESULT _SetCompositionTextAndSelection(TfEditCookie ec, _In_ ITfContext *pContext,
                                            _In_ CStringRange *pstrAddString);
    std::wstring _ApplyCharacterWidthForCommit(const std::wstring &text);
    HRESULT _ApplyCharacterWidthToComposition(TfEditCookie ec, _In_ ITfContext *pContext);

    BOOL _FindComposingRange(TfEditCookie ec, _In_ ITfContext *pContext, _In_ ITfRange *pSelection,
                             _Outptr_result_maybenull_ ITfRange **ppRange);
    HRESULT _SetInputString(TfEditCookie ec, _In_ ITfContext *pContext, _Out_opt_ ITfRange *pRange,
                            _In_ CStringRange *pstrAddString, BOOL exist_composing);
    HRESULT _InsertAtSelection(TfEditCookie ec, _In_ ITfContext *pContext, _In_ CStringRange *pstrAddString,
                               _Outptr_ ITfRange **ppCompRange);

    HRESULT _RemoveDummyCompositionForComposing(TfEditCookie ec, _In_ ITfComposition *pComposition);

    // Invoke key handler edit session. commitReplyMessage / commitReplyDeadline
    // travel down to the session so that, when the committing reply has not
    // arrived, it can hand its request back to the cooperative poll itself: the
    // TSF manager may grant the session asynchronously, and then no caller ever
    // sees the session's result.
    HRESULT _InvokeKeyHandler(_In_ ITfContext *pContext, UINT code, WCHAR wch, DWORD flags, _KEYSTROKE_STATE keyState,
                              uint64_t requestId, std::wstring prefetchedText = {}, UINT localResetToken = 0,
                              uint64_t expectedCompositionEpoch = 0, uint64_t expectedFocusToken = 0,
                              uint64_t deferredReplayToken = 0, UINT commitReplyMessage = 0,
                              ULONGLONG commitReplyDeadlineTick = 0);
    // commitReplyMessage is the asynchronous key request whose reply this session
    // consumes, and commitReplyDeadlineTick the end of the cooperative window it
    // must keep using when it has to hand that request back. 0 means no such
    // request (a session started off the key path, which cannot hand off; see
    // _HandOffUnreadyCommitReply).
    HRESULT _RequestDirectPunctuationEditSession(_In_ ITfContext *pContext, UINT code, WCHAR wch, uint64_t requestId,
                                                 std::wstring prefetchedText, uint64_t expectedFocusToken = 0,
                                                 uint64_t expectedCompositionEpoch = 0,
                                                 uint64_t deferredReplayToken = 0, UINT commitReplyMessage = 0,
                                                 ULONGLONG commitReplyDeadlineTick = 0);

    // function for the language property
    BOOL _SetCompositionLanguage(TfEditCookie ec, _In_ ITfContext *pContext);

    // function for the display attribute
    void _ClearCompositionDisplayAttributes(TfEditCookie ec, _In_ ITfContext *pContext,
                                            _In_opt_ ITfComposition *expectedComposition = nullptr);
    BOOL _SetCompositionDisplayAttributes(TfEditCookie ec, _In_ ITfContext *pContext, TfGuidAtom gaDisplayAttribute);
    BOOL _SetCompositionDisplayAttributesForRange(TfEditCookie ec, _In_ ITfContext *pContext,
                                                  _In_ ITfRange *pRangeComposition, TfGuidAtom gaDisplayAttribute);
    BOOL _InitDisplayAttributeGuidAtom();

    BOOL _InitThreadMgrEventSink();
    void _UninitThreadMgrEventSink();
    void _HandleFocusedContextStackChange(_In_opt_ ITfContext *changedContext);
    // Reports the focused document to the Server (FocusFieldState). A non-NULL
    // document other than the last one, or contextChanged, is a new field.
    void _ReportFocusField(_In_opt_ ITfDocumentMgr *documentMgr, bool editable, bool contextChanged);

    BOOL _InitTextEditSink(_In_opt_ ITfDocumentMgr *pDocMgr);

    void _UpdateLanguageBarOnSetFocus(_In_ ITfDocumentMgr *pDocMgrFocus);

    BOOL _InitKeyEventSink();
    void _UninitKeyEventSink();

    BOOL _InitActiveLanguageProfileNotifySink();
    void _UninitActiveLanguageProfileNotifySink();

    BOOL _IsKeyEaten(_In_ ITfContext *pContext, UINT codeIn, _Out_ UINT *pCodeOut, _Out_writes_(1) WCHAR *pwch,
                     _Out_opt_ _KEYSTROKE_STATE *pKeyState, _In_opt_ const WCHAR *translatedWch = nullptr,
                     bool freshCompositionState = false, LPARAM keyData = 0);

    bool _IsCompositionActiveForKeyGuard();
    bool _ApplyBackspaceHoldGuard(WPARAM wParam, LPARAM lParam);
    void _ApplyCapsLockKeyDownSideEffects(bool capsLockEnabled);
    void _QueueCapsLockEdge(bool actualKeyDown);

    BOOL _IsRangeCovered(TfEditCookie ec, _In_ ITfRange *pRangeTest, _In_ ITfRange *pRangeCover);
    VOID _DeleteCandidateList(BOOL fForce, _In_opt_ ITfContext *pContext);

    WCHAR ConvertVKey(UINT code);

    BOOL _InitThreadFocusSink();
    void _UninitThreadFocusSink();

    BOOL _InitFunctionProviderSink();
    void _UninitFunctionProviderSink();

    BOOL _AddTextProcessorEngine();

    void _StartThemeRegistryWatcher();
    void _StopThemeRegistryWatcher();
    void _RefreshLanguageBarThemeIcons();
    void _RequestLanguageBarCapsIconRefresh();

    BOOL VerifyMetasequoiaIMECLSID(_In_ REFCLSID clsid);

    friend LRESULT CALLBACK CMetasequoiaIME_WindowProc(HWND wndHandle, UINT uMsg, WPARAM wParam, LPARAM lParam);

  private:
    ITfThreadMgr *_pThreadMgr;
    TfClientId _tfClientId;
    DWORD _dwActivateFlags;

    // The cookie of ThreadMgrEventSink
    DWORD _threadMgrEventSinkCookie;

    ITfContext *_pTextEditSinkContext;
    DWORD _textEditSinkCookie;

    // The cookie of ActiveLanguageProfileNotifySink
    DWORD _activeLanguageProfileNotifySinkCookie;

    // The cookie of ThreadFocusSink
    DWORD _dwThreadFocusSinkCookie;

    // Composition Processor Engine object.
    CCompositionProcessorEngine *_pCompositionProcessorEngine;

    // Language bar item object.
    CLangBarItemButton *_pLangBarItem;

    // the current composition object.
    ITfComposition *_pComposition;

    // guidatom for the display attibute.
    TfGuidAtom _gaDisplayAttributeInput;
    TfGuidAtom _gaDisplayAttributeConverted;
    TfGuidAtom _gaDisplayAttributeJapanesePending;

    CANDIDATE_MODE _candidateMode;
    CCandidateListUIPresenter *_pCandidateListUIPresenter;
    BOOL _isCandidateWithWildcard : 1;

    // Reversible smart punctuation: the last Chinese punctuation commit
    // (waiting for a following space) or the last ASCII conversion (waiting
    // for the same punctuation key to revert it). Focus token and foreground
    // window keep a stale state from firing in another document or app.
    struct SmartPunctuationAction
    {
        enum class Kind
        {
            None,
            ChineseCommitted,
            AsciiConverted
        };

        Kind kind = Kind::None;
        WCHAR triggerKey = 0;
        WCHAR chineseLeft = 0;
        // The ASCII form: what the space will produce, or what it produced.
        WCHAR asciiLeft = 0;
        // Character that preceded the punctuation at commit time. A mouse
        // click can park the caret right after a punctuation identical to the
        // one just committed; this fingerprint separates "the same spot" from
        // "a historical twin". 0 means the store gave nothing to record.
        WCHAR beforeChar = 0;
        // Written by both states, but only read for AsciiConverted (the revert
        // window). ChineseCommitted relies on the next key or the focus/window
        // checks to expire instead of a clock.
        ULONGLONG tick = 0;
        uint64_t focusToken = 0;
        HWND foregroundWindow = nullptr;
    };
    SmartPunctuationAction _smartPunctuationAction;

    // Rewrite owed to the SendInput fallback, with the focus session and
    // foreground window it was computed against. Cleared together with the
    // action itself: once the action is gone the rewrite describes a spot that
    // is no longer provably under the caret.
    WCHAR _pendingSmartPunctuationRewrite = 0;
    uint64_t _pendingSmartPunctuationRewriteFocusToken = 0;
    HWND _pendingSmartPunctuationRewriteForegroundWindow = nullptr;
    ULONGLONG _pendingSmartPunctuationRewriteDeadline = 0;

    // Last character known to have reached the application. Hosts such as the
    // VS Code terminal back the context with a proxy text store that only ever
    // receives what this tip commits: keys they route straight to the pty leave
    // no trace, so reading the document there yields nothing or stale text.
    // Keys passed through to the application are tracked here instead, and the
    // document read is used only while this is invalid.
    WCHAR _smartPunctuationShadowChar = 0;
    bool _smartPunctuationShadowValid = false;

    // 中英文间加空格的后备记录：最近一次确知到达文档的字符（本 TIP 写进去的上屏文字，或透传给宿主的
    // 可打印按键）。只在宿主不给读文档时用来判断上屏位置左边是什么；文档读得到时一律以文档为准，
    // 鼠标点到别处这类没有按键的光标移动才不会被它带偏。焦点会话一变就不算数。
    struct ChineseAsciiSpacingMemory
    {
        FanyImeChineseAsciiSpacing::CharClass lastClass = FanyImeChineseAsciiSpacing::CharClass::Other;
        // 本 TIP 上屏写下的最后一个 UTF-16 单元；透传按键记下的不填（0）。
        WCHAR lastUnit = 0;
        bool valid = false;
        uint64_t focusToken = 0;
    };
    ChineseAsciiSpacingMemory _chineseAsciiSpacingMemory;

    // Pairs whose closing half was auto-inserted and still sits immediately to
    // the right of the caret, innermost last.
    struct PairedPunctuationEntry
    {
        WCHAR opening = 0;
        WCHAR closing = 0;
        uint64_t focusToken = 0;
        // The closing half was written inside an edit session, so stepping over
        // it needs the document to confirm it is there.
        bool requiresReadback = false;
    };
    std::vector<PairedPunctuationEntry> _pairedPunctuationStack;
    // Caret steps owed to the paired-punctuation feature: negative is VK_LEFT
    // (a pair was just opened), positive is VK_RIGHT (a pair was stepped over).
    int _pendingPairedCaretDelta = 0;
    uint64_t _pendingPairedCaretFocusToken = 0;
    ULONGLONG _pendingPairedCaretDeadline = 0;
    bool _pairedCaretRetryTimerActive = false;

    ITfDocumentMgr *_pDocMgrLastFocused;
    // Last non-NULL focused document, owned. Identifies the field reported to the
    // Server (UpdateNamedpipeFocusField): focus passing through NULL and back to
    // it (Win+., Excel cell edit) is the same field, not a new one.
    ITfDocumentMgr *_pFocusFieldDocMgr = nullptr;

    ITfContext *_pContext;

    ITfCompartment *_pSIPIMEOnOffCompartment;
    DWORD _dwSIPIMEOnOffCompartmentSinkCookie;

    HWND _msgWndHandle;
    HKEY _themeRegKey;
    HANDLE _themeRegEvent;
    // Accent color changes live under different keys than the theme values;
    // watched alongside _themeRegKey so recoloring the taskbar also refreshes
    // the language bar icons. IsTaskbarDark reads AccentColorMenu from
    // Explorer\Accent first and falls back to DWM\AccentColor, so both keys
    // are watched. Optional: the watcher still runs without them.
    HKEY _dwmRegKey;
    HANDLE _dwmRegEvent;
    HKEY _accentRegKey;
    HANDLE _accentRegEvent;
    std::thread *_pThemeWatcherThread;
    std::atomic<bool> _stopThemeWatcher;
    std::thread *_pIpcThread;
    std::atomic<HANDLE> _hToTsfWorkerThreadPipe;
    std::atomic<UINT> _workerPipeGeneration;
    HANDLE _ipcStopEvent;
    // Auto-reset wake-ups that replace polling (see BindNamedpipeWakeEvents): the
    // worker signals _workerAckEvent after recording the focus acknowledgement,
    // and the UI thread signals _workerPipePublishedEvent when it publishes a
    // worker pipe. Created before the IPC thread starts, closed after it joins.
    HANDLE _workerAckEvent;
    HANDLE _workerPipePublishedEvent;
    // Closes both wake-up events. Only after the IPC thread has joined and the
    // TLS bindings no longer point at them.
    void _CloseIpcWakeEvents();
    std::atomic<bool> _shouldStopIpcThread;
    UINT _ipcReconnectDelayMs;
    UINT _ipcConsecutiveFailures;
    std::mutex _pendingCommitCandidateMutex;
    std::map<UINT, WorkerCandidateCommit> _pendingServerCommitMessages;
    std::map<UINT, WorkerCompartmentSwitch> _pendingWorkerSwitchMessages;
    std::map<UINT, AsyncKeyRequest> _pendingAsyncKeyMessages;
    // See _ExchangeSessionCommitReplyMessage. UI thread only, like the sessions.
    UINT _sessionCommitReplyMessage = 0;
    std::atomic<bool> _workerCommitReady;
    std::atomic<uint64_t> _expectedWorkerFocusToken;
    std::atomic<uint64_t> _acknowledgedWorkerFocusToken;
    std::atomic<uint64_t> _compositionEpoch;
    // De-duplicates the two composition exits that can observe the same commit
    // (_TerminateComposition can re-enter OnCompositionTerminated). Reset when
    // the next composition is created; see _CaptureCompositionStats.
    std::atomic<bool> _compositionStatsCaptured{false};
    std::wstring _voiceCompositionAssemble;
    UINT _voiceCompositionAssembleMsg = 0;
    wchar_t _voiceCompositionAssembleGeneration = 0;
    bool _voiceCompositionAssembleActive = false;
    InlinePreview _inlinePreview = InlinePreview::None;
    std::atomic<bool> _localSessionResetPending;
    std::atomic<UINT> _localSessionResetToken;
    bool _localResetEditSessionQueued;
    UINT _queuedLocalResetToken;
    // Reset token opened by _RequestLocalResync; 0 when the pending reset (if
    // any) is a transport or focus reset.
    UINT _localResyncResetToken;
    bool _focusResetPending;
    bool _activationRequired;
    bool _focusLostToWindowsTextInputHost;
    bool _focusLossDeferPending;
    // Focus window of the last editable document, and whether the last focus
    // callback landed on an editable document at all. Together they tell a
    // move to another field from Chromium swapping documents while typing.
    HWND _focusAnnouncementWindow;
    bool _focusAnnouncementEditable;
    // Thread focus left for a real application switch (not TextInputHost).
    bool _threadFocusLostForAnnouncement;
    bool _hasPendingServerCandidate;
    UINT _pendingServerCandidateMsgType;
    std::wstring _pendingServerCandidateString;
    std::deque<CCandidateListUIPresenter *> _pendingCandidatePresenterCleanup;
    std::deque<DeferredKeyDown> _deferredKeyDowns;
    DeferredKeyDown _deferredKeyInFlight;
    bool _hasDeferredKeyInFlight;
    uint64_t _deferredKeyReplayToken;
    uint64_t _nextDeferredKeyReplayToken;
    bool _deferredKeyProjectionValid;
    bool _deferredProjectedImeOpen;
    bool _deferredProjectedJapaneseMode;
    std::atomic<FanyImeTemporaryJapanese::Policy> _temporaryJapanesePolicy{0};
    FanyImeTemporaryJapanese::Policy _deferredProjectedTemporaryJapanesePolicy = 0;
    bool _deferredProjectedPunctuationOpen;
    bool _deferredProjectedPrefersChinesePunctuation = true;
    bool _deferredProjectedDoubleSingleByteOpen;
    size_t _deferredProjectedInputLength;
    std::wstring _deferredProjectedRawInput;
    size_t _deferredProjectedCaret;
    bool _deferredProjectedCandidateActive;
    bool _deferredProjectedZhuyinListOpen = false;
    // 翻页键触发辅助码：按进入队列的顺序，上一颗交给 Server 的键是不是生效分组里的翻页键（高亮上下移动不改它）。
    // 只是预判：紧跟的字母照它交给 Server 决定，进不进辅助码以 Server 的回复为准，所以猜多了只多一次同步往返。
    bool _pagingHelpcodeHint = false;
    uint64_t _deferredKeyFocusGeneration;
    bool _deferredKeyDrainPosted;
    bool _serverUnavailableFallbackActive;

    // True while the current Backspace hold began inside a composition. The
    // auto-repeats that arrive after that composition is gone must be swallowed
    // instead of falling through to the host and deleting document text (#347).
    // Re-evaluated on every non-repeat Backspace press and cleared on focus
    // changes, thread-focus loss and top-context changes; see KeyRepeatGuard.h
    // for the repeat-bit rule. Deliberately not cleared in
    // ITfThreadMgrEventSink::OnSetFocus: Chromium swaps its document manager on
    // almost every edit, which would disarm the guard mid-hold.
    bool _backspaceHoldArmed;
    DWORD _capsLockTestKeyDownMessageTime;
    bool _capsLockTestKeyDownPending;

    // De-duplicates the passthrough statistics probe: OnTestKeyDown can be
    // called more than once for one key event, and a repeated (virtual key,
    // message time) pair is that same event. GetMessageTime only has tick
    // granularity, so two genuine presses of one key can share a time; the
    // marker is therefore consumed by the first suppression (virtual key 0 is
    // not a key) and the probe pair always arrives adjacently.
    UINT _passthroughStatsVirtualKey;
    LONG _passthroughStatsMessageTime;

    // Bare Shift/Ctrl toggle arming (Weasel-style: release within timeout).
    bool _shiftHotkeyArmed;
    bool _ctrlHotkeyArmed;
    std::chrono::steady_clock::time_point _modifierHotkeyExpire;
    ModifierClickWatch _modifierClickWatch;

    HHOOK _bareShiftHook;
    BYTE _bareShiftDownMask;
    bool _bareShiftArmed;
    UINT _bareShiftSequence;
    UINT _bareShiftHandledSequence;
    uint64_t _bareShiftFocusGeneration;
    ULONGLONG _bareShiftExpireTick;

    LONG _refCount;

    // Support the search integration
    ITfFnSearchCandidateProvider *_pITfFnSearchCandidateProvider;
};
