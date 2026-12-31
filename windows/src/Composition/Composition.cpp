#include "Private.h"
#include "Globals.h"
#include "MetasequoiaIME.h"
#include "CompositionProcessorEngine.h"
#include "MultilineCommit.h"
#include <algorithm>
#include <cwctype>
#include <debugapi.h>
#include <fmt/xchar.h>
#include <string>
#include "FanyDefines.h"
#include "Ipc.h"
#include "JapanesePairPunctuation.h"
#include "../../../engine/contracts/japanese_bracket_candidates.h"
#include "char_classify.h"
#include "stats_collector.h"
#include "../../../engine/contracts/character_width.h"
#include "../../../engine/japanese/romaji_converter.h"

namespace
{
WCHAR SmartPunctuationAsciiForCurrentLanguage(WCHAR chinese, WCHAR key)
{
    // Japanese 、 usually comes from the comma key; converting it like the
    // Chinese enumeration comma (\ or /) would make the same-key revert
    // surprising, so it follows the key that was actually pressed.
    if (Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed) && chinese == L'、')
        return FanyImeTemporaryJapanese::EnumerationMarkAscii(key);
    return CCompositionProcessorEngine::GetSmartPunctuationAscii(chinese);
}

// Keep SEH helpers free of C++ objects with destructors (C2712).
HRESULT SafeRangeSetText(_In_ ITfRange *range, TfEditCookie ec, DWORD flags, _In_reads_opt_(len) const WCHAR *text,
                         LONG len)
{
    if (range == nullptr)
    {
        return E_INVALIDARG;
    }

    __try
    {
        return range->SetText(ec, flags, text, len);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return E_FAIL;
    }
}

HRESULT SafeRangeGetText(_In_ ITfRange *range, TfEditCookie ec, DWORD flags, _Out_writes_(len) WCHAR *text, ULONG len,
                         _Out_ ULONG *fetched)
{
    if (range == nullptr || text == nullptr || fetched == nullptr || len == 0)
    {
        return E_INVALIDARG;
    }

    __try
    {
        return range->GetText(ec, flags, text, len, fetched);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        *fetched = 0;
        return E_FAIL;
    }
}

HRESULT SafeRangeShiftStart(_In_ ITfRange *range, TfEditCookie ec, LONG count, _Out_ LONG *shifted)
{
    if (range == nullptr || shifted == nullptr)
    {
        return E_INVALIDARG;
    }

    __try
    {
        return range->ShiftStart(ec, count, shifted, nullptr);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        *shifted = 0;
        return E_FAIL;
    }
}

HRESULT SafeRangeShiftEnd(_In_ ITfRange *range, TfEditCookie ec, LONG count, _Out_ LONG *shifted)
{
    if (range == nullptr || shifted == nullptr)
    {
        return E_INVALIDARG;
    }

    __try
    {
        return range->ShiftEnd(ec, count, shifted, nullptr);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        *shifted = 0;
        return E_FAIL;
    }
}

// Places the caret after a smart-punctuation replacement. SetText leaves the
// range covering the replaced text, so walking one character from its start
// lands after the single ASCII mark, or between the two halves of a converted
// pair: both forms want the caret after one character of replacement text.
void PlaceSmartPunctuationCaret(TfEditCookie ec, _In_ ITfContext *pContext, _In_ ITfRange *range)
{
    if (range == nullptr || pContext == nullptr)
    {
        return;
    }
    if (FAILED(range->Collapse(ec, TF_ANCHOR_START)))
    {
        return;
    }
    LONG shifted = 0;
    if (FAILED(SafeRangeShiftEnd(range, ec, 1, &shifted)) || shifted != 1)
    {
        return;
    }
    if (FAILED(range->Collapse(ec, TF_ANCHOR_END)))
    {
        return;
    }
    TF_SELECTION selection = {};
    selection.range = range;
    selection.style.ase = TF_AE_NONE;
    selection.style.fInterimChar = FALSE;
    pContext->SetSelection(ec, 1, &selection);
}

bool AreCaretModifiersPhysicallyDown()
{
    // VK_LWIN/VK_RWIN matter as much as Shift here: Win+Left is the window snap
    // shortcut, so an arrow released into a held Win chord rearranges the
    // desktop instead of moving the caret.
    static const int keys[] = {VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN};
    for (int key : keys)
    {
        if ((GetAsyncKeyState(key) & 0x8000) != 0)
        {
            return true;
        }
    }
    return false;
}

bool IsHighSurrogateUnit(wchar_t unit)
{
    const uint32_t codeUnit = static_cast<uint32_t>(static_cast<uint16_t>(unit));
    return codeUnit >= 0xD800 && codeUnit <= 0xDBFF;
}
} // namespace

WCHAR CMetasequoiaIME::_GetPrecedingDocumentChar(TfEditCookie ec, _In_ ITfContext *pContext)
{
    if (pContext == nullptr)
    {
        return 0;
    }

    ITfRange *pAnchor = nullptr;
    bool releaseAnchor = false;

    if (_IsComposing() && _pComposition != nullptr)
    {
        if (FAILED(_pComposition->GetRange(&pAnchor)) || pAnchor == nullptr)
        {
            return 0;
        }
        releaseAnchor = true;
    }
    else
    {
        TF_SELECTION tfSelection = {};
        ULONG fetched = 0;
        const HRESULT hr = pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &tfSelection, &fetched);
        if (FAILED(hr) || fetched != 1 || tfSelection.range == nullptr)
        {
            return 0;
        }
        pAnchor = tfSelection.range;
        releaseAnchor = true;
    }

    ITfRange *pClone = nullptr;
    WCHAR preceding = 0;
    HRESULT hr = pAnchor->Clone(&pClone);
    if (SUCCEEDED(hr) && pClone != nullptr)
    {
        hr = pClone->Collapse(ec, TF_ANCHOR_START);
        if (SUCCEEDED(hr))
        {
            LONG shifted = 0;
            hr = SafeRangeShiftStart(pClone, ec, -1, &shifted);
            if (SUCCEEDED(hr) && shifted == -1)
            {
                // Terminals and other shallow text stores accept the shift but
                // expose no text, leaving preceding at 0.
                WCHAR buffer[2] = {};
                ULONG fetched = 0;
                hr = SafeRangeGetText(pClone, ec, 0, buffer, 1, &fetched);
                if (SUCCEEDED(hr) && fetched == 1)
                {
                    preceding = buffer[0];
                }
            }
        }
        pClone->Release();
    }

    if (releaseAnchor && pAnchor != nullptr)
    {
        pAnchor->Release();
    }
    return preceding;
}

int CMetasequoiaIME::_GetPrecedingDocumentChars(TfEditCookie ec, _In_ ITfContext *pContext,
                                                _Out_writes_(count) WCHAR *buffer, int count, bool *readable)
{
    if (pContext == nullptr || buffer == nullptr || count <= 0)
    {
        return 0;
    }

    ITfRange *pAnchor = nullptr;
    bool releaseAnchor = false;

    if (_IsComposing() && _pComposition != nullptr)
    {
        if (FAILED(_pComposition->GetRange(&pAnchor)) || pAnchor == nullptr)
        {
            return 0;
        }
        releaseAnchor = true;
    }
    else
    {
        TF_SELECTION tfSelection = {};
        ULONG fetched = 0;
        const HRESULT hr = pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &tfSelection, &fetched);
        if (FAILED(hr) || fetched != 1 || tfSelection.range == nullptr)
        {
            return 0;
        }
        pAnchor = tfSelection.range;
        releaseAnchor = true;
    }

    ITfRange *pClone = nullptr;
    int readCount = 0;
    HRESULT hr = pAnchor->Clone(&pClone);
    if (SUCCEEDED(hr) && pClone != nullptr)
    {
        hr = pClone->Collapse(ec, TF_ANCHOR_START);
        if (SUCCEEDED(hr))
        {
            LONG shifted = 0;
            hr = SafeRangeShiftStart(pClone, ec, -count, &shifted);
            if (SUCCEEDED(hr) && shifted < 0)
            {
                // Terminals and other shallow text stores accept the shift but
                // expose no text, which reads back as 0 characters.
                ULONG fetched = 0;
                if (SUCCEEDED(SafeRangeGetText(pClone, ec, 0, buffer, static_cast<ULONG>(count), &fetched)))
                {
                    readCount = static_cast<int>(fetched);
                }
            }
            // A shift that yields no matching text comes from a store that does not expose it.
            if (readable != nullptr)
            {
                *readable = SUCCEEDED(hr) && readCount == -shifted;
            }
        }
        pClone->Release();
    }

    if (releaseAnchor && pAnchor != nullptr)
    {
        pAnchor->Release();
    }
    return readCount;
}

WCHAR CMetasequoiaIME::_GetFollowingDocumentChar(TfEditCookie ec, _In_ ITfContext *pContext)
{
    if (pContext == nullptr)
    {
        return 0;
    }

    TF_SELECTION tfSelection = {};
    ULONG fetched = 0;
    if (FAILED(pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &tfSelection, &fetched)) || fetched != 1 ||
        tfSelection.range == nullptr)
    {
        return 0;
    }

    ITfRange *pClone = nullptr;
    WCHAR following = 0;
    HRESULT hr = tfSelection.range->Clone(&pClone);
    if (SUCCEEDED(hr) && pClone != nullptr)
    {
        hr = pClone->Collapse(ec, TF_ANCHOR_END);
        if (SUCCEEDED(hr))
        {
            LONG shifted = 0;
            hr = SafeRangeShiftEnd(pClone, ec, 1, &shifted);
            if (SUCCEEDED(hr) && shifted == 1)
            {
                // Terminals and other shallow text stores accept the shift but
                // expose no text, leaving following at 0.
                WCHAR buffer[2] = {};
                ULONG got = 0;
                hr = SafeRangeGetText(pClone, ec, 0, buffer, 1, &got);
                if (SUCCEEDED(hr) && got == 1)
                {
                    following = buffer[0];
                }
            }
        }
        pClone->Release();
    }

    tfSelection.range->Release();
    return following;
}

WCHAR CMetasequoiaIME::_GetCharAfterInput(TfEditCookie ec, _In_ ITfContext *pContext)
{
    if (pContext == nullptr)
    {
        return 0;
    }
    if (_pComposition == nullptr)
    {
        // The arrow key that follows would only collapse a selection.
        TF_SELECTION selection = {};
        ULONG fetched = 0;
        if (pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched) != S_OK || fetched != 1 ||
            selection.range == nullptr)
        {
            return 0;
        }
        BOOL empty = FALSE;
        const bool caretOnly = SUCCEEDED(selection.range->IsEmpty(ec, &empty)) && empty;
        selection.range->Release();
        return caretOnly ? _GetFollowingDocumentChar(ec, pContext) : 0;
    }

    ITfRange *range = nullptr;
    if (FAILED(_pComposition->GetRange(&range)) || range == nullptr)
    {
        return 0;
    }
    WCHAR buffer[2] = {};
    ULONG got = 0;
    LONG shifted = 0;
    const bool read = SUCCEEDED(range->Collapse(ec, TF_ANCHOR_END)) &&
                      SUCCEEDED(SafeRangeShiftEnd(range, ec, 1, &shifted)) && shifted == 1 &&
                      SUCCEEDED(SafeRangeGetText(range, ec, 0, buffer, 1, &got)) && got == 1;
    range->Release();
    return read ? buffer[0] : 0;
}

