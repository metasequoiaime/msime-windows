#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace FanyImeMultilingualInput
{
enum class Mode
{
    Chinese = 0,
    Japanese = 1,
    English = 2
};

// The configured destination policy for the language-switch hotkeys.
// Follow switches between the configured default language and English;
// ChineseJapanese switches directly between Chinese and Japanese.
enum class Target : std::uint8_t
{
    Follow = 0,
    ChineseJapanese = 1
};

inline constexpr const char *TargetConfigName(Target target)
{
    switch (target)
    {
    case Target::Follow:
        return "follow";
    case Target::ChineseJapanese:
        return "chinese_japanese";
    }
    return "follow";
}

inline constexpr Target TargetFromConfigName(std::string_view name)
{
    if (name == "chinese_japanese")
        return Target::ChineseJapanese;
    return Target::Follow;
}

// Wire payload of LanguageSwitchTargetChanged: one wide character '0'..'1'
// matching Target's numeric order.
inline constexpr wchar_t EncodeTargetPayload(Target target)
{
    return static_cast<wchar_t>(L'0' + static_cast<int>(target));
}

inline constexpr bool DecodeTargetPayload(wchar_t payload, Target &target)
{
    if (payload < L'0' || payload > L'1')
    {
        return false;
    }
    target = static_cast<Target>(static_cast<int>(payload - L'0'));
    return true;
}

// Destination for a language-switch hotkey under the configured target.
// ChineseJapanese enters Chinese when the current mode is outside the pair and
// alternates strictly between the two languages. Follow returns to the
// configured default language while closed and goes to English while open.
constexpr Mode DestinationForTarget(bool ime_enabled, bool japanese, Target target, bool configured_japanese)
{
    if (target == Target::ChineseJapanese)
    {
        return (ime_enabled && !japanese) ? Mode::Japanese : Mode::Chinese;
    }
    return ime_enabled ? Mode::English : configured_japanese ? Mode::Japanese : Mode::Chinese;
}

// OR'd into modifiers_down of the Main-pipe KeyEvent that requests an explicit
// language-switch destination.
// Only a client that negotiated FanyImeProtocol::LanguageSwitchRequest sets them, and
// only on the VK_SHIFT it normalizes from an already matched language hotkey.
// The binary language toggle still sends a plain VK_SHIFT, so the Server never
// infers a destination request from the key alone. The two state bits carry the
// client's own OPENCLOSE and native language: with ime_mode_scope=app every
// host has its own state, and the Server must switch from the requester's
// state, not its global one.
// The Server strips these bits before any key-modifier policy runs.
constexpr std::uint32_t LanguageSwitchRequestFlag = 0x10000000u;
constexpr std::uint32_t LanguageSwitchFromImeOpenFlag = 0x08000000u;
constexpr std::uint32_t LanguageSwitchFromJapaneseFlag = 0x04000000u;
constexpr std::uint32_t LanguageSwitchRequestMask =
    LanguageSwitchRequestFlag | LanguageSwitchFromImeOpenFlag | LanguageSwitchFromJapaneseFlag;

constexpr std::uint32_t EncodeLanguageSwitchRequest(bool ime_enabled, bool japanese)
{
    return LanguageSwitchRequestFlag | (ime_enabled ? LanguageSwitchFromImeOpenFlag : 0u) |
           (japanese ? LanguageSwitchFromJapaneseFlag : 0u);
}

constexpr bool IsLanguageSwitchRequest(std::uint32_t key, std::uint32_t modifiers)
{
    return key == 0x10u && (modifiers & LanguageSwitchRequestFlag) != 0 && (modifiers & 7u) == 0;
}

constexpr bool LanguageSwitchRequestImeEnabled(std::uint32_t modifiers)
{
    return (modifiers & LanguageSwitchFromImeOpenFlag) != 0;
}

constexpr bool LanguageSwitchRequestJapanese(std::uint32_t modifiers)
{
    return (modifiers & LanguageSwitchFromJapaneseFlag) != 0;
}

inline std::wstring BuildPayload(Mode mode, std::wstring_view text)
{
    std::wstring payload(1, static_cast<wchar_t>(L'0' + static_cast<int>(mode)));
    payload.push_back(L'\t');
    payload.append(text);
    return payload;
}

inline bool ParsePayload(std::wstring_view payload, Mode &mode, std::wstring &text)
{
    if (payload.size() < 2 || payload[0] < L'0' || payload[0] > L'2' || payload[1] != L'\t' ||
        payload.find(L'\0') != std::wstring_view::npos)
    {
        return false;
    }
    mode = static_cast<Mode>(payload[0] - L'0');
    text.assign(payload.substr(2));
    return true;
}
} // namespace FanyImeMultilingualInput
