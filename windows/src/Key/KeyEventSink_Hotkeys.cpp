// Input-mode hotkeys: the mintty bare-Shift keyboard hook, bare-modifier arming, chord and
// modifier-release matching, and queueing a matched hotkey as a deferred preserved key.

#include "Private.h"
#include "Globals.h"
#include "MetasequoiaIME.h"
#include "CandidateListUIPresenter.h"
#include "CompositionProcessorEngine.h"
#include "KeyHandlerEditSession.h"
#include "KeyFocusRecovery.h"
#include "KeyRepeatGuard.h"
#include "stats_collector.h"
#include "stats_passthrough.h"
#include "CaretAnchorPolicy.h"
#include "Compartment.h"
#include "MetasequoiaIMEBaseStructure.h"
#include <debugapi.h>
#include <cwctype>
#include <string>
#include "Ipc.h"
#include "FanyUtils.h"
#include "Config/HostSettings.h"
#include "FanyDefines.h"
#include "FanyLog.h"
#include "EditSession.h"
#include "TfTextLayoutSink.h"
#include "../Utils/PerfTimer.h"
#include <chrono>
#include "../../../engine/contracts/ipc_negotiation.h"
#include "KeyEventSinkInternal.h"

using namespace key_event_sink_detail;

namespace
{
constexpr auto kModifierHotkeyToggleLimit = std::chrono::milliseconds(500);

bool IsControlVk(UINT code)
{
    return code == VK_CONTROL || code == VK_LCONTROL || code == VK_RCONTROL;
}

bool IsAltVk(UINT code)
{
    return code == VK_MENU || code == VK_LMENU || code == VK_RMENU;
}

bool IsWinVk(UINT code)
{
    return code == VK_LWIN || code == VK_RWIN;
}

bool IsOtherKeyboardKeyDown()
{
    // 鼠标键占最前面的几个虚拟键码。从 Backspace 起扫，鼠标键不在这里算组合键，归 ModifierClickWatch 判。
    for (UINT code = VK_BACK; code <= 0xfe; ++code)
    {
        if (!IsShiftVk(code) && (GetAsyncKeyState(code) & 0x8000) != 0)
        {
            return true;
        }
    }
    return false;
}

// Global::IsShiftKeyDownOnly and friends are derived from GetKeyState(), which
// reports the modifier state as of the message the calling thread last pulled
// from its queue.  Hosts that call into ITfKeystrokeMgr outside that dispatch
// -- Word is the known offender -- can therefore hand us a Shift event whose
// GetKeyState() snapshot still describes the previous keystroke.  Bare-modifier
// arming must not depend on that; GetAsyncKeyState() reads the real keyboard.
bool IsOnlyModifierPhysicallyDown(UINT keptDownVk)
{
    static const UINT kModifiers[] = {VK_CONTROL, VK_MENU, VK_SHIFT, VK_LWIN, VK_RWIN};
    for (const UINT modifier : kModifiers)
    {
        if (modifier == keptDownVk)
        {
            continue;
        }
        if ((GetAsyncKeyState(modifier) & 0x8000) != 0)
        {
            return false;
        }
    }
    return (GetAsyncKeyState(keptDownVk) & 0x8000) != 0;
}

} // namespace

void CMetasequoiaIME::_InitBareShiftKeyboardHook()
{
    // Restricted to mintty on purpose.  mintty routes composition over the
    // legacy IMM bridge and never offers a bare modifier key-up to
    // ITfKeyEventSink at all, so there is no sink event to work with.  Hosts
    // that merely report a stale GetKeyState() alongside the release (Word) are
    // handled in the sink instead -- see _MatchModifierReleaseHotkey.  Neither
    // Weasel nor WindInput installs a keyboard hook for this, and windows/
    // AGENTS.md asks that hooks in the injected DLL stay the exception.
    if (_bareShiftHook != nullptr || _bareShiftHookOwner != nullptr ||
        CompareStringOrdinal(Global::current_process_name.c_str(), -1, L"mintty.exe", -1, TRUE) != CSTR_EQUAL)
    {
        return;
    }

    _bareShiftHookOwner = this;
    _bareShiftHook = SetWindowsHookExW(WH_KEYBOARD, _BareShiftKeyboardHookProc, nullptr, GetCurrentThreadId());
    if (_bareShiftHook == nullptr)
    {
        _bareShiftHookOwner = nullptr;
    }
}

