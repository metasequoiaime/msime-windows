#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace FanyImeVimModeApps
{
namespace detail
{
inline std::string FoldExecutableName(std::string name)
{
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) {
        return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : static_cast<char>(ch);
    });
    return name;
}

inline std::string TrimAscii(const std::string &text)
{
    const size_t begin = text.find_first_not_of(" \t\r");
    if (begin == std::string::npos)
        return {};
    const size_t end = text.find_last_not_of(" \t\r");
    return text.substr(begin, end - begin + 1);
}

inline bool ParseStringArray(const std::string &text, size_t pos, std::vector<std::string> &items)
{
    if (pos >= text.size() || text[pos] != '[')
        return false;
    ++pos;
    bool expectItem = true;
    while (pos < text.size())
    {
        const char ch = text[pos];
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n')
        {
            ++pos;
            continue;
        }
        if (ch == '#')
        {
            pos = text.find('\n', pos);
            if (pos == std::string::npos)
                return false;
            continue;
        }
        if (ch == ']')
            return true;
        if (ch == ',')
        {
            if (expectItem)
                return false;
            expectItem = true;
            ++pos;
            continue;
        }
        if (!expectItem || (ch != '"' && ch != '\''))
            return false;

        const char quote = ch;
        std::string item;
        bool closed = false;
        ++pos;
        while (pos < text.size() && text[pos] != '\n')
        {
            const char c = text[pos++];
            if (c == quote)
            {
                closed = true;
                break;
            }
            if (quote == '"' && c == '\\')
            {
                if (pos >= text.size() || (text[pos] != '\\' && text[pos] != '"'))
                    return false;
                item.push_back(text[pos++]);
                continue;
            }
            item.push_back(c);
        }
        if (!closed)
            return false;
        items.push_back(std::move(item));
        expectItem = false;
    }
    return false;
}
} // namespace detail

inline std::vector<std::string> Parse(const std::string &configToml)
{
    size_t lineStart = configToml.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
    bool inInputSection = false;
    while (lineStart < configToml.size())
    {
        size_t lineEnd = configToml.find('\n', lineStart);
        if (lineEnd == std::string::npos)
            lineEnd = configToml.size();
        const std::string rawLine = configToml.substr(lineStart, lineEnd - lineStart);
        const size_t rawLineStart = lineStart;
        lineStart = lineEnd + 1;

        const std::string line = detail::TrimAscii(rawLine.substr(0, rawLine.find('#')));
        if (line.empty())
            continue;
        if (line.front() == '[' && line.back() == ']')
        {
            inInputSection = line == "[input]";
            continue;
        }
        if (!inInputSection)
            continue;
        const size_t eq = rawLine.find('=');
        if (eq == std::string::npos || detail::TrimAscii(rawLine.substr(0, eq)) != "vim_mode_apps")
            continue;

        const size_t valueStart = configToml.find_first_not_of(" \t", rawLineStart + eq + 1);
        std::vector<std::string> apps;
        if (valueStart == std::string::npos || !detail::ParseStringArray(configToml, valueStart, apps))
            return {};
        return apps;
    }
    return {};
}

inline bool Lists(const std::vector<std::string> &apps, const std::string &processName)
{
    if (processName.empty())
        return false;
    const std::string process = detail::FoldExecutableName(processName);
    return std::any_of(apps.begin(), apps.end(),
                       [&](const std::string &app) { return detail::FoldExecutableName(app) == process; });
}
} // namespace FanyImeVimModeApps
