// Deferred key FIFO: barrier checks, the projected composition state that classifies keys queued
// behind it, and the queue/drain/complete/fail path. A failed key is dropped, never replayed.

#include "Private.h"
#include "Globals.h"
#include "MetasequoiaIME.h"
#include "CandidateListUIPresenter.h"
#include "CompositionProcessorEngine.h"
#include "KeyHandlerEditSession.h"
#include "KeyFocusRecovery.h"
#include "KeyRepeatGuard.h"
#include "CapsLockInputPolicy.h"
#include "Composition/CandidateDigitPolicy.h"
#include "stats_collector.h"
#include "stats_passthrough.h"
#include "CaretAnchorPolicy.h"
#include "OfflineCommitPolicy.h"
#include "Compartment.h"
#include "MetasequoiaIMEBaseStructure.h"
#include <debugapi.h>
#include <cwctype>
#include <string>
#include "Ipc.h"
#include "../IPC/FocusRecovery.h"
#include "FanyUtils.h"
#include "Config/HostSettings.h"
#include "FanyDefines.h"
#include "FanyLog.h"
#include "EditSession.h"
#include "TfTextLayoutSink.h"
#include "../Utils/PerfTimer.h"
#include <chrono>
#include "../../../engine/contracts/ipc_negotiation.h"
#include "../../../engine/contracts/mid_sentence_helpcode.h"
#include "../../../engine/contracts/zhuyin_key_policy.h"
#include "KeyEventSinkInternal.h"
#include "JisKanaKey.h"
#include "TemporaryJapaneseKeyPolicy.h"

using namespace key_event_sink_detail;

namespace
{
// Room for a fast burst typed while a slow edit session or a focus session
// activation holds the FIFO. A key that does not fit is not eaten.
constexpr size_t MAX_DEFERRED_KEY_DOWN_COUNT = static_cast<size_t>(MAX_PINYIN_LENGTH) * 2 + 32;

struct DeferredShadowState
{
    bool imeOpen = false;
    bool japaneseMode = false;
    FanyImeTemporaryJapanese::Policy temporaryJapanesePolicy = 0;
    bool punctuationOpen = false;
    bool prefersChinesePunctuation = true;
    bool doubleSingleByteOpen = false;
    size_t inputLength = 0;
    std::wstring rawInput;
    size_t caret = 0;
    bool candidateActive = false;
    bool zhuyinListOpen = false;
    // False once a queued key's effect on the future composition is unknown.
    // The projection is then discarded and the next key re-reads reality.
    bool projectionValid = true;
};

bool ProjectedFollowedPunctuationOpen(const DeferredShadowState &shadow)
{
    return Global::ResolvePunctuationOpen(Global::PreferredPunctuationOpen(
               shadow.imeOpen, Global::hostState.CapsLockEnabled.load(std::memory_order_relaxed),
               (shadow.temporaryJapanesePolicy & FanyImeTemporaryJapanese::EnglishCandidates) != 0, shadow.japaneseMode,
               shadow.prefersChinesePunctuation)) != FALSE;
}

bool IsBareModifierKey(UINT code)
{
    switch (code)
    {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
    case VK_LWIN:
    case VK_RWIN:
        return true;
    default:
        return false;
    }
}

void ApplyDeferredKeyState(DeferredShadowState &shadow, const _KEYSTROKE_STATE &keyState, WCHAR wch = 0, UINT code = 0)
{
    const auto clearComposition = [&shadow]() {
        shadow.inputLength = 0;
        shadow.rawInput.clear();
        shadow.caret = 0;
        shadow.candidateActive = false;
        shadow.zhuyinListOpen = false;
    };

    switch (keyState.Function)
    {
    case FUNCTION_ROMAJI_UNIT_EDIT:
    case FUNCTION_JIS_KANA: {
        static_assert(japanese::JapaneseRawCapacity == MAX_PINYIN_LENGTH);
        if (japanese::JisMark(wch) || code == VK_RETURN)
        {
            clearComposition();
            break;
        }
        const size_t marker = shadow.japaneseMode ? 0 : 1;
        if (shadow.rawInput.size() < marker)
        {
            shadow.projectionValid = false;
            break;
        }
        std::string body(shadow.rawInput.begin() + marker, shadow.rawInput.end());
        size_t caret = shadow.caret > marker ? shadow.caret - marker : 0;
        if (keyState.Function == FUNCTION_ROMAJI_UNIT_EDIT)
            japanese::EditRomajiUnits(body, caret, code, wch, japanese::JapaneseRawCapacity - marker);
        else if (japanese::EditJisKana(body, caret, code, wch))
        {
            clearComposition();
            break;
        }
        if (body.size() + marker <= MAX_PINYIN_LENGTH)
        {
            shadow.rawInput.resize(marker);
            shadow.rawInput.append(body.begin(), body.end());
            shadow.inputLength = shadow.rawInput.size();
            shadow.caret = marker + caret;
            shadow.candidateActive = !body.empty();
        }
        break;
    }
    case FUNCTION_INPUT:
        shadow.caret =
            FanyImeTemporaryJapanese::ClampCaret(shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                                                 shadow.rawInput.data(), shadow.rawInput.size(), shadow.caret);
        // 和真正加入按键缓冲时一样，分号触发的句中辅助码记成反引号，末尾辅助码的触发键记成 kEndMarker。
        wch = CCompositionProcessorEngine::NormalizeMidSentenceHelpcodeTrigger(wch, shadow.rawInput.data(),
                                                                               shadow.rawInput.size(), shadow.caret);
        if (shadow.rawInput.size() < MAX_PINYIN_LENGTH && wch != L'\0')
        {
            const bool duplicateSeparator =
                wch == L'\'' && ((shadow.caret > 0 && shadow.rawInput[shadow.caret - 1] == L'\'') ||
                                 (shadow.caret < shadow.rawInput.size() && shadow.rawInput[shadow.caret] == L'\''));
            if (!duplicateSeparator)
            {
                shadow.rawInput.insert(shadow.caret, 1, wch);
                ++shadow.caret;
            }
        }
        shadow.inputLength = shadow.rawInput.size();
        shadow.candidateActive = false;
        shadow.zhuyinListOpen = false;
        break;
    case FUNCTION_FINALIZE_TEXTSTORE_AND_INPUT:
    case FUNCTION_FINALIZE_CANDIDATELIST_AND_INPUT:
        shadow.rawInput.assign(wch == L'\0' ? 0 : 1, wch);
        shadow.caret = shadow.rawInput.size();
        shadow.inputLength = shadow.rawInput.size();
        shadow.candidateActive = false;
        break;
    case FUNCTION_BACKSPACE: {
        shadow.caret = min(shadow.caret, shadow.rawInput.size());
        if (FanyImeTemporaryJapanese::CanBackspace(shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                                                   shadow.rawInput.data(), shadow.rawInput.size(), shadow.caret))
        {
            shadow.rawInput.erase(shadow.caret - 1, 1);
            --shadow.caret;
        }
        shadow.inputLength = shadow.rawInput.size();
        if (shadow.inputLength == 0)
        {
            shadow.candidateActive = false;
        }
        break;
    }
    case FUNCTION_BACKSPACE_SEGMENT:
    case FUNCTION_MOVE_LEFT_SEGMENT:
    case FUNCTION_MOVE_RIGHT_SEGMENT:
    case FUNCTION_MOVE_LEFT_CANDIDATE:
    case FUNCTION_MOVE_RIGHT_CANDIDATE:
    case FUNCTION_SERVER_COMPOSITION_REWRITE:
        // How much one unit covers is Server-owned, as is whether a candidate
        // arrow moves the highlight or the caret (or how the direct helpcode end
        // trigger rewrites the spelling), so the future raw and caret
        // cannot be predicted here. Invalidate the projection instead of
        // advancing it by one character; the next key re-reads the real
        // composition.
        shadow.projectionValid = false;
        break;
    case FUNCTION_CONVERT_WILDCARD:
        shadow.candidateActive = shadow.inputLength > 0;
        break;
    case FUNCTION_CONVERT:
        // This TIP routes Space+Convert to WM_AsyncFinalizeCandidate, which
        // commits and ends the composition rather than merely opening a list.
        clearComposition();
        break;
    case FUNCTION_LANGUAGE_SWITCH_MODE: {
        shadow.temporaryJapanesePolicy = FanyImeTemporaryJapanese::LeaveEnglish(shadow.temporaryJapanesePolicy);
        const auto target = GetEffectiveLanguageSwitchTarget();
        const auto destination =
            code == 'R'
                ? (shadow.japaneseMode ? FanyImeMultilingualInput::Mode::Chinese
                                       : FanyImeMultilingualInput::Mode::Japanese)
                : FanyImeMultilingualInput::DestinationForTarget(shadow.imeOpen, shadow.japaneseMode, target, false);
        const bool wasImeOpen = shadow.imeOpen;
        const bool wasJapanese = shadow.japaneseMode;
        shadow.imeOpen = destination != FanyImeMultilingualInput::Mode::English;
        if (shadow.imeOpen)
        {
            shadow.japaneseMode = destination == FanyImeMultilingualInput::Mode::Japanese;
        }
        // CN <-> JP leaves OPENCLOSE unchanged, but punctuation still follows the new language.
        if (shadow.imeOpen != wasImeOpen || wasJapanese != shadow.japaneseMode)
        {
            shadow.punctuationOpen = ProjectedFollowedPunctuationOpen(shadow);
        }
        clearComposition();
        break;
    }
    case FUNCTION_TOGGLE_ENGLISH_CANDIDATES: {
        shadow.temporaryJapanesePolicy = FanyImeTemporaryJapanese::ToggleEnglish(shadow.temporaryJapanesePolicy);
        // Punctuation follows the mode, as the dispatch applies it (SyncPunctuationWithEnglishCandidates), so
        // punctuation keys queued behind the toggle classify against the punctuation it selects.
        shadow.punctuationOpen = ProjectedFollowedPunctuationOpen(shadow);
        clearComposition();
        break;
    }
    case FUNCTION_CANCEL:
        clearComposition();
        break;
    case FUNCTION_MOVE_LEFT:
        if (FanyImeTemporaryJapanese::CanMoveCaret(shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                                                   shadow.rawInput.data(), shadow.rawInput.size(),
                                                   static_cast<std::int64_t>(shadow.caret) - 1))
        {
            --shadow.caret;
        }
        break;
    case FUNCTION_DELETE:
        shadow.caret = min(shadow.caret, shadow.rawInput.size());
        if (shadow.caret < shadow.rawInput.size())
        {
            shadow.rawInput.erase(shadow.caret, 1);
        }
        shadow.inputLength = shadow.rawInput.size();
        if (shadow.inputLength == 0)
        {
            shadow.candidateActive = false;
        }
        break;
    case FUNCTION_MOVE_RIGHT:
        if (shadow.caret < shadow.rawInput.size())
        {
            ++shadow.caret;
        }
        break;
    case FUNCTION_MOVE_HOME:
        shadow.caret = FanyImeTemporaryJapanese::MinimumCaret(shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                                                              shadow.rawInput.data(), shadow.rawInput.size());
        break;
    case FUNCTION_MOVE_END:
        shadow.caret = shadow.rawInput.size();
        break;
    case FUNCTION_FINALIZE_TEXTSTORE:
    case FUNCTION_FINALIZE_CANDIDATELIST:
    case FUNCTION_FINALIZE_CANDIDATELISTForVKReturn:
    case FUNCTION_SELECT_BY_NUMBER:
    case FUNCTION_TOGGLE_IME_MODE:
    case FUNCTION_PUNCTUATION:
    case FUNCTION_DOUBLE_SINGLE_BYTE:
        clearComposition();
        break;
    case FUNCTION_SERVER_CANDIDATE_KEY:
        if (FanyImeTemporaryJapanese::IsScriptKey(code))
        {
            clearComposition();
            break;
        }
        if (SupportsJapaneseCandidateKeys() &&
            FanyImeTemporaryJapanese::IsMode(shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                                             shadow.rawInput.data(), shadow.rawInput.size()) &&
            FanyImeTemporaryJapanese::CandidatePunctuation(code, wch) &&
            !(code == VK_OEM_PLUS && (wch == L'=' || wch == L'+')))
        {
            clearComposition();
            break;
        }
        if (Global::hostState.ZhuyinSchemeEnabled.load(std::memory_order_relaxed) && !shadow.japaneseMode)
        {
            if (code == VK_RETURN || FanyImeZhuyin::LookupShiftPunctuationWide(wch) != L'\0')
            {
                clearComposition();
            }
            else if (code == VK_ESCAPE)
            {
                if (shadow.zhuyinListOpen)
                {
                    shadow.zhuyinListOpen = false;
                }
                else
                {
                    clearComposition();
                }
            }
            else if (code == VK_BACK)
            {
                if (shadow.zhuyinListOpen)
                {
                    shadow.zhuyinListOpen = false;
                }
                else
                {
                    // The Server deletes its own unit -- a whole syllable or a
                    // segment -- so the buffer length after this key is
                    // Server-owned, exactly like a segment edit. Do not guess
                    // one character: drop the projection and let the next key
                    // classify against the real state once the restore lands.
                    shadow.projectionValid = false;
                }
            }
            else if (shadow.zhuyinListOpen)
            {
                // Selection closes the list while keeping composition alive; navigation keys keep it open.
                if (code == VK_SPACE || (code >= '1' && code <= '9') || (code >= VK_NUMPAD1 && code <= VK_NUMPAD9))
                {
                    shadow.zhuyinListOpen = false;
                }
            }
            else if (code == VK_DOWN)
            {
                shadow.zhuyinListOpen = true;
            }
            else if (code == VK_SPACE)
            {
                // Space after an already-toned syllable opens the candidate list; otherwise it is tone 1.
                const bool afterTone =
                    !shadow.rawInput.empty() && shadow.rawInput.back() <= 0x7Fu &&
                    FanyImeZhuyin::LookupToneMark(static_cast<char>(shadow.rawInput.back())) != nullptr;
                if (afterTone)
                {
                    shadow.zhuyinListOpen = true;
                }
                else if (shadow.rawInput.size() < MAX_PINYIN_LENGTH)
                {
                    shadow.rawInput.push_back(L' ');
                    shadow.caret = shadow.rawInput.size();
                    shadow.inputLength = shadow.rawInput.size();
                }
            }
            else if (!FanyImeZhuyin::IsNumpadKey(code) &&
                     (FanyImeZhuyin::IsAsciiLower(wch) || FanyImeZhuyin::IsDachenSymbol(wch)) &&
                     shadow.rawInput.size() < MAX_PINYIN_LENGTH)
            {
                // Tone keys extend the spelling. Held keys (Shift+letter, numpad, ...) leave the
                // composition unchanged, so they never reach this branch's push.
                shadow.rawInput.push_back(wch);
                shadow.caret = shadow.rawInput.size();
                shadow.inputLength = shadow.rawInput.size();
            }
        }
        break;
    default:
        break;
    }
}

const wchar_t *DeferredKeyFailureKindName(DeferredKeyFailureKind kind)
{
    switch (kind)
    {
    case DeferredKeyFailureKind::Stale:
        return L"stale";
    case DeferredKeyFailureKind::Offline:
        return L"offline";
    case DeferredKeyFailureKind::Resync:
        return L"resync";
    case DeferredKeyFailureKind::Transport:
        return L"transport";
    default:
        return L"unknown";
    }
}

const wchar_t *DeferredKeyFailureReasonName(DeferredKeyFailureReason reason)
{
    switch (reason)
    {
    case DeferredKeyFailureReason::Superseded:
        return L"superseded";
    case DeferredKeyFailureReason::HostEditRejected:
        return L"host-edit-rejected";
    case DeferredKeyFailureReason::EditSessionRequestFailed:
        return L"edit-session-request-failed";
    case DeferredKeyFailureReason::AsyncPostFailed:
        return L"async-post-failed";
    case DeferredKeyFailureReason::TransportBroken:
        return L"transport-broken";
    case DeferredKeyFailureReason::DeliveryAmbiguous:
        return L"delivery-ambiguous";
    case DeferredKeyFailureReason::ProjectionInvalidated:
        return L"projection-invalidated";
    default:
        return L"unknown";
    }
}

} // namespace

