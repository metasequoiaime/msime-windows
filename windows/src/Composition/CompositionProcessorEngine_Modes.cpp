// Input modes and punctuation: the IME-mode / punctuation / full-width compartments and their
// callbacks, caret-state switch events, and the punctuation and smart-punctuation tables.

#include "Private.h"
#include "MetasequoiaIME.h"
#include "CompositionProcessorEngine.h"
#include "CharacterWidthFollowsLanguage.h"
#include "TfInputProcessorProfile.h"
#include "Globals.h"
#include "FanyDefines.h"
#include "Compartment.h"
#include "LanguageBar.h"
#include "RegKey.h"
#include "define.h"
#include <msctf.h>
#include <string>
#include <fmt/xchar.h>
#include "Ipc.h"
#include "FanyUtils.h"
#include "Config/HostSettings.h"
#include "PunctuationLockPolicy.h"
#include "FanyLog.h"
#include "EditSession.h"
#include "TfTextLayoutSink.h"
#include <new>

namespace
{
// Resolves the caret anchor in a read-only session so the badge event carries
// the position the user was looking at when the shortcut took effect.
class CCaretStateSwitchEditSession : public CEditSessionBase
{
  public:
    CCaretStateSwitchEditSession(CMetasequoiaIME *textService, ITfContext *context, UINT eventType, bool enabled,
                                 uint64_t focusToken, UINT trigger, bool capsLockEnabled, bool imeOpen)
        : CEditSessionBase(textService, context), eventType_(eventType), enabled_(enabled), focusToken_(focusToken),
          trigger_(trigger), capsLockEnabled_(capsLockEnabled), imeOpen_(imeOpen)
    {
    }

    STDMETHODIMP DoEditSession(TfEditCookie ec) override
    {
        if (!_pTextService->_IsFocusSessionCurrent(focusToken_, _pContext))
            return S_OK;
        POINT anchor{};
        if (!ResolveCollapsedSelectionAnchor(_pContext, ec, &anchor))
            return S_OK;
        SendCaretStateSwitchEventToUIProcessViaNamedPipe(eventType_, enabled_, anchor, trigger_, capsLockEnabled_,
                                                         imeOpen_);
        return S_OK;
    }

