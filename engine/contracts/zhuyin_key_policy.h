#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// Shared Dachen (大千標準) Zhuyin key layout and three-stage key classification policy.
// Included by engine (ZhuyinScheme), Windows TSF (sync + deferred shadow classifiers),
// and Server (event_listener_keys) so all three layers stay in lockstep with zero drift.
// Keep dependency-free from Windows SDK headers so portable tests can include it directly.
namespace FanyImeZhuyin
{
inline constexpr uint32_t kVkBackspace = 0x08;
inline constexpr uint32_t kVkTab = 0x09;
inline constexpr uint32_t kVkReturn = 0x0D;
inline constexpr uint32_t kVkEscape = 0x1B;
inline constexpr uint32_t kVkSpace = 0x20;
inline constexpr uint32_t kVkPrior = 0x21;
inline constexpr uint32_t kVkNext = 0x22;
inline constexpr uint32_t kVkUp = 0x26;
inline constexpr uint32_t kVkDown = 0x28;
inline constexpr uint32_t kVkNumpad0 = 0x60;
inline constexpr uint32_t kVkNumpad9 = 0x69;
inline constexpr uint32_t kVkMultiply = 0x6A;
inline constexpr uint32_t kVkDivide = 0x6F;

inline constexpr uint32_t kModShift = 0b00000001u;
inline constexpr uint32_t kModControl = 0b00000010u;
inline constexpr uint32_t kModAlt = 0b00000100u;
inline constexpr uint32_t kModMask = kModShift | kModControl | kModAlt;

enum class SlotKind : uint8_t
{
    Initial = 0,
    Medial = 1,
    Rime = 2,
};

struct DachenKey
{
    char key;
    const char *symbol_utf8;
    char32_t codepoint;
    SlotKind kind;
};

// Standard 37-key Dachen (大千) layout matching upstream `work/msime/crates/engine/src/zhuyin/layout.rs`.
// Covers the entire Bopomofo block ㄅ (U+3105) .. ㄩ (U+3129): 21 initials, 3 medials, 13 rimes.
inline constexpr DachenKey kDachenKeys[37] = {
    {'1', "\xE3\x84\x85", U'\u3105', SlotKind::Initial}, // ㄅ
    {'q', "\xE3\x84\x86", U'\u3106', SlotKind::Initial}, // ㄆ
    {'a', "\xE3\x84\x87", U'\u3107', SlotKind::Initial}, // ㄇ
    {'z', "\xE3\x84\x88", U'\u3108', SlotKind::Initial}, // ㄈ
    {'2', "\xE3\x84\x89", U'\u3109', SlotKind::Initial}, // ㄉ
    {'w', "\xE3\x84\x8A", U'\u310A', SlotKind::Initial}, // ㄊ
    {'s', "\xE3\x84\x8B", U'\u310B', SlotKind::Initial}, // ㄋ
    {'x', "\xE3\x84\x8C", U'\u310C', SlotKind::Initial}, // ㄌ
    {'e', "\xE3\x84\x8D", U'\u310D', SlotKind::Initial}, // ㄍ
    {'d', "\xE3\x84\x8E", U'\u310E', SlotKind::Initial}, // ㄎ
    {'c', "\xE3\x84\x8F", U'\u310F', SlotKind::Initial}, // ㄏ
    {'r', "\xE3\x84\x90", U'\u3110', SlotKind::Initial}, // ㄐ
    {'f', "\xE3\x84\x91", U'\u3111', SlotKind::Initial}, // ㄑ
    {'v', "\xE3\x84\x92", U'\u3112', SlotKind::Initial}, // ㄒ
    {'5', "\xE3\x84\x93", U'\u3113', SlotKind::Initial}, // ㄓ
    {'t', "\xE3\x84\x94", U'\u3114', SlotKind::Initial}, // ㄔ
    {'g', "\xE3\x84\x95", U'\u3115', SlotKind::Initial}, // ㄕ
    {'b', "\xE3\x84\x96", U'\u3116', SlotKind::Initial}, // ㄖ
    {'y', "\xE3\x84\x97", U'\u3117', SlotKind::Initial}, // ㄗ
    {'h', "\xE3\x84\x98", U'\u3118', SlotKind::Initial}, // ㄘ
    {'n', "\xE3\x84\x99", U'\u3119', SlotKind::Initial}, // ㄙ
    {'u', "\xE3\x84\xA7", U'\u3127', SlotKind::Medial},  // ㄧ
    {'j', "\xE3\x84\xA8", U'\u3128', SlotKind::Medial},  // ㄨ
    {'m', "\xE3\x84\xA9", U'\u3129', SlotKind::Medial},  // ㄩ
    {'8', "\xE3\x84\x9A", U'\u311A', SlotKind::Rime},    // ㄚ
    {'i', "\xE3\x84\x9B", U'\u311B', SlotKind::Rime},    // ㄛ
    {'k', "\xE3\x84\x9C", U'\u311C', SlotKind::Rime},    // ㄜ
    {',', "\xE3\x84\x9D", U'\u311D', SlotKind::Rime},    // ㄝ
    {'9', "\xE3\x84\x9E", U'\u311E', SlotKind::Rime},    // ㄞ
    {'o', "\xE3\x84\x9F", U'\u311F', SlotKind::Rime},    // ㄟ
    {'l', "\xE3\x84\xA0", U'\u3120', SlotKind::Rime},    // ㄠ
    {'.', "\xE3\x84\xA1", U'\u3121', SlotKind::Rime},    // ㄡ
    {'0', "\xE3\x84\xA2", U'\u3122', SlotKind::Rime},    // ㄢ
    {'p', "\xE3\x84\xA3", U'\u3123', SlotKind::Rime},    // ㄣ
    {';', "\xE3\x84\xA4", U'\u3124', SlotKind::Rime},    // ㄤ
    {'/', "\xE3\x84\xA5", U'\u3125', SlotKind::Rime},    // ㄥ
    {'-', "\xE3\x84\xA6", U'\u3126', SlotKind::Rime},    // ㄦ
};

// Tone keys: Space (tone 1, unmarked), 6 (ˊ), 3 (ˇ), 4 (ˋ), 7 (˙).
inline constexpr char kToneKeys[5] = {' ', '6', '3', '4', '7'};
inline constexpr const char *kToneMarks[5] = {
    "",
    "\xCB\x8A", // ˊ U+02CA
    "\xCB\x87", // ˇ U+02C7
    "\xCB\x8B", // ˋ U+02CB
    "\xCB\x99", // ˙ U+02D9
};

// Three-stage non-letter symbol declarations matching upstream `layout.rs` / `scheme.rs`.
inline constexpr std::string_view kIdleSymbols = "125890,./;-";
inline constexpr std::string_view kDachenSymbols = "1234567890,./;- ";
inline constexpr std::string_view kListOpenSymbols = "0,./;-";

struct ShiftPunctuationMapping
{
    char key;
    const char *mark_utf8;
    wchar_t mark_wide;
};

// Taiwan full-width punctuation mappings (notice `[` `]` -> `「` `」`, `{` `}` -> `『` `』`).
inline constexpr ShiftPunctuationMapping kShiftPunctuation[8] = {
    {'<', "\xEF\xBC\x8C", L'\uFF0C'}, // ，
    {'>', "\xE3\x80\x82", L'\u3002'}, // 。
    {'?', "\xEF\xBC\x9F", L'\uFF1F'}, // ？
    {':', "\xEF\xBC\x9A", L'\uFF1A'}, // ：
    {'[', "\xE3\x80\x8C", L'\u300C'}, // 「
    {']', "\xE3\x80\x8D", L'\u300D'}, // 」
    {'{', "\xE3\x80\x8E", L'\u300E'}, // 『
    {'}', "\xE3\x80\x8F", L'\u300F'}, // 』
};

constexpr const DachenKey *LookupSymbol(char ch) noexcept
{
    for (const auto &entry : kDachenKeys)
    {
        if (entry.key == ch)
            return &entry;
    }
    return nullptr;
}

constexpr const char *LookupToneMark(char ch) noexcept
{
    for (std::size_t i = 0; i < 5; ++i)
    {
        if (kToneKeys[i] == ch)
            return kToneMarks[i];
    }
    return nullptr;
}

constexpr const char *LookupShiftPunctuation(char ch) noexcept
{
    for (const auto &entry : kShiftPunctuation)
    {
        if (entry.key == ch)
            return entry.mark_utf8;
    }
    return nullptr;
}

constexpr wchar_t LookupShiftPunctuationWide(wchar_t ch) noexcept
{
    if (ch > 0x7F)
        return L'\0';
    for (const auto &entry : kShiftPunctuation)
    {
        if (static_cast<wchar_t>(entry.key) == ch)
            return entry.mark_wide;
    }
    return L'\0';
}

constexpr bool ContainsAscii(std::string_view set, uint32_t ch) noexcept
{
    if (ch > 0x7Fu)
        return false;
    const char c = static_cast<char>(ch);
    for (const char item : set)
    {
        if (item == c)
            return true;
    }
    return false;
}

constexpr bool IsIdleSymbol(uint32_t ch) noexcept
{
    return ContainsAscii(kIdleSymbols, ch);
}

constexpr bool IsDachenSymbol(uint32_t ch) noexcept
{
    return ContainsAscii(kDachenSymbols, ch);
}

constexpr bool IsListOpenSymbol(uint32_t ch) noexcept
{
    return ContainsAscii(kListOpenSymbols, ch);
}

constexpr std::string_view SpellingSymbols(bool composing, bool list_open) noexcept
{
    if (!composing)
        return kIdleSymbols;
    return list_open ? kListOpenSymbols : kDachenSymbols;
}

constexpr bool IsNumpadDigit(uint32_t vk) noexcept
{
    return vk >= kVkNumpad0 && vk <= kVkNumpad9;
}

constexpr bool IsNumpadKey(uint32_t vk) noexcept
{
    return vk >= kVkNumpad0 && vk <= kVkDivide;
}

constexpr bool IsMainKeyboardDigit(uint32_t vk) noexcept
{
    return vk >= static_cast<uint32_t>('0') && vk <= static_cast<uint32_t>('9');
}

constexpr bool IsAsciiLower(uint32_t ch) noexcept
{
    return ch >= static_cast<uint32_t>('a') && ch <= static_cast<uint32_t>('z');
}

constexpr bool IsAsciiUpper(uint32_t ch) noexcept
{
    return ch >= static_cast<uint32_t>('A') && ch <= static_cast<uint32_t>('Z');
}

// CapsLock passes ALL idle Dachen keys (letters and IDLE_SYMBOLS 125890,./;-) straight through to the app.
constexpr bool ShouldPassCapsLockKey(bool zhuyin_active, bool caps_lock_on, bool input_in_progress, uint32_t vk,
                                     uint32_t wch) noexcept
{
    if (!zhuyin_active || !caps_lock_on || input_in_progress)
        return false;
    if (IsNumpadKey(vk))
        return false;
    return IsAsciiLower(wch) || IsAsciiUpper(wch) || IsIdleSymbol(wch);
}

enum class KeyAction : uint8_t
{
    PassThrough = 0,
    Input,
    ToneOrSpace,
    SelectByNumber,
    CommitEnter,
    ShiftPunctuation,
    OpenList,
    NavigateList,
    Backspace,
    Escape,
    // Composing, and the key has no Zhuyin meaning (←/→/Home/End/Delete, Shift+letter, numpad, ...).
    // It must not reach the application while a composition is open: TSF claims it and the Server
    // answers with the unchanged composition.
    Hold,
};

struct KeyContext
{
    bool zhuyin_active = false;
    bool composing = false;
    bool list_open = false;
    bool caps_lock_on = false;
    uint32_t modifiers_down = 0;
};

// Private-use marker appended to Zhuyin preedit payloads (after FanyImePreeditCaretMap if present)
// so candidate-list open/closed state travels synchronously on the key reply pipe with zero race.
// Wire tail: L'\uE002' + (L'1' | L'0').
inline constexpr wchar_t kPreeditListStateMarker = L'\uE002';

inline std::wstring EncodePreeditListOpen(std::wstring preedit, bool list_open)
{
    preedit.push_back(kPreeditListStateMarker);
    preedit.push_back(list_open ? L'1' : L'0');
    return preedit;
}

inline std::optional<bool> DecodePreeditListOpen(std::wstring &preedit)
{
    if (preedit.size() >= 2 && preedit[preedit.size() - 2] == kPreeditListStateMarker)
    {
        const wchar_t flag = preedit.back();
        if (flag == L'0' || flag == L'1')
        {
            preedit.resize(preedit.size() - 2);
            return flag == L'1';
        }
    }
    return std::nullopt;
}

// Caret / editing keys that would act on the document next to an open composition.
constexpr bool IsCompositionEditingKey(uint32_t vk) noexcept
{
    return vk == kVkTab || vk == kVkPrior || vk == kVkNext || (vk >= 0x23u && vk <= 0x28u) || // End Home ← ↑ → ↓
           vk == 0x2Du || vk == 0x2Eu;                                                        // Insert Delete
}

// What a composing key without a Zhuyin meaning becomes: printable characters and editing keys are
// held; everything else (function keys, bare modifiers, ...) still belongs to the application.
constexpr KeyAction HoldWhileComposing(uint32_t vk, uint32_t wch) noexcept
{
    return (wch >= 0x20u && wch != 0x7Fu) || IsCompositionEditingKey(vk) ? KeyAction::Hold : KeyAction::PassThrough;
}

constexpr KeyAction ClassifyKey(uint32_t vk, uint32_t wch, const KeyContext &ctx) noexcept
{
    if (!ctx.zhuyin_active)
        return KeyAction::PassThrough;

    const uint32_t mods = ctx.modifiers_down & kModMask;
    if ((mods & (kModControl | kModAlt)) != 0)
        return KeyAction::PassThrough;

    const bool shift_down = (mods & kModShift) != 0;

    // Taiwan Shift punctuation (< > ? : [ ] { }) applies both when idle and while composing.
    if (wch <= 0x7Fu && LookupShiftPunctuation(static_cast<char>(wch)) != nullptr)
        return KeyAction::ShiftPunctuation;

    // Idle state: only lowercase letters and IDLE_SYMBOLS (125890,./;-) start a composition.
    // Tone digits (3 4 6 7), Space, Shift+letters, numpad keys, and CapsLock pass straight through.
    if (!ctx.composing)
    {
        if (ctx.caps_lock_on || shift_down || IsNumpadKey(vk))
            return KeyAction::PassThrough;
        if (IsAsciiLower(wch) || IsIdleSymbol(wch))
            return KeyAction::Input;
        return KeyAction::PassThrough;
    }

    // Composing state
    if (vk == kVkReturn && !shift_down)
        return KeyAction::CommitEnter;
    if (vk == kVkEscape)
        return KeyAction::Escape;
    if (vk == kVkBackspace)
        return KeyAction::Backspace;

    if (ctx.list_open)
    {
        // While candidate list is open: navigation keys page/move highlight; 1-9 (main or numpad)
        // and Space select; 0,./;- and lowercase a-z close the list and continue composing.
        if (vk == kVkTab || (!shift_down && (vk == kVkUp || vk == kVkDown || vk == kVkPrior || vk == kVkNext)))
            return KeyAction::NavigateList;
        if (!shift_down)
        {
            if (vk == kVkSpace || (vk >= static_cast<uint32_t>('1') && vk <= static_cast<uint32_t>('9')) ||
                (vk >= kVkNumpad0 + 1u && vk <= kVkNumpad9))
            {
                return KeyAction::SelectByNumber;
            }
            if (!IsNumpadKey(vk) && (IsAsciiLower(wch) || IsListOpenSymbol(wch)))
                return KeyAction::Input;
        }
        return HoldWhileComposing(vk, wch);
    }

    // Composing with candidate list closed
    if (vk == kVkDown && !shift_down)
        return KeyAction::OpenList;

    if (IsNumpadKey(vk))
        return HoldWhileComposing(vk, wch);

    if (!shift_down)
    {
        if (vk == kVkSpace)
            return KeyAction::ToneOrSpace;
        if (wch <= 0x7Fu && LookupToneMark(static_cast<char>(wch)) != nullptr)
            return KeyAction::ToneOrSpace;
        if (IsAsciiLower(wch) || IsIdleSymbol(wch))
            return KeyAction::Input;
    }

    return HoldWhileComposing(vk, wch);
}
} // namespace FanyImeZhuyin