bool CMetasequoiaIME::_HasDeferredKeyBarrier() const
{
    if (_focus.IsLocalResetPending() || _focus.IsFocusResetPending() || _focus.IsActivationRequired() ||
        _deferredKeyProjectionValid || !_deferredKeyDowns.empty() || _hasDeferredKeyInFlight)
    {
        return true;
    }
    if (Global::g_connected)
    {
        return !_focus.IsAcknowledged();
    }
    return false;
}

bool CMetasequoiaIME::_DeferredKeyQueueHasCapacity() const
{
    size_t deferredCount = _deferredKeyDowns.size();
    if (_hasDeferredKeyInFlight)
    {
        ++deferredCount;
    }
    return deferredCount < MAX_DEFERRED_KEY_DOWN_COUNT;
}

void CMetasequoiaIME::_EnsureDeferredKeyProjection()
{
    if (_deferredKeyProjectionValid)
    {
        return;
    }
    _deferredKeyProjectionValid = true;
    _deferredProjectedImeOpen = _pCompositionProcessorEngine && _pThreadMgr &&
                                _pCompositionProcessorEngine->GetIMEMode(_pThreadMgr, _tfClientId) != FALSE;
    _deferredProjectedJapaneseMode = Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed);
    _deferredProjectedTemporaryJapanesePolicy = GetTemporaryJapanesePolicy();
    _deferredProjectedPrefersChinesePunctuation = Global::hostState.ManualPunctuation.PrefersChinese();
    _deferredProjectedPunctuationOpen =
        _pCompositionProcessorEngine && _pThreadMgr &&
        _pCompositionProcessorEngine->GetPunctuationMode(_pThreadMgr, _tfClientId) != FALSE;
    _deferredProjectedDoubleSingleByteOpen =
        _pCompositionProcessorEngine && _pThreadMgr &&
        _pCompositionProcessorEngine->GetDoubleSingleByteMode(_pThreadMgr, _tfClientId) != FALSE;
    // In the healthy path every IME-owned key enters the FIFO as well, so its
    // first projection starts from the composition that is already visible.
    // After a failure, _ArmEmptyDeferredProjection starts it from the empty
    // composition the pending reset leaves behind instead.
    _deferredProjectedInputLength = _pCompositionProcessorEngine
                                        ? min(static_cast<size_t>(MAX_PINYIN_LENGTH),
                                              static_cast<size_t>(_pCompositionProcessorEngine->GetVirtualKeyLength()))
                                        : 0;
    _deferredProjectedRawInput.clear();
    _deferredProjectedCaret = 0;
    if (_pCompositionProcessorEngine)
    {
        const CStringRange &buffer = _pCompositionProcessorEngine->GetKeystrokeBuffer();
        if (buffer.Get() && buffer.GetLength() > 0)
        {
            _deferredProjectedRawInput.assign(buffer.Get(), buffer.GetLength());
        }
        _deferredProjectedCaret = min(static_cast<size_t>(_pCompositionProcessorEngine->GetCaretPosition()),
                                      _deferredProjectedRawInput.size());
    }
    // Incremental candidates are still the ordinary composing path: another
    // letter extends the same raw input.  Only an explicit/original candidate
    // list makes the next input a finalize-and-start-new boundary.
    _deferredProjectedCandidateActive = _candidateMode == CANDIDATE_ORIGINAL;
    _deferredProjectedZhuyinListOpen = Global::ZhuyinCandidateListOpen.load(std::memory_order_relaxed);
}

