#pragma once

#include <cstddef>
#include <cstdint>

#include "mid_sentence_helpcode.h"

// 翻页键触发辅助码：翻过页之后接着敲的字母不再当拼音，而是作为末尾辅助码，相当于在输入末尾补了一个
// 末尾辅助码的引导键（kEndMarker）再敲这个字母。翻页键按组各有开关（helpcode.paging_helpcode_*），与末尾、
// 句中、直接辅助码的触发方式都独立，可以同时开着。
//
// 分工：
// - 哪一组翻页键开着、当前方案下是否生效，由 Server 用 PagingHelpcodeKeysChanged 发给 TSF（载荷见
//   PayloadFor）。双拼要开着双拼辅助码或直接辅助码，全拼要开着全拼辅助码，其余方案一律发 "0"。
// - 是否真的进入辅助码只有 Server 知道：要真翻过页（当前不在第一页），且自那次翻页以来输入串没改过，前面
//   的输入也要合适（双拼是一个个完整音节，全拼是每一节都是完整拼音）。TSF 只按「上一颗交给 Server 的键是
//   开着的翻页键」预判，把紧跟的字母打上 FanyImePipeFlags::PagingHelpcodeRewrite 交给 Server，不自己改缓冲，
//   等 Server 的 CompositionRestored 照着重建。Server 对打了标记的字母一律回 CompositionRestored：进了辅助码
//   就是改写后的串，没进就是照常插入这个字母的串。
// - 退格删掉这样敲进来的辅码时要回到翻页时的原串和那一页，TSF 同样交给 Server（IsHelpcodeBackspaceAt）。
namespace FanyImePagingHelpcode
{
// 翻页键分组，与 general.paging_* 的分组一一对应。
inline constexpr unsigned kMinusEqual = 1u;
inline constexpr unsigned kCommaPeriod = 2u;
inline constexpr unsigned kBrackets = 4u;
inline constexpr unsigned kTab = 8u;
inline constexpr unsigned kPageUpDown = 16u;
inline constexpr unsigned kAllGroups = kMinusEqual | kCommaPeriod | kBrackets | kTab | kPageUpDown;

// Win32 虚拟键码。契约头不引 Windows.h，两侧按同一组数值判断。
inline constexpr std::uint32_t kVkTab = 0x09;
inline constexpr std::uint32_t kVkPrior = 0x21;
inline constexpr std::uint32_t kVkNext = 0x22;
inline constexpr std::uint32_t kVkOemPlus = 0xBB;
inline constexpr std::uint32_t kVkOemComma = 0xBC;
inline constexpr std::uint32_t kVkOemMinus = 0xBD;
inline constexpr std::uint32_t kVkOemPeriod = 0xBE;
inline constexpr std::uint32_t kVkOem4 = 0xDB; // [
inline constexpr std::uint32_t kVkOem6 = 0xDD; // ]

// 这颗翻页键属于哪一组；不是翻页键时为 0。上一页、下一页同组。
constexpr unsigned GroupForKey(std::uint32_t virtual_key)
{
    switch (virtual_key)
    {
    case kVkOemMinus:
    case kVkOemPlus:
        return kMinusEqual;
    case kVkOemComma:
    case kVkOemPeriod:
        return kCommaPeriod;
    case kVkOem4:
    case kVkOem6:
        return kBrackets;
    case kVkTab:
        return kTab;
    case kVkPrior:
    case kVkNext:
        return kPageUpDown;
    default:
        return 0u;
    }
}

// PagingHelpcodeKeysChanged 的载荷：一个字符 '0' + 分组位（'0'..'O'）。
template <typename Char> constexpr Char PayloadFor(unsigned groups)
{
    return static_cast<Char>('0' + (groups & kAllGroups));
}

template <typename Char> constexpr bool IsValidPayload(Char ch)
{
    return ch >= Char('0') && ch <= Char('0' + kAllGroups);
}

template <typename Char> constexpr unsigned GroupsFromPayload(Char ch)
{
    return IsValidPayload(ch) ? static_cast<unsigned>(ch - Char('0')) : 0u;
}

// 翻页后紧跟的这颗字母键是否交给 Server 决定：缓冲不空、光标在末尾，且不是以大写字母开头的特殊模式
// （U 拆字、V 数字、K 快捷短语等，它们的字母不是拼音）。是否真的进辅助码由 Server 定，这里只是预判。
template <typename Char> constexpr bool AcceptsLetterAt(const Char *text, std::size_t size, std::size_t caret)
{
    return text != nullptr && size > 0 && caret == size && text[0] >= Char('a') && text[0] <= Char('z');
}

// 光标在末尾、紧挨着的是一段只带一两个辅码的末尾段（kEndMarker + 1~2 个字母）时，退格交给 Server：
// 删的若正是翻页后敲进来的辅码，Server 恢复翻页时的原串和那一页，否则照常删一个字符。两种结果都回
// CompositionRestored。
template <typename Char> constexpr bool IsHelpcodeBackspaceAt(const Char *text, std::size_t size, std::size_t caret)
{
    if (text == nullptr || caret != size || size < 2)
    {
        return false;
    }
    const auto is_letter = [](Char ch) { return FanyImeMidSentenceHelpcode::IsAsciiLetter(ch); };
    if (!is_letter(text[size - 1]))
    {
        return false;
    }
    if (text[size - 2] == Char(FanyImeMidSentenceHelpcode::kEndMarker))
    {
        return true;
    }
    return size >= 3 && is_letter(text[size - 2]) && text[size - 3] == Char(FanyImeMidSentenceHelpcode::kEndMarker);
}
} // namespace FanyImePagingHelpcode