  private:
    UINT eventType_;
    bool enabled_;
    uint64_t focusToken_;
    UINT trigger_;
    bool capsLockEnabled_;
    bool imeOpen_;
};

// Ctrl+Space is the system's Chinese IME toggle, not one of our preserved
// keys: Windows writes OPENCLOSE directly and we only see the compartment
// edge. The chord still being held is what tells it apart from Server,
// host or language-bar writes.
bool IsSystemCtrlSpaceToggleHeld()
{
    return (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0 && (GetAsyncKeyState(VK_SPACE) & 0x8000) != 0 &&
           (GetAsyncKeyState(VK_MENU) & 0x8000) == 0;
}

// \ and / produce 、 as configured (engine/contracts/enumeration_comma.h). Returns false for
// any other key, which then goes through the punctuation tables.
bool ResolveEnumerationCommaKey(WCHAR wch, _Out_ bool *isEnumerationComma)
{
    unsigned bit = 0;
    if (wch == L'\\')
    {
        bit = FanyImeEnumerationComma::kBackslash;
    }
    else if (wch == L'/')
    {
        bit = FanyImeEnumerationComma::kSlash;
    }
    else
    {
        *isEnumerationComma = false;
        return false;
    }
    *isEnumerationComma = (Global::hostState.EnumerationCommaKeys.load(std::memory_order_relaxed) & bit) != 0;
    return true;
}
} // namespace

//+---------------------------------------------------------------------------
//
// IsPunctuation
//
//----------------------------------------------------------------------------

BOOL CCompositionProcessorEngine::IsPunctuation(WCHAR wch)
{
    bool isEnumerationComma = false;
    if (ResolveEnumerationCommaKey(wch, &isEnumerationComma))
    {
        return isEnumerationComma ? TRUE : FALSE;
    }

    for (int i = 0; i < ARRAYSIZE(Global::PunctuationTable); i++)
    {
        if (Global::PunctuationTable[i]._Code == wch)
        {
            return TRUE;
        }
    }

    for (UINT j = 0; j < _PunctuationPair.Count(); j++)
    {
        CPunctuationPair *pPuncPair = _PunctuationPair.GetAt(j);

        if (pPuncPair->_punctuation._Code == wch)
        {
            return TRUE;
        }
    }

    for (UINT k = 0; k < _PunctuationNestPair.Count(); k++)
    {
        CPunctuationNestPair *pPuncNestPair = _PunctuationNestPair.GetAt(k);

        if (pPuncNestPair->_punctuation_begin._Code == wch)
        {
            return TRUE;
        }
        if (pPuncNestPair->_punctuation_end._Code == wch)
        {
            return TRUE;
        }
    }
    return FALSE;
}

//+---------------------------------------------------------------------------
//
// GetPunctuationPair
//
//----------------------------------------------------------------------------

const WCHAR *CCompositionProcessorEngine::GetPunctuation(WCHAR wch)
{
    bool isEnumerationComma = false;
    if (ResolveEnumerationCommaKey(wch, &isEnumerationComma))
    {
        return isEnumerationComma ? L"、" : nullptr;
    }

    for (int i = 0; i < ARRAYSIZE(Global::PunctuationTable); i++)
    {
        if (Global::PunctuationTable[i]._Code == wch)
        {
            return Global::PunctuationTable[i]._Punctuation;
        }
    }

    for (UINT j = 0; j < _PunctuationPair.Count(); j++)
    {
        CPunctuationPair *pPuncPair = _PunctuationPair.GetAt(j);

        if (pPuncPair->_punctuation._Code == wch)
        {
            if (!pPuncPair->_isPairToggle)
            {
                pPuncPair->_isPairToggle = TRUE;
                return pPuncPair->_punctuation._Punctuation;
            }
            else
            {
                pPuncPair->_isPairToggle = FALSE;
                return pPuncPair->_pairPunctuation;
            }
        }
    }

    for (UINT k = 0; k < _PunctuationNestPair.Count(); k++)
    {
        CPunctuationNestPair *pPuncNestPair = _PunctuationNestPair.GetAt(k);

        if (pPuncNestPair->_punctuation_begin._Code == wch)
        {
            if (pPuncNestPair->_nestCount++ == 0)
            {
                return pPuncNestPair->_punctuation_begin._Punctuation;
            }
            else
            {
                return pPuncNestPair->_pairPunctuation_begin;
            }
        }
        if (pPuncNestPair->_punctuation_end._Code == wch)
        {
            // An unmatched closing mark must leave the depth at zero. Decrementing past it would make
            // the next opening mark produce the inner 〈 instead of 《, and the count would never
            // recover without an equal number of extra openings.
            if (pPuncNestPair->_nestCount == 0)
            {
                return pPuncNestPair->_punctuation_end._Punctuation;
            }
            if (--pPuncNestPair->_nestCount == 0)
            {
                return pPuncNestPair->_punctuation_end._Punctuation;
            }
            return pPuncNestPair->_pairPunctuation_end;
        }
    }
    return 0;
}

bool CCompositionProcessorEngine::NestDepthNeedsContext(WCHAR wch)
{
    const CPunctuationNestPair *pair = _PunctuationNestPair.GetAt(0);
    return wch == pair->_punctuation_begin._Code && pair->_nestCount > 0 && !Global::LockKeepsAsciiPunctuation();
}

void CCompositionProcessorEngine::FollowNestContext(const void *field, std::optional<std::wstring_view> textBefore,
                                                    bool unreadable)
{
    CPunctuationNestPair *pair = _PunctuationNestPair.GetAt(0);
    if (textBefore)
    {
        // Count what is still open on the last line; an inner mark only counts inside an outer one.
        const WCHAR outer = pair->_punctuation_begin._Punctuation[0], inner = pair->_pairPunctuation_begin[0];
        int depth = 0;
        for (const WCHAR ch : *textBefore)
        {
            if (ch == L'\r' || ch == L'\n' || ch == L'\u2028' || ch == L'\u2029')
                depth = 0;
            else if (ch == outer || (ch == inner && depth > 0))
                ++depth;
            else if ((ch == pair->_punctuation_end._Punctuation[0] || ch == pair->_pairPunctuation_end[0]) && depth > 0)
                --depth;
        }
        pair->_nestCount = depth;
    }
    else if (unreadable && pair->_field != field)
    {
        pair->_nestCount = 0;
    }
    pair->_field = field;
}

void CCompositionProcessorEngine::BalanceNestPairAfterAutoClose(WCHAR openingCode)
{
    for (UINT k = 0; k < _PunctuationNestPair.Count(); k++)
    {
        CPunctuationNestPair *pPuncNestPair = _PunctuationNestPair.GetAt(k);

        if (pPuncNestPair->_punctuation_begin._Code == openingCode)
        {
            if (pPuncNestPair->_nestCount > 0)
            {
                --pPuncNestPair->_nestCount;
            }
            return;
        }
    }
}

namespace
{
// Chinese -> ASCII mapping for the reversible smart punctuation conversion.
// Every symbol converts only when it reaches the document on its own. The
// paired marks are listed so a lone " or 【 / 《 / （ -- what auto-complete off
// produces -- converts like any other mark; the auto-completed pair form is
// deliberately left out of the feature and never arms a conversion (see
// _NoteCommittedChinesePunctuation), because rewriting one half of 〘|〙
// would orphan the other.
struct SmartPunctuationMapping
{
    WCHAR chinese;
    WCHAR ascii;
};

constexpr SmartPunctuationMapping kSmartPunctuationMap[] = {
    {L'。', L'.'}, {L'，', L','}, {L'！', L'!'}, {L'？', L'?'}, {L'；', L';'}, {L'：', L':'},
    {L'、', L'/'}, {L'“', L'"'},  {L'”', L'"'},  {L'‘', L'\''}, {L'’', L'\''}, {L'【', L'['},
    {L'】', L']'}, {L'《', L'<'}, {L'》', L'>'}, {L'（', L'('}, {L'）', L')'},
};
} // namespace

BOOL CCompositionProcessorEngine::IsSmartAsciiPunctuationKey(WCHAR wch)
{
    // Matches rime-ice punctuator/digit_separators: ",.:"
    return wch == L',' || wch == L'.' || wch == L':';
}

bool CCompositionProcessorEngine::IsSmartPunctuationChinese(WCHAR ch)
{
    for (const SmartPunctuationMapping &mapping : kSmartPunctuationMap)
    {
        if (mapping.chinese == ch)
        {
            return true;
        }
    }
    return false;
}

WCHAR CCompositionProcessorEngine::GetSmartPunctuationAscii(WCHAR chinese)
{
    // 顿号跟随中文标点下出顿号的键位设定（EnumerationCommaKeysChanged）：
    // 只勾 \ 转 \，勾了 / 转 /；两个都勾时保留历史行为转 /。
    if (chinese == L'、')
    {
        const unsigned keys = Global::hostState.EnumerationCommaKeys.load(std::memory_order_relaxed);
        return (keys & FanyImeEnumerationComma::kSlash) != 0 ? L'/' : L'\\';
    }
    for (const SmartPunctuationMapping &mapping : kSmartPunctuationMap)
    {
        if (mapping.chinese == chinese)
        {
            return mapping.ascii;
        }
    }
    return 0;
}

std::wstring CCompositionProcessorEngine::ResolvePunctuation(WCHAR wch, WCHAR precedingChar)
{
    if (Global::LockKeepsAsciiPunctuation() && IsPunctuation(wch))
    {
        return std::wstring(1, wch);
    }

    // Direct ASCII output is opt-in (smart_punctuation_direct_digit and
    // smart_punctuation_direct_letter, both default off): the default path
    // leaves ',' '.' ':' to the reversible space conversion.
    if (Global::hostState.SmartPunctuationEnabled.load(std::memory_order_relaxed) && IsSmartAsciiPunctuationKey(wch))
    {
        const bool afterDigit = precedingChar >= L'0' && precedingChar <= L'9';
        const bool afterLetter =
            (precedingChar >= L'A' && precedingChar <= L'Z') || (precedingChar >= L'a' && precedingChar <= L'z');
        if ((afterDigit && Global::hostState.SmartPunctuationDirectDigitEnabled.load(std::memory_order_relaxed)) ||
            (afterLetter && Global::hostState.SmartPunctuationDirectLetterEnabled.load(std::memory_order_relaxed)))
        {
            return std::wstring(1, wch);
        }
    }

    if (FanyImeTemporaryJapanese::ResolvesJapaneseMarks(
            Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed), GetTemporaryJapanesePolicy(),
            _keystrokeBuffer.Get(), _keystrokeBuffer.GetLength()))
    {
        if (const WCHAR mark = FanyImeTemporaryJapanese::JapaneseMark(wch); mark != 0)
        {
            return std::wstring(1, mark);
        }
    }