WCHAR CMetasequoiaIME::_GetPrecedingCharForSmartPunctuation(TfEditCookie ec, _In_ ITfContext *pContext)
{
    if (_smartPunctuationShadowValid)
    {
        return _smartPunctuationShadowChar;
    }
    return _GetPrecedingDocumentChar(ec, pContext);
}

//+---------------------------------------------------------------------------
//
// 中英文间加空格
//
// 上屏文字与文档前后文字的交界在 TSF 这里补，因为只有这里看得见文档：光标被鼠标挪走、直接敲进宿主的
// 空格和回车、带标点上屏，Server 一样都看不到。规则在 engine/contracts/chinese_ascii_spacing.h。
//
//----------------------------------------------------------------------------

bool CMetasequoiaIME::_IsChineseAsciiSpacingActive() const
{
    // 日语模式和注音方案不补，和 Server 的 SchemeAllowsChineseAsciiSpacing 一致。
    return Global::hostState.ChineseAsciiSpacingEnabled.load(std::memory_order_relaxed) &&
           !Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed) &&
           !Global::hostState.ZhuyinSchemeEnabled.load(std::memory_order_relaxed);
}

void CMetasequoiaIME::_PrepareNestPunctuation(ITfContext *pContext, WCHAR wch, const TfEditCookie *ec,
                                              std::wstring_view pending)
{
    CCompositionProcessorEngine *engine = _pCompositionProcessorEngine;
    if (engine == nullptr || pContext == nullptr || (wch != L'<' && wch != L'>'))
    {
        return;
    }
    // A transitory context may hold only the composition or, as in Chromium, the whole field: reading nothing from one
    // says nothing about the document.
    TF_STATUS status = {};
    const bool transitory = FAILED(pContext->GetStatus(&status)) || (status.dwStaticFlags & TF_SS_TRANSITORY) != 0;
    bool unreadable = transitory;
    std::optional<std::wstring> before;
    if (ec != nullptr && engine->NestDepthNeedsContext(wch))
    {
        WCHAR buffer[256];
        bool readable = false;
        const int count = _GetPrecedingDocumentChars(*ec, pContext, buffer, ARRAYSIZE(buffer), &readable);
        unreadable = !readable || (transitory && count == 0);
        if (!unreadable)
        {
            before = std::wstring(buffer, count).append(pending);
        }
    }
    engine->FollowNestContext(pContext, before, unreadable);
}

FanyImeChineseAsciiSpacing::Neighbor CMetasequoiaIME::_ReadChineseAsciiSpacingNeighbor(TfEditCookie ec,
                                                                                       _In_ ITfContext *pContext,
                                                                                       _In_ ITfRange *anchor,
                                                                                       bool before)
{
    namespace Spacing = FanyImeChineseAsciiSpacing;
    Spacing::Neighbor neighbor;
    if (pContext == nullptr || anchor == nullptr)
    {
        return neighbor;
    }

    ITfRange *probe = nullptr;
    if (FAILED(anchor->Clone(&probe)) || probe == nullptr)
    {
        return neighbor;
    }
    if (SUCCEEDED(probe->Collapse(ec, before ? TF_ANCHOR_START : TF_ANCHOR_END)))
    {
        // 两个单元：紧挨着的字符可能是代理对（扩展 B 的汉字）。
        LONG shifted = 0;
        const HRESULT shiftResult =
            before ? SafeRangeShiftStart(probe, ec, -2, &shifted) : SafeRangeShiftEnd(probe, ec, 2, &shifted);
        if (SUCCEEDED(shiftResult))
        {
            if (shifted == 0)
            {
                // 移不动：要么真的到了文档头尾，要么是 CUAS 的临时上下文（TF_SS_TRANSITORY），那里的文档只有
                // 组合本身，前面的文字一概看不见，不能当成「什么都没有」。
                TF_STATUS status = {};
                const bool transitory =
                    SUCCEEDED(pContext->GetStatus(&status)) && (status.dwStaticFlags & TF_SS_TRANSITORY) != 0;
                if (!transitory)
                {
                    neighbor.read = Spacing::NeighborRead::DocumentEdge;
                }
            }
            else
            {
                WCHAR buffer[2] = {};
                ULONG fetched = 0;
                // 终端一类的浅文本存储接受移动却读不出文字，那就是 Unavailable。
                if (SUCCEEDED(SafeRangeGetText(probe, ec, 0, buffer, 2, &fetched)) && fetched > 0 && fetched <= 2)
                {
                    neighbor.read = Spacing::NeighborRead::Known;
                    neighbor.cls = before ? Spacing::LastClass(buffer, fetched) : Spacing::FirstClass(buffer, fetched);
                }
            }
        }
    }
    probe->Release();
    return neighbor;
}

FanyImeChineseAsciiSpacing::Padding CMetasequoiaIME::_DecideChineseAsciiSpacing(TfEditCookie ec,
                                                                                _In_ ITfContext *pContext,
                                                                                _In_ ITfRange *target,
                                                                                std::wstring_view text)
{
    namespace Spacing = FanyImeChineseAsciiSpacing;
    if (text.empty())
    {
        return {};
    }
    const bool memoryValid =
        _chineseAsciiSpacingMemory.valid && _IsFocusSessionCurrent(_chineseAsciiSpacingMemory.focusToken, pContext);
    const Spacing::CharClass left = Spacing::ResolveLeft(_ReadChineseAsciiSpacingNeighbor(ec, pContext, target, true),
                                                         memoryValid, _chineseAsciiSpacingMemory.lastClass);
    const Spacing::CharClass right =
        Spacing::ResolveRight(_ReadChineseAsciiSpacingNeighbor(ec, pContext, target, false));
    return Spacing::DecidePadding(left, text.data(), text.size(), right);
}

bool CMetasequoiaIME::_ApplyChineseAsciiSpacingBeforeCommit(TfEditCookie ec, _In_ ITfContext *pContext,
                                                            _In_ ITfComposition *composition)
{
    if (!_IsChineseAsciiSpacingActive())
    {
        // 开关关着时不读文档、不改文字。记录也作废，免得重新打开时拿很久以前的一次上屏当前文。
        _ForgetChineseAsciiSpacingMemory();
        return true;
    }
    if (composition == nullptr || pContext == nullptr)
    {
        return true;
    }

    ITfRange *compositionRange = nullptr;
    if (FAILED(composition->GetRange(&compositionRange)) || compositionRange == nullptr)
    {
        return true;
    }

    // 上屏文字都很短（管道一帧放得下的候选）。比这还长的组合不补，也不知道它的结尾，记录作废。
    constexpr ULONG kMaxSpacedUnits = 1024;
    std::wstring text(kMaxSpacedUnits + 1, L'\0');
    ULONG fetched = 0;
    const HRESULT readResult =
        SafeRangeGetText(compositionRange, ec, 0, text.data(), static_cast<ULONG>(text.size()), &fetched);
    if (FAILED(readResult) || fetched == 0)
    {
        // 取消或已清空的组合：什么都没写进文档，记录保持原样。
        compositionRange->Release();
        return true;
    }
    if (fetched > kMaxSpacedUnits)
    {
        _ForgetChineseAsciiSpacingMemory();
        compositionRange->Release();
        return true;
    }
    text.resize(fetched);

    const FanyImeChineseAsciiSpacing::Padding padding =
        _DecideChineseAsciiSpacing(ec, pContext, compositionRange, text);
    if (padding.before || padding.after)
    {
        std::wstring spaced;
        spaced.reserve(text.size() + 2);
        if (padding.before)
        {
            spaced.push_back(L' ');
        }
        spaced += text;
        if (padding.after)
        {
            spaced.push_back(L' ');
        }
        // 和其余上屏路径一样整段写进组合范围，宿主按一次组合更新处理；不在组合外单独插空格，
        // Chromium 一类宿主对组合进行中的外部插入处理得并不一致。
        const HRESULT writeResult =
            SafeRangeSetText(compositionRange, ec, 0, spaced.c_str(), static_cast<LONG>(spaced.size()));
        if (!_IsCompositionCurrent(composition))
        {
            // SetText 让宿主重入结束了这个组合，它的回调接手了收尾。
            _ForgetChineseAsciiSpacingMemory();
            compositionRange->Release();
            return false;
        }
        if (SUCCEEDED(writeResult))
        {
            text = std::move(spaced);
            // 光标落在补出来的尾随空格之后：接着打汉字时左边是空格，不会再补一个。
            ITfRange *caret = nullptr;
            if (SUCCEEDED(compositionRange->Clone(&caret)) && caret != nullptr)
            {
                if (SUCCEEDED(caret->Collapse(ec, TF_ANCHOR_END)))
                {
                    TF_SELECTION selection = {};
                    selection.range = caret;
                    selection.style.ase = TF_AE_NONE;
                    selection.style.fInterimChar = FALSE;
                    pContext->SetSelection(ec, 1, &selection);
                }
                caret->Release();
            }
        }
    }

    _RememberChineseAsciiSpacingText(text);
    compositionRange->Release();
    return true;
}

void CMetasequoiaIME::_RememberChineseAsciiSpacingText(std::wstring_view written)
{
    if (written.empty())
    {
        return;
    }
    _chineseAsciiSpacingMemory.lastClass = FanyImeChineseAsciiSpacing::LastClass(written.data(), written.size());
    _chineseAsciiSpacingMemory.lastUnit = written.back();
    _chineseAsciiSpacingMemory.valid = true;
    _chineseAsciiSpacingMemory.focusToken = _CaptureFocusSessionToken();
}

void CMetasequoiaIME::_ForgetChineseAsciiSpacingMemory()
{
    _chineseAsciiSpacingMemory = {};
}

void CMetasequoiaIME::_NoteKeyForChineseAsciiSpacing(UINT code, WCHAR wch, bool isEaten)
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
    case VK_CAPITAL:
        // 修饰键不改文档。
        return;
    case VK_BACK:
    case VK_DELETE:
    case VK_INSERT:
    case VK_RETURN:
    case VK_TAB:
    case VK_ESCAPE:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_UP:
    case VK_DOWN:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
        // 组合里吃掉的这些键只改预编辑；交还宿主的会移动光标或改文字，记录不再描述光标左边。
        if (!isEaten)
        {
            _ForgetChineseAsciiSpacingMemory();
        }
        return;
    default:
        break;
    }

    if (isEaten)
    {
        // 吃掉的键进组合或换成标点，真正写进文档时由上屏路径记录。
        return;
    }
    if (wch == 0 || std::iswprint(static_cast<wint_t>(wch)) == 0)
    {
        // Ctrl 组合键（粘贴、撤销……）和功能键：不知道宿主拿它做了什么。
        _ForgetChineseAsciiSpacingMemory();
        return;
    }
    // 透传给宿主的可打印字符就是光标左边的新字符：直接敲的空格让下一次上屏不再补，直接敲的字母数字
    // 让紧接着的汉字补上。
    _chineseAsciiSpacingMemory.lastClass = FanyImeChineseAsciiSpacing::Classify(static_cast<char32_t>(wch));
    _chineseAsciiSpacingMemory.lastUnit = 0;
    _chineseAsciiSpacingMemory.valid = true;
    _chineseAsciiSpacingMemory.focusToken = _CaptureFocusSessionToken();
}