void CMetasequoiaIME::_UninitBareShiftKeyboardHook()
{
    HHOOK hook = _bareShiftHook;
    _bareShiftHook = nullptr;
    if (_bareShiftHookOwner == this)
    {
        _bareShiftHookOwner = nullptr;
    }
    if (hook != nullptr)
    {
        UnhookWindowsHookEx(hook);
    }

    _bareShiftDownMask = 0;
    _bareShiftArmed = false;
    _bareShiftFocusGeneration = 0;
    _bareShiftExpireTick = 0;
}

LRESULT CALLBACK CMetasequoiaIME::_BareShiftKeyboardHookProc(int code, WPARAM wParam, LPARAM lParam)
{
    CMetasequoiaIME *owner = _bareShiftHookOwner;
    if (code == HC_ACTION && owner != nullptr &&
        !IsSelfGeneratedSendInputExtraInfo(static_cast<ULONG_PTR>(GetMessageExtraInfo())))
    {
        const UINT virtualKey = static_cast<UINT>(wParam);
        const bool isShift = IsShiftVk(virtualKey);
        const bool isKeyUp = (static_cast<ULONG_PTR>(lParam) & 0x80000000u) != 0;
        const bool wasDown = (static_cast<ULONG_PTR>(lParam) & 0x40000000u) != 0;

        if (isShift)
        {
            const UINT scanCode = (static_cast<UINT>(lParam) >> 16) & 0x00ffu;
            const BYTE shiftBit = scanCode == 0x36 ? 0x02 : 0x01;
            if (!isKeyUp)
            {
                if (!wasDown)
                {
                    if (owner->_bareShiftDownMask == 0)
                    {
                        owner->_modifierClickWatch.Begin(GetAsyncKeyState, GetKeyState);
                        owner->_bareShiftArmed = !IsOtherKeyboardKeyDown();
                        ++owner->_bareShiftSequence;
                        if (owner->_bareShiftSequence == 0)
                        {
                            ++owner->_bareShiftSequence;
                        }
                        owner->_bareShiftFocusGeneration = owner->_deferredKeyFocusGeneration;
                        owner->_bareShiftExpireTick =
                            GetTickCount64() + static_cast<ULONGLONG>(kModifierHotkeyToggleLimit.count());
                    }
                    owner->_bareShiftDownMask |= shiftBit;
                }
            }
            else
            {
                owner->_bareShiftDownMask &= static_cast<BYTE>(~shiftBit);
                if (owner->_bareShiftDownMask == 0)
                {
                    const bool shouldPost = owner->_bareShiftArmed && GetTickCount64() < owner->_bareShiftExpireTick &&
                                            !owner->_modifierClickWatch.Clicked(GetAsyncKeyState, GetKeyState);
                    owner->_bareShiftArmed = false;
                    if (shouldPost && owner->_msgWndHandle != nullptr)
                    {
                        // lParam 带上最后松开的是哪一侧，二三候选键用（左 Shift 第二、右 Shift 第三）。
                        PostMessage(owner->_msgWndHandle, WM_BareShiftRelease, owner->_bareShiftSequence,
                                    shiftBit == 0x02 ? 1 : 0);
                    }
                }
            }
        }
        else if (!isKeyUp)
        {
            owner->_bareShiftArmed = false;
        }
    }

    return CallNextHookEx(owner ? owner->_bareShiftHook : nullptr, code, wParam, lParam);
}

void CMetasequoiaIME::_MarkBareShiftHandled()
{
    if (_bareShiftHook != nullptr)
    {
        _bareShiftHandledSequence = _bareShiftSequence;
    }
}