void CMetasequoiaIME::_ApplyDeferredKeyProjection(const _KEYSTROKE_STATE &keyState, WCHAR wch, UINT code)
{
    _EnsureDeferredKeyProjection();
    DeferredShadowState shadow;
    shadow.imeOpen = _deferredProjectedImeOpen;
    shadow.japaneseMode = _deferredProjectedJapaneseMode;
    shadow.temporaryJapanesePolicy = _deferredProjectedTemporaryJapanesePolicy;
    shadow.punctuationOpen = _deferredProjectedPunctuationOpen;
    shadow.prefersChinesePunctuation = _deferredProjectedPrefersChinesePunctuation;
    shadow.doubleSingleByteOpen = _deferredProjectedDoubleSingleByteOpen;
    shadow.inputLength = _deferredProjectedInputLength;
    shadow.rawInput = _deferredProjectedRawInput;
    shadow.caret = _deferredProjectedCaret;
    shadow.candidateActive = _deferredProjectedCandidateActive;
    shadow.zhuyinListOpen = _deferredProjectedZhuyinListOpen;
    if (keyState.Function == FUNCTION_TOGGLE_ENGLISH_CANDIDATES)
    {
        HostSettings::RefreshPunctuationLock();
    }
    ApplyDeferredKeyState(shadow, keyState, wch, code);
    if (keyState.Function == FUNCTION_CANCEL && !GlobalIme::word_for_creating_word.empty())
    {
        // Esc inside a creating word may keep the selected word alive
        // (input.escape_keeps_selected_word is Server-owned), so the
        // composition is not necessarily gone.
        shadow.projectionValid = false;
    }
    if (!shadow.projectionValid)
    {
        // The queued key's effect on the composition is unknown (a segment
        // edit -- Ctrl+Backspace deletion or Ctrl+Left/Right caret move -- has
        // a Server-owned unit length): drop the projection so the next key
        // classifies against the real state instead of against a guess that
        // could edit a different amount than TSF believes.
        _deferredKeyProjectionValid = false;
        _deferredProjectedInputLength = 0;
        _deferredProjectedRawInput.clear();
        _deferredProjectedCaret = 0;
        _deferredProjectedCandidateActive = false;
        _deferredProjectedZhuyinListOpen = false;
        return;
    }
    _deferredProjectedImeOpen = shadow.imeOpen;
    _deferredProjectedJapaneseMode = shadow.japaneseMode;
    _deferredProjectedTemporaryJapanesePolicy = shadow.temporaryJapanesePolicy;
    _deferredProjectedPunctuationOpen = shadow.punctuationOpen;
    _deferredProjectedInputLength = shadow.inputLength;
    _deferredProjectedRawInput = std::move(shadow.rawInput);
    _deferredProjectedCaret = shadow.caret;
    _deferredProjectedCandidateActive = shadow.candidateActive;
    _deferredProjectedZhuyinListOpen = shadow.zhuyinListOpen;

    if (keyState.Function == FUNCTION_BACKSPACE && shadow.inputLength == 0)
    {
        // This queued Backspace ends the composition when it replays, even
        // though the real composition still contains it. Arm the repeat guard
        // from the projection too, so the repeats already waiting behind it
        // are classified as IME-owned from the projected state instead of
        // falling back to the host while the real state lags behind.
        _backspaceHoldArmed = true;
    }
}

void CMetasequoiaIME::_ApplyDeferredPreservedKeyProjection(REFGUID preservedKey)
{
    _EnsureDeferredKeyProjection();
    if (_pCompositionProcessorEngine == nullptr)
    {
        return;
    }
    switch (_pCompositionProcessorEngine->GetPreservedKeyAction(preservedKey))
    {
    case CCompositionProcessorEngine::PreservedKeyAction::ToggleImeMode:
        HostSettings::RefreshPunctuationLock();
        _deferredProjectedImeOpen = !_deferredProjectedImeOpen;
        _deferredProjectedPunctuationOpen =
            Global::ResolvePunctuationOpen(Global::PreferredPunctuationOpen(
                _deferredProjectedImeOpen, Global::hostState.CapsLockEnabled.load(std::memory_order_relaxed),
                (_deferredProjectedTemporaryJapanesePolicy & FanyImeTemporaryJapanese::EnglishCandidates) != 0,
                _deferredProjectedJapaneseMode, _deferredProjectedPrefersChinesePunctuation)) != FALSE;
        _deferredProjectedInputLength = 0;
        _deferredProjectedRawInput.clear();
        _deferredProjectedCaret = 0;
        _deferredProjectedCandidateActive = false;
        _deferredProjectedZhuyinListOpen = false;
        break;
    case CCompositionProcessorEngine::PreservedKeyAction::ToggleDoubleSingleByteMode:
        _deferredProjectedDoubleSingleByteOpen = !_deferredProjectedDoubleSingleByteOpen;
        break;
    case CCompositionProcessorEngine::PreservedKeyAction::TogglePunctuationMode:
        HostSettings::RefreshPunctuationLock();
        _deferredProjectedPunctuationOpen = Global::ResolvePunctuationOpen(!_deferredProjectedPunctuationOpen) != FALSE;
        if (!Global::IsPunctuationLocked() &&
            IsChinesePunctuationState(
                _deferredProjectedImeOpen, Global::hostState.CapsLockEnabled.load(std::memory_order_relaxed),
                (_deferredProjectedTemporaryJapanesePolicy & FanyImeTemporaryJapanese::EnglishCandidates) != 0,
                _deferredProjectedJapaneseMode))
        {
            _deferredProjectedPrefersChinesePunctuation = _deferredProjectedPunctuationOpen;
        }
        break;
    default:
        break;
    }
}