bool CMetasequoiaIME::_SmartPunctuationFingerprintMatches(TfEditCookie ec, _In_ ITfContext *pContext, WCHAR beforeChar)
{
    if (beforeChar == 0)
    {
        // Nothing was recorded at commit time, so there is no fingerprint to
        // check against.
        return true;
    }

    // Read the two characters left of the caret: the punctuation itself and,
    // before it, the character this check compares. A shallow text store
    // accepts the shift but reads back nothing, and there the pending state is
    // the only evidence available.
    WCHAR buffer[2] = {};
    const int readCount = _GetPrecedingDocumentChars(ec, pContext, buffer, 2);
    if (readCount == 0)
    {
        return true;
    }
    if (readCount == 1)
    {
        // Only the punctuation itself exists at the document start; anything
        // else means the document moved under the action.
        return false;
    }
    return buffer[0] == beforeChar;
}

WCHAR CMetasequoiaIME::_GetPairedPunctuationClosingFor(WCHAR opening)
{
    return FanyPairedPunctuation::ClosingFor(opening);
}

void CMetasequoiaIME::_PushPairedPunctuation(WCHAR opening, WCHAR closing, bool requiresReadback)
{
    if (opening == 0 || closing == 0)
    {
        return;
    }

    // Deep nesting is never legitimate here; drop the outermost entry rather
    // than let a host that swallows our bookkeeping keys grow the stack.
    if (_pairedPunctuationStack.size() >= PAIRED_PUNCTUATION_MAX_DEPTH)
    {
        _pairedPunctuationStack.erase(_pairedPunctuationStack.begin());
    }

    PairedPunctuationEntry entry;
    entry.opening = opening;
    entry.closing = closing;
    entry.focusToken = _CaptureFocusSessionToken();
    entry.requiresReadback = requiresReadback;
    _pairedPunctuationStack.push_back(entry);
}

void CMetasequoiaIME::_ClearPairedPunctuationStack()
{
    _pairedPunctuationStack.clear();
}

bool CMetasequoiaIME::_TryStepOverPairedPunctuation(TfEditCookie ec, _In_ ITfContext *pContext, WCHAR closing)
{
    if (closing == 0 || _pairedPunctuationStack.empty())
    {
        return false;
    }

    const PairedPunctuationEntry top = _pairedPunctuationStack.back();
    if (top.closing != closing || !_IsFocusSessionCurrent(top.focusToken, pContext))
    {
        _ClearPairedPunctuationStack();
        return false;
    }

    // A mouse click or a host-side edit moves the caret without producing any
    // key event, so the stack alone cannot prove the closing half is still on
    // the right. Confirm against the document; hosts whose text store exposes
    // nothing read back 0, and there the stack is the only evidence available
    // and is trusted, exactly as the smart-punctuation shadow does.
    const WCHAR following = _GetFollowingDocumentChar(ec, pContext);
    if (!FanyPairedPunctuation::CanStepOver(closing, following, top.requiresReadback))
    {
        _ClearPairedPunctuationStack();
        return false;
    }

    _FinishPairStepOver();
    return true;
}

void CMetasequoiaIME::_FinishPairStepOver()
{
    _pairedPunctuationStack.pop_back();
    // Nothing is committed on this path, so any pending smart-punctuation
    // action now describes a commit the user has stepped past.
    _ClearSmartPunctuationAction();
    _InvalidateSmartPunctuationShadow();
    _QueuePairedPunctuationCaretMove(1);
}

bool CMetasequoiaIME::_IsPairedJapaneseBracketComposition()
{
    if (_pComposition == nullptr || _pCompositionProcessorEngine == nullptr ||
        !Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed) ||
        !Global::hostState.PairedPunctuationEnabled.load(std::memory_order_relaxed) ||
        Global::IsPairedPunctuationExcludedProcess(Global::current_process_name))
    {
        return false;
    }
    const std::wstring buffer = _pCompositionProcessorEngine->GetKeystrokeBuffer().ToWString();
    return !buffer.empty() && FanyImeJapaneseBrackets::IsCandidateKey(static_cast<std::uint32_t>(buffer.front()));
}

bool CMetasequoiaIME::_TryStepOverPairInSession(TfEditCookie ec, _In_ ITfContext *pContext)
{
    TF_SELECTION selection = {};
    ULONG fetched = 0;
    if (pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched) != S_OK || fetched != 1 ||
        selection.range == nullptr)
    {
        return false;
    }
    bool moved = false;
    LONG shifted = 0;
    if (SUCCEEDED(selection.range->Collapse(ec, TF_ANCHOR_END)) &&
        SUCCEEDED(SafeRangeShiftEnd(selection.range, ec, 1, &shifted)) && shifted == 1 &&
        SUCCEEDED(selection.range->Collapse(ec, TF_ANCHOR_END)))
    {
        moved = SUCCEEDED(pContext->SetSelection(ec, 1, &selection));
    }
    selection.range->Release();
    return moved;
}

// Writes the closing half to the right of the caret, which already sits just
// past the opening half, and leaves the caret between the two.
bool CMetasequoiaIME::_TryOpenPairInSession(TfEditCookie ec, _In_ ITfContext *pContext, WCHAR opening, WCHAR closing)
{
    // A CUAS transitory context forwards text to the application but not the
    // caret, so the text that follows would land behind the closing half.
    TF_STATUS status = {};
    if (FAILED(pContext->GetStatus(&status)) || (status.dwStaticFlags & TF_SS_TRANSITORY) != 0)
    {
        return false;
    }
    TF_SELECTION selection = {};
    ULONG fetched = 0;
    if (pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched) != S_OK || fetched != 1 ||
        selection.range == nullptr)
    {
        return false;
    }
    bool opened = false;
    if (SUCCEEDED(selection.range->Collapse(ec, TF_ANCHOR_END)) &&
        SafeRangeSetText(selection.range, ec, 0, &closing, 1) == S_OK)
    {
        ITfRange *closingRange = nullptr;
        const bool cloned = SUCCEEDED(selection.range->Clone(&closingRange)) && closingRange != nullptr;
        opened = cloned && SUCCEEDED(selection.range->Collapse(ec, TF_ANCHOR_START)) &&
                 SUCCEEDED(pContext->SetSelection(ec, 1, &selection)) &&
                 _GetFollowingDocumentChar(ec, pContext) == closing;
        if (!opened)
        {
            // The caret did not end up in front of the closing half: take it
            // back rather than let the following text land outside the pair.
            SafeRangeSetText(cloned ? closingRange : selection.range, ec, 0, nullptr, 0);
        }
        if (closingRange != nullptr)
        {
            closingRange->Release();
        }
    }
    selection.range->Release();
    if (opened)
    {
        _PushPairedPunctuation(opening, closing, /*requiresReadback=*/true);
    }
    return opened;
}

HRESULT CMetasequoiaIME::_CommitBracketTextWithPairs(TfEditCookie ec, _In_ ITfContext *pContext,
                                                     const std::wstring &text, bool compositionFollows)
{
    // The composition only holds the raw bracket key. Drop it first, so that
    // both sides of the caret are document text.
    HRESULT hr = _HandleCancel(ec, pContext);
    if (FAILED(hr))
    {
        return hr;
    }

    for (std::size_t i = 0; i < text.size(); ++i)
    {
        const WCHAR ch = text[i];
        const WCHAR closing = _GetPairedPunctuationClosingFor(ch);
        WCHAR trackedClosing = 0;
        if (!_pairedPunctuationStack.empty() &&
            _IsFocusSessionCurrent(_pairedPunctuationStack.back().focusToken, pContext))
        {
            trackedClosing = _pairedPunctuationStack.back().closing;
        }
        const WCHAR following = trackedClosing != 0 ? _GetFollowingDocumentChar(ec, pContext) : 0;
        const auto action = FanyPairedPunctuation::DecideBracketTextAction(ch, trackedClosing, following);

        if (action == FanyPairedPunctuation::BracketTextAction::StepOver && _TryStepOverPairInSession(ec, pContext))
        {
            _pairedPunctuationStack.pop_back();
            continue;
        }
        if (FanyPairedPunctuation::IsClosing(ch))
        {
            _ClearPairedPunctuationStack();
        }

        // Nothing follows the last character, so its pair can use the deferred
        // arrow key that every host honours.
        const bool deferCaret = closing != 0 && !compositionFollows && i + 1 == text.size();
        std::wstring written = _ApplyCharacterWidthForCommit(std::wstring(1, ch));
        if (deferCaret)
        {
            written.push_back(closing);
        }
        CStringRange range;
        range.Set(written.c_str(), written.length());
        hr = _AddCharAndFinalize(ec, pContext, &range);
        if (FAILED(hr))
        {
            return hr;
        }
        if (deferCaret)
        {
            _PushPairedPunctuation(ch, closing);
            _QueuePairedPunctuationCaretMove(-1);
        }
        else if (closing != 0)
        {
            (void)_TryOpenPairInSession(ec, pContext, ch, closing);
        }
    }

    _ClearSmartPunctuationAction();
    _InvalidateSmartPunctuationShadow();
    return S_OK;
}

void CMetasequoiaIME::_NoteKeyForPairedPunctuation(UINT code, bool isEaten, KEYSTROKE_FUNCTION function)
{
    if (_pairedPunctuationStack.empty() && _pendingPairedCaretDelta == 0)
    {
        return;
    }
    if (function == FUNCTION_JUMP_OUT_OF_PAIR)
    {
        // The jump itself still needs the pair it was claimed for.
        return;
    }

    const bool candidateSession = _IsComposing() || _candidateMode != CANDIDATE_NONE;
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
    case VK_CAPITAL:
        // Modifier presses edit nothing, so the tracked pairs still hold.
        return;
    case VK_BACK:
    case VK_DELETE:
    case VK_INSERT:
    case VK_RETURN:
    case VK_ESCAPE:
        if (FanyPairedPunctuation::KeepsPairStackWhenEaten(code, isEaten))
            return;
        // Anything that moves the caret or deletes text breaks the invariant
        // that the closing half sits immediately to the right of the caret. A
        // still-deferred caret move was computed against that invariant too, so
        // it must not land on whatever the user has just done instead.
        _ClearPairedPunctuationStack();
        _CancelPairedPunctuationCaretMove();
        return;
    case VK_TAB:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_UP:
    case VK_DOWN:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
        if (FanyPairedPunctuation::KeepsPairStackInCandidateSession(code, candidateSession))
            return;
        // Outside a candidate session these keys move the document caret or
        // focus, so the closing half is no longer guaranteed beside the caret.
        _ClearPairedPunctuationStack();
        _CancelPairedPunctuationCaretMove();
        return;
    default:
        break;
    }

    const UINT modifiers = ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0 ? 0b010u : 0u) |
                           ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0 ? 0b100u : 0u);
    if (Global::IsTerminalProcess(Global::current_process_name) &&
        FanyPairedPunctuation::BreaksPairInTerminal(code, modifiers, isEaten))
    {
        _ClearPairedPunctuationStack();
        _CancelPairedPunctuationCaretMove();
        return;
    }

    // Ordinary text insertion happens at the caret and keeps the closing half
    // on its right, so the stack survives it. A focus change does not.
    if (!_pairedPunctuationStack.empty() && !_IsFocusSessionCurrent(_pairedPunctuationStack.back().focusToken))
    {
        _ClearPairedPunctuationStack();
    }
}

