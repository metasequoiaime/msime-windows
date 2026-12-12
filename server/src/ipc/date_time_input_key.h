#pragma once

#include <cstddef>
#include <string>

// Shift+T 指定日期时间里的数字、/ 和 :：插入 wch 后这一串能否当编码键收。开关从配置读，调用方不另传。
bool IsDateTimeInputCharAt(const std::string &raw_input, std::size_t caret, wchar_t wch);
