#pragma once

#include <cstddef>
#include <algorithm>
#include "engine/contracts/quick_phrase_text.h"
#include "engine/contracts/ipc_protocol_limits.h"
#include <string>

namespace FanyImeIpc
{
// 多行快捷短语在候选窗、展开面板和 UI-less 候选串里只显示第一行，末尾补 ↵ 表示还有内容。
// 纯展示函数：上屏读的是 page_words 里的原文，不要拿这个结果去提交。
inline std::string QuickPhraseDisplayText(const std::string &text)
{
    const auto end = text.find('\n');
    const std::string_view line(text.data(), (std::min)(end, text.size()));
    constexpr auto limit = FanyImePipeLimits::CandidateTextMaxLength;
    const size_t bytes =
        QuickPhraseText::NeedsLongCommit(line) ? QuickPhraseText::PrefixBytes(line, limit - 1) : line.size();
    std::string preview(line.substr(0, bytes));
    if (bytes < line.size())
        preview += "\xE2\x80\xA6";
    if (end != std::string::npos)
        preview += " \xE2\x86\xB5";
    return preview;
}

inline std::wstring ClipPreview(std::wstring_view text, size_t budget)
{
    if (text.size() <= budget)
        return std::wstring(text);
    if (!budget)
        return {};
    auto prefix = budget - 1;
    if (prefix && text[prefix - 1] >= 0xd800 && text[prefix - 1] <= 0xdbff)
        --prefix;
    return std::wstring(text.substr(0, prefix)) + L"\u2026";
}

inline std::wstring QuickPhraseDisplayText(const std::wstring &text)
{
    const auto end = text.find(L'\n');
    auto preview = ClipPreview(std::wstring_view(text).substr(0, end), FanyImePipeLimits::CandidateTextMaxLength);
    if (end != std::wstring::npos)
        preview += L" \u21B5";
    return preview;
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