void CMetasequoiaIME::_CancelPairedPunctuationCaretMove()
{
    if (_pairedCaretRetryTimerActive && _msgWndHandle != nullptr)
    {
        KillTimer(_msgWndHandle, TIMER_PAIRED_PUNCTUATION_CARET);
    }
    _pairedCaretRetryTimerActive = false;
    _pendingPairedCaretDelta = 0;
    _pendingPairedCaretFocusToken = 0;
    _pendingPairedCaretDeadline = 0;
}

void CMetasequoiaIME::_QueuePairedPunctuationCaretMove(int delta)
{
    if (delta == 0 || _msgWndHandle == nullptr)
    {
        return;
    }

    const uint64_t focusToken = _CaptureFocusSessionToken();
    if (focusToken == 0)
    {
        return;
    }

    // A still-pending move belongs to the same burst only while the focus
    // session matches; otherwise it is stale and its steps must not be added.
    if (_pendingPairedCaretDelta != 0 && _pendingPairedCaretFocusToken == focusToken)
    {
        delta += _pendingPairedCaretDelta;
    }

    delta = max(-PAIRED_PUNCTUATION_CARET_MAX_STEPS, min(PAIRED_PUNCTUATION_CARET_MAX_STEPS, delta));
    if (delta == 0)
    {
        _CancelPairedPunctuationCaretMove();
        return;
    }

    _pendingPairedCaretDelta = delta;
    _pendingPairedCaretFocusToken = focusToken;
    _pendingPairedCaretDeadline = GetTickCount64() + PAIRED_PUNCTUATION_CARET_TIMEOUT_MS;

    if (!PostMessage(_msgWndHandle, WM_PairedPunctuationCaretMove, static_cast<WPARAM>(focusToken & 0xFFFFFFFFULL),
                     static_cast<LPARAM>((focusToken >> 32) & 0xFFFFFFFFULL)))
    {
        _CancelPairedPunctuationCaretMove();
    }
}

void CMetasequoiaIME::_RunPairedPunctuationCaretMove()
{
    if (_pendingPairedCaretDelta == 0)
    {
        _CancelPairedPunctuationCaretMove();
        return;
    }

    if (!_IsFocusSessionCurrent(_pendingPairedCaretFocusToken) || GetTickCount64() > _pendingPairedCaretDeadline)
    {
        // The document this move was computed against is gone, or the chord was
        // held long enough that the caret is no longer where we left it.
        _ClearPairedPunctuationStack();
        _CancelPairedPunctuationCaretMove();
        return;
    }

    if (AreCaretModifiersPhysicallyDown())
    {
        if (!_pairedCaretRetryTimerActive && _msgWndHandle != nullptr)
        {
            _pairedCaretRetryTimerActive = SetTimer(_msgWndHandle, TIMER_PAIRED_PUNCTUATION_CARET,
                                                    PAIRED_PUNCTUATION_CARET_RETRY_MS, nullptr) != 0;
            if (!_pairedCaretRetryTimerActive)
            {
                _ClearPairedPunctuationStack();
                _CancelPairedPunctuationCaretMove();
            }
        }
        return;
    }

    const int delta = _pendingPairedCaretDelta;
    const WORD vk = delta < 0 ? VK_LEFT : VK_RIGHT;
    const int steps = delta < 0 ? -delta : delta;

    INPUT inputs[PAIRED_PUNCTUATION_CARET_MAX_STEPS * 2] = {};
    for (int i = 0; i < steps; ++i)
    {
        inputs[i * 2].type = INPUT_KEYBOARD;
        inputs[i * 2].ki.wVk = vk;
        inputs[i * 2].ki.dwExtraInfo = PAIRED_PUNCTUATION_SENDINPUT_EXTRA_INFO;
        inputs[i * 2 + 1] = inputs[i * 2];
        inputs[i * 2 + 1].ki.dwFlags = KEYEVENTF_KEYUP;
    }

    _CancelPairedPunctuationCaretMove();
    if (SendInput(static_cast<UINT>(steps * 2), inputs, sizeof(INPUT)) != static_cast<UINT>(steps * 2))
    {
        // The caret is no longer provably between the halves.
        _ClearPairedPunctuationStack();
    }
    _InvalidateSmartPunctuationShadow();
}

void CMetasequoiaIME::_ClearSmartPunctuationAction()
{
    _smartPunctuationAction = {};
    // Every caller clears because the spot the action described is gone. A
    // rewrite still queued for that spot would backspace into whatever took
    // its place, so it goes with it. The one caller that clears and then
    // queues -- _ExecuteSmartPunctuationAction -- clears first.
    _CancelSmartPunctuationSendInputRewrite();
}

bool CMetasequoiaIME::_RewritePrecedingCharInPlace(TfEditCookie ec, _In_ ITfContext *pContext, WCHAR expected,
                                                   WCHAR replacement)
{
    if (pContext == nullptr || replacement == 0)
    {
        return false;
    }

    TF_SELECTION tfSelection = {};
    ULONG fetched = 0;
    HRESULT hr = pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &tfSelection, &fetched);
    if (FAILED(hr) || fetched != 1 || tfSelection.range == nullptr)
    {
        return false;
    }

    // Cover the character just committed: one to the left of the caret.
    LONG shiftedStart = 0;
    hr = tfSelection.range->Collapse(ec, TF_ANCHOR_START);
    if (SUCCEEDED(hr))
    {
        hr = SafeRangeShiftStart(tfSelection.range, ec, -1, &shiftedStart);
        if (SUCCEEDED(hr) && shiftedStart != -1)
        {
            hr = E_FAIL;
        }
    }

    // Read the covered character back before writing. A shallow store accepts
    // the shift and would accept the write too, reporting success while the
    // character on screen -- which it never held -- stays as it is. Only a
    // store that hands the character back can be rewritten in place.
    if (SUCCEEDED(hr))
    {
        WCHAR buffer[2] = {};
        ULONG got = 0;
        hr = SafeRangeGetText(tfSelection.range, ec, 0, buffer, 1, &got);
        if (SUCCEEDED(hr) && (got != 1 || buffer[0] != expected))
        {
            hr = E_FAIL;
        }
    }

    const WCHAR text[1] = {replacement};
    const bool rewritten = SUCCEEDED(hr) && SUCCEEDED(SafeRangeSetText(tfSelection.range, ec, 0, text, 1));
    if (rewritten)
    {
        PlaceSmartPunctuationCaret(ec, pContext, tfSelection.range);
    }
    tfSelection.range->Release();
    // Which of the two rewrite paths a host takes is invisible from the outside
    // until it misbehaves, and the host list is not knowable up front. The
    // opt-in trace records the decision so a report of "nothing happens in app
    // X" can be answered without guessing.
    DebugTsfIssue47(L"smart-punct-inplace-rewrite", FANY_IME_NO_REQUEST_ID, 0, replacement, 0, 0, rewritten ? 1 : 0,
                    _IsComposing(),
                    _pCompositionProcessorEngine ? _pCompositionProcessorEngine->GetVirtualKeyLength() : 0, hr,
                    _CaptureCompositionEpoch());
    return rewritten;
}

void CMetasequoiaIME::_CancelSmartPunctuationSendInputRewrite()
{
    _pendingSmartPunctuationRewrite = 0;
    _pendingSmartPunctuationRewriteFocusToken = 0;
    _pendingSmartPunctuationRewriteForegroundWindow = nullptr;
    _pendingSmartPunctuationRewriteDeadline = 0;
}

bool CMetasequoiaIME::_QueueSmartPunctuationSendInputRewrite(WCHAR replacement)
{
    if (replacement == 0 || _msgWndHandle == nullptr)
    {
        return false;
    }

    const uint64_t focusToken = _CaptureFocusSessionToken();
    if (focusToken == 0)
    {
        return false;
    }

    _pendingSmartPunctuationRewrite = replacement;
    _pendingSmartPunctuationRewriteFocusToken = focusToken;
    _pendingSmartPunctuationRewriteForegroundWindow = GetForegroundWindow();
    _pendingSmartPunctuationRewriteDeadline = GetTickCount64() + SMART_PUNCTUATION_SENDINPUT_TIMEOUT_MS;

    // Posted rather than sent: SendInput from inside the edit session would
    // interleave the synthetic keys with the one still being processed.
    if (!PostMessage(_msgWndHandle, WM_RewriteSmartPunctuationViaSendInput,
                     static_cast<WPARAM>(focusToken & 0xFFFFFFFFULL),
                     static_cast<LPARAM>((focusToken >> 32) & 0xFFFFFFFFULL)))
    {
        _CancelSmartPunctuationSendInputRewrite();
        return false;
    }
    return true;
}

void CMetasequoiaIME::_RunSmartPunctuationSendInputRewrite()
{
    const WCHAR replacement = _pendingSmartPunctuationRewrite;
    const bool current = replacement != 0 && _IsFocusSessionCurrent(_pendingSmartPunctuationRewriteFocusToken) &&
                         GetForegroundWindow() == _pendingSmartPunctuationRewriteForegroundWindow &&
                         GetTickCount64() <= _pendingSmartPunctuationRewriteDeadline;
    _CancelSmartPunctuationSendInputRewrite();

    if (!current)
    {
        // The document this rewrite was computed against is gone. The character
        // already on screen is left alone rather than backspaced blindly.
        _ClearSmartPunctuationAction();
        _InvalidateSmartPunctuationShadow();
        return;
    }

    INPUT inputs[4] = {};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_BACK;
    inputs[0].ki.dwExtraInfo = SMART_PUNCTUATION_SENDINPUT_EXTRA_INFO;
    inputs[1] = inputs[0];
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;

    inputs[2].type = INPUT_KEYBOARD;
    inputs[2].ki.wScan = replacement;
    inputs[2].ki.dwFlags = KEYEVENTF_UNICODE;
    inputs[2].ki.dwExtraInfo = SMART_PUNCTUATION_SENDINPUT_EXTRA_INFO;
    inputs[3] = inputs[2];
    inputs[3].ki.dwFlags |= KEYEVENTF_KEYUP;

    const bool sent = SendInput(ARRAYSIZE(inputs), inputs, sizeof(INPUT)) == ARRAYSIZE(inputs);
    DebugTsfIssue47(L"smart-punct-sendinput-rewrite", FANY_IME_NO_REQUEST_ID, VK_BACK, replacement, 0, 0, sent ? 1 : 0,
                    _IsComposing(),
                    _pCompositionProcessorEngine ? _pCompositionProcessorEngine->GetVirtualKeyLength() : 0,
                    sent ? S_OK : E_FAIL, _CaptureCompositionEpoch());
    if (sent)
    {
        _smartPunctuationShadowChar = replacement;
        _smartPunctuationShadowValid = true;
        return;
    }

    // Nothing is known about how much of the burst reached the application.
    _ClearSmartPunctuationAction();
    _InvalidateSmartPunctuationShadow();
}