bool CMetasequoiaIME::_ClassifyDeferredKeyDown(_In_ ITfContext *pContext, WPARAM wParam, LPARAM lParam,
                                               _In_opt_ const WCHAR *translatedWch, _In_opt_ const UINT *modifiersDown,
                                               _Out_ WCHAR *classifiedWch, _Out_ UINT *classifiedCode,
                                               _Out_ _KEYSTROKE_STATE *keyState)
{
    if (pContext == nullptr || classifiedWch == nullptr || classifiedCode == nullptr || keyState == nullptr ||
        _pCompositionProcessorEngine == nullptr || _pThreadMgr == nullptr)
    {
        return false;
    }

    *classifiedWch = translatedWch ? *translatedWch : ConvertVKey(static_cast<UINT>(wParam));
    *classifiedCode = VKeyFromVKPacketAndWchar(static_cast<UINT>(wParam), *classifiedWch);
    keyState->Category = CATEGORY_NONE;
    keyState->Function = FUNCTION_NONE;

    const UINT capturedModifiers = modifiersDown ? *modifiersDown : CaptureIpcModifiers();
    const bool projectedImeOpen = _deferredKeyProjectionValid
                                      ? _deferredProjectedImeOpen
                                      : _pCompositionProcessorEngine->GetIMEMode(_pThreadMgr, _tfClientId) != FALSE;
    if (projectedImeOpen && !_serverUnavailableFallbackActive && !_IsKeyboardDisabled() &&
        (IsJapaneseModeToggle(*classifiedCode, capturedModifiers) ||
         IsCharacterSetInputModeToggle(*classifiedCode, capturedModifiers)))
    {
        keyState->Category = CATEGORY_COMPOSING;
        keyState->Function = *classifiedCode == 'R' ? FUNCTION_LANGUAGE_SWITCH_MODE : FUNCTION_TOGGLE_CHARACTER_SET;
        return true;
    }
    if (projectedImeOpen && !_serverUnavailableFallbackActive && !_IsKeyboardDisabled() &&
        IsEnglishInputModeToggle(*classifiedCode, capturedModifiers))
    {
        keyState->Category = CATEGORY_COMPOSING;
        keyState->Function = FUNCTION_TOGGLE_ENGLISH_CANDIDATES;
        return true;
    }

    // 同上：译文上屏（Ctrl+Enter 高亮那条、Ctrl+数字指定序号那条）也要在这条 Ctrl/Alt 拦截之前
    // 分类，否则这颗键会被交还给应用。
    const bool projectedCandidateActive =
        _deferredKeyProjectionValid ? _deferredProjectedCandidateActive : (_candidateMode == CANDIDATE_ORIGINAL);
    const bool projectedInputActive = _deferredKeyProjectionValid
                                          ? _deferredProjectedInputLength > 0
                                          : _pCompositionProcessorEngine->GetVirtualKeyLength() > 0;
    const CStringRange &composingInput = _pCompositionProcessorEngine->GetKeystrokeBuffer();
    const bool serverTakesTranslationKeys =
        _deferredKeyProjectionValid
            ? Global::ServerTakesTranslationKeys(_deferredProjectedJapaneseMode,
                                                 _deferredProjectedTemporaryJapanesePolicy,
                                                 _deferredProjectedRawInput.data(), _deferredProjectedRawInput.size())
            : Global::ServerTakesTranslationKeys(
                  Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed),
                  GetTemporaryJapanesePolicy(), composingInput.Get(), composingInput.GetLength());
    // DR Dict 查高亮候选（Ctrl+Shift+Enter）同理，与同步分类器一致。
    if (projectedImeOpen && !_IsKeyboardDisabled() &&
        ((projectedCandidateActive &&
          (IsTranslationCommitShortcut(*classifiedCode, capturedModifiers, serverTakesTranslationKeys) ||
           IsTranslationDigitShortcut(*classifiedCode, capturedModifiers, serverTakesTranslationKeys))) ||
         (!_serverUnavailableFallbackActive && projectedCandidateActive &&
          IsDictionaryCandidateLookupShortcut(*classifiedCode, capturedModifiers)) ||
         (!_serverUnavailableFallbackActive && projectedInputActive &&
          IsPinyinCommitShortcut(*classifiedCode, capturedModifiers))))
    {
        keyState->Category = CATEGORY_CANDIDATE;
        keyState->Function = FUNCTION_SERVER_CANDIDATE_KEY;
        return true;
    }

    // Other Ctrl/Alt/Windows combinations belong to the application. In particular,
    // never turn a recovery FIFO into a shortcut sink. The segment edit chords
    // (Ctrl+Backspace, Ctrl+Left, Ctrl+Right) are the exception; their unit
    // length is Server-owned, and the projection may already be invalid, so the
    // liveness test falls back to the projected input when one exists and to
    // the real state otherwise.
    {
        const bool projectedCompositionActive =
            _deferredKeyProjectionValid
                ? (_deferredProjectedInputLength > 0 || _deferredProjectedCandidateActive)
                : (_pCompositionProcessorEngine->GetVirtualKeyLength() > 0 || _candidateMode != CANDIDATE_NONE);
        const KEYSTROKE_FUNCTION segmentEdit = SegmentEditFunction(*classifiedCode, capturedModifiers);
        if (segmentEdit != FUNCTION_NONE && !_IsKeyboardDisabled() &&
            (projectedCompositionActive || !GlobalIme::word_for_creating_word.empty()))
        {
            keyState->Category = CATEGORY_COMPOSING;
            keyState->Function = segmentEdit;
            return true;
        }
    }
    if ((capturedModifiers & 0b00000110) != 0 || (GetAsyncKeyState(VK_LWIN) & 0x8000) != 0 ||
        (GetAsyncKeyState(VK_RWIN) & 0x8000) != 0 || IsBareModifierKey(*classifiedCode) || _IsKeyboardDisabled())
    {
        return false;
    }

    DeferredShadowState shadow;
    if (_deferredKeyProjectionValid)
    {
        shadow.imeOpen = _deferredProjectedImeOpen;
        shadow.japaneseMode = _deferredProjectedJapaneseMode;
        shadow.temporaryJapanesePolicy = _deferredProjectedTemporaryJapanesePolicy;
        shadow.punctuationOpen = _deferredProjectedPunctuationOpen;
        shadow.prefersChinesePunctuation = _deferredProjectedPrefersChinesePunctuation;
        shadow.doubleSingleByteOpen = _deferredProjectedDoubleSingleByteOpen;
        shadow.inputLength = _deferredProjectedInputLength;
        shadow.rawInput = _deferredProjectedRawInput;
        shadow.caret = _deferredProjectedCaret;
        shadow.candidateActive = _deferredProjectedCandidateActive;
        shadow.zhuyinListOpen = _deferredProjectedZhuyinListOpen;
    }
    else
    {
        shadow.imeOpen = _pCompositionProcessorEngine->GetIMEMode(_pThreadMgr, _tfClientId) != FALSE;
        shadow.japaneseMode = Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed);
        shadow.temporaryJapanesePolicy = GetTemporaryJapanesePolicy();
        shadow.punctuationOpen = _pCompositionProcessorEngine->GetPunctuationMode(_pThreadMgr, _tfClientId) != FALSE;
        shadow.prefersChinesePunctuation = Global::hostState.ManualPunctuation.PrefersChinese();
        shadow.doubleSingleByteOpen =
            _pCompositionProcessorEngine->GetDoubleSingleByteMode(_pThreadMgr, _tfClientId) != FALSE;
        shadow.inputLength = min(static_cast<size_t>(MAX_PINYIN_LENGTH),
                                 static_cast<size_t>(_pCompositionProcessorEngine->GetVirtualKeyLength()));
        const CStringRange &buffer = _pCompositionProcessorEngine->GetKeystrokeBuffer();
        if (buffer.Get() && buffer.GetLength() > 0)
        {
            shadow.rawInput.assign(buffer.Get(), buffer.GetLength());
        }
        shadow.caret =
            min(static_cast<size_t>(_pCompositionProcessorEngine->GetCaretPosition()), shadow.rawInput.size());
        shadow.candidateActive = _candidateMode == CANDIDATE_ORIGINAL;
        shadow.zhuyinListOpen = Global::ZhuyinCandidateListOpen.load(std::memory_order_relaxed);
    }

    // Settings can change while keys wait. Keep the projected English toggle, but
    // always use the latest configured R-mode eligibility.
    shadow.temporaryJapanesePolicy = static_cast<FanyImeTemporaryJapanese::Policy>(
        (shadow.temporaryJapanesePolicy & FanyImeTemporaryJapanese::EnglishCandidates) |
        (GetTemporaryJapanesePolicy() & (FanyImeTemporaryJapanese::Allowed | FanyImeTemporaryJapanese::Reverse |
                                         FanyImeTemporaryJapanese::JisKana | FanyImeTemporaryJapanese::EditByKana)));

    const auto setKeyState = [keyState](KEYSTROKE_CATEGORY category, KEYSTROKE_FUNCTION function) {
        keyState->Category = category;
        keyState->Function = function;
        return true;
    };

    if (shadow.imeOpen && FanyImeTemporaryJapanese::RouteRomajiUnitEdit(
                              shadow.japaneseMode, shadow.temporaryJapanesePolicy, shadow.rawInput.data(),
                              shadow.rawInput.size(), shadow.caret, *classifiedCode, *classifiedWch, capturedModifiers))
        return setKeyState(CATEGORY_CANDIDATE, FUNCTION_ROMAJI_UNIT_EDIT);
    if (shadow.imeOpen &&
        ClassifyJisKana(*classifiedCode, lParam, capturedModifiers, shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                        shadow.rawInput.data(), shadow.rawInput.size(), *classifiedWch))
        return setKeyState(CATEGORY_CANDIDATE, FUNCTION_JIS_KANA);

    // Backspace hold guard (#347): inside a hold that began in composition, a
    // repeat that arrives after the projected composition is gone must still be
    // claimed. Handing it back here would make it application text and delete
    // document content; instead it is queued as an ordinary FUNCTION_BACKSPACE
    // and swallowed by _DispatchKeyDown when it replays.
    //
    // This is ShouldSuppressBackspaceRepeat against the projected state, widened
    // by one case: an empty projected buffer is claimed even while
    // word_for_creating_word is still set. That is the retraction window of #35,
    // where the queued Backspace may restore the spelling and leave the
    // composition alive -- the regular classifier cannot claim VK_BACK once the
    // projected length is 0, so the replay side has to re-test the real state
    // instead of letting the host delete document text here.
    if (static_cast<UINT>(wParam) == VK_BACK && _backspaceHoldArmed && IsAutoRepeat(lParam) &&
        shadow.inputLength == 0 && !shadow.candidateActive)
    {
        return setKeyState(CATEGORY_COMPOSING, FUNCTION_BACKSPACE);
    }

    // Tab right after the key that commits: the composition is still on screen,
    // so claim it from the projected state and run it once the commit is done.
    if (shadow.imeOpen && shadow.inputLength == 0 && !shadow.candidateActive &&
        (_deferredKeyProjectionValid || (_IsComposing() == FALSE && _candidateMode == CANDIDATE_NONE)) &&
        _CanJumpOutOfPair(pContext, *classifiedCode, capturedModifiers))
    {
        return setKeyState(CATEGORY_COMPOSING, FUNCTION_JUMP_OUT_OF_PAIR);
    }

    // 与同步路径（CompositionProcessorEngine_KeyClassify.cpp）一致：直接辅助码下进入末尾辅助码的引导键和删掉它的退格
    // 交给 Server 改写，按影子状态算。
    if (shadow.imeOpen && !shadow.japaneseMode &&
        CCompositionProcessorEngine::IsDirectHelpcodeEndTriggerRewriteKey(
            *classifiedCode, *classifiedWch, shadow.rawInput.data(), shadow.rawInput.size(), shadow.caret))
    {
        return setKeyState(CATEGORY_COMPOSING, FUNCTION_SERVER_COMPOSITION_REWRITE);
    }

    if (shadow.imeOpen && !shadow.japaneseMode && Global::hostState.ZhuyinSchemeEnabled.load(std::memory_order_relaxed))
    {
        const bool zhuyinComposing =
            shadow.inputLength != 0 || shadow.candidateActive ||
            (!_deferredKeyProjectionValid && (_IsComposing() != FALSE || _candidateMode != CANDIDATE_NONE));
        const FanyImeZhuyin::KeyContext zhuyinCtx{
            /*zhuyin_active=*/true, zhuyinComposing,
            shadow.zhuyinListOpen,  (GetKeyState(VK_CAPITAL) & 0x0001) != 0,
            capturedModifiers,
        };
        const auto action =
            FanyImeZhuyin::ClassifyKey(*classifiedCode, static_cast<uint32_t>(*classifiedWch), zhuyinCtx);
        switch (action)
        {
        case FanyImeZhuyin::KeyAction::Input:
            return setKeyState(CATEGORY_COMPOSING, FUNCTION_INPUT);
        case FanyImeZhuyin::KeyAction::ToneOrSpace:
        case FanyImeZhuyin::KeyAction::SelectByNumber:
        case FanyImeZhuyin::KeyAction::CommitEnter:
        case FanyImeZhuyin::KeyAction::OpenList:
        case FanyImeZhuyin::KeyAction::NavigateList:
        case FanyImeZhuyin::KeyAction::Backspace:
        case FanyImeZhuyin::KeyAction::Escape:
        case FanyImeZhuyin::KeyAction::Hold:
            return setKeyState(CATEGORY_CANDIDATE, FUNCTION_SERVER_CANDIDATE_KEY);
        case FanyImeZhuyin::KeyAction::ShiftPunctuation:
            return zhuyinComposing ? setKeyState(CATEGORY_CANDIDATE, FUNCTION_SERVER_CANDIDATE_KEY)
                                   : setKeyState(CATEGORY_COMPOSING, FUNCTION_PUNCTUATION);
        case FanyImeZhuyin::KeyAction::PassThrough:
        default:
            // Unclaimed keys under Zhuyin never fall through into Pinyin/punctuation rules.
            return false;
        }
    }

    // 小键盘输入数字：与同步路径同一条规则，按影子状态算。
    if (shadow.imeOpen && CCompositionProcessorEngine::IsNumpadDigitInputKey(
                              *classifiedCode, *classifiedWch, capturedModifiers, shadow.rawInput.size(),
                              FanyImeTemporaryJapanese::IsMode(shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                                                               shadow.rawInput.data(), shadow.rawInput.size())))
    {
        return setKeyState(CATEGORY_COMPOSING, FUNCTION_INPUT);
    }

    // 二三候选的 ; '，与同步路径的 IsCandidateSlotCharacterKey 同一条规则，按影子状态算：日语模式下照旧，英文候选模式里
    // 单引号仍是输入。生效时单引号不再是手动隔音符；分号让给下面的 ing 韵母和辅助码引导键。
    const bool candidateSlotCharacterKey =
        shadow.imeOpen &&
        FanyImeCandidateSelectKeys::IsEnabledCharacterKey(
            Global::hostState.CandidateSelectKeys.load(std::memory_order_relaxed), *classifiedCode, *classifiedWch) &&
        !FanyImeTemporaryJapanese::IsMode(shadow.japaneseMode, shadow.temporaryJapanesePolicy, shadow.rawInput.data(),
                                          shadow.rawInput.size()) &&
        !(*classifiedCode == VK_OEM_7 &&
          (shadow.temporaryJapanesePolicy & FanyImeTemporaryJapanese::EnglishCandidates) != 0);

    _KEYSTROKE_STATE inputState = {};
    WCHAR inputWch = *classifiedWch;
    bool isInputKey = false;
    if (shadow.imeOpen)
    {
        isInputKey = _pCompositionProcessorEngine->IsVirtualKeyNeedForFreshComposition(*classifiedCode, &inputWch,
                                                                                       &inputState) != FALSE;
        // A queued language switch can change CN/JP before its settings snapshot arrives.
        // Only the long-vowel key depends on that language in the fresh helper.
        if (*classifiedCode == VK_OEM_MINUS && *classifiedWch == L'-')
        {
            isInputKey = ClassifyJapaneseKey(*classifiedCode, *classifiedWch, capturedModifiers, shadow.japaneseMode,
                                             shadow.temporaryJapanesePolicy, shadow.rawInput.data(),
                                             shadow.rawInput.size(), shadow.inputLength > 0)
                             .Function == FUNCTION_INPUT;
        }
        if (!isInputKey && shadow.inputLength > 0 &&
            ((*classifiedWch == L'\'' && !candidateSlotCharacterKey) ||
             (_pCompositionProcessorEngine->IsWildcard() &&
              _pCompositionProcessorEngine->IsWildcardChar(*classifiedWch))))
        {
            isInputKey = true;
        }
        // 直接辅助码开着时 ; 韵母不看奇偶（辅码会打乱奇偶），交给下面的 IsDirectHelpcodeInputKey，与同步路径和
        // Server 用同一条规则；这里再按奇偶放行，uiab/; 这类输入两边就会分叉。
        if (!isInputKey && !shadow.japaneseMode &&
            Global::hostState.MicrosoftShuangpinEnabled.load(std::memory_order_relaxed) &&
            !Global::hostState.DirectHelpcodeEnabled.load(std::memory_order_relaxed) && *classifiedCode == VK_OEM_1 &&
            *classifiedWch == L';' && !shadow.rawInput.empty())
        {
            // 与同步路径同一条规则：大写触发开着、或缓冲里有末尾段时，段不算这一节的键。
            isInputKey = FanyImeMidSentenceHelpcode::AcceptsSemicolonFinalAt(
                shadow.rawInput.data(), shadow.rawInput.size(), min(shadow.caret, shadow.rawInput.size()),
                {Global::hostState.MidSentenceHelpcodeUppercaseEnabled.load(std::memory_order_relaxed),
                 (Global::hostState.EndHelpcodeTriggers.load(std::memory_order_relaxed) &
                  FanyImeEndHelpcode::kUppercase) != 0});
        }
        // 与 CompositionProcessorEngine_KeyClassify.cpp 的句中辅助码、末尾辅助码（间接）判断一致，按影子状态算。
        if (!isInputKey && !shadow.japaneseMode)
        {
            isInputKey = CCompositionProcessorEngine::IsMidSentenceHelpcodeTriggerKey(
                *classifiedCode, *classifiedWch, shadow.rawInput.data(), shadow.rawInput.size(), shadow.caret);
        }
        // 直接辅助码的 / 与不看奇偶的 ; 韵母，同样按影子状态算。
        if (!isInputKey && !shadow.japaneseMode)
        {
            isInputKey = CCompositionProcessorEngine::IsDirectHelpcodeInputKey(
                *classifiedCode, *classifiedWch, shadow.rawInput.data(), shadow.rawInput.size(), shadow.caret);
        }
        // T 模式指定日期时间的数字、/ 和 :，与同步路径同一条形状规则，按影子状态算。
        if (!isInputKey && !shadow.japaneseMode)
        {
            isInputKey = CCompositionProcessorEngine::IsDateTimeInputKey(
                *classifiedCode, *classifiedWch, shadow.rawInput.data(), shadow.rawInput.size(), shadow.caret);
        }
        // V 模式列着候选时，字母是选词键而不是输入：否则上面那个空组合判定会把它当字母输入。
        if (isInputKey && shadow.candidateActive &&
            CCompositionProcessorEngine::IsVModeSelectionLetterKey(*classifiedCode, shadow.rawInput.data(),
                                                                   shadow.rawInput.size()))
        {
            isInputKey = false;
        }
        // V 模式的数字和运算符，同上。
        if (!isInputKey && !shadow.japaneseMode)
        {
            isInputKey = CCompositionProcessorEngine::IsVModeInputKey(*classifiedWch, shadow.rawInput.data(),
                                                                      shadow.rawInput.size(), shadow.caret);
        }
        // Same "input in progress" as _IsKeyEaten: a live candidate list or the
        // #35 retraction window keeps the key IME-owned even with an empty
        // projected buffer, and without a projection the real state decides.
        const bool inputInProgress =
            shadow.inputLength != 0 || shadow.candidateActive || !GlobalIme::word_for_creating_word.empty() ||
            (!_deferredKeyProjectionValid && (_IsComposing() != FALSE || _candidateMode != CANDIDATE_NONE));
        if (ShouldPassCapsLockAlphabet((GetKeyState(VK_CAPITAL) & 0x0001) != 0, inputInProgress, *classifiedCode,
                                       *classifiedWch))
        {
            // Match the normal fresh-composition path for CapsLock with or without Shift
            isInputKey = false;
        }
    }

    if (shadow.imeOpen && FanyImeTemporaryJapanese::RouteScriptKey(
                              SupportsJapaneseScriptKeys(), shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                              shadow.rawInput.data(), shadow.rawInput.size(), *classifiedCode, capturedModifiers,
                              SupportsJapaneseScriptComposition() && !GlobalIme::word_for_creating_word.empty()))
        return setKeyState(CATEGORY_CANDIDATE, FUNCTION_SERVER_CANDIDATE_KEY);
    // Same direct-output rule as _IsKeyEaten, on the projected state. A pending
    // revert is not considered: a queued key never replays as one.
    const bool japaneseSmartPunctuation = FanyImeTemporaryJapanese::ShouldHandleJapaneseSmartPunctuationLocally(
        shadow.japaneseMode, shadow.punctuationOpen && !shadow.doubleSingleByteOpen, shadow.inputLength > 0,
        shadow.candidateActive, Global::hostState.SmartPunctuationEnabled.load(std::memory_order_relaxed),
        Global::hostState.SmartPunctuationDirectDigitEnabled.load(std::memory_order_relaxed) ||
            Global::hostState.SmartPunctuationDirectLetterEnabled.load(std::memory_order_relaxed),
        /*revertArmed=*/false, *classifiedWch);
    if (shadow.imeOpen && !japaneseSmartPunctuation && SupportsJapaneseStandaloneMarks() &&
        FanyImeTemporaryJapanese::RouteStandaloneMark(shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                                                      shadow.rawInput.data(), shadow.rawInput.size(), *classifiedCode,
                                                      *classifiedWch, capturedModifiers))
        return setKeyState(CATEGORY_CANDIDATE, FUNCTION_SERVER_CANDIDATE_KEY);
    if (shadow.imeOpen &&
        FanyImeTemporaryJapanese::RouteCandidateKey(
            SupportsJapaneseCandidateKeys(), shadow.japaneseMode, shadow.temporaryJapanesePolicy,
            shadow.rawInput.data(), shadow.rawInput.size(), *classifiedCode, *classifiedWch, capturedModifiers))
        return setKeyState(CATEGORY_CANDIDATE, FUNCTION_SERVER_CANDIDATE_KEY);
    const auto japaneseKey = ClassifyJapaneseKey(
        *classifiedCode, *classifiedWch, capturedModifiers, shadow.japaneseMode, shadow.temporaryJapanesePolicy,
        shadow.rawInput.data(), shadow.rawInput.size(), shadow.inputLength > 0);
    const bool japaneseKeyMode = FanyImeTemporaryJapanese::IsMode(shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                                                                  shadow.rawInput.data(), shadow.rawInput.size());
    if (isInputKey &&
        (japaneseKey.Function == FUNCTION_INPUT ||
         (japaneseKeyMode && shadow.inputLength > 0 && *classifiedCode == VK_OEM_7 && *classifiedWch == L'\'')))
        return setKeyState(CATEGORY_COMPOSING, FUNCTION_INPUT);

    if (shadow.candidateActive && isInputKey)
    {
        return setKeyState(CATEGORY_CANDIDATE, FUNCTION_FINALIZE_CANDIDATELIST_AND_INPUT);
    }
    if (!shadow.candidateActive && isInputKey)
    {
        return setKeyState(CATEGORY_COMPOSING, FUNCTION_INPUT);
    }

    if (shadow.imeOpen && shadow.inputLength > 0)
    {
        const bool candidateKey = shadow.candidateActive;
        switch (*classifiedCode)
        {
        case VK_BACK:
            return candidateKey ? setKeyState(CATEGORY_CANDIDATE, FUNCTION_CANCEL)
                                : setKeyState(CATEGORY_COMPOSING, FUNCTION_BACKSPACE);
        case VK_DELETE:
            return candidateKey ? setKeyState(CATEGORY_CANDIDATE, FUNCTION_CANCEL)
                                : setKeyState(CATEGORY_COMPOSING, FUNCTION_DELETE);
        case VK_SPACE:
            return setKeyState(CATEGORY_CANDIDATE, FUNCTION_CONVERT);
        case VK_RETURN:
            return candidateKey ? setKeyState(CATEGORY_CANDIDATE, FUNCTION_FINALIZE_CANDIDATELIST)
                                : setKeyState(CATEGORY_CANDIDATE, FUNCTION_FINALIZE_CANDIDATELISTForVKReturn);
        case VK_ESCAPE:
            return setKeyState(CATEGORY_CANDIDATE, FUNCTION_CANCEL);
        case VK_LEFT:
            // 与同步路径一致：候选态下横排左右键选词开着时交给 Server 定。
            return setKeyState(CATEGORY_COMPOSING, candidateKey && UsesHorizontalArrowSelection()
                                                       ? FUNCTION_MOVE_LEFT_CANDIDATE
                                                       : FUNCTION_MOVE_LEFT);
        case VK_RIGHT:
            return setKeyState(CATEGORY_COMPOSING, candidateKey && UsesHorizontalArrowSelection()
                                                       ? FUNCTION_MOVE_RIGHT_CANDIDATE
                                                       : FUNCTION_MOVE_RIGHT);
        case VK_HOME:
            return setKeyState(CATEGORY_COMPOSING, FUNCTION_MOVE_HOME);
        case VK_END:
            return setKeyState(CATEGORY_COMPOSING, FUNCTION_MOVE_END);
        case VK_OEM_MINUS:
        case VK_OEM_PLUS:
            if (japaneseKeyMode)
            {
                // 日语模式禁用 -/= 翻页：'-' 输入长音符（ー），其余字符退回标点上屏。
                return setKeyState(japaneseKey.Category, japaneseKey.Function);
            }
            return setKeyState(CATEGORY_CANDIDATE, FUNCTION_SERVER_CANDIDATE_KEY);
        case VK_OEM_COMMA:
        case VK_OEM_PERIOD:
        case VK_OEM_4:
        case VK_OEM_6:
        case VK_TAB:
        case VK_PRIOR:
        case VK_NEXT:
        case VK_UP:
        case VK_DOWN:
            return setKeyState(CATEGORY_CANDIDATE, FUNCTION_SERVER_CANDIDATE_KEY);
        default:
            break;
        }

        // Same order as the sync classifier: a V-mode letter selects (a is the first candidate), then a
        // highlighted-candidate punctuation such as Shift+0 ')' commits with punctuation, and only then does
        // the digit key code select. Checking the key code first would turn Shift+digit punctuation into
        // number selection.
        if (shadow.candidateActive && CCompositionProcessorEngine::IsVModeSelectionLetterKey(
                                          *classifiedCode, shadow.rawInput.data(), shadow.rawInput.size()))
        {
            return setKeyState(CATEGORY_CANDIDATE, FUNCTION_SELECT_BY_NUMBER);
        }
        // 与同步路径一致：直接弄出 ￥ / ¥ 的键盘把键交给标点上屏，等 Server 回金额文本。
        if (shadow.candidateActive && FanyImeVModeInput::IsCurrencySymbol(*classifiedWch) &&
            FanyImeVModeInput::IsComposition(shadow.rawInput.data(), shadow.rawInput.size(),
                                             Global::hostState.VModeTrigger.load(std::memory_order_relaxed)))
        {
            return setKeyState(CATEGORY_COMPOSING, FUNCTION_PUNCTUATION);
        }
        // 二三候选的 ; '：与同步路径一样排在标点顶高亮候选之前。
        if (candidateSlotCharacterKey)
        {
            return setKeyState(CATEGORY_CANDIDATE, FUNCTION_SELECT_BY_NUMBER);
        }
        if (shadow.candidateActive && *classifiedWch != L'\0' &&
            Global::CommitWithHighlightedCandPunc.count(*classifiedWch) > 0)
        {
            return setKeyState(CATEGORY_COMPOSING, FUNCTION_PUNCTUATION);
        }
        if (IsCandidateDigitKey(*classifiedCode))
        {
            return setKeyState(CATEGORY_CANDIDATE, FUNCTION_SELECT_BY_NUMBER);
        }
        if (Global::CommitWithHighlightedCandPunc.count(*classifiedWch) > 0 ||
            (shadow.punctuationOpen && _pCompositionProcessorEngine->IsPunctuation(*classifiedWch)))
        {
            return setKeyState(CATEGORY_COMPOSING, FUNCTION_PUNCTUATION);
        }
        return false;
    }

    // Same numpad '/' exception as _IsKeyEaten.
    if (shadow.punctuationOpen && *classifiedCode != VK_DIVIDE &&
        _pCompositionProcessorEngine->IsPunctuation(*classifiedWch))
    {
        return setKeyState(CATEGORY_COMPOSING, FUNCTION_PUNCTUATION);
    }
    if (shadow.doubleSingleByteOpen && _pCompositionProcessorEngine->IsDoubleSingleByte(*classifiedWch))
    {
        return setKeyState(CATEGORY_COMPOSING, FUNCTION_DOUBLE_SINGLE_BYTE);
    }
    if (!shadow.imeOpen && *classifiedWch != L'\0' && std::iswprint(static_cast<wint_t>(*classifiedWch)) != 0)
    {
        // A queued Shift may make this future key English. It still belongs
        // behind the FIFO prefix; CATEGORY_NONE/FUNCTION_NONE marks a direct
        // application-text replay instead of misclassifying it as Chinese.
        return true;
    }
    return false;
}

