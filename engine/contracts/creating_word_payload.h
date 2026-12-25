#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace FanyImeCreatingWord
{
constexpr wchar_t kSeparator = L'\t';
constexpr std::size_t kMaxCaretDigits = 9;

struct Payload
{
    std::wstring remaining_raw;
    std::wstring word;
    std::wstring display_preedit;
    std::optional<std::size_t> caret;
};

inline std::wstring Format(const Payload &payload)
{
    std::wstring wire = payload.remaining_raw;
    wire += kSeparator;
    wire += payload.word;
    wire += kSeparator;
    wire += payload.display_preedit;
    if (payload.caret)
    {
        wire += kSeparator;
        wire += std::to_wstring(*payload.caret);
    }
    return wire;
}

inline bool Parse(std::wstring_view wire, Payload &payload)
{
    payload = {};
    const auto take_field = [&wire](std::wstring &field) {
        const std::size_t separator = wire.find(kSeparator);
        field = wire.substr(0, separator);
        if (separator == std::wstring_view::npos)
            return false;
        wire.remove_prefix(separator + 1);
        return true;
    };
    if (!take_field(payload.remaining_raw))
        return false;
    if (!take_field(payload.word) || !take_field(payload.display_preedit) || wire.empty())
        return true;
    if (wire.size() > kMaxCaretDigits)
        return false;
    std::size_t caret = 0;
    for (const wchar_t ch : wire)
    {
        if (ch < L'0' || ch > L'9')
            return false;
        caret = caret * 10 + static_cast<std::size_t>(ch - L'0');
    }
    payload.caret = caret;
    return true;
}
} // namespace FanyImeCreatingWord
