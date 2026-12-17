#pragma once

#include <string>
#include <string_view>

// 全角输入时对进入文档的 ASCII 文本做宽度转换的共享规则。
// 只在这里做字符映射；何时转换由 TSF 根据当前全半角状态决定。
namespace FanyImeCharacterWidth
{
inline constexpr wchar_t FullWidth(wchar_t ch)
{
    if (ch == L' ')
        return static_cast<wchar_t>(0x3000);
    if (ch >= 0x21 && ch <= 0x7E)
        return static_cast<wchar_t>(0xFEE0 + ch);
    return ch;
}

inline std::wstring ToFullWidth(std::wstring_view text)
{
    std::wstring result;
    result.reserve(text.size());
    for (const wchar_t ch : text)
        result.push_back(FullWidth(ch));
    return result;
}
} // namespace FanyImeCharacterWidth