HRESULT CMetasequoiaIME::_ExecuteJapaneseSelectionScript(TfEditCookie ec, _In_ ITfContext *pContext, UINT keycode)
{
    if (pContext == nullptr)
        return E_INVALIDARG;
    if (_IsComposing() || !Global::hostState.JapaneseInputModeEnabled.load(std::memory_order_relaxed) ||
        !GlobalIme::word_for_creating_word.empty())
        return S_FALSE;
    TF_SELECTION selection = {};
    ULONG fetched = 0;
    HRESULT hr = pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched);
    if (FAILED(hr) || fetched != 1 || selection.range == nullptr)
        return FAILED(hr) ? hr : S_FALSE;
    BOOL empty = TRUE;
    if (FAILED(selection.range->IsEmpty(ec, &empty)) || empty)
    {
        selection.range->Release();
        return S_FALSE;
    }

    ITfRange *reader = nullptr;
    if (FAILED(selection.range->Clone(&reader)) || reader == nullptr)
    {
        selection.range->Release();
        return E_FAIL;
    }
    std::wstring text;
    constexpr size_t kMaxSelectionChars = 4096;
    bool unusable = false;
    for (;;)
    {
        WCHAR buffer[256];
        ULONG got = 0;
        if (FAILED(SafeRangeGetText(reader, ec, 0, buffer, ARRAYSIZE(buffer), &got)) || got == 0)
            break;
        text.append(buffer, got);
        if (text.size() > kMaxSelectionChars)
        {
            unusable = true;
            break;
        }
        if (got < ARRAYSIZE(buffer))
            break;
        LONG shifted = 0;
        if (FAILED(SafeRangeShiftStart(reader, ec, static_cast<LONG>(got), &shifted)) ||
            shifted != static_cast<LONG>(got))
        {
            unusable = true;
            break;
        }
    }
    reader->Release();
    if (unusable || text.empty())
    {
        selection.range->Release();
        return S_OK;
    }

    const std::wstring converted = japanese::ConvertScriptText(text, keycode);
    if (converted != text)
    {
        hr = SafeRangeSetText(selection.range, ec, 0, converted.data(), static_cast<LONG>(converted.size()));
        if (FAILED(hr))
        {
            selection.range->Release();
            return hr;
        }
        // Keep the converted text selected so another F6-F9 converts it again.
        selection.style.ase = TF_AE_NONE;
        selection.style.fInterimChar = FALSE;
        (void)pContext->SetSelection(ec, 1, &selection);
    }
    selection.range->Release();
    return S_OK;
}

bool CMetasequoiaIME::_CanInterceptSmartPunctuationConvert()
{
    const SmartPunctuationAction &state = _smartPunctuationAction;
    if (state.kind != SmartPunctuationAction::Kind::ChineseCommitted ||
        !Global::hostState.SmartPunctuationEnabled.load(std::memory_order_relaxed))
    {
        return false;
    }
    if (!Global::hostState.SmartPunctuationSpaceConvertEnabled.load(std::memory_order_relaxed))
    {
        return false;
    }
    // No time window: the state only survives until the next key, focus change
    // or foreground change, which is already narrower than an input-stream
    // burst, and a clock would cut off a slow but deliberate space.
    return _IsFocusSessionCurrent(state.focusToken) && GetForegroundWindow() == state.foregroundWindow;
}

bool CMetasequoiaIME::_CanInterceptSmartPunctuationRevert(WCHAR wch)
{
    const SmartPunctuationAction &state = _smartPunctuationAction;
    if (state.kind != SmartPunctuationAction::Kind::AsciiConverted || wch == 0 || wch != state.triggerKey ||
        !Global::hostState.SmartPunctuationEnabled.load(std::memory_order_relaxed) ||
        !Global::hostState.SmartPunctuationRepeatToChineseEnabled.load(std::memory_order_relaxed))
    {
        return false;
    }
    if (state.tick == 0 || GetTickCount64() - state.tick > SMART_PUNCTUATION_REPEAT_INTERVAL_MS)
    {
        return false;
    }
    return _IsFocusSessionCurrent(state.focusToken) && GetForegroundWindow() == state.foregroundWindow;
}

void CMetasequoiaIME::_WriteDirectSmartPunctuationState(WCHAR triggerKey, WCHAR chinese, WCHAR ascii, WCHAR beforeChar)
{
    _smartPunctuationAction = {};
    _smartPunctuationAction.kind = SmartPunctuationAction::Kind::AsciiConverted;
    _smartPunctuationAction.triggerKey = triggerKey;
    _smartPunctuationAction.chineseLeft = chinese;
    _smartPunctuationAction.asciiLeft = ascii;
    _smartPunctuationAction.beforeChar = beforeChar;
    _smartPunctuationAction.tick = GetTickCount64();
    _smartPunctuationAction.focusToken = _CaptureFocusSessionToken();
    _smartPunctuationAction.foregroundWindow = GetForegroundWindow();
}

void CMetasequoiaIME::_NoteCommittedChinesePunctuation(const std::wstring &committedText, bool autoClosedPair,
                                                       WCHAR beforeChar, WCHAR key)
{
    if (committedText.empty() || !Global::hostState.SmartPunctuationEnabled.load(std::memory_order_relaxed))
    {
        // The feature being off at commit time must not arm a conversion that
        // a later re-enable would consume.
        return;
    }
    if (autoClosedPair)
    {
        // An auto-completed pair is out of scope on purpose. The two halves sit
        // on either side of the caret, so rewriting just the left one would
        // leave the right one orphaned (〔《>〕). The space inserts normally.
        return;
    }
    const WCHAR tail = committedText.back();
    if (!CCompositionProcessorEngine::IsSmartPunctuationChinese(tail))
    {
        // ASCII commits (direct output, numpad '.') keep whatever
        // _ResolveSmartPunctuation recorded so the same key can revert them.
        return;
    }

    _smartPunctuationAction = {};
    _smartPunctuationAction.kind = SmartPunctuationAction::Kind::ChineseCommitted;
    _smartPunctuationAction.chineseLeft = tail;
    _smartPunctuationAction.asciiLeft = SmartPunctuationAsciiForCurrentLanguage(tail, key);
    _smartPunctuationAction.triggerKey = _smartPunctuationAction.asciiLeft;
    _smartPunctuationAction.beforeChar = beforeChar;
    _smartPunctuationAction.tick = GetTickCount64();
    _smartPunctuationAction.focusToken = _CaptureFocusSessionToken();
    _smartPunctuationAction.foregroundWindow = GetForegroundWindow();
}

void CMetasequoiaIME::_InvalidateSmartPunctuationShadow()
{
    _smartPunctuationShadowChar = 0;
    _smartPunctuationShadowValid = false;
}

void CMetasequoiaIME::_UpdateSmartPunctuationShadow(UINT code, WCHAR wch, bool isEaten)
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
    case VK_CAPITAL:
        // Modifier presses edit nothing, so the shadow still describes the caret.
        return;
    case VK_BACK:
    case VK_DELETE:
    case VK_INSERT:
    case VK_RETURN:
    case VK_TAB:
    case VK_ESCAPE:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_UP:
    case VK_DOWN:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
        _InvalidateSmartPunctuationShadow();
        return;
    default:
        break;
    }

    if (CCompositionProcessorEngine::IsSmartAsciiPunctuationKey(wch))
    {
        // _ResolveSmartPunctuation needs the current shadow to decide the form,
        // and records whatever it commits once that decision is made.
        return;
    }

    if (isEaten || wch == 0 || std::iswprint(static_cast<wint_t>(wch)) == 0)
    {
        // Eaten keys feed the composition and reach the document as committed
        // text, which even a proxy store exposes, so let the document answer.
        _InvalidateSmartPunctuationShadow();
        return;
    }

    _smartPunctuationShadowChar = wch;
    _smartPunctuationShadowValid = true;
}

void CMetasequoiaIME::_NoteKeyForSmartPunctuation(UINT code, WCHAR wch, bool isEaten, KEYSTROKE_FUNCTION function)
{
    _UpdateSmartPunctuationShadow(code, wch, isEaten);
    // 中英文间加空格的后备记录跟着同一批按键走：每个按键（含交还宿主的）都经过这里。
    _NoteKeyForChineseAsciiSpacing(code, wch, isEaten);
    // Self-generated caret moves never reach here: the sinks bail out on the
    // extra-info marker before noting the key, so stepping over a pair does not
    // clear the very stack it is walking.
    _NoteKeyForPairedPunctuation(code, isEaten, function);

    // The two intercept keys must survive until the edit session reads them:
    // the space that converts the last Chinese punctuation, and the punctuation
    // key that reverts a conversion. Only the classification result protects
    // the state; the claim predicates are broader than the modes that allow a
    // claim, so a passthrough key (English punctuation, full-width, composing,
    // candidate) must still clear a pending action rather than leave it armed
    // for the next space.
    if (function == FUNCTION_SMART_PUNCTUATION_CONVERT || function == FUNCTION_SMART_PUNCTUATION_REVERT)
    {
        return;
    }
    _ClearSmartPunctuationAction();
}

std::wstring CMetasequoiaIME::_ResolveSmartPunctuation(WCHAR wch, WCHAR precedingChar)
{
    if (_pCompositionProcessorEngine == nullptr)
    {
        return {};
    }

    // A fresh punctuation resolution replaces whatever conversion is pending:
    // the previous commit is no longer the most recent input.
    _ClearSmartPunctuationAction();

    const bool smartEnabled = Global::hostState.SmartPunctuationEnabled.load(std::memory_order_relaxed);
    std::wstring resolved = _pCompositionProcessorEngine->ResolvePunctuation(wch, precedingChar);
    if (!CCompositionProcessorEngine::IsSmartAsciiPunctuationKey(wch) || !smartEnabled)
    {
        if (!resolved.empty())
        {
            _smartPunctuationShadowChar = resolved.back();
            _smartPunctuationShadowValid = true;
        }
        return resolved;
    }

    // ResolvePunctuation returns the ASCII key only when the sub-switch for
    // the preceding character class is on; record it so the same key can
    // revert to Chinese within the window.
    const bool committedAscii = resolved.size() == 1 && resolved[0] == wch &&
                                (Global::hostState.SmartPunctuationDirectDigitEnabled.load(std::memory_order_relaxed) ||
                                 Global::hostState.SmartPunctuationDirectLetterEnabled.load(std::memory_order_relaxed));
    if (committedAscii)
    {
        const std::wstring fallback = _pCompositionProcessorEngine->ResolvePunctuation(wch, 0);
        const WCHAR chineseChar = fallback.size() == 1 ? fallback.front() : 0;
        if (chineseChar != 0)
        {
            _WriteDirectSmartPunctuationState(wch, chineseChar, wch, precedingChar);
        }
    }
    if (!resolved.empty())
    {
        _smartPunctuationShadowChar = resolved.back();
        _smartPunctuationShadowValid = true;
    }
    return resolved;
}

