#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace japanese
{
struct RomajiPreedit
{
    std::string text;
    std::vector<std::size_t> caret;
};

// Raw ASCII keystrokes including the visible R marker in temporary mode.
// Separators added for display never become editing or candidate boundaries.
RomajiPreedit FormatRomajiPreedit(std::string_view raw, bool temporary);
} // namespace japanese
