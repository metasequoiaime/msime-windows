#pragma once

#include <string>

namespace SurfaceThemeConfig
{
// Reads [appearance] from the shared config.toml and resolves a surface override
// ("follow" | "dark" | "light") against theme_mode and the Windows app theme.
bool IsLight(const char *surface_key);

// Reads [general].ui_language from config.toml (defaults to "auto") and applies it
// to msime::i18n and msimeui for standalone panel executables.
std::string ReadUiLanguage();
void ApplyConfiguredUiLanguage();
} // namespace SurfaceThemeConfig
