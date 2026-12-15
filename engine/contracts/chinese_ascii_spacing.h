#pragma once

// 中英文之间自动加空格（input.chinese_ascii_spacing）的共享规则，TSF 与 Server 共用这一份。
//
// 只看相邻两个码点的类别：汉字挨着 ASCII 英文字母或数字时补一个半角空格。标点、空格、全角字母数字、
// 假名、表情都是 Other，挨着它们永远不补，所以「我用，Python」「Python 写」这类已有分隔的地方不会多出空格。
//
// 分工：
// - 上屏文字和文档里前后文字的交界由 TSF 在上屏那一刻处理。它从文档里读光标两侧的真实字符
//   （ReadNeighbor 的三种结果），读不到时才退回它自己记下的「最近一次写进文档的字符」（ResolveLeft）。
// - 一条候选内部（「卡拉OK」「3D打印」）补不补由 Server 按 input.chinese_ascii_spacing_within_word
//   决定（SpaceWithinUtf8）；造词前缀接英文词的那一处交界也由 Server 补（JoinUtf8），因为它们在同一次
//   上屏里，TSF 看到的只是一整段文字。
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace FanyImeChineseAsciiSpacing
{
enum class CharClass : std::uint8_t
{
    Other,
    Han,
    AsciiAlnum,
};

inline constexpr bool IsHan(char32_t code_point)
{
    return code_point == 0x3007 || (code_point >= 0x3400 && code_point <= 0x4DBF) ||
           (code_point >= 0x4E00 && code_point <= 0x9FFF) || (code_point >= 0xF900 && code_point <= 0xFAFF) ||
           (code_point >= 0x20000 && code_point <= 0x2FA1F) || (code_point >= 0x30000 && code_point <= 0x323AF);
}

inline constexpr CharClass Classify(char32_t code_point)
{
    if (IsHan(code_point))
        return CharClass::Han;
    if ((code_point >= U'a' && code_point <= U'z') || (code_point >= U'A' && code_point <= U'Z') ||
        (code_point >= U'0' && code_point <= U'9'))
        return CharClass::AsciiAlnum;
    return CharClass::Other;
}

inline constexpr bool NeedsSpace(CharClass left, CharClass right)
{
    return (left == CharClass::Han && right == CharClass::AsciiAlnum) ||
           (left == CharClass::AsciiAlnum && right == CharClass::Han);
}

// ---- 宽字符（TSF 的 UTF-16；非 Windows 平台上 wchar_t 是 UTF-32，同样适用） ----

namespace detail
{
inline constexpr bool IsHighSurrogate(char32_t unit)
{
    return unit >= 0xD800 && unit <= 0xDBFF;
}

inline constexpr bool IsLowSurrogate(char32_t unit)
{
    return unit >= 0xDC00 && unit <= 0xDFFF;
}

inline constexpr char32_t CombineSurrogates(char32_t high, char32_t low)
{
    return 0x10000 + ((high - 0xD800) << 10) + (low - 0xDC00);
}
} // namespace detail

// 第一个码点的类别；空串或落单的代理项都是 Other。
template <typename CharT> inline constexpr CharClass FirstClass(const CharT *text, std::size_t length)
{
    if (text == nullptr || length == 0)
        return CharClass::Other;
    const auto first = static_cast<char32_t>(text[0]);
    if (detail::IsHighSurrogate(first))
    {
        if (length < 2 || !detail::IsLowSurrogate(static_cast<char32_t>(text[1])))
            return CharClass::Other;
        return Classify(detail::CombineSurrogates(first, static_cast<char32_t>(text[1])));
    }
    if (detail::IsLowSurrogate(first))
        return CharClass::Other;
    return Classify(first);
}

// 最后一个码点的类别；空串或落单的代理项都是 Other。
template <typename CharT> inline constexpr CharClass LastClass(const CharT *text, std::size_t length)
{
    if (text == nullptr || length == 0)
        return CharClass::Other;
    const auto last = static_cast<char32_t>(text[length - 1]);
    if (detail::IsLowSurrogate(last))
    {
        if (length < 2 || !detail::IsHighSurrogate(static_cast<char32_t>(text[length - 2])))
            return CharClass::Other;
        return Classify(detail::CombineSurrogates(static_cast<char32_t>(text[length - 2]), last));
    }
    if (detail::IsHighSurrogate(last))
        return CharClass::Other;
    return Classify(last);
}

// ---- TSF：上屏文字与文档前后文字的交界 ----

// 从文档里读上屏位置一侧的字符得到的结果。
enum class NeighborRead : std::uint8_t
{
    // 读到了，class 就是那个字符的类别。
    Known,
    // 文档在这一侧到头了（段首、空文档），这一侧什么都没有，不补。
    DocumentEdge,
    // 宿主不给读：终端一类的浅文本存储接受移动却读不出文字，CUAS 的临时上下文（TF_SS_TRANSITORY）
    // 里只有组合本身。只有这时才用 TSF 自己记的上一次写入。
    Unavailable,
};

struct Neighbor
{
    NeighborRead read = NeighborRead::Unavailable;
    CharClass cls = CharClass::Other;
};

// 上屏文字左边的字符类别：文档读得到就以文档为准（鼠标点到别处、宿主自己改了文字都如实反映）；
// 读不到才用 TSF 记下的最近一次写入，那份记录在透传按键、光标键、换焦点时已经作废或改写，
// 作废了就当作没有前文，宁可不补也不乱补。
inline constexpr CharClass ResolveLeft(Neighbor document, bool memory_valid, CharClass memory)
{
    if (document.read == NeighborRead::Known)
        return document.cls;
    if (document.read == NeighborRead::DocumentEdge)
        return CharClass::Other;
    return memory_valid ? memory : CharClass::Other;
}

// 右边只认读到的字符：读不到时不知道光标后面有什么，不补。
inline constexpr CharClass ResolveRight(Neighbor document)
{
    return document.read == NeighborRead::Known ? document.cls : CharClass::Other;
}

struct Padding
{
    bool before = false;
    bool after = false;
};

// 上屏文字首尾各要不要补一个空格。空文字（取消、清空的组合）什么都不补。
template <typename CharT>
inline constexpr Padding DecidePadding(CharClass left, const CharT *text, std::size_t length, CharClass right)
{
    Padding padding;
    if (text == nullptr || length == 0)
        return padding;
    padding.before = NeedsSpace(left, FirstClass(text, length));
    padding.after = NeedsSpace(LastClass(text, length), right);
    return padding;
}

// ---- Server：UTF-8 的候选文字 ----

namespace detail
{
// 解出 text[offset] 处的一个 UTF-8 码点并给出它的字节长度；非法或截断的序列按一个 Other 字节处理。
inline bool DecodeUtf8(std::string_view text, std::size_t offset, char32_t &code_point, std::size_t &length)
{
    const auto lead = static_cast<unsigned char>(text[offset]);
    length = 1;
    if (lead < 0x80)
    {
        code_point = lead;
        return true;
    }
    std::size_t continuation_count = 0;
    if ((lead & 0xE0) == 0xC0)
    {
        code_point = lead & 0x1F;
        continuation_count = 1;
    }
    else if ((lead & 0xF0) == 0xE0)
    {
        code_point = lead & 0x0F;
        continuation_count = 2;
    }
    else if ((lead & 0xF8) == 0xF0)
    {
        code_point = lead & 0x07;
        continuation_count = 3;
    }
    else
    {
        return false;
    }
    if (offset + 1 + continuation_count > text.size())
        return false;
    for (std::size_t index = 0; index < continuation_count; ++index)
    {
        const auto continuation = static_cast<unsigned char>(text[offset + 1 + index]);
        if ((continuation & 0xC0) != 0x80)
            return false;
        code_point = (code_point << 6) | (continuation & 0x3F);
    }
    length = 1 + continuation_count;
    return true;
}

inline CharClass ClassAt(std::string_view text, std::size_t offset, std::size_t &length)
{
    char32_t code_point = 0;
    return DecodeUtf8(text, offset, code_point, length) ? Classify(code_point) : CharClass::Other;
}
} // namespace detail

inline CharClass FirstClassUtf8(std::string_view text)
{
    if (text.empty())
        return CharClass::Other;
    std::size_t length = 1;
    return detail::ClassAt(text, 0, length);
}

inline CharClass LastClassUtf8(std::string_view text)
{
    if (text.empty())
        return CharClass::Other;
    // 往回找最后一个码点的起点：跳过至多三个续字节。
    std::size_t start = text.size() - 1;
    for (int steps = 0; steps < 3 && start > 0 && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80; ++steps)
        --start;
    std::size_t length = 1;
    const CharClass cls = detail::ClassAt(text, start, length);
    return start + length == text.size() ? cls : CharClass::Other;
}

// 一条候选内部每处汉字与 ASCII 字母/数字相邻的地方补一个空格（「卡拉OK」→「卡拉 OK」）。
inline std::string SpaceWithinUtf8(std::string_view text)
{
    std::string result;
    result.reserve(text.size() + 4);
    CharClass previous = CharClass::Other;
    for (std::size_t offset = 0; offset < text.size();)
    {
        std::size_t length = 1;
        const CharClass current = detail::ClassAt(text, offset, length);
        if (NeedsSpace(previous, current))
            result.push_back(' ');
        result.append(text.substr(offset, length));
        previous = current;
        offset += length;
    }
    return result;
}

// 同一次上屏里的两段（造词前缀接英文词）拼起来，交界处需要时补一个空格；只看交界，不动两段内部。
inline std::string JoinUtf8(std::string_view left, std::string_view right)
{
    std::string result(left);
    if (NeedsSpace(LastClassUtf8(left), FirstClassUtf8(right)))
        result.push_back(' ');
    result.append(right);
    return result;
}
} // namespace FanyImeChineseAsciiSpacing