HRESULT CMetasequoiaIME::_ExecuteSmartPunctuationAction(TfEditCookie ec, _In_ ITfContext *pContext, WCHAR wch,
                                                        KEYSTROKE_FUNCTION function)
{
    const SmartPunctuationAction state = _smartPunctuationAction;
    // The action consumes the pending state either way: success keeps the
    // converted form armed for the revert, failure falls back to committing
    // the key normally. An early return must not leave the key armed.
    _ClearSmartPunctuationAction();

    const bool smartEnabled = Global::hostState.SmartPunctuationEnabled.load(std::memory_order_relaxed);
    if (function == FUNCTION_SMART_PUNCTUATION_CONVERT)
    {
        const std::wstring plainSpace = _ApplyCharacterWidthForCommit(L" ");
        CStringRange spaceString;
        spaceString.Set(plainSpace.c_str(), static_cast<LONG>(plainSpace.size()));
        const auto insertPlainSpace = [&]() -> HRESULT { return _AddCharAndFinalize(ec, pContext, &spaceString); };

        if (!smartEnabled || state.kind != SmartPunctuationAction::Kind::ChineseCommitted || state.chineseLeft == 0)
        {
            return insertPlainSpace();
        }

        WCHAR left = _GetPrecedingDocumentChar(ec, pContext);
        if (left == 0)
        {
            // Terminals and proxy stores expose no document text; the
            // commit-time state is the only evidence of what is on screen.
            left = state.chineseLeft;
        }
        if (left != state.chineseLeft)
        {
            // The caret moved (mouse click) or something else edited the
            // document. Rewriting a punctuation that was not just committed
            // would turn historical text into ASCII.
            return insertPlainSpace();
        }
        if (!_SmartPunctuationFingerprintMatches(ec, pContext, state.beforeChar))
        {
            // Same punctuation, different neighbourhood: the caret sits on a
            // historical copy rather than the spot just committed.
            return insertPlainSpace();
        }

        if (!CCompositionProcessorEngine::IsSmartPunctuationChinese(left) ||
            !Global::hostState.SmartPunctuationSpaceConvertEnabled.load(std::memory_order_relaxed))
        {
            return insertPlainSpace();
        }
        const WCHAR asciiOpen = state.asciiLeft;
        if (asciiOpen == 0)
        {
            return insertPlainSpace();
        }

        // In-place rewrite first: it stays inside the document and never
        // touches the input queue. A host that cannot be rewritten that way
        // gets the synthetic Backspace instead -- the character is on its
        // screen either way, and only one of the two paths can reach it.
        if (!_RewritePrecedingCharInPlace(ec, pContext, left, asciiOpen) &&
            !_QueueSmartPunctuationSendInputRewrite(asciiOpen))
        {
            return insertPlainSpace();
        }

        _smartPunctuationAction = {};
        _smartPunctuationAction.kind = SmartPunctuationAction::Kind::AsciiConverted;
        _smartPunctuationAction.triggerKey = state.triggerKey;
        _smartPunctuationAction.chineseLeft = state.chineseLeft;
        _smartPunctuationAction.asciiLeft = asciiOpen;
        // The revert happens at the same spot, so it checks the same
        // fingerprint the commit recorded.
        _smartPunctuationAction.beforeChar = state.beforeChar;
        _smartPunctuationAction.tick = GetTickCount64();
        _smartPunctuationAction.focusToken = _CaptureFocusSessionToken();
        _smartPunctuationAction.foregroundWindow = GetForegroundWindow();
        _smartPunctuationShadowChar = asciiOpen;
        _smartPunctuationShadowValid = true;
        return S_OK;
    }

    // Revert: the punctuation key that produced the ASCII form is pressed
    // again inside the window. Replace it back with the Chinese form.
    const auto insertChinesePunctuation = [&]() -> HRESULT {
        std::wstring chinese;
        if (state.chineseLeft != 0)
        {
            chinese.assign(1, state.chineseLeft);
        }
        else if (_pCompositionProcessorEngine != nullptr)
        {
            const WCHAR *punctuation = _pCompositionProcessorEngine->GetPunctuation(wch);
            if (punctuation != nullptr && punctuation[0] != L'\0')
            {
                chinese.assign(punctuation);
            }
        }
        if (chinese.empty())
        {
            return E_FAIL;
        }
        chinese = _ApplyCharacterWidthForCommit(chinese);
        CStringRange chineseString;
        chineseString.Set(chinese.c_str(), chinese.length());
        const HRESULT insertHr = _AddCharAndFinalize(ec, pContext, &chineseString);
        if (SUCCEEDED(insertHr))
        {
            // The intercepted key never updated the shadow, so point it at the
            // character that now actually reached the document.
            _smartPunctuationShadowChar = chinese.back();
            _smartPunctuationShadowValid = true;
        }
        return insertHr;
    };

    if (!smartEnabled || !Global::hostState.SmartPunctuationRepeatToChineseEnabled.load(std::memory_order_relaxed) ||
        state.kind != SmartPunctuationAction::Kind::AsciiConverted || state.chineseLeft == 0)
    {
        return insertChinesePunctuation();
    }

    // The document read confirms what the state remembers: while the host
    // exposes text, what sits around the caret must be the converted form.
    // A read of 0 means the host exposes nothing and the state is trusted.
    const WCHAR left = _GetPrecedingDocumentChar(ec, pContext);
    if (left != 0 && left != state.asciiLeft)
    {
        return insertChinesePunctuation();
    }
    if (!_SmartPunctuationFingerprintMatches(ec, pContext, state.beforeChar))
    {
        return insertChinesePunctuation();
    }
    // Same two paths as the conversion: rewrite the document where the host
    // exposes one, otherwise backspace the ASCII form off the screen. Falling
    // through to insertChinesePunctuation() here would leave the ASCII form in
    // place and append the Chinese one after it ("1.。").
    if (!_RewritePrecedingCharInPlace(ec, pContext, state.asciiLeft, state.chineseLeft) &&
        !_QueueSmartPunctuationSendInputRewrite(state.chineseLeft))
    {
        return insertChinesePunctuation();
    }

    _smartPunctuationShadowChar = state.chineseLeft;
    _smartPunctuationShadowValid = true;
    return S_OK;
}

HRESULT CMetasequoiaIME::_ExecuteSmartPunctuationFallback(TfEditCookie ec, _In_ ITfContext *pContext, WCHAR wch,
                                                          KEYSTROKE_FUNCTION function)
{
    std::wstring fallback;
    if (function == FUNCTION_SMART_PUNCTUATION_CONVERT)
    {
        fallback = L" ";
    }
    else
    {
        if (_pCompositionProcessorEngine != nullptr)
        {
            fallback = _pCompositionProcessorEngine->ResolvePunctuation(wch, 0);
        }
    }
    if (fallback.empty())
    {
        return E_FAIL;
    }

    fallback = _ApplyCharacterWidthForCommit(fallback);
    CStringRange fallbackString;
    fallbackString.Set(fallback.c_str(), fallback.length());
    const HRESULT hr = _AddCharAndFinalize(ec, pContext, &fallbackString);
    if (SUCCEEDED(hr))
    {
        _smartPunctuationShadowChar = fallback.back();
        _smartPunctuationShadowValid = true;
    }
    // The key was claimed and can no longer be handed back, so the pending
    // action is consumed either way.
    _ClearSmartPunctuationAction();
    return hr;
}

//+---------------------------------------------------------------------------
//
// ITfCompositionSink::OnCompositionTerminated
//
// Callback for ITfCompositionSink.  The system calls this method whenever
// someone other than this service ends a composition.
//----------------------------------------------------------------------------

