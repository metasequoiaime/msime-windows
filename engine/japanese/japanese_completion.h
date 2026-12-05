#pragma once

#include <string>
#include <string_view>

namespace japanese
{
// Most likely next token from an attested multi-character suffix. Backed by static model data.
std::string_view ExpectedNextToken(std::string_view surface);
// Empty when the local language model has no supported sentence ending.
std::string CompleteLoanword(std::string_view katakana, bool productive_ending);
std::string CompleteSentence(std::string_view surface);
} // namespace japanese
