#pragma once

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
} // namespace FanyPairedPunctuation