void CMetasequoiaIME::_HandleHookedBareShiftRelease(UINT sequence, bool right)
{
    if (_bareShiftHook == nullptr || sequence == 0 || sequence != _bareShiftSequence ||
        sequence == _bareShiftHandledSequence || _bareShiftFocusGeneration != _deferredKeyFocusGeneration ||
        !Global::g_connected || _pThreadMgr == nullptr || _pCompositionProcessorEngine == nullptr ||
        (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0)
    {
        return;
    }
    const bool slotShift = (Global::hostState.CandidateSelectKeys.load(std::memory_order_relaxed) &
                            FanyImeCandidateSelectKeys::kShift) != 0;
    if (!slotShift && !HostSettings::SwitchLanguageHotkeys().shift)
    {
        return;
    }

    BOOL hasThreadFocus = FALSE;
    if (FAILED(_pThreadMgr->IsThreadFocus(&hasThreadFocus)) || !hasThreadFocus)
    {
        return;
    }

    ITfDocumentMgr *documentMgr = nullptr;
    ITfContext *context = nullptr;
    if (FAILED(_pThreadMgr->GetFocus(&documentMgr)) || documentMgr == nullptr)
    {
        return;
    }
    const HRESULT getTopResult = documentMgr->GetTop(&context);
    documentMgr->Release();
    if (FAILED(getTopResult) || context == nullptr)
    {
        return;
    }

    // 钩子已经做过单按判定；有输入时先当二三候选键，否则才切换中英文（那个开关关着就什么都不做）。
    const LPARAM slotLParam = static_cast<LPARAM>(
        static_cast<ULONG_PTR>(right ? FanyImeCandidateSelectKeys::kRightShiftScanCode : 0x2Au) << 16);
    BOOL eaten = FALSE;
    const bool queued =
        (slotShift && _TryQueueCandidateSlotRelease(context, VK_SHIFT, slotLParam, /*hookVerified=*/true)) ||
        (HostSettings::SwitchLanguageHotkeys().shift &&
         _QueueInputHotkey(context, Global::MetasequoiaIMEGuidImeModePreserveKey, &eaten));
    DebugTsfIssue47(L"bare-shift-hook-release", FANY_IME_NO_REQUEST_ID, VK_SHIFT, L'\0', 0, 0, queued ? 1 : 0,
                    _IsComposing(),
                    _pCompositionProcessorEngine ? _pCompositionProcessorEngine->GetVirtualKeyLength() : 0, S_OK);
    if (queued)
    {
        _bareShiftHandledSequence = sequence;
        _shiftHotkeyArmed = false;
        _ctrlHotkeyArmed = false;
        Global::IsShiftKeyDownOnly = FALSE;
        Global::PureShiftKeyDown = FALSE;
        Global::PureShiftKeyUp = FALSE;
        Global::ModifiersValue &= ~(TF_MOD_SHIFT | TF_MOD_LSHIFT | TF_MOD_RSHIFT);
    }
    context->Release();
}

void CMetasequoiaIME::_TrackModifierHotkeyArming(WPARAM wParam, LPARAM lParam, bool isKeyUp)
{
    if (isKeyUp)
    {
        return;
    }

    const UINT code = LOWORD(wParam);
    const bool isShift = IsShiftVk(code);
    const bool isCtrl = IsControlVk(code);
    const bool isOtherModifier = IsAltVk(code) || IsWinVk(code);

    if (!isShift && !isCtrl && !isOtherModifier)
    {
        _shiftHotkeyArmed = false;
        _ctrlHotkeyArmed = false;
        return;
    }

    // Ignore auto-repeat; only the first down can arm a bare-modifier toggle.
    if ((lParam & 0x40000000) != 0)
    {
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    if (isShift && IsOnlyModifierPhysicallyDown(VK_SHIFT))
    {
        _modifierClickWatch.Begin(GetAsyncKeyState, GetKeyState);
        _shiftHotkeyArmed = true;
        _ctrlHotkeyArmed = false;
        _modifierHotkeyExpire = now + kModifierHotkeyToggleLimit;
        return;
    }
    if (isCtrl && IsOnlyModifierPhysicallyDown(VK_CONTROL))
    {
        _modifierClickWatch.Begin(GetAsyncKeyState, GetKeyState);
        _ctrlHotkeyArmed = true;
        _shiftHotkeyArmed = false;
        _modifierHotkeyExpire = now + kModifierHotkeyToggleLimit;
        return;
    }

    _shiftHotkeyArmed = false;
    _ctrlHotkeyArmed = false;
}

void CMetasequoiaIME::_DisarmModifierHotkeyAfterMouseClick(WPARAM wParam)
{
    const UINT code = LOWORD(wParam);
    const bool armed = (IsShiftVk(code) && _shiftHotkeyArmed) || (IsControlVk(code) && _ctrlHotkeyArmed);
    if (armed && _modifierClickWatch.Clicked(GetAsyncKeyState, GetKeyState))
    {
        _shiftHotkeyArmed = false;
        _ctrlHotkeyArmed = false;
    }
}

bool CMetasequoiaIME::_MatchChordInputHotkey(WPARAM wParam, _Out_ GUID *hotkeyGuid) const
{
    if (hotkeyGuid == nullptr)
    {
        return false;
    }

    const UINT code = LOWORD(wParam);
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const auto hotkeys = HostSettings::SwitchLanguageHotkeys();

    if (code == VK_SPACE && ctrl && alt && !shift && hotkeys.ctrl_alt_space)
    {
        *hotkeyGuid = Global::MetasequoiaIMEGuidImeModePreserveKey02;
        return true;
    }
    const bool win = (GetKeyState(VK_LWIN) & 0x8000) != 0 || (GetKeyState(VK_RWIN) & 0x8000) != 0;
    const unsigned modifiers = (shift ? FanyImeKeyChord::Shift : 0) | (ctrl ? FanyImeKeyChord::Control : 0) |
                               (alt ? FanyImeKeyChord::Alt : 0) | (win ? FanyImeKeyChord::Win : 0);
    const auto action = hotkeys.input_state.Match(code, modifiers);
    if (action == FanyImeInputStateShortcuts::Action::FullWidth)
    {
        *hotkeyGuid = Global::MetasequoiaIMEGuidDoubleSingleBytePreserveKey;
        return true;
    }
    if (action == FanyImeInputStateShortcuts::Action::Punctuation)
    {
        *hotkeyGuid = Global::MetasequoiaIMEGuidPunctuationPreserveKey;
        return true;
    }
    return false;
}

bool CMetasequoiaIME::_MatchModifierReleaseHotkey(WPARAM wParam, _Out_ GUID *hotkeyGuid)
{
    if (hotkeyGuid == nullptr)
    {
        return false;
    }

    const UINT code = LOWORD(wParam);
    const auto now = std::chrono::steady_clock::now();
    const auto hotkeys = HostSettings::SwitchLanguageHotkeys();

    // _shiftHotkeyArmed already encodes "this Shift went down alone and nothing
    // else has been pressed since" -- _TrackModifierHotkeyArming disarms on any
    // other key-down.  Matching on the released virtual key plus that latch is
    // enough, and unlike Global::PureShiftKeyUp it does not require the host's
    // GetKeyState() snapshot to have caught up with the release.
    if (IsShiftVk(code) && _shiftHotkeyArmed)
    {
        const bool fire = now < _modifierHotkeyExpire && hotkeys.shift;
        _shiftHotkeyArmed = false;
        _ctrlHotkeyArmed = false;
        if (fire)
        {
            *hotkeyGuid = Global::MetasequoiaIMEGuidImeModePreserveKey;
            return true;
        }
        return false;
    }

    if (IsControlVk(code) && _ctrlHotkeyArmed)
    {
        const bool fire = now < _modifierHotkeyExpire && hotkeys.ctrl;
        _shiftHotkeyArmed = false;
        _ctrlHotkeyArmed = false;
        if (fire)
        {
            *hotkeyGuid = Global::MetasequoiaIMEGuidImeModePreserveKey03;
            return true;
        }
        return false;
    }

    return false;
}

bool CMetasequoiaIME::_QueueInputHotkey(_In_ ITfContext *pContext, REFGUID hotkeyGuid, _Out_ BOOL *pIsEaten)
{
    if (pIsEaten == nullptr)
    {
        return false;
    }
    *pIsEaten = FALSE;
    if (pContext == nullptr || !_DeferredKeyQueueHasCapacity())
    {
        return false;
    }

    if (_pCompositionProcessorEngine != nullptr &&
        _pCompositionProcessorEngine->GetPreservedKeyAction(hotkeyGuid) ==
            CCompositionProcessorEngine::PreservedKeyAction::ToggleImeMode &&
        !_serverUnavailableFallbackActive && UsesLanguageSwitchTargetRequest())
    {
        // Keep the existing configured language-hotkey detection (bare Shift
        // by default), but let the Server decide the configured language-pair
        // destination instead of the binary toggle. As in OnPreservedKey, a
        // matched language action is sent as VK_SHIFT; raw modifier key-downs
        // never enter this path.
        _KEYSTROKE_STATE switchState = {};
        switchState.Category = CATEGORY_COMPOSING;
        switchState.Function = FUNCTION_LANGUAGE_SWITCH_MODE;
        *pIsEaten = _QueueDeferredKeyDown(pContext, VK_SHIFT, 0, L'\0', 0, switchState) ? TRUE : FALSE;
    }
    else
    {
        *pIsEaten = _QueueDeferredPreservedKey(pContext, hotkeyGuid) ? TRUE : FALSE;
    }
    if (*pIsEaten && _focus.IsLocalResetPending())
    {
        const UINT resetToken = _focus.LocalResetToken();
        _RequestLocalSessionReset(pContext, resetToken);
    }
    return *pIsEaten != FALSE;
}

// The Server took the Space of Ctrl+Alt+Space, and the host may never have shown us its Alt either. Disarm the
// bare-Ctrl and bare-Shift toggles, or releasing the chord would switch a second time.
void CMetasequoiaIME::_HandleServerLanguageSwitchHotkey(_In_ ITfContext *pContext)
{
    _shiftHotkeyArmed = false;
    _ctrlHotkeyArmed = false;
    BOOL eaten = FALSE;
    (void)_QueueInputHotkey(pContext, Global::MetasequoiaIMEGuidImeModePreserveKey02, &eaten);
}

bool CMetasequoiaIME::_TryQueueCandidateSlotRelease(_In_ ITfContext *pContext, WPARAM wParam, LPARAM lParam,
                                                    bool hookVerified)
{
    const UINT code = LOWORD(wParam);
    const bool shift = IsShiftVk(code);
    if (pContext == nullptr || (!shift && !IsControlVk(code)))
    {
        return false;
    }
    // 单按判定与切换中英文同一份：按下时只有这一个修饰键、之后没按过别的键和鼠标键、500 ms 内松开。超时就不选词，
    // 判定留给 _MatchModifierReleaseHotkey 照常解除。
    if (!hookVerified &&
        (!(shift ? _shiftHotkeyArmed : _ctrlHotkeyArmed) || std::chrono::steady_clock::now() >= _modifierHotkeyExpire))
    {
        return false;
    }

    // 右 Shift 的扫描码是 0x36，右 Ctrl 带扩展位；宿主直接给左右虚拟键码时以键码为准。
    const bool right = shift ? (code == VK_RSHIFT || ((static_cast<UINT>(lParam) >> 16) & 0xffu) ==
                                                         FanyImeCandidateSelectKeys::kRightShiftScanCode)
                             : (code == VK_RCONTROL || (static_cast<ULONG_PTR>(lParam) & 0x01000000u) != 0);
    const UINT slotVk = FanyImeCandidateSelectKeys::ModifierReleaseKey(
        Global::hostState.CandidateSelectKeys.load(std::memory_order_relaxed), shift, right);
    // 离线时没有候选权威，排进去的选词只会变成原样上屏，不如照旧切换中英文。
    if (slotVk == 0 || !Global::g_connected || _serverUnavailableFallbackActive || _IsKeyboardDisabled() ||
        _pCompositionProcessorEngine == nullptr || _pThreadMgr == nullptr || !_DeferredKeyQueueHasCapacity())
    {
        return false;
    }

    // 「有输入」按排在前面的键都生效之后算（与延迟分类器一致）；没有在途的键时看真实状态。条件与数字选词相同：
    // 有输入串或列着候选。
    const bool imeOpen = _deferredKeyProjectionValid
                             ? _deferredProjectedImeOpen
                             : _pCompositionProcessorEngine->GetIMEMode(_pThreadMgr, _tfClientId) != FALSE;
    const bool inputActive =
        _deferredKeyProjectionValid
            ? (_deferredProjectedInputLength > 0 || _deferredProjectedCandidateActive)
            : (_pCompositionProcessorEngine->GetVirtualKeyLength() > 0 || _candidateMode != CANDIDATE_NONE);
    if (!imeOpen || !inputActive)
    {
        return false;
    }

    // 预先定好的选词键，派发时不再分类（同目标语言切换的 VK_SHIFT）：_DispatchKeyDown 见到二三候选键码就打上
    // FanyImePipeFlags::CandidateSlotSelect。
    _KEYSTROKE_STATE slotState = {};
    slotState.Category = CATEGORY_CANDIDATE;
    slotState.Function = FUNCTION_SELECT_BY_NUMBER;
    if (!_QueueDeferredKeyDown(pContext, slotVk, 0, L'\0', 0, slotState))
    {
        return false;
    }
    _shiftHotkeyArmed = false;
    _ctrlHotkeyArmed = false;
    if (_focus.IsLocalResetPending())
    {
        const UINT resetToken = _focus.LocalResetToken();
        _RequestLocalSessionReset(pContext, resetToken);
    }
    return true;
}
