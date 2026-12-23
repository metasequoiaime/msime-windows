#pragma once

#include <cstdint>

// 二三候选键（input.second_third_semicolon_quote / second_third_shift / second_third_ctrl，可同时开）：用分号 /
// 单引号、 单按左右 Shift、左右 Ctrl 上屏当前页的第二、第三个候选。TSF 与 Server 共用这里的键位、载荷与序号规则。
//
// - Server 按设置和当前方案算出此刻生效的键，经 FanyImeWorkerReplyType::CandidateSelectKeysChanged 发给 TSF
//   （载荷见 PayloadFor）。日语、注音方案下一律为 0；全拼的单引号是隔音符，只有另开
//   input.quanpin_quote_selects_third 时才算进来。
// - TSF 只在有候选（与数字选词同一个条件）时把生效的键分成「数字选词」，并且让位给编码用途：双拼 ing 韵母、
//   辅助码引导键、日语模式、英文候选模式下的单引号都照旧。左右 Shift / Ctrl 是单按松开时触发，沿用切换中英文的
//   那套「中间没按过别的键和鼠标键、500 ms 内松开」判定，触发后这次松开就不再切换中英文。
// - 派发时 TSF 给这颗键打上 FanyImePipeFlags::CandidateSlotSelect。Server 以标记为准，不再查配置：把它改写成对应的
//   数字键（DigitForKey），之后与按数字 2、3 选词走同一条路径。
namespace FanyImeCandidateSelectKeys
{
inline constexpr unsigned kSemicolon = 1u; // ';' 选第二候选
inline constexpr unsigned kQuote = 2u;     // '\'' 选第三候选
inline constexpr unsigned kShift = 4u;     // 左 Shift 选第二、右 Shift 选第三
inline constexpr unsigned kControl = 8u;   // 左 Ctrl 选第二、右 Ctrl 选第三
inline constexpr unsigned kAll = kSemicolon | kQuote | kShift | kControl;

// 写出来的虚拟键码，这个头不依赖 <windows.h>。
inline constexpr std::uint32_t kVkOem1 = 0xBAu;     // VK_OEM_1，美式键盘的 ;:
inline constexpr std::uint32_t kVkOem7 = 0xDEu;     // VK_OEM_7，美式键盘的 '"
inline constexpr std::uint32_t kVkLShift = 0xA0u;   // VK_LSHIFT
inline constexpr std::uint32_t kVkRShift = 0xA1u;   // VK_RSHIFT
inline constexpr std::uint32_t kVkLControl = 0xA2u; // VK_LCONTROL
inline constexpr std::uint32_t kVkRControl = 0xA3u; // VK_RCONTROL
inline constexpr std::uint32_t kRightShiftScanCode = 0x36u;

// 设置里的三组键，可以同时开（input.second_third_semicolon_quote / _shift / _ctrl）。
struct Selection
{
    bool semicolon_quote = false;
    bool shift = false;
    bool control = false;
};

// 此刻生效的键：quote_allowed 为假时（全拼且没开 input.quanpin_quote_selects_third）; ' 这组只留分号。
constexpr unsigned FlagsFor(Selection selection, bool quote_allowed)
{
    return (selection.semicolon_quote ? kSemicolon | (quote_allowed ? kQuote : 0u) : 0u) |
           (selection.shift ? kShift : 0u) | (selection.control ? kControl : 0u);
}

// CandidateSelectKeysChanged 的载荷：一个字符 '0' + 上面的位，'0'..'?'。
template <typename Char> constexpr Char PayloadFor(unsigned flags)
{
    return static_cast<Char>('0' + (flags & kAll));
}

template <typename Char> constexpr bool IsValidPayload(Char ch)
{
    return ch >= Char('0') && ch <= static_cast<Char>('0' + kAll);
}

template <typename Char> constexpr unsigned FlagsFromPayload(Char ch)
{
    return IsValidPayload(ch) ? static_cast<unsigned>(ch - Char('0')) : 0u;
}

// 页内序号（0 起）：第二候选 1、第三候选 2；不是二三候选键时 -1。只看键位与字符，不看开关。分号和单引号要同时
// 对上键位与字符：Shift+; 打出的是 ':'，不算。
constexpr int SlotForKey(std::uint32_t keycode, std::uint32_t wch)
{
    if (keycode == kVkOem1 && wch == static_cast<std::uint32_t>(';'))
        return 1;
    if (keycode == kVkOem7 && wch == static_cast<std::uint32_t>('\''))
        return 2;
    if (keycode == kVkLShift || keycode == kVkLControl)
        return 1;
    if (keycode == kVkRShift || keycode == kVkRControl)
        return 2;
    return -1;
}

// 分号、单引号在 flags 下是不是二三候选键（左右 Shift / Ctrl 走松开判定，见 ModifierReleaseKey）。
constexpr bool IsEnabledCharacterKey(unsigned flags, std::uint32_t keycode, std::uint32_t wch)
{
    const int slot = SlotForKey(keycode, wch);
    if (keycode == kVkOem1)
        return slot == 1 && (flags & kSemicolon) != 0;
    if (keycode == kVkOem7)
        return slot == 2 && (flags & kQuote) != 0;
    return false;
}

// 单按松开的修饰键在 flags 下对应的键码：shift 为真是 Shift，否则是 Ctrl；right 是右侧那颗。未启用时返回 0。
constexpr std::uint32_t ModifierReleaseKey(unsigned flags, bool shift, bool right)
{
    if (shift)
        return (flags & kShift) != 0 ? (right ? kVkRShift : kVkLShift) : 0u;
    return (flags & kControl) != 0 ? (right ? kVkRControl : kVkLControl) : 0u;
}

// Server 收到带 FanyImePipeFlags::CandidateSlotSelect 的键时改写成的数字键：'2' 或 '3'；不是二三候选键时 0。
constexpr std::uint32_t DigitForKey(std::uint32_t keycode, std::uint32_t wch)
{
    const int slot = SlotForKey(keycode, wch);
    return slot >= 0 ? static_cast<std::uint32_t>('1' + slot) : 0u;
}
} // namespace FanyImeCandidateSelectKeys
