#pragma once

#include "candidate_digit_key.h"

#include <cstddef>
#include <cstdint>

// 小键盘数字当输入（input.numpad_types_digits）：组字时按小键盘 0~9，把数字插进输入串（abc123），不选候选词。
//
// 只有 TSF 用 Accepts 判断，判成输入的键打上 FanyImePipeFlags::NumpadDigitInput。Server 以标记为准，不再查配置，
// 所以按键排队时改了设置，两边的输入串也不会分叉。没有输入时不收，数字照旧交给应用；日语模式不收，注音方案在这之前
// 就按自己的规则处理完了小键盘。
namespace FanyImeNumpadDigitInput
{
constexpr bool IsNumpadDigit(std::uint32_t keycode)
{
    return keycode >= FanyImeCandidateDigitKey::kNumpad0 && keycode <= FanyImeCandidateDigitKey::kNumpad9;
}

constexpr bool Accepts(bool enabled, std::uint32_t keycode, std::uint32_t character, std::uint32_t modifiers,
                       std::size_t input_length, bool japanese_mode)
{
    constexpr std::uint32_t kAnyModifier = 7u;
    return enabled && IsNumpadDigit(keycode) && character == keycode - FanyImeCandidateDigitKey::kNumpad0 + '0' &&
           (modifiers & kAnyModifier) == 0 && input_length > 0 && !japanese_mode;
}
} // namespace FanyImeNumpadDigitInput
