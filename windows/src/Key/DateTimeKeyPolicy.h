#pragma once

#include "../../../engine/contracts/date_time_input.h"

#include <atomic>
#include <cstddef>

inline void StoreDateTimeMode(std::atomic_bool &modeSwitch, wchar_t payload)
{
    modeSwitch.store(payload == L'1', std::memory_order_relaxed);
}

inline bool IsDateTimeKey(unsigned keyCode, wchar_t wch, const wchar_t *buffer, std::size_t length, std::size_t caret,
                          bool dateTimeMode)
{
    constexpr unsigned kNumpad0 = 0x60;
    constexpr unsigned kNumpad9 = 0x69;
    constexpr unsigned kOemSemicolonColon = 0xBA;
    constexpr unsigned kOemSlashQuestion = 0xBF;
    const bool digit_key = (keyCode >= L'0' && keyCode <= L'9') || (keyCode >= kNumpad0 && keyCode <= kNumpad9);
    const bool digit = digit_key && wch >= L'0' && wch <= L'9';
    const bool slash = keyCode == kOemSlashQuestion && wch == L'/';
    const bool colon = keyCode == kOemSemicolonColon && wch == L':';
    return (digit || slash || colon) && buffer != nullptr &&
           FanyImeDateTimeInput::AcceptsAt(buffer, length, caret < length ? caret : length, wch, dateTimeMode);
}
