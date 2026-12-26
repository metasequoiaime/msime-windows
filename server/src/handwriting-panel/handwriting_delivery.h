#pragma once

#include <Windows.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace HandwritingDelivery
{
enum class SelectAction
{
    DirectCommit,
    CopyToClipboard,
};

enum class DeliveryOutcome
{
    Committed,
    Copied,
    FallbackCopiedNoTarget,
    FallbackCopiedSendBlocked,
    PartialCommit,
    ClipboardFailed,
};

inline std::string TrimAscii(std::string_view value)
{
    const size_t first = value.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos)
    {
        return {};
    }
    const size_t last = value.find_last_not_of(" \t\r\n");
    return std::string(value.substr(first, last - first + 1));
}

inline std::string StripInlineComment(std::string_view value)
{
    char quote = '\0';
    bool escaped = false;
    for (size_t i = 0; i < value.size(); ++i)
    {
        const char ch = value[i];
        if (quote != '\0')
        {
            if (quote == '"' && ch == '\\' && !escaped)
            {
                escaped = true;
                continue;
            }
            if (ch == quote && !escaped)
            {
                quote = '\0';
            }
            escaped = false;
            continue;
        }
        if (ch == '"' || ch == '\'')
        {
            quote = ch;
            continue;
        }
        if (ch == '#')
        {
            return std::string(value.substr(0, i));
        }
    }
    return std::string(value);
}

inline std::string UnquoteTomlString(std::string_view value)
{
    std::string trimmed = TrimAscii(value);
    if (trimmed.size() >= 2 && (trimmed.front() == '"' || trimmed.front() == '\'') && trimmed.back() == trimmed.front())
    {
        return trimmed.substr(1, trimmed.size() - 2);
    }
    return trimmed;
}

inline SelectAction ParseSelectActionValue(std::string_view value)
{
    return value == "copy" ? SelectAction::CopyToClipboard : SelectAction::DirectCommit;
}

// Parses [handwriting].select_action from config.toml text.
// Missing or unrecognized values fall back to DirectCommit.
inline SelectAction ParseSelectActionFromToml(std::string_view toml_text)
{
    bool in_handwriting = false;
    size_t pos = 0;
    bool first_line = true;
    while (pos <= toml_text.size())
    {
        const size_t end = toml_text.find('\n', pos);
        std::string_view raw_line =
            end == std::string_view::npos ? toml_text.substr(pos) : toml_text.substr(pos, end - pos);
        if (first_line)
        {
            first_line = false;
            if (raw_line.size() >= 3 && raw_line[0] == '\xEF' && raw_line[1] == '\xBB' && raw_line[2] == '\xBF')
            {
                raw_line.remove_prefix(3);
            }
        }

        const std::string line = TrimAscii(StripInlineComment(raw_line));
        if (!line.empty())
        {
            if (line.front() == '[' && line.back() == ']')
            {
                const bool is_array_table = line.size() >= 2 && line[1] == '[';
                in_handwriting =
                    !is_array_table && TrimAscii(std::string_view(line).substr(1, line.size() - 2)) == "handwriting";
            }
            else if (in_handwriting)
            {
                const size_t equals = line.find('=');
                if (equals != std::string::npos)
                {
                    const std::string key = TrimAscii(std::string_view(line).substr(0, equals));
                    if (key == "select_action")
                    {
                        const std::string value = UnquoteTomlString(std::string_view(line).substr(equals + 1));
                        return ParseSelectActionValue(value);
                    }
                }
            }
        }

        if (end == std::string_view::npos)
        {
            break;
        }
        pos = end + 1;
    }
    return SelectAction::DirectCommit;
}

inline SelectAction LoadSelectActionFromFile(const std::filesystem::path &config_path)
{
    std::ifstream input(config_path, std::ios::binary);
    if (!input)
    {
        return SelectAction::DirectCommit;
    }
    const std::string content((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    return ParseSelectActionFromToml(content);
}

// Builds a single KEYEVENTF_UNICODE key-down/key-up sequence covering every UTF-16 code unit
// (including surrogate pairs for rare CJK Extension B+ characters).
inline std::vector<INPUT> BuildUnicodeInputs(std::wstring_view text, ULONG_PTR extra_info = 0)
{
    std::vector<INPUT> inputs;
    inputs.reserve(text.size() * 2);
    for (wchar_t ch : text)
    {
        INPUT down{};
        down.type = INPUT_KEYBOARD;
        down.ki.wVk = 0;
        down.ki.wScan = ch;
        down.ki.dwFlags = KEYEVENTF_UNICODE;
        down.ki.dwExtraInfo = extra_info;

        INPUT up = down;
        up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;

        inputs.push_back(down);
        inputs.push_back(up);
    }
    return inputs;
}

inline bool ShouldClearCanvas(DeliveryOutcome outcome)
{
    return outcome == DeliveryOutcome::Committed;
}

template <typename SendFn, typename CopyFn>
DeliveryOutcome DeliverCandidate(SelectAction action, bool has_external_target, std::wstring_view text,
                                 SendFn &&send_inputs, CopyFn &&copy_to_clipboard, ULONG_PTR extra_info = 0)
{
    if (text.empty())
    {
        return DeliveryOutcome::ClipboardFailed;
    }
    if (action == SelectAction::CopyToClipboard)
    {
        return copy_to_clipboard(text) ? DeliveryOutcome::Copied : DeliveryOutcome::ClipboardFailed;
    }
    if (!has_external_target)
    {
        return copy_to_clipboard(text) ? DeliveryOutcome::FallbackCopiedNoTarget : DeliveryOutcome::ClipboardFailed;
    }

    std::vector<INPUT> inputs = BuildUnicodeInputs(text, extra_info);
    const UINT requested = static_cast<UINT>(inputs.size());
    const UINT injected = send_inputs(inputs);
    if (injected == requested)
    {
        return DeliveryOutcome::Committed;
    }
    if (injected == 0)
    {
        return copy_to_clipboard(text) ? DeliveryOutcome::FallbackCopiedSendBlocked : DeliveryOutcome::ClipboardFailed;
    }
    return DeliveryOutcome::PartialCommit;
}
} // namespace HandwritingDelivery
