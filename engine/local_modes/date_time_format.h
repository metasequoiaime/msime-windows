#pragma once

#include "date_time_query.h"

#include <cstddef>
#include <string>
#include <vector>

namespace metasequoia::local_modes
{
inline constexpr std::size_t kMaxDateTimeFormatLength = 64;

enum class DateTimeFormatError
{
    None,
    Empty,
    TooLong,
    UnbalancedQuote,
    NoToken,
};

DateTimeFormatError check_date_time_format(const std::string &pattern);
std::string render_date_time_format(const std::string &pattern, const LocalDateTime &now);
std::vector<std::string> date_time_format_presets(const std::string &category);

std::string chinese_digits(unsigned value);
std::string chinese_number(unsigned value);
} // namespace metasequoia::local_modes