STDAPI CMetasequoiaIME::OnCompositionTerminated(TfEditCookie ecWrite, _In_ ITfComposition *pComposition)
{
    if (pComposition == nullptr || !_IsCompositionCurrent(pComposition))
    {
        DebugTsfIssue47(L"host-terminated-stale-composition", FANY_IME_NO_REQUEST_ID, 0, L'\0', 0, 0, -1,
                        _IsComposing(),
                        _pCompositionProcessorEngine ? _pCompositionProcessorEngine->GetVirtualKeyLength() : 0, S_FALSE,
                        _CaptureCompositionEpoch());
        // A delayed termination callback for an older composition must never
        // delete the current candidate presenter or release newer ownership.
        return S_OK;
    }

    DebugTsfIssue47(L"host-terminated-current-composition", FANY_IME_NO_REQUEST_ID, 0, L'\0', 0, 0, -1, TRUE,
                    _pCompositionProcessorEngine ? _pCompositionProcessorEngine->GetVirtualKeyLength() : 0, S_OK,
                    _CaptureCompositionEpoch());

    // The callback already carries a write cookie and the host has already
    // ended this exact composition. Detach ownership before making COM calls,
    // so a re-entrant/stale callback cannot observe it as current or tear down
    // a composition created later.
    ITfComposition *terminatedComposition = pComposition;
    terminatedComposition->AddRef();
    // 宿主自己结束的组合（多半伴随光标被挪走）：不补空格，也不知道光标此刻在哪，后备记录作废。
    _ForgetChineseAsciiSpacingMemory();

    // Hosts can end composition before reporting focus loss. Candidate and explicit
    // text commits relinquish preview ownership before their first reentrant write.
    const bool discardPreview = _inlinePreview != InlinePreview::None;
    if (!discardPreview)
    {
        _CaptureCompositionStats(ecWrite, terminatedComposition);
    }

    _pComposition->Release();
    _pComposition = nullptr;
    _inlinePreview = InlinePreview::None;

    ITfContext *ownerContext = _pContext;
    if (ownerContext)
    {
        ownerContext->AddRef();
        _pContext->Release();
        _pContext = nullptr;
    }

    uint64_t nextEpoch = _compositionEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (nextEpoch == 0)
    {
        _compositionEpoch.fetch_add(1, std::memory_order_acq_rel);
    }

    // Detach and end the old candidate/session before the COM cleanup calls
    // below can re-enter and create a presenter for a newer composition.
    _DeleteCandidateList(FALSE, ownerContext);
    _ClearCreatingWordState();
    if (Global::g_connected)
    {
        // EndCandidateUiSession is intentionally idempotent, but a presenter
        // can exist before its UI session becomes active. Always send one
        // exact routed clear so the Server cannot retain that composition.
        SendHideCandidateWndEventToUIProcess();
    }

    // Edit only the detached composition's range with the host's write cookie.
    if (discardPreview)
    {
        ITfRange *previewRange = nullptr;
        if (SUCCEEDED(terminatedComposition->GetRange(&previewRange)) && previewRange)
        {
            const HRESULT removeHr = SafeRangeSetText(previewRange, ecWrite, 0, L"", 0);
            if (FAILED(removeHr))
                _DebugCompositionRecovery(L"host-terminated-preview", removeHr);
            previewRange->Release();
        }
    }
    if (ownerContext)
    {
        _ClearCompositionDisplayAttributes(ecWrite, ownerContext, terminatedComposition);
    }
    terminatedComposition->Release();

    if (ownerContext)
    {
        ownerContext->Release();
    }

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _IsComposing
//
//----------------------------------------------------------------------------

BOOL CMetasequoiaIME::_IsComposing()
{
    return _pComposition != nullptr;
}

//+---------------------------------------------------------------------------
//
// _SetComposition
//
//----------------------------------------------------------------------------

void CMetasequoiaIME::_SetComposition(_In_ ITfComposition *pComposition)
{
    QueueTsfHostWindowDiagnostic(pComposition ? L"composition-start" : L"composition-clear",
                                 fmt::format(L"epoch={}", _compositionEpoch.load(std::memory_order_acquire)));
    _pComposition = pComposition;
    _compositionStatsCaptured.store(false, std::memory_order_release);
    uint64_t nextEpoch = _compositionEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (nextEpoch == 0)
    {
        _compositionEpoch.fetch_add(1, std::memory_order_acq_rel);
    }
}

//+---------------------------------------------------------------------------
//
// _CaptureCompositionStats
//
// Reads the committed text of a terminating composition and queues one
// statistics event. Called from the two composition exits; the first observer
// wins because _TerminateComposition can re-enter OnCompositionTerminated for
// the same composition. This function only reads the document: it walks a
// private clone of the composition range, swallows no HRESULT and changes no
// teardown ordering. Any failure is silent.
//----------------------------------------------------------------------------

bool CMetasequoiaIME::_CaptureCompositionStats(TfEditCookie ec, _In_ ITfComposition *pComposition,
                                               _Out_opt_ MsimeStats::CharClassCounts *deferredCounts)
{
    if (!Global::hostState.StatisticsEnabled.load(std::memory_order_relaxed))
    {
        // Nothing to capture while the switch is off: no range read, no
        // classification, no pipe. The capture flag stays untouched so a
        // composition that spans a settings change is simply not counted.
        return false;
    }
    if (_compositionStatsCaptured.exchange(true, std::memory_order_acq_rel))
    {
        return false;
    }
    if (pComposition == nullptr)
    {
        return false;
    }

    ITfRange *pCompositionRange = nullptr;
    if (FAILED(pComposition->GetRange(&pCompositionRange)) || pCompositionRange == nullptr)
    {
        return false;
    }
    // The walk below shifts the range start, so it must never touch what the
    // host handed back: a host that returns the live composition range would
    // see its composition collapse to the end, and the display-attribute clear
    // that follows in _TerminateComposition would then leave stale underlines.
    ITfRange *pRange = nullptr;
    const HRESULT cloneResult = pCompositionRange->Clone(&pRange);
    pCompositionRange->Release();
    if (FAILED(cloneResult) || pRange == nullptr)
    {
        return false;
    }

    // Hosts may hand back fewer units than requested, so read in small blocks
    // and walk the range start forward. A high surrogate at the end of a full
    // block is left unconsumed so the next read can still pair it; a trailing
    // isolated one comes back through a short read and counts as other.
    // Statistics never read an unbounded document range.
    constexpr size_t kBlockUnits = 256;
    constexpr size_t kMaxCaptureUnits = 64 * 1024;
    wchar_t buffer[kBlockUnits] = {};
    size_t totalCaptured = 0;
    MsimeStats::CharClassCounts counts;
    while (totalCaptured < kMaxCaptureUnits)
    {
        const size_t request = (std::min)(kBlockUnits, kMaxCaptureUnits - totalCaptured);
        ULONG fetched = 0;
        const HRESULT readResult = SafeRangeGetText(pRange, ec, 0, buffer, static_cast<ULONG>(request), &fetched);
        if (FAILED(readResult) || fetched == 0)
        {
            break;
        }

        size_t consume = fetched;
        if (fetched == request && IsHighSurrogateUnit(buffer[fetched - 1]))
        {
            --consume;
        }
        if (consume == 0)
        {
            break; // only possible at the capture cap; never spin on one unit
        }

        counts.Add(MsimeStats::ClassifyText(buffer, consume));
        totalCaptured += consume;

        LONG shifted = 0;
        if (FAILED(SafeRangeShiftStart(pRange, ec, static_cast<LONG>(consume), &shifted)) ||
            shifted != static_cast<LONG>(consume))
        {
            break;
        }
    }

    pRange->Release();
    if (deferredCounts)
    {
        *deferredCounts = counts;
    }
    else
    {
        MsimeStats::QueueStatisticsEvent(counts);
    }
    return true;
}

//+---------------------------------------------------------------------------
//
// _AddComposingAndChar
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_AddComposingAndChar(TfEditCookie ec, _In_ ITfContext *pContext,
                                              _In_ CStringRange *pstrAddString, InlinePreview preview)
{
    // Set ownership before SetText, which can terminate composition reentrantly.
    _inlinePreview = preview;
    HRESULT hr = S_OK;

    if (_pComposition != nullptr)
    {
        ITfRange *pRangeComposition = nullptr;
        hr = _pComposition->GetRange(&pRangeComposition);
        if (SUCCEEDED(hr) && pRangeComposition != nullptr)
        {
            hr = SafeRangeSetText(pRangeComposition, ec, 0, pstrAddString->Get(), (LONG)pstrAddString->GetLength());
            if (SUCCEEDED(hr))
            {
                _SetCompositionDisplayAttributesForRange(ec, pContext, pRangeComposition, _gaDisplayAttributeInput);

                TF_SELECTION sel;
                pRangeComposition->Collapse(ec, TF_ANCHOR_END);
                sel.range = pRangeComposition;
                sel.style.ase = TF_AE_NONE;
                sel.style.fInterimChar = FALSE;
                pContext->SetSelection(ec, 1, &sel);

                pRangeComposition->Release();
                return hr;
            }
            pRangeComposition->Release();
        }
    }

    ULONG fetched = 0;
    TF_SELECTION tfSelection;

    if (pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &tfSelection, &fetched) != S_OK || fetched == 0)
        return S_FALSE;

    //
    // make range start to selection
    //
    ITfRange *pAheadSelection = nullptr;
    hr = pContext->GetStart(ec, &pAheadSelection);
    if (SUCCEEDED(hr))
    {
        hr = pAheadSelection->ShiftEndToRange(ec, tfSelection.range, TF_ANCHOR_START);
        if (SUCCEEDED(hr))
        {
            ITfRange *pRange = nullptr;
            BOOL exist_composing = _FindComposingRange(ec, pContext, pAheadSelection, &pRange);

            std::wstring strAddString(pstrAddString->Get(), pstrAddString->GetLength());

            _SetInputString(ec, pContext, pRange, pstrAddString, exist_composing);

            if (pRange)
            {
                pRange->Release();
            }
        }
    }

    tfSelection.range->Release();

    if (pAheadSelection)
    {
        pAheadSelection->Release();
    }

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _AddCharAndFinalize
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_AddCharAndFinalize(TfEditCookie ec, _In_ ITfContext *pContext,
                                             _In_ CStringRange *pstrAddString, bool requireSelection)
{
    _inlinePreview = InlinePreview::None;
    HRESULT hr = E_FAIL;

    if (_pComposition != nullptr)
    {
        hr = _SetCompositionTextAndSelection(ec, pContext, pstrAddString);
        if (SUCCEEDED(hr))
        {
            return hr;
        }
    }

    ULONG fetched = 0;
    TF_SELECTION tfSelection;

    if ((hr = pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &tfSelection, &fetched)) != S_OK || fetched != 1)
        return requireSelection && hr == S_OK ? S_FALSE : hr;

    // Direct write with no composition never reaches _TerminateComposition, so
    // the Chinese/ASCII spacing for its two edges is decided here, against the
    // text around the selection it replaces.
    const std::wstring_view original(pstrAddString->Get(), static_cast<size_t>(pstrAddString->GetLength()));
    std::wstring spaced;
    if (_pComposition == nullptr && _IsChineseAsciiSpacingActive())
    {
        const FanyImeChineseAsciiSpacing::Padding padding =
            _DecideChineseAsciiSpacing(ec, pContext, tfSelection.range, original);
        if (padding.before || padding.after)
        {
            spaced.reserve(original.size() + 2);
            if (padding.before)
                spaced.push_back(L' ');
            spaced.append(original);
            if (padding.after)
                spaced.push_back(L' ');
        }
    }
    const std::wstring_view written = spaced.empty() ? original : std::wstring_view(spaced);

    // We use SetText here instead of InsertTextAtSelection because we've already started a composition
    // We don't want to the app to adjust the insertion point inside our composition
    hr = SafeRangeSetText(tfSelection.range, ec, 0, written.data(), static_cast<LONG>(written.size()));
    if (hr == S_OK)
    {
        // Direct write with no composition: this text never passes through
        // _TerminateComposition / OnCompositionTerminated, so it is the third
        // and last commit exit and must be counted here.
        if (_pComposition == nullptr)
        {
            MsimeStats::QueueStatisticsEvent(MsimeStats::ClassifyText(written.data(), written.size()));
            if (_IsChineseAsciiSpacingActive())
                _RememberChineseAsciiSpacingText(written);
            else
                _ForgetChineseAsciiSpacingMemory();
        }

        // Update the selection, we'll make it an insertion point just past
        // the inserted text.
        tfSelection.range->Collapse(ec, TF_ANCHOR_END);
        pContext->SetSelection(ec, 1, &tfSelection);
    }

    tfSelection.range->Release();

    return hr;
}

HRESULT CMetasequoiaIME::_CommitMultilineCandidate(TfEditCookie ec, _In_ ITfContext *pContext, const std::wstring &text)
{
    // 组合里的预编辑不是要上屏的内容：先清空并结束组合，剩下的就是普通的文档写入。
    if (_pComposition != nullptr)
    {
        ITfRange *pRangeComposition = nullptr;
        if (SUCCEEDED(_pComposition->GetRange(&pRangeComposition)) && pRangeComposition != nullptr)
        {
            SafeRangeSetText(pRangeComposition, ec, 0, nullptr, 0);
            pRangeComposition->Release();
        }
    }
    // 和普通上屏一样收尾：清掉按键缓冲、候选 presenter 和造词前缀，再结束组合。只结束组合会把
    // 按键缓冲（如 cu）和候选态留下，下一个键就会拼成 cun、候选窗还锚在旧组合的位置，方向键也会
    // 被当成候选键发给已经清空的 Server。
    _HandleCompleteCommitFirst(ec, pContext);

    // 一次提交整段多行文本时，Chromium 系宿主（QQ、Electron 应用）会重排段落。逐行提交，
    // 每行都是一次普通的单行插入，行间换行用文档约定的 CRLF。
    HRESULT hr = S_OK;
    for (const std::wstring &segment : MultilineCommitSegments(text))
    {
        hr = _WriteTextAtSelection(ec, pContext, segment);
        if (FAILED(hr))
        {
            break;
        }
    }

    if (SUCCEEDED(hr))
    {
        MsimeStats::QueueStatisticsEvent(MsimeStats::ClassifyText(text.c_str(), text.size()));
        // 多行快捷短语按用户写好的原样上屏，不补空格；只记下它的结尾给下一次上屏判断左边。
        _RememberChineseAsciiSpacingText(text);
    }
    else
    {
        _ForgetChineseAsciiSpacingMemory();
    }
    return hr;
}

HRESULT CMetasequoiaIME::_WriteTextAtSelection(TfEditCookie ec, _In_ ITfContext *pContext, const std::wstring &text)
{
    ULONG fetched = 0;
    TF_SELECTION selection;
    if (pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched) != S_OK || fetched != 1)
    {
        // 多行提交拿不到选区就是失败：调用方按 FAILED 判错，绝不能报成 S_FALSE 让它当成功收尾。
        return E_FAIL;
    }

    HRESULT hr = SafeRangeSetText(selection.range, ec, 0, text.c_str(), static_cast<LONG>(text.size()));
    if (SUCCEEDED(hr))
    {
        selection.range->Collapse(ec, TF_ANCHOR_END);
        pContext->SetSelection(ec, 1, &selection);
    }
    selection.range->Release();
    return hr;
}