    const WCHAR *punctuation = GetPunctuation(wch);
    return punctuation ? std::wstring(punctuation) : std::wstring();
}

//+---------------------------------------------------------------------------
//
// IsDoubleSingleByte
//
//----------------------------------------------------------------------------

BOOL CCompositionProcessorEngine::IsDoubleSingleByte(WCHAR wch)
{
    if (L' ' <= wch && wch <= L'~')
    {
        return TRUE;
    }
    return FALSE;
}

//+---------------------------------------------------------------------------
//
// ToggleIMEMode
//
//----------------------------------------------------------------------------
void CCompositionProcessorEngine::ToggleIMEMode(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId)
{
    ReleaseConfiguredImeModeDefense();
    BOOL isOpen = FALSE;
    CCompartment CompartmentKeyboardOpen(pThreadMgr, tfClientId, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
    CompartmentKeyboardOpen._GetCompartmentBOOL(isOpen);
    SetKeyboardOpenCompartment(pThreadMgr, tfClientId, isOpen ? FALSE : TRUE);

    SyncPunctuationWithImeMode(pThreadMgr, tfClientId, isOpen ? FALSE : TRUE);
}

//+---------------------------------------------------------------------------
//
// SetIMEMode
//
//----------------------------------------------------------------------------
void CCompositionProcessorEngine::SetIMEMode(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId, BOOL bOpen)
{
    BOOL isOpen = FALSE;
    CCompartment CompartmentKeyboardOpen(pThreadMgr, tfClientId, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
    CompartmentKeyboardOpen._GetCompartmentBOOL(isOpen);

    if (isOpen != bOpen)
    {
        ReleaseConfiguredImeModeDefense();
        SetKeyboardOpenCompartment(pThreadMgr, tfClientId, bOpen);
        SyncCharacterWidthWithImeMode(pThreadMgr, tfClientId, bOpen);
        if (_pTextService != nullptr)
        {
            _pTextService->_ClearPairedPunctuationStack();
        }
    }
}

HRESULT CCompositionProcessorEngine::SetKeyboardOpenCompartment(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId,
                                                                BOOL isOpen)
{
    CCompartment compartment(pThreadMgr, tfClientId, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
    const BOOL previousSuppression = _suppressKeyboardCloseCommit;
    _suppressKeyboardCloseCommit = TRUE;
    const HRESULT result = compartment._SetCompartmentBOOL(isOpen);
    _suppressKeyboardCloseCommit = previousSuppression;
    return result;
}

HRESULT CCompositionProcessorEngine::SetIMEModeForLanguageSwitch(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId,
                                                                 BOOL bOpen)
{
    BOOL isOpen = FALSE;
    CCompartment compartment(pThreadMgr, tfClientId, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
    HRESULT result = compartment._GetCompartmentBOOL(isOpen);
    if (result != S_OK || isOpen == bOpen)
    {
        return result;
    }

    ReleaseConfiguredImeModeDefense();
    result = SetKeyboardOpenCompartment(pThreadMgr, tfClientId, bOpen);
    if (result != S_OK)
    {
        return result;
    }
    result = compartment._GetCompartmentBOOL(isOpen);
    if (result != S_OK || isOpen != bOpen)
    {
        return result == S_OK ? S_FALSE : result;
    }
    // Same punctuation follow-up as the binary toggle (OnPreservedKey), and the
    // same rule the deferred FIFO projected for the keys behind this one.
    SyncPunctuationWithImeMode(pThreadMgr, tfClientId, bOpen);
    return S_OK;
}

void CCompositionProcessorEngine::ReleaseConfiguredImeModeDefense()
{
    if (!_defendConfiguredImeMode)
    {
        return;
    }
    _defendConfiguredImeMode = FALSE;
}

void CCompositionProcessorEngine::SyncPunctuationWithImeMode(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId,
                                                             BOOL isOpen)
{
    const std::weak_ptr<const char> lifetime = _lifetime;
    SetPunctuationMode(
        pThreadMgr, tfClientId,
        Global::PreferredPunctuationOpen(isOpen, Global::hostState.CapsLockEnabled.load(std::memory_order_relaxed),
                                         Global::EnglishCandidatesActive()));
    if (lifetime.expired())
    {
        return;
    }
    SyncCharacterWidthWithImeMode(pThreadMgr, tfClientId, isOpen);
}

void CCompositionProcessorEngine::SyncCharacterWidthWithImeMode(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId,
                                                                BOOL isOpen)
{
    const int width = FanyCharacterWidthFollowsLanguage::WidthModeForLanguage(
        Global::hostState.FullwidthFollowsLanguageEnabled.load(std::memory_order_relaxed), isOpen != FALSE,
        Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed),
        Global::hostState.ChineseFullwidthEnabled.load(std::memory_order_relaxed),
        Global::hostState.JapaneseFullwidthEnabled.load(std::memory_order_relaxed));
    if (width < 0)
    {
        return;
    }
    const std::weak_ptr<const char> lifetime = _lifetime;
    const bool previousSuppression = _suppressWidthPreferenceLearning;
    _suppressWidthPreferenceLearning = true;
    SetDoubleSingleByteMode(pThreadMgr, tfClientId, width != 0 ? TRUE : FALSE);
    if (!lifetime.expired())
    {
        _suppressWidthPreferenceLearning = previousSuppression;
    }
}

bool CCompositionProcessorEngine::IsInChinesePunctuationState(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId)
{
    return IsChinesePunctuationState(
        GetIMEMode(pThreadMgr, tfClientId) != FALSE, Global::hostState.CapsLockEnabled.load(std::memory_order_relaxed),
        Global::EnglishCandidatesActive(), Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed));
}

void CCompositionProcessorEngine::RememberManualPunctuation(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId,
                                                            BOOL chinese)
{
    if (!Global::IsPunctuationLocked() && IsInChinesePunctuationState(pThreadMgr, tfClientId))
    {
        Global::hostState.ManualPunctuation.Pick(chinese != FALSE);
    }
}

void CCompositionProcessorEngine::ApplyAdoptedPunctuation(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId)
{
    if (!Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed))
    {
        ResyncPunctuationForLanguage(pThreadMgr, tfClientId);
    }
}

void CCompositionProcessorEngine::ResyncPunctuationForLanguage(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId)
{
    const bool capsLockEnabled = Global::hostState.CapsLockEnabled.load(std::memory_order_relaxed);
    const bool englishCandidates = Global::EnglishCandidatesActive();
    if (FollowedPunctuationOpen(GetIMEMode(pThreadMgr, tfClientId) != FALSE, capsLockEnabled, englishCandidates))
    {
        SetPunctuationMode(pThreadMgr, tfClientId,
                           Global::PreferredPunctuationOpen(TRUE, capsLockEnabled, englishCandidates));
    }
}

bool CCompositionProcessorEngine::SyncPunctuationWithLanguage(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId)
{
    const bool japanese = Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed);
    if (_japanesePunctuationApplied == japanese)
    {
        return false;
    }
    _japanesePunctuationApplied = japanese;
    ResyncPunctuationForLanguage(pThreadMgr, tfClientId);
    return true;
}

