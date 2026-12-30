#pragma once

#include "japanese_preedit_style.h"
#include <cstddef>
#include <cstdint>

// Shared TSF/Server classification of the display-only R prefix. The engine
// receives the body without R. Policy is supplied by the Server after negotiation.
namespace FanyImeTemporaryJapanese
{
using Policy = std::uint8_t;
inline constexpr Policy Allowed = 1;
inline constexpr Policy EnglishCandidates = 2;
// Derived from negotiated capabilities, never sent in the two-bit policy payload.
inline constexpr Policy Reverse = 4;
inline constexpr Policy JisKana = 8;
inline constexpr Policy EditByKana = 64; // bits 4 and 5 encode the inline display style
// Pack negotiated layout and inline display into one worker-frame character.
inline constexpr std::wstring_view PayloadAlphabet = L"0123456789ABCDEFGHIJKLMNabcdefghijklmnopqrstuvwx";
constexpr bool IsValidPayload(wchar_t ch)
{
    return PayloadAlphabet.find(ch) != PayloadAlphabet.npos;
}
constexpr Policy FromPayload(wchar_t ch)
{
    const auto index = PayloadAlphabet.find(ch);
    if (index == PayloadAlphabet.npos)
        return 0;
    const unsigned layout = static_cast<unsigned>(index % 24);
    return Policy((layout & 3) | ((layout & ~3u) << 1) | (index >= 24 ? EditByKana : 0));
}
constexpr wchar_t ToPayload(Policy policy)
{
    const unsigned index = (policy & 3) | ((policy >> 1) & 0x1c);
    return index < 24 ? PayloadAlphabet[index + (policy & EditByKana ? 24 : 0)] : L'0';
}
constexpr Policy InlineStyleBits(japanese::PreeditStyle style)
{
    return static_cast<Policy>(static_cast<unsigned>(style) << 4);
}
constexpr japanese::PreeditStyle InlineStyle(Policy policy)
{
    return static_cast<japanese::PreeditStyle>((policy >> 4) & 3);
}
constexpr Policy ToggleEnglish(Policy policy)
{
    return policy ^ EnglishCandidates;
}
constexpr Policy LeaveEnglish(Policy policy)
{
    return policy & ~EnglishCandidates;
}
template <typename Char> constexpr bool IsMode(bool japanese, Policy policy, const Char *raw, std::size_t length)
{
    const bool prefixed = (policy & Allowed) && !(policy & EnglishCandidates) && length && raw && raw[0] == Char('R');
    return japanese ? !(prefixed && (policy & Reverse)) : prefixed;
}
// The TSF inline preedit renders kana when the JIS layout or the kana style is
// selected. Enter commits that same reading instead of the raw romaji buffer.
template <typename Char>
constexpr bool KanaEnterCommit(bool japanese, Policy policy, const Char *raw, std::size_t length)
{
    return IsMode(japanese, policy, raw, length) &&
           ((policy & JisKana) != 0 || InlineStyle(policy) == japanese::PreeditStyle::Kana);
}
template <typename Char>
constexpr bool RouteRomajiUnitEdit(bool japanese, Policy policy, const Char *raw, std::size_t length, std::size_t caret,
                                   std::uint32_t key, std::uint32_t ch, std::uint32_t mods)
{
    if (!(policy & EditByKana) || (policy & (JisKana | EnglishCandidates)) || (mods & 6u) ||
        length <= (japanese ? 0u : 1u) || !IsMode(japanese, policy, raw, length))
        return false;
    if (key == 0x08 || key == 0x2e || key == 0x25 || key == 0x27)
        return !(mods & 1u);
    // Inside a contraction, insertion must retain both surrounding kana.
    return caret < length && key >= 'A' && key <= 'Z' && ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'));
}

// R is a display-only mode prefix. Caret positions in the romaji body start at 1.
template <typename Char>
constexpr std::size_t MinimumCaret(bool japanese, Policy policy, const Char *raw, std::size_t length)
{
    return IsMode(japanese, policy, raw, length) != japanese ? 1 : 0;
}

// Shared by standalone punctuation and candidate commits.
constexpr wchar_t JapaneseMark(std::uint32_t ch)
{
    switch (ch)
    {
    case L'，':
    case L',':
        return L'、';
    case L'．':
    case L'.':
        return L'。';
    case L'!':
        return L'！';
    case L'?':
        return L'？';
    case L'[':
        return L'「';
    case L']':
        return L'」';
    case L'(':
        return L'（';
    case L')':
        return L'）';
    case L';':
        return L'；';
    case L':':
        return L'：';
    case L'{':
        return L'『';
    case L'}':
        return L'』';
    case L'/':
        return L'・';
    case L'~':
        return L'〜';
    case L'『':
    case L'』':
    case L'・':
    case L'〜':
    case L'（':
    case L'）':
    case L'；':
    case L'：':
    case L'、':
    case L'。':
    case L'！':
    case L'？':
    case L'「':
    case L'」':
        return static_cast<wchar_t>(ch);
    default:
        return 0;
    }
}

template <typename Char> constexpr bool HasRomajiBody(const Char *raw, std::size_t length, std::size_t start = 0)
{
    for (auto i = start; i < length; ++i)
        if (raw[i] != Char('\''))
            return true;
    return false;
}

template <typename Char>
constexpr bool RouteStandaloneMark(bool japanese, Policy policy, const Char *raw, std::size_t length, std::uint32_t key,
                                   std::uint32_t ch, std::uint32_t mods)
{
    return !(policy & EnglishCandidates) && (mods & 6u) == 0 && key != 0x6e && key != 0x6f && JapaneseMark(ch) &&
           IsMode(japanese, policy, raw, length) && !HasRomajiBody(raw, length, japanese ? 0u : 1u);
}

constexpr bool IsSmartPunctuationAsciiKey(std::uint32_t ch)
{
    return ch == ',' || ch == '.' || ch == ':';
}

// Japanese punctuation normally goes through the Server's fixed-mark path.
// When a smart-punctuation direct rule or a pending same-key revert applies,
// TSF handles the key locally instead so it can inspect the document context.
// Only , . : have a direct rule, but every convertible mark can be reverted.
template <typename Char>
constexpr bool ShouldHandleJapaneseSmartPunctuationLocally(bool japanese, bool punctuationOpen, bool composing,
                                                           bool candidatesActive, bool smartEnabled,
                                                           bool directDigitOrLetter, bool revertArmed, Char ch)
{
    return japanese && punctuationOpen && !composing && !candidatesActive &&
           (revertArmed ||
            (smartEnabled && directDigitOrLetter && IsSmartPunctuationAsciiKey(static_cast<std::uint32_t>(ch))));
}

// Whether punctuation TSF resolves itself takes the Japanese marks. Reverse R
// input (Chinese inside Japanese mode) and English candidates do not.
template <typename Char>
constexpr bool ResolvesJapaneseMarks(bool japanese, Policy policy, const Char *raw, std::size_t length)
{
    return japanese && !(policy & EnglishCandidates) && IsMode(japanese, policy, raw, length);
}

// The ASCII form of an enumeration mark committed in Japanese mode is the key
// that typed it: normally the comma, or a slash key configured to produce it.
constexpr wchar_t EnumerationMarkAscii(std::uint32_t key)
{
    return key == '\\' || key == '/' ? static_cast<wchar_t>(key) : L',';
}

constexpr wchar_t CandidatePunctuation(std::uint32_t key, std::uint32_t ch)
{
    if (key == 0x6e || key == 0x6f)
        return key == 0x6e ? L'.' : L'/';
    if (const auto mark = JapaneseMark(ch))
        return mark;
    switch (ch)
    {
    case 0x27:
        return 0;
    case L'-':
        return key == 0xbd ? 0 : L'-';
    default:
        return ((ch >= 0x21 && ch <= 0x2f) || (ch >= 0x3a && ch <= 0x40) || (ch >= 0x5b && ch <= 0x60) ||
                (ch >= 0x7b && ch <= 0x7e))
                   ? static_cast<wchar_t>(ch)
                   : 0;
    }
}

template <typename Char>
constexpr bool RouteCandidateKey(bool negotiated, bool japanese, Policy policy, const Char *raw, std::size_t length,
                                 std::uint32_t key, std::uint32_t character, std::uint32_t modifiers)
{
    return negotiated && !(policy & EnglishCandidates) && length > (japanese ? 0u : 1u) &&
           IsMode(japanese, policy, raw, length) && (modifiers & 6u) == 0 &&
           ((key == 0xBD && character == '-') || CandidatePunctuation(key, character) != 0);
}

constexpr bool IsScriptKey(std::uint32_t key)
{
    return key >= 0x75 && key <= 0x78; // VK_F6 through VK_F9
}

template <typename Char>
constexpr bool RouteScriptKey(bool negotiated, bool japanese, Policy policy, const Char *raw, std::size_t length,
                              std::uint32_t key, std::uint32_t modifiers, bool has_selected_prefix = false)
{
    // A script-converted composition keeps its text as a selected prefix and may
    // have an empty raw buffer; F6-F9 must still reach the Server to reconvert it.
    return IsScriptKey(key) && negotiated && (modifiers & 7u) == 0 &&
           (length > (japanese ? 0u : 1u) || (japanese && has_selected_prefix)) &&
           IsMode(japanese, policy, raw, length);
}

// Configured candidate paging keys take precedence over Japanese punctuation
// commits. Minus keeps its first-page long-vowel exception; brackets page only
// when the bracket paging switch is enabled.
constexpr bool CandidateKeyTurnsPage(bool routed, bool minus_equal_enabled, std::uint32_t key, std::uint32_t character,
                                     int page, bool brackets_enabled = false)
{
    if (!routed)
        return false;
    switch (key)
    {
    case 0xBB:
        return minus_equal_enabled && (character == '=' || character == '+');
    case 0xBD:
        return minus_equal_enabled && character == '-' && page > 0;
    case 0xDB:
    case 0xDD:
        return brackets_enabled;
    default:
        return false;
    }
}

enum class KeyAction
{
    None,
    LongVowel,
    Punctuation
};

// Virtual-key and modifier values are the existing Windows pipe contract values.
// Decide before candidate paging, word-to-character conversion and punctuation commit.
template <typename Char>
constexpr KeyAction ClassifyKey(std::uint32_t key, std::uint32_t character, std::uint32_t modifiers, bool japanese,
                                Policy policy, const Char *raw, std::size_t length, bool composition_active)
{
    if ((modifiers & 6u) != 0 || (key != 0xBD && key != 0xBB) || !IsMode(japanese, policy, raw, length))
        return KeyAction::None;
    if (key == 0xBD && character == '-')
        return KeyAction::LongVowel;
    return length > 0 && composition_active ? KeyAction::Punctuation : KeyAction::None;
}

template <typename Char>
constexpr std::size_t ClampCaret(bool japanese, Policy policy, const Char *raw, std::size_t length, std::size_t caret)
{
    const auto minimum = MinimumCaret(japanese, policy, raw, length);
    return caret < minimum ? minimum : (caret > length ? length : caret);
}

template <typename Char>
constexpr bool CanBackspace(bool japanese, Policy policy, const Char *raw, std::size_t length, std::size_t caret)
{
    const auto minimum = MinimumCaret(japanese, policy, raw, length);
    return caret > 0 && caret <= length && !(caret == minimum && length > minimum);
}

template <typename Char>
constexpr bool CanMoveCaret(bool japanese, Policy policy, const Char *raw, std::size_t length, std::int64_t next)
{
    return next >= static_cast<std::int64_t>(MinimumCaret(japanese, policy, raw, length)) &&
           next <= static_cast<std::int64_t>(length);
}

template <typename Char> constexpr bool IsValidPolicyFrame(const Char *data, std::size_t capacity)
{
    return data != nullptr && capacity >= 2 && IsValidPayload(data[0]) && data[1] == Char(0);
}
} // namespace FanyImeTemporaryJapanese
