#pragma once

#include <array>
#include <cstdint>
#include <string_view>

// Optional Japanese punctuation helpers. Pressing [ ] { } in full-width
// Japanese punctuation mode can start a one-key candidate composition instead
// of committing the bracket directly. The keys stay the same; only the
// candidate list offered for the opening and closing families differs.
namespace FanyImeJapaneseBrackets
{
inline constexpr std::array<std::string_view, 10> OpeningSquareCandidates = {
    "「", "『", "【", "《", "〈", "〔", "［", "｛", "[", "{",
};
inline constexpr std::array<std::string_view, 10> OpeningCurlyCandidates = {
    "『", "「", "【", "《", "〈", "〔", "｛", "［", "{", "[",
};
inline constexpr std::array<std::string_view, 10> ClosingSquareCandidates = {
    "」", "』", "】", "》", "〉", "〕", "］", "｝", "]", "}",
};
inline constexpr std::array<std::string_view, 10> ClosingCurlyCandidates = {
    "』", "」", "】", "》", "〉", "〕", "｝", "］", "}", "]",
};

inline constexpr bool IsCandidateKey(std::uint32_t ch)
{
    return ch == '[' || ch == ']' || ch == '{' || ch == '}';
}

inline constexpr bool IsOpeningKey(std::uint32_t ch)
{
    return ch == '[' || ch == '{';
}

inline constexpr bool IsClosingKey(std::uint32_t ch)
{
    return ch == ']' || ch == '}';
}

inline const std::array<std::string_view, 10> &CandidatesFor(std::uint32_t ch)
{
    if (ch == '{')
        return OpeningCurlyCandidates;
    if (ch == '}')
        return ClosingCurlyCandidates;
    if (ch == ']')
        return ClosingSquareCandidates;
    return OpeningSquareCandidates;
}

// The caller has already established Japanese mode and a standalone mark.
// ASCII punctuation mode keeps its existing literal/width behavior; only a
// new Server that negotiated the capability may start the candidate page.
inline constexpr bool ShouldStartCandidates(bool configured, bool client_supported, bool ascii_punctuation,
                                            std::uint32_t ch)
{
    return configured && client_supported && !ascii_punctuation && IsCandidateKey(ch);
}
} // namespace FanyImeJapaneseBrackets
