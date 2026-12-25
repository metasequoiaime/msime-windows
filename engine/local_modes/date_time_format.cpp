#include "date_time_format.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <string_view>

namespace metasequoia::local_modes
{
namespace
{
using Renderer = std::string (*)(const LocalDateTime &);

struct Token
{
    std::string_view text;
    Renderer render;
};

std::string padded(unsigned value, int width)
{
    char buffer[16] = {};
    std::snprintf(buffer, sizeof(buffer), "%0*u", width, value);
    return buffer;
}

std::string localized(unsigned value)
{
    return value == 0 ? "〇" : chinese_number(value);
}

unsigned hour12(const LocalDateTime &now)
{
    return now.hour % 12 == 0 ? 12 : now.hour % 12;
}

constexpr std::array<Token, 23> kTokens = {{
    {"YYYy", [](const LocalDateTime &now) { return chinese_digits(now.year); }},
    {"YYYY", [](const LocalDateTime &now) { return padded(now.year, 4); }},
    {"YY", [](const LocalDateTime &now) { return padded(now.year % 100, 2); }},
    {"MM", [](const LocalDateTime &now) { return padded(now.month, 2); }},
    {"Mm", [](const LocalDateTime &now) { return localized(now.month); }},
    {"DD", [](const LocalDateTime &now) { return padded(now.day, 2); }},
    {"Dd", [](const LocalDateTime &now) { return localized(now.day); }},
    {"Dw",
     [](const LocalDateTime &now) {
         constexpr const char *kDays[] = {"日", "一", "二", "三", "四", "五", "六"};
         return std::string(kDays[std::min(now.weekday, 6U)]);
     }},
    {"HH", [](const LocalDateTime &now) { return padded(now.hour, 2); }},
    {"Hh", [](const LocalDateTime &now) { return localized(now.hour); }},
    {"hH", [](const LocalDateTime &now) { return localized(hour12(now)); }},
    {"hh", [](const LocalDateTime &now) { return padded(hour12(now), 2); }},
    {"mm", [](const LocalDateTime &now) { return padded(now.minute, 2); }},
    {"mM", [](const LocalDateTime &now) { return localized(now.minute); }},
    {"ss", [](const LocalDateTime &now) { return padded(now.second, 2); }},
    {"sS", [](const LocalDateTime &now) { return localized(now.second); }},
    {"Ap", [](const LocalDateTime &now) { return std::string(now.hour < 12 ? "上午" : "下午"); }},
    {"M", [](const LocalDateTime &now) { return std::to_string(now.month); }},
    {"D", [](const LocalDateTime &now) { return std::to_string(now.day); }},
    {"H", [](const LocalDateTime &now) { return std::to_string(now.hour); }},
    {"h", [](const LocalDateTime &now) { return std::to_string(hour12(now)); }},
    {"m", [](const LocalDateTime &now) { return std::to_string(now.minute); }},
    {"s", [](const LocalDateTime &now) { return std::to_string(now.second); }},
}};

struct Parsed
{
    DateTimeFormatError error = DateTimeFormatError::None;
    std::string text;
};

std::size_t character_count(const std::string &text)
{
    return static_cast<std::size_t>(std::count_if(
        text.begin(), text.end(), [](char byte) { return (static_cast<unsigned char>(byte) & 0xC0) != 0x80; }));
}

Parsed parse(const std::string &pattern, const LocalDateTime &now)
{
    if (pattern.empty())
        return {DateTimeFormatError::Empty, {}};
    if (character_count(pattern) > kMaxDateTimeFormatLength)
        return {DateTimeFormatError::TooLong, {}};

    std::string text;
    bool quoted = false;
    bool has_token = false;
    for (std::size_t index = 0; index < pattern.size();)
    {
        if (pattern[index] == '\'')
        {
            const bool literal_quote = index + 1 < pattern.size() && pattern[index + 1] == '\'';
            if (literal_quote)
                text += '\'';
            else
                quoted = !quoted;
            index += literal_quote ? 2 : 1;
            continue;
        }
        const std::string_view rest = std::string_view(pattern).substr(index);
        const auto token =
            quoted ? kTokens.end() : std::find_if(kTokens.begin(), kTokens.end(), [&](const Token &item) {
                return rest.substr(0, item.text.size()) == item.text;
            });
        if (token == kTokens.end())
        {
            text += pattern[index++];
            continue;
        }
        text += token->render(now);
        index += token->text.size();
        has_token = true;
    }
    if (quoted)
        return {DateTimeFormatError::UnbalancedQuote, {}};
    if (!has_token)
        return {DateTimeFormatError::NoToken, {}};
    return {DateTimeFormatError::None, std::move(text)};
}
} // namespace

std::string chinese_digits(unsigned value)
{
    static constexpr const char *kDigits[] = {"〇", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
    std::string result;
    for (const char digit : std::to_string(value))
    {
        result += kDigits[digit - '0'];
    }
    return result;
}

std::string chinese_number(unsigned value)
{
    static constexpr const char *kDigits[] = {"", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
    if (value < 10)
    {
        return kDigits[value];
    }
    if (value == 10)
    {
        return "十";
    }
    if (value < 20)
    {
        return std::string("十") + kDigits[value - 10];
    }
    if (value % 10 == 0)
    {
        return std::string(kDigits[value / 10]) + "十";
    }
    return std::string(kDigits[value / 10]) + "十" + kDigits[value % 10];
}

DateTimeFormatError check_date_time_format(const std::string &pattern)
{
    return parse(pattern, {}).error;
}

std::string render_date_time_format(const std::string &pattern, const LocalDateTime &now)
{
    return parse(pattern, now).text;
}

std::vector<std::string> date_time_format_presets(const std::string &category)
{
    if (category == "date")
        return {"YYYY年M月D日", "YYYY-MM-DD",       "YYYY/MM/DD",   "YYYY.MM.DD",     "YYYYMMDD",
                "YY年M月D日",   "M月D日",           "MM-DD",        "MMDD",           "YYYY年M月D日 星期Dw",
                "M月D日 周Dw",  "YYYY-MM-DD HH:mm", "M月D日 HH:mm", "YYYy年Mm月Dd日", "YYYY/M/D"};
    if (category == "time")
        return {"HH:mm",
                "HH:mm:ss",
                "HHmm",
                "HHmmss",
                "Aph:mm",
                "Aph点mm分",
                "YYYY-MM-DD HH:mm:ss",
                "YYYY年M月D日 HH:mm",
                "M月D日 Aph:mm"};
    return {};
}
} // namespace metasequoia::local_modes