void CCompositionProcessorEngine::SyncPunctuationWithCapsLock(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId,
                                                              bool capsLockEnabled)
{
    if (!ShouldResyncPunctuationForCapsLock(_capsLockPunctuationKnown, _capsLockPunctuationApplied, capsLockEnabled))
    {
        return;
    }
    _capsLockPunctuationKnown = true;
    _capsLockPunctuationApplied = capsLockEnabled;
    SetPunctuationMode(pThreadMgr, tfClientId,
                       Global::PreferredPunctuationOpen(GetIMEMode(pThreadMgr, tfClientId), capsLockEnabled,
                                                        Global::EnglishCandidatesActive()));
}

void CCompositionProcessorEngine::SyncPunctuationWithEnglishCandidates(_In_ ITfThreadMgr *pThreadMgr,
                                                                       TfClientId tfClientId, bool englishCandidates)
{
    if (_englishCandidatesPunctuationApplied == englishCandidates)
    {
        return;
    }
    _englishCandidatesPunctuationApplied = englishCandidates;
    SetPunctuationMode(pThreadMgr, tfClientId,
                       Global::PreferredPunctuationOpen(
                           GetIMEMode(pThreadMgr, tfClientId),
                           Global::hostState.CapsLockEnabled.load(std::memory_order_relaxed), englishCandidates));
}

void CCompositionProcessorEngine::ApplyPendingImeModeAfterCompositionCommit(_In_ ITfThreadMgr *pThreadMgr,
                                                                            TfClientId tfClientId)
{
    if (!_hasPendingImeModeAfterCompositionCommit)
    {
        return;
    }
    _hasPendingImeModeAfterCompositionCommit = FALSE;
    const BOOL isOpen = _pendingImeModeAfterCompositionCommit;
    SetKeyboardOpenCompartment(pThreadMgr, tfClientId, isOpen);
    SyncPunctuationWithImeMode(pThreadMgr, tfClientId, isOpen);
}

/**
 * @brief 获取当前 IME 的状态
 *
 * @param pThreadMgr
 * @param tfClientId
 * @return BOOL True: 中文输入法打开， False: 中文输入法关闭
 */
