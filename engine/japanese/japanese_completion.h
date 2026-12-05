#pragma once

#include <string>
#include <string_view>

namespace japanese
{
// Empty when the local language model has no supported sentence ending.
std::string CompleteLoanword(std::string_view katakana, bool productive_ending);
std::string CompleteSentence(std::string_view surface);
} // namespace japanese
