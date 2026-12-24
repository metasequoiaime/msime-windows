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

enum class BracketTextAction
{
    Write,
    OpenPair,
    StepOver,
};

// What one character of a bracket commit does to the document when more text
// follows it in the same commit. `trackedClosing` is the closing half on top of
// the pair stack (0 if none) and `following` the character read back from the
// right of the caret (0 if unreadable). Stepping over needs both to agree: the
// caret is moved inside the edit session, so a host that exposes no text cannot
// confirm the move and gets the plain character instead.
inline constexpr BracketTextAction DecideBracketTextAction(wchar_t ch, wchar_t trackedClosing, wchar_t following)
{
    if (ClosingFor(ch) != 0)
        return BracketTextAction::OpenPair;
    if (IsClosing(ch) && trackedClosing == ch && following == ch)
        return BracketTextAction::StepOver;
    return BracketTextAction::Write;
}

// An unreadable document normally leaves the pair stack as the only evidence,
// and it is trusted. A pair completed inside an edit session is the exception:
// the host may have dropped the closing half, and trusting the stack would then
// swallow the closing key.
inline constexpr bool CanStepOver(wchar_t closing, wchar_t following, bool requiresReadback)
{
    return following == closing || (following == 0 && !requiresReadback);
}
} // namespace FanyPairedPunctuation