BOOL CCompositionProcessorEngine::GetIMEMode(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId)
{
    BOOL isOpen = FALSE;
    CCompartment CompartmentKeyboardOpen(pThreadMgr, tfClientId, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
    CompartmentKeyboardOpen._GetCompartmentBOOL(isOpen);
    return isOpen;
}

//+---------------------------------------------------------------------------
//
// SetPunctuationMode
//
//----------------------------------------------------------------------------
void CCompositionProcessorEngine::SetPunctuationMode(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId, BOOL bOpen)
{
    HostSettings::RefreshPunctuationLock();
    _appliedPunctuationLock = Global::hostState.PunctuationLockMode.load(std::memory_order_relaxed);
    bOpen = Global::ResolvePunctuationOpen(bOpen);

    BOOL isOpen = FALSE;
    CCompartment CompartmentPunctuation(pThreadMgr, tfClientId, Global::MetasequoiaIMEGuidCompartmentPunctuation);
    CompartmentPunctuation._GetCompartmentBOOL(isOpen);

    if (isOpen != bOpen)
    {
        const std::weak_ptr<const char> lifetime = _lifetime;
        WritePunctuationCompartment(CompartmentPunctuation, bOpen);
        if (!lifetime.expired() && _pTextService != nullptr)
        {
            // The closing halves already on screen can no longer be stepped
            // over by the key that produced them once the mode decides a
            // different character for it.
            _pTextService->_ClearPairedPunctuationStack();
        }
    }
}

void CCompositionProcessorEngine::ApplyPunctuationLock(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId)
{
    if (ShouldResyncPunctuationForLock(Global::IsPunctuationLocked(),
                                       _appliedPunctuationLock != Global::PunctuationLock::Follow))
    {
        SyncPunctuationWithImeMode(pThreadMgr, tfClientId, GetIMEMode(pThreadMgr, tfClientId));
    }
}

void CCompositionProcessorEngine::WritePunctuationCompartment(CCompartment &compartment, BOOL bOpen)
{
    const std::weak_ptr<const char> lifetime = _lifetime;
    const BOOL previous = _writingPunctuation;
    _writingPunctuation = TRUE;
    compartment._SetCompartmentBOOL(bOpen);
    if (!lifetime.expired())
    {
        _writingPunctuation = previous;
    }
}

/**
 * @brief 获取当前标点符号模式
 *
 * @param pThreadMgr
 * @param tfClientId
 * @return BOOL True: 中文标点符号打开， False: 中文标点符号关闭
 */
BOOL CCompositionProcessorEngine::GetPunctuationMode(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId)
{
    BOOL isOpen = FALSE;
    CCompartment CompartmentPunctuation(pThreadMgr, tfClientId, Global::MetasequoiaIMEGuidCompartmentPunctuation);
    CompartmentPunctuation._GetCompartmentBOOL(isOpen);
    return isOpen;
}

/**
 * @brief 设置全角/半角模式
 *
 * @param pThreadMgr
 * @param tfClientId
 * @param bOpen True: 全角， False: 半角
 */
void CCompositionProcessorEngine::SetDoubleSingleByteMode(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId,
                                                          BOOL bOpen)
{
    BOOL isOpen = FALSE;
    CCompartment CompartmentDoubleSingleByte(pThreadMgr, tfClientId,
                                             Global::MetasequoiaIMEGuidCompartmentDoubleSingleByte);
    CompartmentDoubleSingleByte._GetCompartmentBOOL(isOpen);

    if (isOpen != bOpen)
    {
        CompartmentDoubleSingleByte._SetCompartmentBOOL(bOpen);
    }
}

//+---------------------------------------------------------------------------
//
// GetDoubleSingleByteMode
//
//----------------------------------------------------------------------------
BOOL CCompositionProcessorEngine::GetDoubleSingleByteMode(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId)
{
    BOOL isOpen = FALSE;
    CCompartment CompartmentDoubleSingleByte(pThreadMgr, tfClientId,
                                             Global::MetasequoiaIMEGuidCompartmentDoubleSingleByte);
    CompartmentDoubleSingleByte._GetCompartmentBOOL(isOpen);
    return isOpen;
}

//+---------------------------------------------------------------------------
//
// SetupPunctuationPair
//
//----------------------------------------------------------------------------

void CCompositionProcessorEngine::SetupPunctuationPair()
{
    // Punctuation pair
    const int pair_count = 2;
    // Left quotation mark and right quotation mark “”
    CPunctuationPair punc_quotation_mark(L'"', L"“", L"”");
    // Left single quotation mark and right single quotation mark ‘’
    CPunctuationPair punc_apostrophe(L'\'', L"‘", L"’");

    CPunctuationPair puncPairs[pair_count] = {
        punc_quotation_mark,
        punc_apostrophe,
    };

    for (int i = 0; i < pair_count; ++i)
    {
        CPunctuationPair *pPuncPair = _PunctuationPair.Append();
        *pPuncPair = puncPairs[i];
    }

    // Punctuation nest pair
    CPunctuationNestPair punc_angle_bracket(L'<', L"《", L"〈", L'>', L"》", L"〉");

    CPunctuationNestPair *pPuncNestPair = _PunctuationNestPair.Append();
    *pPuncNestPair = punc_angle_bracket;
}

void CCompositionProcessorEngine::InitializeMetasequoiaIMECompartment(_In_ ITfThreadMgr *pThreadMgr,
                                                                      TfClientId tfClientId)
{
    // Default CN/EN on IME activate / switch-in (input.default_ime_mode).
    const BOOL openChinese = HostSettings::ConfiguredDefaultImeModeIsChinese();
    Global::hostState.JapaneseInputModeEnabled.store(HostSettings::JapaneseInputMode(), std::memory_order_relaxed);
    // Use the suppressing writer so the OPENCLOSE sink does not treat this as
    // a user choice and drop the defense we are about to arm.
    SetKeyboardOpenCompartment(pThreadMgr, tfClientId, openChinese);
    _keyboardOpen = openChinese;
    _keyboardOpenKnown = TRUE;
    _defendConfiguredImeMode = TRUE;

    CCompartment CompartmentDoubleSingleByte(pThreadMgr, tfClientId,
                                             Global::MetasequoiaIMEGuidCompartmentDoubleSingleByte);
    const bool previousSuppression = _suppressWidthPreferenceLearning;
    _suppressWidthPreferenceLearning = true;
    CompartmentDoubleSingleByte._SetCompartmentBOOL(FALSE);
    _suppressWidthPreferenceLearning = previousSuppression;

    _capsLockPunctuationKnown = true;
    _capsLockPunctuationApplied = Global::hostState.CapsLockEnabled.load(std::memory_order_relaxed);
    _englishCandidatesPunctuationApplied = Global::EnglishCandidatesActive();
    _japanesePunctuationApplied = Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed);
    SyncPunctuationWithImeMode(pThreadMgr, tfClientId, openChinese);

    PrivateCompartmentsUpdated(pThreadMgr);
}

