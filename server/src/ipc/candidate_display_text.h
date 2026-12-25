#pragma once

#include <cstddef>
#include <string>
#include "ipc/ipc_protocol_limits.h"

namespace FanyImeIpc
{
// 超过一个回复包（199 个 UTF-16 码元）的候选只可能是长快捷短语（上限 4096），整段显示会把候选窗
// 撑出屏幕，所以它的预览只留这么多个字（按 Unicode 码点数），后面用 … 收尾。一个包装得下的候选
// 照旧完整显示，AI 整句等现有候选的样子不变。
inline constexpr std::size_t kLongQuickPhrasePreviewChars = 32;

// 多行快捷短语在候选窗、展开面板和 UI-less 候选串里只显示第一行，末尾补 ↵ 表示还有内容；
// 长快捷短语的第一行再截到 kLongQuickPhrasePreviewChars 个字并补 …。
// 纯展示函数：上屏读的是 page_words 里的原文，不要拿这个结果去提交。
inline std::string QuickPhraseDisplayText(const std::string &text)
{
    // UTF-16 长度：每个码点一个码元，四字节序列（BMP 以外）是一对代理，多算一个。
    std::size_t utf16_units = 0;
    for (const char ch : text)
    {
        const auto byte = static_cast<unsigned char>(ch);
        if ((byte & 0xC0) != 0x80)
            utf16_units += byte >= 0xF0 ? 2 : 1;
    }
    const bool long_text = utf16_units > FanyImePipeLimits::CandidateTextMaxLength;
    const auto newline = text.find('\n');
    std::string line = newline == std::string::npos ? text : text.substr(0, newline);
    if (long_text)
    {
        // 数码点：续字节（10xxxxxx）不算新字，截断点总落在一个字的开头。
        std::size_t chars = 0;
        for (std::size_t i = 0; i < line.size(); ++i)
        {
            if ((static_cast<unsigned char>(line[i]) & 0xC0) == 0x80)
                continue;
            if (chars == kLongQuickPhrasePreviewChars)
            {
                line.resize(i);
                line += "\xE2\x80\xA6";
                break;
            }
            ++chars;
        }
    }
    if (newline != std::string::npos)
        line += " \xE2\x86\xB5";
    return line;
}

inline std::wstring QuickPhraseDisplayText(const std::wstring &text)
{
    const bool long_text = text.size() > FanyImePipeLimits::CandidateTextMaxLength;
    const auto newline = text.find(L'\n');
    std::wstring line = newline == std::wstring::npos ? text : text.substr(0, newline);
    if (long_text)
    {
        // 数码点：低代理和它前面的高代理算同一个字，截断点不会把一对代理拆开。
        std::size_t chars = 0;
        for (std::size_t i = 0; i < line.size(); ++i)
        {
            if (line[i] >= 0xDC00 && line[i] <= 0xDFFF && i > 0 && line[i - 1] >= 0xD800 && line[i - 1] <= 0xDBFF)
                continue;
            if (chars == kLongQuickPhrasePreviewChars)
            {
                line.resize(i);
                line += L"\u2026";
                break;
            }
            ++chars;
        }
    }
    if (newline == std::wstring::npos)
        return line;
    return line + L" \u21B5";
}

inline bool IsCombiningMark(char32_t c)
{
    return (c >= 0x0300 && c <= 0x036F) || (c >= 0x1AB0 && c <= 0x1AFF) || (c >= 0x1DC0 && c <= 0x1DFF) ||
           (c >= 0x20D0 && c <= 0x20FF) || (c >= 0x3099 && c <= 0x309A) || (c >= 0xFE20 && c <= 0xFE2F);
}

inline bool IsOnlyCombiningMarks(const std::wstring &text)
{
    for (const wchar_t c : text)
        if (!IsCombiningMark(c))
            return false;
    return !text.empty();
}

inline bool IsOnlyCombiningMarks(const std::string &text)
{
    for (std::size_t i = 0; i < text.size();)
    {
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t length = (lead & 0xE0) == 0xC0 ? 2 : (lead & 0xF0) == 0xE0 ? 3 : 0;
        if (length == 0 || i + length > text.size())
            return false;
        char32_t c = lead & (length == 2 ? 0x1F : 0x0F);
        for (std::size_t k = 1; k < length; ++k)
            c = (c << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
        if (!IsCombiningMark(c))
            return false;
        i += length;
    }
    return !text.empty();
}

// 整条都是组合记号时单独画会被裁掉，垫虚线圆圈。只用于展示，上屏读原文。
inline std::string CandidateDisplayText(const std::string &text)
{
    const std::string shown = QuickPhraseDisplayText(text);
    return IsOnlyCombiningMarks(text) ? "\xE2\x97\x8C" + shown : shown;
}

inline std::wstring CandidateDisplayText(const std::wstring &text)
{
    const std::wstring shown = QuickPhraseDisplayText(text);
    return IsOnlyCombiningMarks(text) ? L"\u25CC" + shown : shown;
}

// U 模式候选的读音注解。拆字表用逗号分隔一个字的前两个读音（长 = zhǎng,cháng），
// 候选窗里换成「 / 」更易读；空串仍返回空串，调用方据此不显示注解。
inline std::string ReadingAnnotation(const std::string &reading)
{
    std::string text;
    std::size_t start = 0;
    while (start <= reading.size())
    {
        const std::size_t comma = reading.find(',', start);
        const std::size_t end = comma == std::string::npos ? reading.size() : comma;
        if (end > start)
        {
            if (!text.empty())
                text += " / ";
            text.append(reading, start, end - start);
        }
        if (comma == std::string::npos)
            break;
        start = comma + 1;
    }
    return text;
}
} // namespace FanyImeIpc