_KEYSTROKE_STATE CMetasequoiaIME::_ResolvePagingHelpcodeKeyState(UINT code, WCHAR wch, const _KEYSTROKE_STATE &keyState)
{
    UNREFERENCED_PARAMETER(wch);
    _KEYSTROKE_STATE resolved = keyState;
    const bool afterPagingKey = _pagingHelpcodeHint;
    if (keyState.Function == FUNCTION_SERVER_CANDIDATE_KEY)
    {
        // 上下键只移高亮，翻过的页还在，预判保持不变；其余候选键按是不是生效分组里的翻页键算。
        if (code != VK_UP && code != VK_DOWN)
        {
            _pagingHelpcodeHint = (Global::hostState.PagingHelpcodeKeys.load(std::memory_order_relaxed) &
                                   FanyImePagingHelpcode::GroupForKey(code)) != 0;
        }
    }
    else
    {
        _pagingHelpcodeHint = false;
    }

    if (!_deferredKeyProjectionValid ||
        FanyImeTemporaryJapanese::IsMode(_deferredProjectedJapaneseMode, _deferredProjectedTemporaryJapanesePolicy,
                                         _deferredProjectedRawInput.data(), _deferredProjectedRawInput.size()) ||
        _msgWndHandle == nullptr || !UsesPagingHelpcodeTrigger())
    {
        return resolved;
    }
    const WCHAR *raw = _deferredProjectedRawInput.data();
    const size_t size = _deferredProjectedRawInput.size();
    const size_t caret = min(_deferredProjectedCaret, size);
    const bool letter = afterPagingKey && keyState.Function == FUNCTION_INPUT && code >= 'A' && code <= 'Z' &&
                        FanyImePagingHelpcode::AcceptsLetterAt(raw, size, caret);
    const bool backspace = keyState.Function == FUNCTION_BACKSPACE && code == VK_BACK &&
                           FanyImePagingHelpcode::IsHelpcodeBackspaceAt(raw, size, caret);
    if (letter || backspace)
    {
        // 进不进辅助码（字母）、回不回得到翻页时的那一页（退格）只有 Server 知道：不自己改缓冲，等它的
        // CompositionRestored，派发时打上 FanyImePipeFlags::PagingHelpcodeRewrite。
        resolved.Category = CATEGORY_COMPOSING;
        resolved.Function = FUNCTION_SERVER_COMPOSITION_REWRITE;
    }
    return resolved;
}

