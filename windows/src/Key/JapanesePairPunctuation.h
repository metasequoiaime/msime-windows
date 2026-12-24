#pragma once

#include <cstdint>

// Pure paired-punctuation glyph tables shared by the TSF auto-completion path
// and the Windows policy tests. No TSF, Windows, or engine dependency belongs
// here: every caller already owns the caret and stack state.
namespace FanyPairedPunctuation
{
inline constexpr wchar_t ClosingFor(wchar_t opening)
{
    switch (opening)
    {
    case L'“':
        return L'”';
    case L'‘':
        return L'’';
    case L'「':
        return L'」';
    case L'『':
        return L'』';
    case L'【':
        return L'】';
    case L'《':
        return L'》';
    case L'〈':
        return L'〉';
    case L'〔':
        return L'〕';
    case L'［':
        return L'］';
    case L'｛':
        return L'｝';
    case L'{':
        return L'}';
    case L'（':
        return L'）';
    default:
        return 0;
    }
}

inline constexpr bool IsClosing(wchar_t ch)
{
    switch (ch)
    {
    case L'”':
    case L'’':
    case L'」':
    case L'』':
    case L'】':
    case L'》':
    case L'〉':
    case L'〕':
    case L'］':
    case L'｝':
    case L'}':
    case L'）':
        return true;
    default:
        return false;
    }
}

// Candidate navigation keys move the highlight or composition caret, not the
// document caret. Keeping the pair stack here lets a right bracket selected
// after paging still step over its auto-inserted closing half.
inline constexpr bool KeepsPairStackInCandidateSession(std::uint32_t key, bool candidateSession)
{
    if (!candidateSession)
        return false;
    switch (key)
    {
    case 0x09: // VK_TAB
    case 0x21: // VK_PRIOR
    case 0x22: // VK_NEXT
    case 0x23: // VK_END
    case 0x24: // VK_HOME
    case 0x25: // VK_LEFT
    case 0x26: // VK_UP
    case 0x27: // VK_RIGHT
    case 0x28: // VK_DOWN
        return true;
    default:
        return false;
    }
}
} // namespace FanyPairedPunctuation