void CCompositionProcessorEngine::ApplyHostSettings(_In_ ITfThreadMgr *pThreadMgr, TfClientId tfClientId)
{
    // The snapshot carries every setting. Resyncing also recomputes the character width, so an
    // unrelated change must not undo a width the user picked while a lock is on.
    if (ShowConfiguredLanguageBar(pThreadMgr, tfClientId) &&
        PunctuationLockChanged(Global::hostState.PunctuationLockMode.load(std::memory_order_relaxed),
                               _appliedPunctuationLock))
    {
        ApplyPunctuationLock(pThreadMgr, tfClientId);
    }
}

void CCompositionProcessorEngine::SendCaretStateSwitchEvent(UINT eventType, bool enabled, UINT trigger,
                                                            bool capsLockEnabled)
{
    // Only explicit user actions call this: shortcuts (including the system
    // Ctrl+Space toggle), Caps Lock, and moving focus into another text
    // field. Compartment writes from the Server, the
    // host's conversion mode or activation never do, so none of those can
    // surface a badge the user did not ask for.
    if (!_pOwnerThreadMgr || !_pTextService || !Global::g_connected || !SupportsCaretStateIndicator())
        return;
    const uint64_t focusToken = _pTextService->_CaptureFocusSessionToken();
    if (focusToken == 0)
        return;
    ITfDocumentMgr *document = nullptr;
    if (FAILED(_pOwnerThreadMgr->GetFocus(&document)) || !document)
        return;
    ITfContext *context = nullptr;
    const HRESULT topResult = document->GetTop(&context);
    document->Release();
    if (FAILED(topResult) || !context)
        return;
    if (trigger == FanyImeCaretStateTrigger::UserToggle)
        capsLockEnabled = Global::hostState.CapsLockEnabled.load(std::memory_order_relaxed);
    // Captured now so the punctuation badge's mode slot reflects this moment,
    // not whatever the toolbar snapshot says when the event is rendered.
    const bool imeOpen = GetIMEMode(_pOwnerThreadMgr, _tfClientId) != FALSE;
    auto *session = new (std::nothrow) CCaretStateSwitchEditSession(_pTextService, context, eventType, enabled,
                                                                    focusToken, trigger, capsLockEnabled, imeOpen);
    if (session)
    {
        HRESULT sessionResult = E_FAIL;
        context->RequestEditSession(_tfClientId, session, TF_ES_ASYNCDONTCARE | TF_ES_READ, &sessionResult);
        session->Release();
    }
    context->Release();
}

//+---------------------------------------------------------------------------
//
// CompartmentCallback
//
//----------------------------------------------------------------------------