bool CMetasequoiaIME::_QueueDeferredKeyDown(_In_ ITfContext *pContext, WPARAM wParam, LPARAM lParam,
                                            WCHAR translatedWch, UINT modifiersDown, const _KEYSTROKE_STATE &keyState,
                                            bool scheduleDrain)
{
    // Repeats are owned but do not enqueue another global configuration toggle.
    if ((keyState.Function == FUNCTION_TOGGLE_CHARACTER_SET ||
         keyState.Function == FUNCTION_TOGGLE_ENGLISH_CANDIDATES) &&
        (lParam & 0x40000000) != 0)
        return true;
    if (pContext == nullptr || !_DeferredKeyQueueHasCapacity())
    {
        return false;
    }

    pContext->AddRef();
    DeferredKeyDown key;
    key.kind = keyState.Category == CATEGORY_NONE && keyState.Function == FUNCTION_NONE
                   ? DeferredKeyDown::Kind::ApplicationText
                   : DeferredKeyDown::Kind::KeyDown;
    key.context = pContext;
    key.wParam = wParam;
    key.lParam = lParam;
    key.translatedWch = translatedWch;
    key.modifiersDown = modifiersDown;
    key.keyState = keyState;
    if (key.kind == DeferredKeyDown::Kind::KeyDown)
    {
        // 每颗键都按进队列的顺序经过这里，翻页键触发辅助码的预判（上一颗键是不是翻页键）就在这里按顺序维护，
        // 投影出的缓冲正是这颗键之前的样子。
        _EnsureDeferredKeyProjection();
        key.keyState = _ResolvePagingHelpcodeKeyState(
            VKeyFromVKPacketAndWchar(static_cast<UINT>(wParam), translatedWch), translatedWch, keyState);
    }
    else
    {
        _pagingHelpcodeHint = false;
    }
    key.focusGeneration = _deferredKeyFocusGeneration;
    key.queuedAt = std::chrono::steady_clock::now();
    _deferredKeyDowns.push_back(key);
    if (key.kind == DeferredKeyDown::Kind::KeyDown)
    {
        _ApplyDeferredKeyProjection(key.keyState, translatedWch,
                                    VKeyFromVKPacketAndWchar(static_cast<UINT>(wParam), translatedWch));
    }
    else
    {
        _EnsureDeferredKeyProjection();
    }
    if (scheduleDrain)
    {
        _ScheduleDeferredKeyDownDrain();
    }
    return true;
}

bool CMetasequoiaIME::_QueueDeferredPreservedKey(_In_ ITfContext *pContext, REFGUID preservedKey)
{
    if (pContext == nullptr || !_DeferredKeyQueueHasCapacity())
    {
        return false;
    }

    pContext->AddRef();
    DeferredKeyDown key;
    key.kind = DeferredKeyDown::Kind::PreservedKey;
    key.context = pContext;
    key.preservedKey = preservedKey;
    key.focusGeneration = _deferredKeyFocusGeneration;
    key.queuedAt = std::chrono::steady_clock::now();
    _deferredKeyDowns.push_back(key);
    _ApplyDeferredPreservedKeyProjection(preservedKey);
    _ScheduleDeferredKeyDownDrain();
    return true;
}

