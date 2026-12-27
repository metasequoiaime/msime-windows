// 明暗主题：全局主题模式、各界面的主题覆盖，以及按系统「应用使用浅色主题」解析出实际主题。
#include "config/ime_config_internal.h"
#include "config/value_config_items.h"
#include <Windows.h>
#include <winreg.h>
#include <string>

using namespace ime_config_detail;

namespace
{
std::string NormalizeThemeMode(const std::string &mode)
{
    if (mode == "light" || mode == "system")
        return mode;
    if (mode == "auto")
        return "system";
    return "dark";
}

std::string NormalizeSurfaceTheme(const std::string &theme)
{
    if (theme == "light" || theme == "dark" || theme == "follow")
        return theme;
    return "follow";
}

} // namespace

bool IsSystemAppsLightTheme()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                      KEY_READ, &key) != ERROR_SUCCESS)
    {
        return false;
    }
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LONG result =
        RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr, reinterpret_cast<LPBYTE>(&value), &size);
    RegCloseKey(key);
    return result == ERROR_SUCCESS && value != 0;
}

std::string ResolveConfiguredTheme(const std::string &surface_theme)
{
    const std::string surface = NormalizeSurfaceTheme(surface_theme);
    if (surface == "light" || surface == "dark")
        return surface;
    const std::string mode = CurrentImeSettings()->theme_mode;
    if (mode == "light")
        return "light";
    if (mode == "system" || mode == "auto")
        return IsSystemAppsLightTheme() ? "light" : "dark";
    return "dark";
}

std::string GetConfiguredThemeMode()
{
    return CurrentImeSettings()->theme_mode;
}

bool SetConfiguredThemeMode(const std::string &mode)
{
    if (mode != "dark" && mode != "light" && mode != "system" && mode != "auto")
        return false;
    const std::string normalized = NormalizeThemeMode(mode);
    return StoreSetting("appearance", "theme_mode", EscapeTomlBasicString(normalized), &ImeSettings::theme_mode,
                        normalized);
}

const std::string &GetConfiguredThemeSettings()
{
    return GetConfiguredChoice(ChoiceConfig::ThemeSettings);
}

const std::string &GetConfiguredThemeCand()
{
    return GetConfiguredChoice(ChoiceConfig::ThemeCand);
}

const std::string &GetConfiguredThemeFtb()
{
    return GetConfiguredChoice(ChoiceConfig::ThemeFtb);
}

const std::string &GetConfiguredThemeMenu()
{
    return GetConfiguredChoice(ChoiceConfig::ThemeMenu);
}

const std::string &GetConfiguredThemeVoice()
{
    return GetConfiguredChoice(ChoiceConfig::ThemeVoice);
}