// static
HRESULT CCompositionProcessorEngine::CompartmentCallback(_In_ void *pv, REFGUID guidCompartment)
{
    CCompositionProcessorEngine *fakeThis = (CCompositionProcessorEngine *)pv;
    if (nullptr == fakeThis)
    {
        return E_INVALIDARG;
    }

    ITfThreadMgr *pThreadMgr = fakeThis->_pOwnerThreadMgr;
    if (!pThreadMgr)
    {
        return E_UNEXPECTED;
    }
    pThreadMgr->AddRef();
    const HWND ownerWindow = fakeThis->_ownerMsgWndHandle;

    if (IsEqualGUID(guidCompartment, Global::MetasequoiaIMEGuidCompartmentDoubleSingleByte))
    {
        BOOL isDoubleSingleByte = FALSE;
        CCompartment CompartmentDoubleSingleByte(pThreadMgr, fakeThis->_tfClientId,
                                                 Global::MetasequoiaIMEGuidCompartmentDoubleSingleByte);
        CompartmentDoubleSingleByte._GetCompartmentBOOL(isDoubleSingleByte);
        // 0: halfwidth, 1: fullwidth
        if (FanyCharacterWidthFollowsLanguage::ShouldLearnWidthPreference(
                fakeThis->_suppressWidthPreferenceLearning,
                Global::hostState.FullwidthFollowsLanguageEnabled.load(std::memory_order_relaxed),
                fakeThis->GetIMEMode(pThreadMgr, fakeThis->_tfClientId) != FALSE))
        {
            const bool fullwidth = isDoubleSingleByte != FALSE;
            const bool japanese = Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed);
            const bool previous = japanese ? Global::hostState.JapaneseFullwidthEnabled.load(std::memory_order_relaxed)
                                           : Global::hostState.ChineseFullwidthEnabled.load(std::memory_order_relaxed);
            if (previous != fullwidth)
            {
                if (japanese)
                    Global::hostState.JapaneseFullwidthEnabled.store(fullwidth, std::memory_order_relaxed);
                else
                    Global::hostState.ChineseFullwidthEnabled.store(fullwidth, std::memory_order_relaxed);
                if (ownerWindow && IsWindow(ownerWindow))
                {
                    PostMessage(ownerWindow, WM_NotifyFullwidthPreference, fullwidth ? 1 : 0, japanese ? 1 : 0);
                }
            }
        }
        if (ownerWindow && IsWindow(ownerWindow))
        {
            PostMessage(ownerWindow, WM_UpdateDoubleSingleByte, (WPARAM)(isDoubleSingleByte ? 1 : 0), 0);
        }
        fakeThis->PrivateCompartmentsUpdated(pThreadMgr);
    }
    else if (IsEqualGUID(guidCompartment, Global::MetasequoiaIMEGuidCompartmentPunctuation))
    {
        BOOL isPunctuation = FALSE;
        CCompartment CompartmentPunctuation(pThreadMgr, fakeThis->_tfClientId,
                                            Global::MetasequoiaIMEGuidCompartmentPunctuation);
        CompartmentPunctuation._GetCompartmentBOOL(isPunctuation);
        if (!fakeThis->_writingPunctuation)
        {
            fakeThis->RememberManualPunctuation(pThreadMgr, fakeThis->_tfClientId, isPunctuation);
        }
        if (ownerWindow && IsWindow(ownerWindow))
        {
            PostMessage(ownerWindow, WM_UpdatePuncMode, (WPARAM)(isPunctuation ? 1 : 0), 0);
            // The language bar button writes the compartment directly. Undone by message because a
            // compartment cannot be rewritten from inside its own change notification.
            if (ShouldRestoreLockedPunctuation(Global::IsPunctuationLocked(),
                                               Global::ResolvePunctuationOpen(FALSE) != FALSE, isPunctuation != FALSE))
            {
                PostMessage(ownerWindow, WM_ApplyPunctuationLock, 0, 0);
            }
        }
        fakeThis->PrivateCompartmentsUpdated(pThreadMgr);
    }
    else if (IsEqualGUID(guidCompartment, GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION) ||
             IsEqualGUID(guidCompartment, GUID_COMPARTMENT_KEYBOARD_INPUTMODE_SENTENCE))
    {
        fakeThis->ConversionModeCompartmentUpdated(pThreadMgr);
    }
    else if (IsEqualGUID(guidCompartment, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE))
    {
        // 如果标点状态和当前输入法状态不一致，那么，需要更新标点状态
        BOOL isOpen = FALSE;
        CCompartment CompartmentKeyboardOpen(pThreadMgr, fakeThis->_tfClientId, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
        if (FAILED(CompartmentKeyboardOpen._GetCompartmentBOOL(isOpen)))
        {
            pThreadMgr->Release();
            return S_OK;
        }
        const BOOL keyboardWasOpen = fakeThis->_keyboardOpen;
        const BOOL keyboardStateWasKnown = fakeThis->_keyboardOpenKnown;
        fakeThis->_keyboardOpen = isOpen;
        fakeThis->_keyboardOpenKnown = TRUE;
        const BOOL keyboardStateChanged = keyboardStateWasKnown && keyboardWasOpen != isOpen;
        const BOOL externallyClosed =
            keyboardStateChanged && keyboardWasOpen && !isOpen && !fakeThis->_suppressKeyboardCloseCommit;
        // Language-bar clicks write OPENCLOSE without going through
        // SetIMEMode/ToggleIMEMode. Treat any non-suppressed edge as the user
        // (or a true external writer) accepting a new mode.
        if (keyboardStateChanged && !fakeThis->_suppressKeyboardCloseCommit)
        {
            fakeThis->ReleaseConfiguredImeModeDefense();
        }
        HostSettings::RefreshPunctuationLock();
        fakeThis->_appliedPunctuationLock = Global::hostState.PunctuationLockMode.load(std::memory_order_relaxed);
        BOOL isPunctuation = FALSE;
        CCompartment CompartmentPunctuation(pThreadMgr, fakeThis->_tfClientId,
                                            Global::MetasequoiaIMEGuidCompartmentPunctuation);
        CompartmentPunctuation._GetCompartmentBOOL(isPunctuation);
        const BOOL desiredPunctuation = Global::ResolveFollowedPunctuationOpen(isOpen);
        if (desiredPunctuation != isPunctuation)
        {
            fakeThis->WritePunctuationCompartment(CompartmentPunctuation, desiredPunctuation);
        }
        fakeThis->SyncCharacterWidthWithImeMode(pThreadMgr, fakeThis->_tfClientId, isOpen);

        if (ownerWindow && IsWindow(ownerWindow))
        {
            PostMessage(ownerWindow, WM_UpdateIMEStatus, (WPARAM)(isOpen ? 1 : 0), 0);
        }

        fakeThis->KeyboardOpenCompartmentUpdated(pThreadMgr);
        if (externallyClosed)
        {
            fakeThis->CommitCompositionOnExternalKeyboardClose();
        }
        if (keyboardStateChanged && !fakeThis->_suppressKeyboardCloseCommit && IsSystemCtrlSpaceToggleHeld())
        {
            fakeThis->SendCaretStateSwitchEvent(FanyImePipeEventType::IMESwitch, isOpen != FALSE);
        }
    }

    pThreadMgr->Release();
    pThreadMgr = nullptr;

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// UpdatePrivateCompartments
//
//----------------------------------------------------------------------------

void CCompositionProcessorEngine::ConversionModeCompartmentUpdated(_In_ ITfThreadMgr *pThreadMgr)
{
    if (!_pCompartmentConversion)
    {
        return;
    }

    DWORD conversionMode = 0;
    if (FAILED(_pCompartmentConversion->_GetCompartmentDWORD(conversionMode)))
    {
        return;
    }

    if (_defendConfiguredImeMode)
    {
        // Chromium rewrites the whole conversion DWORD on Chrome_WidgetWin_1
        // (NATIVE, SYMBOL, often FULLSHAPE together). Mirroring any of those
        // bits into our private compartments would wipe the defaults applied
        // at Activate. Push private state back instead, and skip the pull.
        PrivateCompartmentsUpdated(pThreadMgr);
        KeyboardOpenCompartmentUpdated(pThreadMgr);
        return;
    }

    BOOL isDouble = FALSE;
    CCompartment CompartmentDoubleSingleByte(pThreadMgr, _tfClientId,
                                             Global::MetasequoiaIMEGuidCompartmentDoubleSingleByte);
    const bool previousSuppression = _suppressWidthPreferenceLearning;
    _suppressWidthPreferenceLearning = true;
    if (SUCCEEDED(CompartmentDoubleSingleByte._GetCompartmentBOOL(isDouble)))
    {
        if (!isDouble && (conversionMode & TF_CONVERSIONMODE_FULLSHAPE))
        {
            CompartmentDoubleSingleByte._SetCompartmentBOOL(TRUE);
        }
        else if (isDouble && !(conversionMode & TF_CONVERSIONMODE_FULLSHAPE))
        {
            CompartmentDoubleSingleByte._SetCompartmentBOOL(FALSE);
        }
    }
    _suppressWidthPreferenceLearning = previousSuppression;
    SetPunctuationMode(pThreadMgr, _tfClientId, (conversionMode & TF_CONVERSIONMODE_SYMBOL) ? TRUE : FALSE);

    BOOL fOpen = FALSE;
    CCompartment CompartmentKeyboardOpen(pThreadMgr, _tfClientId, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
    if (SUCCEEDED(CompartmentKeyboardOpen._GetCompartmentBOOL(fOpen)))
    {
        if (fOpen && !(conversionMode & TF_CONVERSIONMODE_NATIVE))
        {
            CompartmentKeyboardOpen._SetCompartmentBOOL(FALSE);
        }
        else if (!fOpen && (conversionMode & TF_CONVERSIONMODE_NATIVE))
        {
            CompartmentKeyboardOpen._SetCompartmentBOOL(TRUE);
        }
    }
}

//+---------------------------------------------------------------------------
//
// PrivateCompartmentsUpdated()
//
//----------------------------------------------------------------------------

void CCompositionProcessorEngine::PrivateCompartmentsUpdated(_In_ ITfThreadMgr *pThreadMgr)
{
    if (!_pCompartmentConversion)
    {
        return;
    }

    DWORD conversionMode = 0;
    DWORD conversionModePrev = 0;
    if (FAILED(_pCompartmentConversion->_GetCompartmentDWORD(conversionMode)))
    {
        return;
    }

    conversionModePrev = conversionMode;

    BOOL isDouble = FALSE;
    CCompartment CompartmentDoubleSingleByte(pThreadMgr, _tfClientId,
                                             Global::MetasequoiaIMEGuidCompartmentDoubleSingleByte);
    if (SUCCEEDED(CompartmentDoubleSingleByte._GetCompartmentBOOL(isDouble)))
    {
        if (!isDouble && (conversionMode & TF_CONVERSIONMODE_FULLSHAPE))
        {
            conversionMode &= ~TF_CONVERSIONMODE_FULLSHAPE;
        }
        else if (isDouble && !(conversionMode & TF_CONVERSIONMODE_FULLSHAPE))
        {
            conversionMode |= TF_CONVERSIONMODE_FULLSHAPE;
        }
    }

    BOOL isPunctuation = FALSE;
    CCompartment CompartmentPunctuation(pThreadMgr, _tfClientId, Global::MetasequoiaIMEGuidCompartmentPunctuation);
    if (SUCCEEDED(CompartmentPunctuation._GetCompartmentBOOL(isPunctuation)))
    {
        if (!isPunctuation && (conversionMode & TF_CONVERSIONMODE_SYMBOL))
        {
            conversionMode &= ~TF_CONVERSIONMODE_SYMBOL;
        }
        else if (isPunctuation && !(conversionMode & TF_CONVERSIONMODE_SYMBOL))
        {
            conversionMode |= TF_CONVERSIONMODE_SYMBOL;
        }
    }

    if (conversionMode != conversionModePrev)
    {
        _pCompartmentConversion->_SetCompartmentDWORD(conversionMode);
    }
}

//+---------------------------------------------------------------------------
//
// KeyboardOpenCompartmentUpdated
//
//----------------------------------------------------------------------------

void CCompositionProcessorEngine::KeyboardOpenCompartmentUpdated(_In_ ITfThreadMgr *pThreadMgr)
{
    if (!_pCompartmentConversion)
    {
        return;
    }

    DWORD conversionMode = 0;
    DWORD conversionModePrev = 0;
    if (FAILED(_pCompartmentConversion->_GetCompartmentDWORD(conversionMode)))
    {
        return;
    }

    conversionModePrev = conversionMode;

    BOOL isOpen = FALSE;
    CCompartment CompartmentKeyboardOpen(pThreadMgr, _tfClientId, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
    if (SUCCEEDED(CompartmentKeyboardOpen._GetCompartmentBOOL(isOpen)))
    {
        if (isOpen && !(conversionMode & TF_CONVERSIONMODE_NATIVE))
        {
            conversionMode |= TF_CONVERSIONMODE_NATIVE;
        }
        else if (!isOpen && (conversionMode & TF_CONVERSIONMODE_NATIVE))
        {
            conversionMode &= ~TF_CONVERSIONMODE_NATIVE;
        }
    }

    if (conversionMode != conversionModePrev)
    {
        _pCompartmentConversion->_SetCompartmentDWORD(conversionMode);
    }
}

void CCompositionProcessorEngine::CommitCompositionOnExternalKeyboardClose()
{
    CMetasequoiaIME *textService = _pTextService;
    if (textService == nullptr || !textService->_IsComposing() || textService->_pContext == nullptr)
    {
        return;
    }

    ITfContext *context = textService->_pContext;
    context->AddRef();
    const uint64_t compositionEpoch = textService->_CaptureCompositionEpoch();
    const uint64_t focusToken = textService->_CaptureFocusSessionToken();

    _KEYSTROKE_STATE keyState = {};
    keyState.Category = CATEGORY_COMPOSING;
    keyState.Function = FUNCTION_TOGGLE_IME_MODE;
    textService->_InvokeKeyHandler(context, 0, L'\0', 0, keyState, FANY_IME_NO_REQUEST_ID, {}, 0, compositionEpoch,
                                   focusToken);
    context->Release();
}
