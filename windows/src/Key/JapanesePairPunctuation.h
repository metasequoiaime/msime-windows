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

// Keys that delete text, break the line or cancel. One the IME claimed edits the
// spelling, never the document, so correcting a typo inside a pair keeps it
// tracked. Being in a composition is not enough: behind the deferred queue the
// real composition can lag a key that is on its way to the document.
inline constexpr bool KeepsPairStackWhenEaten(std::uint32_t key, bool eaten)
{
    switch (key)
    {
    case 0x08: // VK_BACK
    case 0x0D: // VK_RETURN
    case 0x1B: // VK_ESCAPE
    case 0x2E: // VK_DELETE
        return eaten;
    default:
        return false;
    }
}

// Bare Tab only; `modifiers` is Shift 1, Ctrl 2, Alt 4.
inline constexpr bool IsJumpOutKey(std::uint32_t key, std::uint32_t modifiers)
{
    return key == 0x09 && (modifiers & 0b111u) == 0;
}

// Tab indents and moves between fields, so unlike the closing key an unreadable
// document is not taken on trust. `trustTracked` is the exception for terminals,
// which can never confirm and where BreaksPairInTerminal keeps the record honest.
inline constexpr bool CanJumpOut(wchar_t trackedClosing, wchar_t following, bool trustTracked)
{
    return trackedClosing != 0 && (following == trackedClosing || (following == 0 && trustTracked));
}

// Keys a shell binds to line editing (Ctrl+C, Ctrl+U, Alt+B, F8) or the terminal
// to switching tabs. They can empty the line or move the caret with nothing to
// read back, so the pair is forgotten. `modifiers` is Shift 1, Ctrl 2, Alt 4.
inline constexpr bool BreaksPairInTerminal(std::uint32_t key, std::uint32_t modifiers, bool eaten)
{
    const bool functionKey = key >= 0x70 && key <= 0x87; // VK_F1..VK_F24
    return !eaten && ((modifiers & 0b110u) != 0 || functionKey);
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
