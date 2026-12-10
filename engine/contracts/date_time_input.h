#pragma once

#include <cstddef>

// Shift+T 日期时间模式的输入形状。T 后面跟小写字母是唤醒词（rq / sj / xq，取此刻的日期时间），跟数字、/ 或 :
// 是指定的日期时间：
//
//   YYYYMMDD                 日期                          20241225
//   YYYYMMDDhh[:mm[:ss]]     日期加时间，只写 hh 时分钟取 00  2024122514:30
//   YYYY/M[M]/D[D]           日期                          2024/12/25
//   YYYY/M[M]                年月                          2024/12
//   M[M]/D[D]                今年的某月某日                 12/25
//   h[h]:mm[:ss]             时间                          9:05、14:30:00
//
// 被分隔符（/ 或 :）隔开的段可以留空，最后一段除外：留空的年、月取今天的值，留空的时、分、秒取 0。
// 例如 //25 是今年本月 25 日，/12 是今年 12 月，:30 是 00:30，2024122514::05 是 14:00:05。最后一段留空只是
// 还能接着打，还没写完，不出候选。YYYYMMDDhh 的 hh 在数字块里，不是分隔符隔开的段，不能留空。
//
// 数字、/ 和 : 只在还能接成上面某一种形状时才是编码键：接不上的数字仍是选词键，接不上的 / 和 : 仍按标点
// 处理，Shift+数字始终选词。TSF 在同步吃键阶段按这里判断，Server 按同一条规则改输入串，引擎按它解析，三处
// 必须一致，否则两边的输入串会分叉。开头的 / 和 :，以及留空的中间段，还要看 T 模式开没开：关着时都不收，和
// 没有省略写法时一样。TSF 看不到配置，由 Server 用 DateTimeModeChanged 告诉它，见 AcceptsAt。
//
// 这里只看形状：月份、日期、时分秒的取值由引擎检查，取值不对时不出候选。
namespace FanyImeDateTimeInput
{
inline constexpr char kModePrefix = 'T';
// 最长的形状是 YYYYMMDDhh:mm:ss。
inline constexpr std::size_t kMaxBodyLength = 16;
inline constexpr std::size_t kMaxGroups = 3;

enum class Shape
{
    None,
    Date,         // YYYYMMDD
    DateTime,     // YYYYMMDDhh[:mm[:ss]]
    YearMonthDay, // YYYY/M/D
    YearMonth,    // YYYY/M
    MonthDay,     // M/D
    Time,         // h:mm[:ss]
};

// 被分隔符切开的一段数字：在 T 后面那一串里的起点和长度。
struct Group
{
    std::size_t start = 0;
    std::size_t length = 0;
};

struct Match
{
    Shape shape = Shape::None;
    std::size_t group_count = 0;
    Group groups[kMaxGroups] = {};
};

namespace detail
{
template <typename Char> constexpr bool IsDigit(Char ch)
{
    return ch >= Char('0') && ch <= Char('9');
}

struct Pattern
{
    char separator;                     // 段与段之间的分隔符，只有一段时用不上
    std::size_t max_groups;             // 最多几段
    std::size_t min_complete_groups;    // 至少几段才算写完
    std::size_t min_length[kMaxGroups]; // 每段至少几位
    std::size_t max_length[kMaxGroups]; // 每段至多几位
    bool may_be_empty[kMaxGroups]; // 段能否留空。只对非最后一段有效：最后一段留空是还没写完
    Shape shape_by_groups[kMaxGroups]; // 写完时按段数给出的形状
};

// 顺序就是写完时的认定顺序：20241225 同时是 YYYYMMDD 写完和 YYYYMMDDhh 没写完，按前者算。
// 年、月留空只见于 YYYY/M/D 与 YYYY/M 两种：/12 必须读成「省了年」的年月，所以两段时第一段也能留空。
// 日期加时间的 hh 不在 may_be_empty 里，YYYYMMDDhh 整块必须有 10 位。
inline constexpr Pattern kPatterns[] = {
    {'\0', 1, 1, {8, 0, 0}, {8, 0, 0}, {false, false, false}, {Shape::Date, Shape::None, Shape::None}},
    {':', 3, 1, {10, 2, 2}, {10, 2, 2}, {false, true, false}, {Shape::DateTime, Shape::DateTime, Shape::DateTime}},
    {'/', 3, 2, {4, 1, 1}, {4, 2, 2}, {true, true, false}, {Shape::None, Shape::YearMonth, Shape::YearMonthDay}},
    {'/', 2, 2, {1, 1, 0}, {2, 2, 0}, {false, false, false}, {Shape::None, Shape::MonthDay, Shape::None}},
    {':', 3, 2, {1, 2, 2}, {2, 2, 2}, {true, true, false}, {Shape::None, Shape::Time, Shape::Time}},
};

// 把 T 后面那一串切成数字段。只能含数字、/ 和 :，最多三段；有多个分隔符时必须是同一种。
template <typename Char>
constexpr bool Split(const Char *body, std::size_t size, Group (&groups)[kMaxGroups], std::size_t &count,
                     char &separator)
{
    count = 1;
    separator = '\0';
    groups[0] = {0, 0};
    for (std::size_t index = 0; index < size; ++index)
    {
        const Char ch = body[index];
        if (IsDigit(ch))
        {
            ++groups[count - 1].length;
            continue;
        }
        if (ch != Char('/') && ch != Char(':'))
        {
            return false;
        }
        const char current = ch == Char('/') ? '/' : ':';
        if ((separator != '\0' && current != separator) || count == kMaxGroups)
        {
            return false;
        }
        separator = current;
        groups[count] = {index + 1, 0};
        ++count;
    }
    return true;
}

// complete 为 false 时只要求还能接成这个形状：最后一段可以没写完，紧跟在分隔符后面时甚至可以是空的。
// allow_empty 为 false 时非最后一段留空不放过，和没有省略写法时一样（T 模式关着）。允许时非最后一段留空直接放过，
// 取值时由 parse_specific 补上默认值；只有这种空段才会让长度低于 min_length。
constexpr bool Fits(const Pattern &pattern, const Group (&groups)[kMaxGroups], std::size_t count, char separator,
                    bool complete, bool allow_empty)
{
    if (count > pattern.max_groups || (count > 1 && separator != pattern.separator) ||
        (complete && count < pattern.min_complete_groups))
    {
        return false;
    }
    for (std::size_t index = 0; index < count; ++index)
    {
        const std::size_t length = groups[index].length;
        const bool last = index + 1 == count;
        if (length == 0 && allow_empty && pattern.may_be_empty[index] && !last)
        {
            continue;
        }
        if (length > pattern.max_length[index] || (length < pattern.min_length[index] && (complete || !last)))
        {
            return false;
        }
    }
    return true;
}
} // namespace detail

// T 后面那一串是否按指定日期时间处理：数字开头，或者 / 、: 开头（省略写法，如 /12/25、:30）。唤醒词只有小写
// 字母，不会以它们开头，两边不会混淆。
template <typename Char> constexpr bool IsSpecificBody(const Char *body, std::size_t size)
{
    return body != nullptr && size > 0 && (detail::IsDigit(body[0]) || body[0] == Char('/') || body[0] == Char(':'));
}

// T 后面那一串写完了时是哪种形状，各段在哪里；没写完或不是这些形状时 shape 为 None。
template <typename Char> constexpr Match MatchComplete(const Char *body, std::size_t size)
{
    Match match;
    char separator = '\0';
    if (body == nullptr || size == 0 || size > kMaxBodyLength ||
        !detail::Split(body, size, match.groups, match.group_count, separator))
    {
        return Match{};
    }
    for (const detail::Pattern &pattern : detail::kPatterns)
    {
        if (detail::Fits(pattern, match.groups, match.group_count, separator, true, true))
        {
            match.shape = pattern.shape_by_groups[match.group_count - 1];
            return match;
        }
    }
    return Match{};
}

// T 后面那一串是否还能接成某一种形状（空串也算：刚进 T 模式）。这是输入过程中的判断，最后一段可以没写完。
// allow_empty 为 false 时中间段不许留空，见 detail::Fits。
template <typename Char> constexpr bool IsViablePrefix(const Char *body, std::size_t size, bool allow_empty)
{
    if (size == 0)
    {
        return true;
    }
    Group groups[kMaxGroups] = {};
    std::size_t count = 0;
    char separator = '\0';
    if (body == nullptr || size > kMaxBodyLength || !detail::Split(body, size, groups, count, separator))
    {
        return false;
    }
    for (const detail::Pattern &pattern : detail::kPatterns)
    {
        if (detail::Fits(pattern, groups, count, separator, false, allow_empty))
        {
            return true;
        }
    }
    return false;
}

// 整个输入串 text（开头是 T）里，光标停在 text[caret] 时能否插入 ch（数字、/ 或 :）。插入后 T 后面那一串
// 还得能接成某一种形状，所以 Trq 后面不收数字，2024/12/25 后面也不再收。
// date_time_mode 是 T 模式开没开。关着时，开头的 / 和 : 仍是标点，中间留空的段也不收，和没有这个模式时一样：否则
// T 后面一按斜杠就被吞掉，T14: 再按冒号就变成编码键。数字与非空的段不受这个参数影响。
template <typename Char>
constexpr bool AcceptsAt(const Char *text, std::size_t size, std::size_t caret, Char ch, bool date_time_mode)
{
    if (text == nullptr || size == 0 || text[0] != Char(kModePrefix) || caret < 1 || caret > size ||
        size > kMaxBodyLength || (!detail::IsDigit(ch) && ch != Char('/') && ch != Char(':')))
    {
        return false;
    }
    Char body[kMaxBodyLength] = {};
    std::size_t length = 0;
    for (std::size_t index = 1; index <= size; ++index)
    {
        if (index == caret)
        {
            body[length++] = ch;
        }
        if (index < size)
        {
            body[length++] = text[index];
        }
    }
    if (!date_time_mode && (body[0] == Char('/') || body[0] == Char(':')))
    {
        return false;
    }
    return IsViablePrefix(body, length, date_time_mode);
}
} // namespace FanyImeDateTimeInput
