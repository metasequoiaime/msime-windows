#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace SafeFile
{
std::optional<std::string> ReadWholeFile(const std::filesystem::path &path);

bool ReplaceFileText(const std::filesystem::path &path, const std::string &text);
} // namespace SafeFile
