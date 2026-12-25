#pragma once

#include "../../../engine/contracts/date_time_input.h"

#include <atomic>
#include <cstddef>

namespace Global
{
// Shift+T 日期时间模式是否开着（DateTimeModeChanged）。默认关：TSF 在收到 Server 的值之前按关处理，开头的 / 和 :
// 与中间留空的段都仍是标点。Server 在这之前按它自己的开关判断，两边的输入串可能在这段时间里分叉。
inline std::atomic_bool DateTimeModeEnabled{false};
} // namespace Global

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
