#include "ipc/date_time_input_key.h"

#include "config/ime_config.h"
#include "engine/contracts/date_time_input.h"

// 开关与 DateTimeModeChanged 发给 TSF 的是同一个值（IsDateTimeModeActive），两边不能读到不同的开关。只收 ASCII：
// static_cast<char> 会截断，宽字符不能被截成 / 或 :。
bool IsDateTimeInputCharAt(const std::string &raw_input, std::size_t caret, wchar_t wch)
{
    if (wch > 0x7f)
    {
        return false;
    }
    return FanyImeDateTimeInput::AcceptsAt(raw_input.data(), raw_input.size(), caret, static_cast<char>(wch),
                                           IsDateTimeModeActive());
}