HRESULT CMetasequoiaIME::_InsertTextToComposition(TfEditCookie ec, _In_ ITfContext *pContext,
                                                  _In_ CStringRange *pstrAddString)
{
    _inlinePreview = InlinePreview::None;
    if (_pComposition == nullptr)
    {
        return E_FAIL;
    }

    ITfRange *pRangeComposition = nullptr;
    HRESULT hr = _pComposition->GetRange(&pRangeComposition);
    if (FAILED(hr) || pRangeComposition == nullptr)
    {
        return FAILED(hr) ? hr : E_FAIL;
    }

    hr = SafeRangeSetText(pRangeComposition, ec, 0, pstrAddString->Get(), (LONG)pstrAddString->GetLength());
    if (SUCCEEDED(hr))
    {
        TF_SELECTION tfSelection;
        pRangeComposition->Collapse(ec, TF_ANCHOR_END);
        tfSelection.range = pRangeComposition;
        tfSelection.style.ase = TF_AE_NONE;
        tfSelection.style.fInterimChar = FALSE;
        pContext->SetSelection(ec, 1, &tfSelection);
    }

    pRangeComposition->Release();
    return hr;
}

//+---------------------------------------------------------------------------
//
// _SetCompositionTextAndSelection
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_SetCompositionTextAndSelection(TfEditCookie ec, _In_ ITfContext *pContext,
                                                         _In_ CStringRange *pstrAddString)
{
    _inlinePreview = InlinePreview::None;
    if (_pComposition == nullptr)
    {
        return E_FAIL;
    }

    ITfRange *pRangeComposition = nullptr;
    HRESULT hr = _pComposition->GetRange(&pRangeComposition);
    if (FAILED(hr) || pRangeComposition == nullptr)
    {
        return FAILED(hr) ? hr : E_FAIL;
    }

    hr = SafeRangeSetText(pRangeComposition, ec, 0, pstrAddString->Get(), (LONG)pstrAddString->GetLength());
    if (SUCCEEDED(hr))
    {
        TF_SELECTION tfSelection;
        pRangeComposition->Collapse(ec, TF_ANCHOR_END);
        tfSelection.range = pRangeComposition;
        tfSelection.style.ase = TF_AE_NONE;
        tfSelection.style.fInterimChar = FALSE;
        pContext->SetSelection(ec, 1, &tfSelection);
    }

    pRangeComposition->Release();
    return hr;
}

std::wstring CMetasequoiaIME::_ApplyCharacterWidthForCommit(const std::wstring &text)
{
    if (!_pCompositionProcessorEngine || !_pThreadMgr ||
        _pCompositionProcessorEngine->GetDoubleSingleByteMode(_pThreadMgr, _tfClientId) == FALSE)
    {
        return text;
    }
    return FanyImeCharacterWidth::ToFullWidth(text);
}

HRESULT CMetasequoiaIME::_ApplyCharacterWidthToComposition(TfEditCookie ec, _In_ ITfContext *pContext)
{
    // A voice preview is not keyboard text: its final commit must stay identical
    // to what the preview showed, so never rewrite the composition for it.
    if (_inlinePreview == InlinePreview::Voice || !_pComposition || !pContext || !_pCompositionProcessorEngine ||
        !_pThreadMgr || _pCompositionProcessorEngine->GetDoubleSingleByteMode(_pThreadMgr, _tfClientId) == FALSE)
    {
        return S_OK;
    }

    ITfRange *pRangeComposition = nullptr;
    if (FAILED(_pComposition->GetRange(&pRangeComposition)) || pRangeComposition == nullptr)
    {
        return S_OK;
    }

    // The raw spelling is capped far below this; if a host-produced range is
    // larger, skip rather than write back a truncated composition.
    constexpr ULONG kMaxCompositionUnits = 4096;
    std::wstring text(kMaxCompositionUnits + 1, L'\0');
    ULONG fetched = 0;
    const HRESULT readResult =
        SafeRangeGetText(pRangeComposition, ec, 0, text.data(), static_cast<ULONG>(text.size()), &fetched);
    if (FAILED(readResult) || fetched == 0 || fetched > kMaxCompositionUnits)
    {
        pRangeComposition->Release();
        return S_OK;
    }
    text.resize(fetched);

    const std::wstring converted = FanyImeCharacterWidth::ToFullWidth(text);
    if (converted == text)
    {
        pRangeComposition->Release();
        return S_OK;
    }

    CStringRange convertedRange;
    convertedRange.Set(converted.c_str(), static_cast<LONG>(converted.size()));
    const HRESULT result = _SetCompositionTextAndSelection(ec, pContext, &convertedRange);
    pRangeComposition->Release();
    return result;
}

//+---------------------------------------------------------------------------
//
// _FindComposingRange
//
//----------------------------------------------------------------------------

BOOL CMetasequoiaIME::_FindComposingRange(TfEditCookie ec, _In_ ITfContext *pContext, _In_ ITfRange *pSelection,
                                          _Outptr_result_maybenull_ ITfRange **ppRange)
{
    if (ppRange == nullptr)
    {
        return FALSE;
    }

    *ppRange = nullptr;

    // find GUID_PROP_COMPOSING
    ITfProperty *pPropComp = nullptr;
    IEnumTfRanges *enumComp = nullptr;

    HRESULT hr = pContext->GetProperty(GUID_PROP_COMPOSING, &pPropComp);
    if (FAILED(hr) || pPropComp == nullptr)
    {
        return FALSE;
    }

    hr = pPropComp->EnumRanges(ec, &enumComp, pSelection);
    if (FAILED(hr) || enumComp == nullptr)
    {
        pPropComp->Release();
        return FALSE;
    }

    BOOL isCompExist = FALSE;
    VARIANT var;
    ULONG fetched = 0;

    while (enumComp->Next(1, ppRange, &fetched) == S_OK && fetched == 1)
    {
        hr = pPropComp->GetValue(ec, *ppRange, &var);
        if (hr == S_OK)
        {
            if (var.vt == VT_I4 && var.lVal != 0)
            {
                isCompExist = TRUE;
                break;
            }
        }
        (*ppRange)->Release();
        *ppRange = nullptr;
    }

    pPropComp->Release();
    enumComp->Release();

    return isCompExist;
}

//+---------------------------------------------------------------------------
//
// _SetInputString
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_SetInputString(TfEditCookie ec, _In_ ITfContext *pContext, _Out_opt_ ITfRange *pRange,
                                         _In_ CStringRange *pstrAddString, BOOL exist_composing)
{
    ITfRange *pRangeInsert = nullptr;
    if (!exist_composing)
    {
        _InsertAtSelection(ec, pContext, pstrAddString, &pRangeInsert);
        if (pRangeInsert == nullptr)
        {
            return S_OK;
        }
        else
        {
            // pRange = pRangeInsert;

            /* To make TsfPad work, we need to get range manually */
            _pComposition->GetRange(&pRange);
        }
    }
    if (pRange != nullptr)
    {
        SafeRangeSetText(pRange, ec, 0, pstrAddString->Get(), (LONG)pstrAddString->GetLength());
    }

    _SetCompositionLanguage(ec, pContext);

    _SetCompositionDisplayAttributes(ec, pContext, _gaDisplayAttributeInput);

    // update the selection, we'll make it an insertion point just past
    // the inserted text.
    ITfRange *pSelection = nullptr;
    TF_SELECTION sel;

    if ((pRange != nullptr) && (pRange->Clone(&pSelection) == S_OK))
    {
        pSelection->Collapse(ec, TF_ANCHOR_END);

        sel.range = pSelection;
        sel.style.ase = TF_AE_NONE;
        sel.style.fInterimChar = FALSE;
        pContext->SetSelection(ec, 1, &sel);
        pSelection->Release();
    }

    if (pRangeInsert)
    {
        pRangeInsert->Release();
    }

    if (!exist_composing && pRange)
    {
        pRange->Release();
    }

    return S_OK;
}

//+---------------------------------------------------------------------------
//
// _InsertAtSelection
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_InsertAtSelection(TfEditCookie ec, _In_ ITfContext *pContext,
                                            _In_ CStringRange *pstrAddString, _Outptr_ ITfRange **ppCompRange)
{
    ITfRange *rangeInsert = nullptr;
    ITfInsertAtSelection *pias = nullptr;
    HRESULT hr = S_OK;

    if (ppCompRange == nullptr)
    {
        hr = E_INVALIDARG;
        goto Exit;
    }

    *ppCompRange = nullptr;

    hr = pContext->QueryInterface(IID_ITfInsertAtSelection, (void **)&pias);
    if (FAILED(hr))
    {
        goto Exit;
    }

    hr = pias->InsertTextAtSelection(ec, TF_IAS_QUERYONLY, pstrAddString->Get(), (LONG)pstrAddString->GetLength(),
                                     &rangeInsert);

    if (FAILED(hr) || rangeInsert == nullptr)
    {
        rangeInsert = nullptr;
        pias->Release();
        goto Exit;
    }

    *ppCompRange = rangeInsert;
    pias->Release();
    hr = S_OK;

Exit:
    return hr;
}

//+---------------------------------------------------------------------------
//
// _RemoveDummyCompositionForComposing
//
//----------------------------------------------------------------------------

HRESULT CMetasequoiaIME::_RemoveDummyCompositionForComposing(TfEditCookie ec, _In_ ITfComposition *pComposition)
{
    HRESULT hr = S_OK;

    ITfRange *pRange = nullptr;

    if (pComposition)
    {
        hr = pComposition->GetRange(&pRange);
        if (SUCCEEDED(hr))
        {
            hr = SafeRangeSetText(pRange, ec, 0, nullptr, 0);
            pRange->Release();
        }
    }

    return hr;
}

//+---------------------------------------------------------------------------
//
// _SetCompositionLanguage
//
//----------------------------------------------------------------------------

BOOL CMetasequoiaIME::_SetCompositionLanguage(TfEditCookie ec, _In_ ITfContext *pContext)
{
    HRESULT hr = S_OK;
    BOOL ret = TRUE;

    CCompositionProcessorEngine *pCompositionProcessorEngine = nullptr;
    pCompositionProcessorEngine = _pCompositionProcessorEngine;

    LANGID langidProfile = 0;
    pCompositionProcessorEngine->GetLanguageProfile(&langidProfile);

    ITfRange *pRangeComposition = nullptr;
    ITfProperty *pLanguageProperty = nullptr;

    // we need a range and the context it lives in
    hr = _pComposition->GetRange(&pRangeComposition);
    if (FAILED(hr))
    {
        ret = FALSE;
        goto Exit;
    }

    // get our the language property
    hr = pContext->GetProperty(GUID_PROP_LANGID, &pLanguageProperty);
    if (FAILED(hr))
    {
        ret = FALSE;
        goto Exit;
    }

    VARIANT var;
    var.vt = VT_I4; // we're going to set DWORD
    var.lVal = langidProfile;

    hr = pLanguageProperty->SetValue(ec, pRangeComposition, &var);
    if (FAILED(hr))
    {
        ret = FALSE;
        goto Exit;
    }

Exit:
    if (pLanguageProperty)
    {
        pLanguageProperty->Release();
    }
    if (pRangeComposition)
    {
        pRangeComposition->Release();
    }
    return ret;
}
