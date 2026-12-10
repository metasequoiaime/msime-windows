#pragma once

#include <cstdint>

#ifdef _WIN32
#include <Windows.h>

using ImeKeyCode = UINT;
using ImeModifierMask = UINT;
using ImeCharacter = WCHAR;
#else
using ImeKeyCode = std::uint32_t;
using ImeModifierMask = std::uint32_t;
using ImeCharacter = char16_t;
#endif

namespace ImeKey
{
inline constexpr ImeKeyCode Backspace = 0x08;
inline constexpr ImeKeyCode Tab = 0x09;
inline constexpr ImeKeyCode Return = 0x0D;
inline constexpr ImeKeyCode Shift = 0x10;
inline constexpr ImeKeyCode Escape = 0x1B;
inline constexpr ImeKeyCode Space = 0x20;
inline constexpr ImeKeyCode Down = 0x28;
inline constexpr ImeKeyCode Semicolon = 0xBA;
inline constexpr ImeKeyCode Comma = 0xBC;
inline constexpr ImeKeyCode Minus = 0xBD;
inline constexpr ImeKeyCode Period = 0xBE;
inline constexpr ImeKeyCode Slash = 0xBF;        // VK_OEM_2
inline constexpr ImeKeyCode Backquote = 0xC0;    // VK_OEM_3
inline constexpr ImeKeyCode OpenBracket = 0xDB;  // VK_OEM_4
inline constexpr ImeKeyCode CloseBracket = 0xDD; // VK_OEM_6
inline constexpr ImeKeyCode Apostrophe = 0xDE;
} // namespace ImeKey
