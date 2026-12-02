#pragma once
#include "ipc_protocol_limits.h"
#include <cstddef>
#include <string>
#include <string_view>

namespace QuickPhraseText
{
inline constexpr std::size_t MaxBytes = 65536;

// Number of complete UTF-8 bytes fitting a Windows UTF-16 budget (input is valid UTF-8).
inline std::size_t PrefixBytes(std::string_view text, std::size_t units)
{
    std::size_t i = 0;
    while (i < text.size() && units)
    {
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t width = lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
        const std::size_t cost = width == 4 ? 2 : 1;
        if (cost > units || width > text.size() - i)
            break;
        units -= cost;
        i += width;
    }
    return i;
}

inline bool NeedsLongCommit(std::string_view text)
{
    constexpr auto units = FanyImePipeLimits::CandidateTextMaxLength;
    return text.size() > units && PrefixBytes(text, units) < text.size();
}

// The dictionary and the limit both use UTF-8, with a single LF per line break.
inline std::string Normalize(std::string_view text)
{
    std::string result;
    result.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] == '\r')
        {
            result += '\n';
            if (i + 1 < text.size() && text[i + 1] == '\n')
                ++i;
        }
        else
            result += text[i];
    }
    return result;
}
} // namespace QuickPhraseText
