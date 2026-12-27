#include "surface_theme_config.h"
#include "utils/common_utils.h"

#include <Windows.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace
{
std::string TrimAscii(std::string_view value)
{
    const size_t first = value.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos)
    {
        return {};
    }
    const size_t last = value.find_last_not_of(" \t\r\n");
    return std::string(value.substr(first, last - first + 1));
}

std::string StripInlineComment(std::string_view value)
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

std::string UnquoteTomlString(std::string_view value)
{
    std::string trimmed = TrimAscii(value);
    if (trimmed.size() >= 2 && (trimmed.front() == '"' || trimmed.front() == '\'') && trimmed.back() == trimmed.front())
    {
        return trimmed.substr(1, trimmed.size() - 2);
    }
    return trimmed;
}

std::string ReadConfigText()
{
    const std::wstring config_dir = CommonUtils::get_ime_config_dir_w();
    if (config_dir.empty())
        return {};
    std::ifstream input(std::filesystem::path(config_dir) / L"config.toml", std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

bool IsWindowsAppsLight()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                      KEY_READ, &key) != ERROR_SUCCESS)
        return false;
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LONG result =
        RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr, reinterpret_cast<LPBYTE>(&value), &size);
    RegCloseKey(key);
    return result == ERROR_SUCCESS && value != 0;
}
} // namespace

std::string SurfaceThemeConfig::ParseString(std::string_view toml_text, std::string_view section, std::string_view key)
{
    if (toml_text.substr(0, 3) == "\xEF\xBB\xBF")
        toml_text.remove_prefix(3);
    bool in_section = false;
    while (!toml_text.empty())
    {
        const size_t end = toml_text.find('\n');
        const std::string line = TrimAscii(StripInlineComment(toml_text.substr(0, end)));
        toml_text.remove_prefix(end == std::string_view::npos ? toml_text.size() : end + 1);
        if (line.empty())
            continue;
        if (line.front() == '[' && line.back() == ']')
        {
            // [[name]] leaves "[name]" here, which never equals a section name.
            in_section = TrimAscii(std::string_view(line).substr(1, line.size() - 2)) == section;
            continue;
        }
        const size_t equals = line.find('=');
        if (in_section && equals != std::string::npos && TrimAscii(std::string_view(line).substr(0, equals)) == key)
            return UnquoteTomlString(std::string_view(line).substr(equals + 1));
    }
    return {};
}

std::string SurfaceThemeConfig::ReadString(std::string_view section, std::string_view key)
{
    return ParseString(ReadConfigText(), section, key);
}

bool SurfaceThemeConfig::IsLight(const char *surface_key)
{
    const std::string config = ReadConfigText();
    const std::string surface = ParseString(config, "appearance", surface_key);
    if (surface == "light")
        return true;
    if (surface == "dark")
        return false;

    const std::string mode = ParseString(config, "appearance", "theme_mode");
    if (mode == "light")
        return true;
    return (mode == "system" || mode == "auto") && IsWindowsAppsLight();
}
