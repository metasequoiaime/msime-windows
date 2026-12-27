#pragma once

#include <string>
#include <string_view>

namespace SurfaceThemeConfig
{
// Reads [appearance] from the shared config.toml and resolves a surface override
// ("follow" | "dark" | "light") against theme_mode and the Windows app theme.
bool IsLight(const char *surface_key);

// The panels do not link the Server configuration. These read one string value of the shared
// config.toml; a missing file, section or key yields an empty string.
std::string ParseString(std::string_view toml_text, std::string_view section, std::string_view key);
std::string ReadString(std::string_view section, std::string_view key);
} // namespace SurfaceThemeConfig