void CMetasequoiaIME::_ClearDeferredKeyDowns()
{
    const size_t queuedCount = _deferredKeyDowns.size();
    const bool hadInFlight = _hasDeferredKeyInFlight;
    const uint64_t inFlightToken = _deferredKeyReplayToken;
    if (queuedCount != 0 || hadInFlight)
    {
        DebugTsfIssue47(L"deferred-queue-cleared", FANY_IME_NO_REQUEST_ID,
                        hadInFlight ? static_cast<UINT>(_deferredKeyInFlight.wParam) : 0,
                        hadInFlight ? _deferredKeyInFlight.translatedWch : L'\0',
                        hadInFlight ? _deferredKeyInFlight.keyState.Category : 0,
                        hadInFlight ? _deferredKeyInFlight.keyState.Function : 0, -1, _IsComposing(),
                        _pCompositionProcessorEngine ? _pCompositionProcessorEngine->GetVirtualKeyLength() : 0, S_FALSE,
                        inFlightToken);
    }
    // A posted drain belongs to the current message window/generation.  It
    // may never run if Deactivate destroys that window, so never carry this
    // latch into a later Activate on the same TIP instance.
    _deferredKeyDrainPosted = false;
    if (++_deferredKeyFocusGeneration == 0)
    {
        ++_deferredKeyFocusGeneration;
    }
    while (!_deferredKeyDowns.empty())
    {
        ITfContext *context = _deferredKeyDowns.front().context;
        _deferredKeyDowns.pop_front();
        if (context)
        {
            context->Release();
        }
    }
    if (_hasDeferredKeyInFlight)
    {
        ITfContext *context = _deferredKeyInFlight.context;
        _hasDeferredKeyInFlight = false;
        _deferredKeyReplayToken = 0;
        _deferredKeyInFlight = {};
        if (context)
        {
            context->Release();
        }
    }
    _deferredKeyProjectionValid = false;
    _deferredProjectedImeOpen = false;
    _deferredProjectedJapaneseMode = false;
    _deferredProjectedTemporaryJapanesePolicy = 0;
    _deferredProjectedPunctuationOpen = false;
    _deferredProjectedDoubleSingleByteOpen = false;
    _deferredProjectedInputLength = 0;
    _deferredProjectedRawInput.clear();
    _deferredProjectedCaret = 0;
    _deferredProjectedCandidateActive = false;
    _deferredProjectedZhuyinListOpen = false;
    _shiftHotkeyArmed = false;
    _ctrlHotkeyArmed = false;
    _backspaceHoldArmed = false;
}

void CMetasequoiaIME::_ArmEmptyDeferredProjection()
{
    // Keys typed while the reset is pending are drained after it has cancelled
    // the composition, so classify them against that empty composition rather
    // than against the one still on screen.
    _deferredKeyProjectionValid = false;
    _EnsureDeferredKeyProjection();
    _deferredProjectedInputLength = 0;
    _deferredProjectedRawInput.clear();
    _deferredProjectedCaret = 0;
    _deferredProjectedCandidateActive = false;
    _deferredProjectedZhuyinListOpen = false;
}

void CMetasequoiaIME::_ReleaseIdleDeferredProjection()
{
    // Once the reset gate has reopened and nothing is queued, the real
    // composition is authoritative again and the healthy path (including the
    // synchronous first-key drain) must not stay behind a stale barrier.
    if (!_deferredKeyProjectionValid || !_deferredKeyDowns.empty() || _hasDeferredKeyInFlight ||
        _focus.IsLocalResetPending())
    {
        return;
    }
    _deferredKeyProjectionValid = false;
    _deferredProjectedInputLength = 0;
    _deferredProjectedRawInput.clear();
    _deferredProjectedCaret = 0;
    _deferredProjectedCandidateActive = false;
    _deferredProjectedZhuyinListOpen = false;
}

void CMetasequoiaIME::_ResetSessionAfterFailure(DeferredKeyFailureKind kind, LocalResetText text)
{
    if (kind == DeferredKeyFailureKind::Stale)
    {
        return;
    }
    DebugTsfIssue47(L"session-failure-reset", FANY_IME_NO_REQUEST_ID, 0, L'\0', 0, static_cast<UINT>(kind), -1,
                    _IsComposing(),
                    _pCompositionProcessorEngine ? _pCompositionProcessorEngine->GetVirtualKeyLength() : 0, S_FALSE,
                    _deferredKeyReplayToken);
    // Every queued key was classified against the composition that is being
    // discarded: swallow them with it, never hand them back or resend them.
    // The Backspace hold guard survives, so the rest of a hold that began in
    // the composition cannot delete document text once it is gone (#347).
    const bool backspaceHoldArmed = _backspaceHoldArmed;
    _ClearDeferredKeyDowns();
    _backspaceHoldArmed = backspaceHoldArmed;

    if (kind == DeferredKeyFailureKind::Transport)
    {
        MarkNamedpipeSessionDirtyForOwner(this, LocalResetText::Keep);
    }
    else if (kind == DeferredKeyFailureKind::Resync)
    {
        (void)_RequestLocalResync(text);
    }
    // Offline keeps the local composition: it is the only authority there.
    if (kind != DeferredKeyFailureKind::Offline && _focus.IsLocalResetPending())
    {
        _ArmEmptyDeferredProjection();
    }
    _TryLeaveServerUnavailableFallback();
}

void CMetasequoiaIME::_CompleteDeferredKeyReplay(uint64_t replayToken)
{
    if (replayToken == 0 || !_hasDeferredKeyInFlight || _deferredKeyReplayToken != replayToken)
    {
        return;
    }

    DebugTsfIssue47(L"deferred-replay-complete", FANY_IME_NO_REQUEST_ID, static_cast<UINT>(_deferredKeyInFlight.wParam),
                    _deferredKeyInFlight.translatedWch, _deferredKeyInFlight.keyState.Category,
                    _deferredKeyInFlight.keyState.Function, 1, _IsComposing(),
                    _pCompositionProcessorEngine ? _pCompositionProcessorEngine->GetVirtualKeyLength() : 0, S_OK,
                    replayToken);

    ITfContext *context = _deferredKeyInFlight.context;
    if (_deferredKeyDowns.empty())
    {
        // The exact final edit session has completed, so the real composition
        // has caught up with the future projection.
        _deferredKeyProjectionValid = false;
        _deferredProjectedInputLength = 0;
        _deferredProjectedRawInput.clear();
        _deferredProjectedCaret = 0;
        _deferredProjectedCandidateActive = false;
        _deferredProjectedZhuyinListOpen = false;
    }
    _deferredKeyInFlight = {};
    _hasDeferredKeyInFlight = false;
    _deferredKeyReplayToken = 0;
    if (context)
    {
        context->Release();
    }
    _TryLeaveServerUnavailableFallback();
    _ScheduleDeferredKeyDownDrain();
}

bool CMetasequoiaIME::_IsDeferredKeyReplayCurrent(uint64_t replayToken, uint64_t focusGeneration,
                                                  _In_opt_ ITfContext *expectedContext) const
{
    return replayToken != 0 && _hasDeferredKeyInFlight && _deferredKeyReplayToken == replayToken &&
           focusGeneration == _deferredKeyFocusGeneration && _deferredKeyInFlight.focusGeneration == focusGeneration &&
           (expectedContext == nullptr || _deferredKeyInFlight.context == expectedContext);
}

void CMetasequoiaIME::_FailDeferredKey(uint64_t replayToken, DeferredKeyFailureReason reason)
{
    if (replayToken == 0 || !_hasDeferredKeyInFlight || _deferredKeyReplayToken != replayToken)
    {
        return;
    }
    DeferredKeyFailureKind kind =
        ResolveDeferredKeyFailure(reason, _serverUnavailableFallbackActive,
                                  _deferredKeyInFlight.keyState.Function == FUNCTION_LANGUAGE_SWITCH_MODE);
    if (_deferredKeyInFlight.focusGeneration != _deferredKeyFocusGeneration)
    {
        // A focus change already discarded everything this key belonged to.
        kind = DeferredKeyFailureKind::Stale;
    }
    const std::wstring stage = std::wstring(L"deferred-key-dropped:") + DeferredKeyFailureKindName(kind) + L":" +
                               DeferredKeyFailureReasonName(reason);
    DebugTsfIssue47(stage.c_str(), FANY_IME_NO_REQUEST_ID, static_cast<UINT>(_deferredKeyInFlight.wParam),
                    _deferredKeyInFlight.translatedWch, _deferredKeyInFlight.keyState.Category,
                    _deferredKeyInFlight.keyState.Function, 1, _IsComposing(),
                    _pCompositionProcessorEngine ? _pCompositionProcessorEngine->GetVirtualKeyLength() : 0, S_FALSE,
                    replayToken);
    if (kind == DeferredKeyFailureKind::Stale)
    {
        // Retire the token without applying the key. Whatever superseded it
        // owns the cleanup; the keys behind it keep their order.
        _CompleteDeferredKeyReplay(replayToken);
        return;
    }
    // The key is dropped with the queue: an eaten key is never handed back to
    // the host and never sent again. A delivered commit whose reply was lost
    // may already have run on the Server; resending it would pick again from a
    // page the first run may have reordered, so the user chooses again.
    const bool zhuyinListOpen = Global::hostState.ZhuyinSchemeEnabled.load(std::memory_order_relaxed) &&
                                !Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed) &&
                                Global::ZhuyinCandidateListOpen.load(std::memory_order_relaxed);
    const LocalResetText resetText =
        LocalResetTextForFailedKey(static_cast<UINT>(_deferredKeyInFlight.wParam), zhuyinListOpen);
    _ResetSessionAfterFailure(kind);
    if (resetText == LocalResetText::Discard)
    {
        _focus.DiscardTypedTextOnLocalReset();
    }
}

