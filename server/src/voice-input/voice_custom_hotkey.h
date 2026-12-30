#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

// 自定义语音快捷键的写法与取舍，设置页（提交时校验）和键盘钩子（触发）共用。
//
// 写法是「修饰键+…+主键」，不分大小写，例如 F2、RCtrl、Ctrl+Alt+S、0x71。触发时主键会被吃掉，前台软件收不到，
// 所以打字要用的键必须配合 Ctrl / Alt / Win，否则在水杉激活期间就打不出来了。
namespace VoiceInput
{
constexpr std::uint8_t kCustomModCtrl = 1u << 0;
constexpr std::uint8_t kCustomModAlt = 1u << 1;
constexpr std::uint8_t kCustomModShift = 1u << 2;
constexpr std::uint8_t kCustomModWin = 1u << 3;

struct ParsedCustomHotkey
{
    DWORD vk = 0;
    std::uint8_t mods = 0;

    bool valid() const
    {
        return vk != 0;
    }
    bool operator==(const ParsedCustomHotkey &other) const
    {
        return vk == other.vk && mods == other.mods;
    }
};

namespace custom_hotkey_detail
{
struct NamedKey
{
    std::string_view name;
    DWORD vk;
};

inline constexpr NamedKey kNamedKeys[] = {
    {"space", VK_SPACE},       {"tab", VK_TAB},           {"enter", VK_RETURN},
    {"return", VK_RETURN},     {"ins", VK_INSERT},        {"insert", VK_INSERT},
    {"del", VK_DELETE},        {"delete", VK_DELETE},     {"home", VK_HOME},
    {"end", VK_END},           {"pgup", VK_PRIOR},        {"pageup", VK_PRIOR},
    {"pgdn", VK_NEXT},         {"pagedown", VK_NEXT},     {"pause", VK_PAUSE},
    {"scrolllock", VK_SCROLL}, {"scrlk", VK_SCROLL},      {"printscreen", VK_SNAPSHOT},
    {"prtsc", VK_SNAPSHOT},    {"rctrl", VK_RCONTROL},    {"ralt", VK_RMENU},
    {"rshift", VK_RSHIFT},     {"rwin", VK_RWIN},         {"`", VK_OEM_3},
    {"~", VK_OEM_3},           {"backtick", VK_OEM_3},    {"grave", VK_OEM_3},
    {"tilde", VK_OEM_3},       {"-", VK_OEM_MINUS},       {"minus", VK_OEM_MINUS},
    {"=", VK_OEM_PLUS},        {"equal", VK_OEM_PLUS},    {"plus", VK_OEM_PLUS},
    {"[", VK_OEM_4},           {"lbracket", VK_OEM_4},    {"leftbracket", VK_OEM_4},
    {"]", VK_OEM_6},           {"rbracket", VK_OEM_6},    {"rightbracket", VK_OEM_6},
    {"\\", VK_OEM_5},          {"backslash", VK_OEM_5},   {";", VK_OEM_1},
    {"semicolon", VK_OEM_1},   {"'", VK_OEM_7},           {"quote", VK_OEM_7},
    {"apostrophe", VK_OEM_7},  {",", VK_OEM_COMMA},       {"comma", VK_OEM_COMMA},
    {".", VK_OEM_PERIOD},      {"period", VK_OEM_PERIOD}, {"dot", VK_OEM_PERIOD},
    {"/", VK_OEM_2},           {"slash", VK_OEM_2},
};

inline std::string NormalizeToken(std::string_view token)
{
    std::string out;
    out.reserve(token.size());
    for (char ch : token)
    {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '_')
            continue;
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
        out.push_back(ch);
    }
    if (out == "-")
        return out;
    // page-up、scroll-lock 这类写法。
    std::string joined;
    for (const char ch : out)
    {
        if (ch != '-')
            joined.push_back(ch);
    }
    return joined;
}

inline DWORD ParseNumber(std::string_view digits, unsigned base, DWORD max)
{
    if (digits.empty())
        return 0;
    DWORD value = 0;
    for (const char ch : digits)
    {
        unsigned digit = 0;
        if (ch >= '0' && ch <= '9')
            digit = static_cast<unsigned>(ch - '0');
        else if (ch >= 'a' && ch <= 'f')
            digit = static_cast<unsigned>(10 + (ch - 'a'));
        else
            return 0;
        if (digit >= base)
            return 0;
        value = value * base + digit;
        if (value > max)
            return 0;
    }
    return value;
}

inline DWORD ParseKeyToken(const std::string &token)
{
    if (token.size() == 1)
    {
        const char ch = token[0];
        if (ch >= 'a' && ch <= 'z')
            return static_cast<DWORD>('A' + (ch - 'a'));
        if (ch >= '0' && ch <= '9')
            return static_cast<DWORD>(ch);
    }
    if (token.size() >= 2 && token[0] == 'f')
    {
        if (const DWORD number = ParseNumber(std::string_view(token).substr(1), 10, 24))
            return VK_F1 + number - 1;
    }
    for (const NamedKey &key : kNamedKeys)
    {
        if (token == key.name)
            return key.vk;
    }
    if (token.rfind("0x", 0) == 0)
        return ParseNumber(std::string_view(token).substr(2), 16, 0xFE);
    return 0;
}

inline std::uint8_t ParseModifierToken(const std::string &token)
{
    if (token == "ctrl" || token == "control")
        return kCustomModCtrl;
    if (token == "alt")
        return kCustomModAlt;
    if (token == "shift")
        return kCustomModShift;
    if (token == "win")
        return kCustomModWin;
    return 0;
}

// 不能当主键的键，带不带修饰键都不行。
inline bool IsForbiddenKey(DWORD vk)
{
    switch (vk)
    {
    case VK_SHIFT:
    case VK_CONTROL:
    case VK_MENU:
    // 左侧修饰键要留给组合键与中英切换。
    case VK_LSHIFT:
    case VK_LCONTROL:
    case VK_LMENU:
    case VK_LWIN:
    // 吃掉 CapsLock 会让 Server 与系统记的大写锁定状态不一致。
    case VK_CAPITAL:
    // Esc 固定用来取消录音。
    case VK_ESCAPE:
    case VK_PROCESSKEY:
    case VK_PACKET:
        return true;
    default:
        // 鼠标键不经过键盘钩子。
        return vk <= VK_XBUTTON2;
    }
}

// 打字用不到、可以不带修饰键单独使用的键。
inline bool WorksAlone(DWORD vk)
{
    switch (vk)
    {
    case VK_PAUSE:
    case VK_SCROLL:
    case VK_SNAPSHOT:
    case VK_INSERT:
    case VK_RCONTROL:
    case VK_RMENU:
    case VK_RSHIFT:
    case VK_RWIN:
        return true;
    default:
        return (vk >= VK_F1 && vk <= VK_F24) || (vk >= VK_BROWSER_BACK && vk <= VK_LAUNCH_APP2);
    }
}
} // namespace custom_hotkey_detail

// 写法不认识或不允许使用时返回无效值。
inline ParsedCustomHotkey ParseCustomHotkey(std::string_view spec)
{
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= spec.size())
    {
        const std::size_t plus = spec.find('+', start);
        const std::size_t end = plus == std::string_view::npos ? spec.size() : plus;
        parts.push_back(custom_hotkey_detail::NormalizeToken(spec.substr(start, end - start)));
        if (parts.back().empty())
            return {};
        start = end + 1;
    }
    ParsedCustomHotkey parsed;
    for (std::size_t i = 0; i + 1 < parts.size(); ++i)
    {
        const std::uint8_t modifier = custom_hotkey_detail::ParseModifierToken(parts[i]);
        if (modifier == 0)
            return {};
        parsed.mods |= modifier;
    }
    const DWORD vk = custom_hotkey_detail::ParseKeyToken(parts.back());
    if (vk == 0 || custom_hotkey_detail::IsForbiddenKey(vk))
        return {};
    if (!custom_hotkey_detail::WorksAlone(vk) && (parsed.mods & (kCustomModCtrl | kCustomModAlt | kCustomModWin)) == 0)
        return {};
    parsed.vk = vk;
    return parsed;
}
} // namespace VoiceInput
