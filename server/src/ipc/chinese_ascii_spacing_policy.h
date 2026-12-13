#pragma once

// 汉字与 ASCII 英文字母/数字相邻时补半角空格的纯函数规则：只看两个相邻码点
// 的类别 (input.chinese_ascii_spacing)。已有空格的两边隔着空格这个 Other
// 类别，自然不会重复补。全角字母/数字是 Other 类别，不在补空格范围内。
// Header-only pure policy so tests can pin it without linking the server stack.

#include "ipc/candidate_text_policy.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace FanyImeIpc
{
enum class SpacingCharClass
{
    Other,
    Han,
    AsciiAlnum,
};

inline SpacingCharClass ClassifyForSpacing(char32_t code_point)
{
    if (IsHanCodePoint(code_point))
        return SpacingCharClass::Han;
    if (code_point < 0x80 && ((code_point >= U'a' && code_point <= U'z') ||
                              (code_point >= U'A' && code_point <= U'Z') || (code_point >= U'0' && code_point <= U'9')))
        return SpacingCharClass::AsciiAlnum;
    return SpacingCharClass::Other;
}

inline bool NeedsSpacingBetween(SpacingCharClass left, SpacingCharClass right)
{
    return (left == SpacingCharClass::Han && right == SpacingCharClass::AsciiAlnum) ||
           (left == SpacingCharClass::AsciiAlnum && right == SpacingCharClass::Han);
}

namespace spacing_detail
{
// 解出 text[offset] 处的一个 UTF-8 码点并给出它的字节长度；非法字节或被截断的多字节
// 序列返回 nullopt，调用方按一个 Other 类字节原样保留。
inline std::optional<char32_t> DecodeNext(std::string_view text, std::size_t offset, std::size_t &length)
{
    const auto lead = static_cast<unsigned char>(text[offset]);
    if (lead < 0x80)
    {
        length = 1;
        return lead;
    }
    char32_t code_point = 0;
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
        length = 1;
        return std::nullopt;
    }
    if (offset + 1 + continuation_count > text.size())
    {
        length = 1;
        return std::nullopt;
    }
    for (std::size_t index = 0; index < continuation_count; ++index)
    {
        const auto continuation = static_cast<unsigned char>(text[offset + 1 + index]);
        if ((continuation & 0xC0) != 0x80)
        {
            length = 1;
            return std::nullopt;
        }
        code_point = (code_point << 6) | (continuation & 0x3F);
    }
    length = 1 + continuation_count;
    return code_point;
}

} // namespace spacing_detail

inline SpacingCharClass LastSpacingClass(std::string_view text)
{
    SpacingCharClass result = SpacingCharClass::Other;
    bool have_previous = false;
    for (std::size_t offset = 0; offset < text.size();)
    {
        std::size_t length = 1;
        const auto code_point = spacing_detail::DecodeNext(text, offset, length);
        result = code_point ? ClassifyForSpacing(*code_point) : SpacingCharClass::Other;
        have_previous = true;
        offset += length;
    }
    return have_previous ? result : SpacingCharClass::Other;
}

/**
 * 给 text 补空格：内部每个汉字与 ASCII 字母/数字相邻处补一个半角空格；text 开头与
 * previous_committed 末尾相邻时同样处理。previous_committed 是本焦点会话最近一次
 * 上屏的显示文字，空串表示没有可参照的前文。
 */
inline std::string ApplyChineseAsciiSpacing(std::string_view text, std::string_view previous_committed)
{
    std::string result;
    result.reserve(text.size() + 4);
    SpacingCharClass previous = LastSpacingClass(previous_committed);
    for (std::size_t offset = 0; offset < text.size();)
    {
        std::size_t length = 1;
        const auto code_point = spacing_detail::DecodeNext(text, offset, length);
        const SpacingCharClass current = code_point ? ClassifyForSpacing(*code_point) : SpacingCharClass::Other;
        if (NeedsSpacingBetween(previous, current))
            result.push_back(' ');
        result.append(text.substr(offset, length));
        previous = current;
        offset += length;
    }
    return result;
}
} // namespace FanyImeIpc