void CMetasequoiaIME::_ScheduleDeferredKeyDownDrain()
{
    if (!_deferredKeyDowns.empty() && !_hasDeferredKeyInFlight && !_deferredKeyDrainPosted && _msgWndHandle &&
        IsWindow(_msgWndHandle))
    {
        _deferredKeyDrainPosted = true;
        if (!PostMessage(_msgWndHandle, WM_DrainDeferredKeyDown, 0, 0))
        {
            // The owner window is thread-affine. A synchronous fallback keeps
            // a transient queue-post failure from stranding an eaten key.
            SendMessage(_msgWndHandle, WM_DrainDeferredKeyDown, 0, 0);
        }
    }
}

bool CMetasequoiaIME::_IsServerUnavailableFallbackActive() const
{
    return _serverUnavailableFallbackActive;
}

void CMetasequoiaIME::_TryLeaveServerUnavailableFallback()
{
    if (FanyImeFocusRecovery::CanLeaveServerUnavailableFallback(
            _focus.FallbackFacts(_serverUnavailableFallbackActive, _IsComposing())))
    {
        _serverUnavailableFallbackActive = false;
    }
}

void CMetasequoiaIME::_DrainOneDeferredKeyDown()
{
    _deferredKeyDrainPosted = false;
    if (_hasDeferredKeyInFlight || _deferredKeyDowns.empty() || !Global::g_connected)
    {
        return;
    }
    if (_focus.IsLocalResetPending())
    {
        PostOwnerMessageWithSyncFallback(_msgWndHandle, WM_IpcReconnect);
        return;
    }
    if (_serverUnavailableFallbackActive)
    {
        // Every key typed into the offline lane is one more request for the
        // Server. Re-probing the transport here is not allowed while the local
        // composition owns the keystroke stream, so count the key itself.
        _NoteKeyEventIpcFailure();
    }
    else if (!EnsureNamedpipeFocusSessionActivated())
    {
        // Do not strand an eaten key when the Server cannot establish a
        // focus session. The queued FIFO becomes an isolated local/raw-input
        // lane until its composition has been finalized.
        _serverUnavailableFallbackActive = true;
        _NoteKeyEventIpcFailure();
    }

    _deferredKeyInFlight = _deferredKeyDowns.front();
    _deferredKeyDowns.pop_front();
    _hasDeferredKeyInFlight = true;
    do
    {
        _deferredKeyReplayToken = ++_nextDeferredKeyReplayToken;
    } while (_deferredKeyReplayToken == 0);

    DeferredKeyDown &key = _deferredKeyInFlight;
    if (key.queuedAt != std::chrono::steady_clock::time_point{})
    {
        const double queuedMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - key.queuedAt).count();
        DebugTsfKeyLatency(L"deferred-key-queue", 0, queuedMs, S_OK);
    }
    const uint64_t replayToken = _deferredKeyReplayToken;
    const uint64_t focusToken = _CaptureFocusSessionToken();
    if (key.focusGeneration != _deferredKeyFocusGeneration)
    {
        // All queued keys belong to the focused top context that captured
        // them. Never dispatch into another editor after another focus change.
        _ClearDeferredKeyDowns();
        return;
    }
    if (!_serverUnavailableFallbackActive && !_IsFocusSessionCurrent(focusToken, key.context))
    {
        // The session is ready, so the key's context is no longer the focused
        // top context: never dispatch it into another editor.
        _FailDeferredKey(replayToken, DeferredKeyFailureReason::Superseded);
        return;
    }

    BOOL eaten = FALSE;
    if (key.kind == DeferredKeyDown::Kind::ApplicationText)
    {
        (void)_RequestDeferredApplicationTextEditSession(key.context, key.translatedWch, focusToken,
                                                         key.focusGeneration, replayToken);
        return;
    }
    if (key.kind == DeferredKeyDown::Kind::PreservedKey)
    {
        const auto preservedAction = _pCompositionProcessorEngine
                                         ? _pCompositionProcessorEngine->GetPreservedKeyAction(key.preservedKey)
                                         : CCompositionProcessorEngine::PreservedKeyAction::None;
        const bool awaitsEditSession =
            preservedAction == CCompositionProcessorEngine::PreservedKeyAction::ToggleImeMode;
        // OnPreservedKey changes compartments synchronously; a failure of the
        // commit phase that follows drops the key and never toggles twice.
        _DispatchPreservedKey(key.context, key.preservedKey, &eaten, key.focusGeneration, true, replayToken);
        if (!awaitsEditSession && _deferredKeyReplayToken == replayToken)
        {
            _CompleteDeferredKeyReplay(replayToken);
        }
        return;
    }

    if (key.keyState.Function == FUNCTION_JUMP_OUT_OF_PAIR)
    {
        _JumpOutOfPair(key.context);
        if (_deferredKeyReplayToken == replayToken)
        {
            _CompleteDeferredKeyReplay(replayToken);
        }
        return;
    }

    if (_serverUnavailableFallbackActive)
    {
        const auto route = RouteOfflineKey(key.keyState.Function, static_cast<unsigned>(key.wParam));
        if (route.step == OfflineStep::Fail)
        {
            // Its tail was classified for the projected destination. The
            // language switch cannot run offline, so discard that tail through the
            // normal offline failure path while preserving local raw input.
            _FailDeferredKey(replayToken, DeferredKeyFailureReason::HostEditRejected);
            return;
        }
        if (route.step == OfflineStep::Swallow)
        {
            _CompleteDeferredKeyReplay(replayToken);
            return;
        }
        _KEYSTROKE_STATE offlineState = key.keyState;
        offlineState.Category = CATEGORY_COMPOSING;
        offlineState.Function = route.function;
        const WCHAR offlineWch = offlineState.Function == FUNCTION_OFFLINE_COMMIT
                                     ? OfflineTypedChar(key.translatedWch, key.modifiersDown)
                                     : key.translatedWch;
        _InvokeKeyHandler(key.context, static_cast<UINT>(key.wParam), offlineWch, static_cast<DWORD>(key.lParam),
                          offlineState, FANY_IME_NO_REQUEST_ID, {}, 0, 0, 0, replayToken);
        return;
    }

    if (Global::hostState.ZhuyinSchemeEnabled.load(std::memory_order_relaxed) &&
        !Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed) &&
        (key.modifiersDown & 0b00000110u) == 0 && key.keyState.Function != FUNCTION_TOGGLE_CHARACTER_SET &&
        key.keyState.Function != FUNCTION_TOGGLE_ENGLISH_CANDIDATES &&
        key.keyState.Function != FUNCTION_LANGUAGE_SWITCH_MODE)
    {
        // Re-classify against LIVE composition & candidate-list state (just updated synchronously
        // by the previous in-flight key's reply) so fast-typed sequences like `su3` + `Space` + `1`
        // never misroute across list-open or composition-end boundaries.
        const UINT liveCode = VKeyFromVKPacketAndWchar(static_cast<UINT>(key.wParam), key.translatedWch);
        const bool liveComposing =
            _IsComposing() != FALSE || _candidateMode != CANDIDATE_NONE ||
            (_pCompositionProcessorEngine && _pCompositionProcessorEngine->GetVirtualKeyLength() > 0);
        const FanyImeZhuyin::KeyContext liveCtx{
            /*zhuyin_active=*/true,
            liveComposing,
            Global::ZhuyinCandidateListOpen.load(std::memory_order_relaxed),
            (GetKeyState(VK_CAPITAL) & 0x0001) != 0,
            key.modifiersDown,
        };
        const auto liveAction = FanyImeZhuyin::ClassifyKey(liveCode, static_cast<uint32_t>(key.translatedWch), liveCtx);
        switch (liveAction)
        {
        case FanyImeZhuyin::KeyAction::Input:
            key.keyState.Category = CATEGORY_COMPOSING;
            key.keyState.Function = FUNCTION_INPUT;
            break;
        case FanyImeZhuyin::KeyAction::ToneOrSpace:
        case FanyImeZhuyin::KeyAction::SelectByNumber:
        case FanyImeZhuyin::KeyAction::CommitEnter:
        case FanyImeZhuyin::KeyAction::OpenList:
        case FanyImeZhuyin::KeyAction::NavigateList:
        case FanyImeZhuyin::KeyAction::Backspace:
        case FanyImeZhuyin::KeyAction::Escape:
        case FanyImeZhuyin::KeyAction::Hold:
            key.keyState.Category = CATEGORY_CANDIDATE;
            key.keyState.Function = FUNCTION_SERVER_CANDIDATE_KEY;
            break;
        case FanyImeZhuyin::KeyAction::ShiftPunctuation:
            key.keyState.Category = liveComposing ? CATEGORY_CANDIDATE : CATEGORY_COMPOSING;
            key.keyState.Function = liveComposing ? FUNCTION_SERVER_CANDIDATE_KEY : FUNCTION_PUNCTUATION;
            break;
        case FanyImeZhuyin::KeyAction::PassThrough:
        default:
            // The key was claimed when it was queued (the composition looked alive then), so the
            // application never saw it. A printable one is typed as literal text -- the `3` after a
            // Backspace that emptied the composition -- instead of vanishing; other keys are dropped.
            if (!liveComposing && key.translatedWch >= 0x20 && key.translatedWch != 0x7F)
            {
                key.keyState.Category = CATEGORY_COMPOSING;
                key.keyState.Function = FUNCTION_PUNCTUATION;
                break;
            }
            _CompleteDeferredKeyReplay(replayToken);
            return;
        }
    }

    const KeyDownDispatchResult result =
        _DispatchKeyDown(key.context, key.wParam, key.lParam, &eaten, &key.translatedWch, &key.modifiersDown,
                         &key.keyState, false, key.focusGeneration, replayToken);
    if (result == KeyDownDispatchResult::Superseded)
    {
        _FailDeferredKey(replayToken, DeferredKeyFailureReason::Superseded);
        return;
    }
    if (result == KeyDownDispatchResult::TransportFailed)
    {
        // DefinitelyNotSent and DeliveryAmbiguous alike: the key is dropped,
        // never written again.
        _FailDeferredKey(replayToken, DeferredKeyFailureReason::TransportBroken);
        return;
    }

    if (result == KeyDownDispatchResult::Complete && _deferredKeyReplayToken == replayToken)
    {
        _CompleteDeferredKeyReplay(replayToken);
    }
}
