#pragma once

#include "config/ime_config.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace VoiceInput
{
enum class HoldShortcut
{
    None,
    RAlt,
    CtrlWin,
    RCtrlRAlt,
    Custom
};

enum class HotkeyAction
{
    None,
    CancelRecording,
    ToggleRecording,
    StartHold,
    ReleaseHold,
    RequestLock
};

struct HotkeyDecision
{
    HotkeyAction action = HotkeyAction::None;
    bool swallow = false;
};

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
};

inline std::string NormalizeHotkeyToken(std::string_view token)
{
    std::string out;
    out.reserve(token.size());
    for (char ch : token)
    {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '_' || ch == '-')
            continue;
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
        out.push_back(ch);
    }
    return out;
}

inline DWORD ParseVirtualKeyToken(const std::string &tok)
{
    if (tok.empty())
        return 0;
    if (tok.size() == 1)
    {
        const char ch = tok[0];
        if (ch >= 'a' && ch <= 'z')
            return static_cast<DWORD>('A' + (ch - 'a'));
        if (ch >= '0' && ch <= '9')
            return static_cast<DWORD>(ch);
        switch (ch)
        {
        case '`':
        case '~':
            return VK_OEM_3;
        case '=':
            return VK_OEM_PLUS;
        case '[':
            return VK_OEM_4;
        case ']':
            return VK_OEM_6;
        case '\\':
            return VK_OEM_5;
        case ';':
            return VK_OEM_1;
        case '\'':
            return VK_OEM_7;
        case ',':
            return VK_OEM_COMMA;
        case '.':
            return VK_OEM_PERIOD;
        case '/':
            return VK_OEM_2;
        default:
            break;
        }
    }
    if (tok[0] == 'f' && tok.size() >= 2 && tok.size() <= 3)
    {
        int num = 0;
        bool all_digits = true;
        for (size_t i = 1; i < tok.size(); ++i)
        {
            if (tok[i] < '0' || tok[i] > '9')
            {
                all_digits = false;
                break;
            }
            num = num * 10 + (tok[i] - '0');
        }
        if (all_digits && num >= 1 && num <= 24)
            return static_cast<DWORD>(VK_F1 + (num - 1));
    }
    if (tok == "space")
        return VK_SPACE;
    if (tok == "tab")
        return VK_TAB;
    if (tok == "enter" || tok == "return")
        return VK_RETURN;
    if (tok == "caps" || tok == "capslock")
        return VK_CAPITAL;
    if (tok == "ins" || tok == "insert")
        return VK_INSERT;
    if (tok == "del" || tok == "delete")
        return VK_DELETE;
    if (tok == "home")
        return VK_HOME;
    if (tok == "end")
        return VK_END;
    if (tok == "pgup" || tok == "pageup")
        return VK_PRIOR;
    if (tok == "pgdn" || tok == "pagedown")
        return VK_NEXT;
    if (tok == "pause")
        return VK_PAUSE;
    if (tok == "scrolllock" || tok == "scrlk")
        return VK_SCROLL;
    if (tok == "printscreen" || tok == "prtsc")
        return VK_SNAPSHOT;
    if (tok == "backtick" || tok == "grave" || tok == "tilde")
        return VK_OEM_3;
    if (tok == "minus")
        return VK_OEM_MINUS;
    if (tok == "equal" || tok == "plus")
        return VK_OEM_PLUS;
    if (tok == "lbracket" || tok == "leftbracket")
        return VK_OEM_4;
    if (tok == "rbracket" || tok == "rightbracket")
        return VK_OEM_6;
    if (tok == "backslash")
        return VK_OEM_5;
    if (tok == "semicolon")
        return VK_OEM_1;
    if (tok == "quote" || tok == "apostrophe")
        return VK_OEM_7;
    if (tok == "comma")
        return VK_OEM_COMMA;
    if (tok == "period" || tok == "dot")
        return VK_OEM_PERIOD;
    if (tok == "slash")
        return VK_OEM_2;
    if (tok == "lctrl")
        return VK_LCONTROL;
    if (tok == "rctrl")
        return VK_RCONTROL;
    if (tok == "lalt")
        return VK_LMENU;
    if (tok == "ralt")
        return VK_RMENU;
    if (tok == "lshift")
        return VK_LSHIFT;
    if (tok == "rshift")
        return VK_RSHIFT;
    if (tok == "lwin")
        return VK_LWIN;
    if (tok == "rwin")
        return VK_RWIN;
    if (tok.rfind("0x", 0) == 0 || tok.rfind("vk0x", 0) == 0)
    {
        const size_t start = tok[0] == 'v' ? 4 : 2;
        if (start >= tok.size())
            return 0;
        unsigned long val = 0;
        for (size_t i = start; i < tok.size(); ++i)
        {
            const char c = tok[i];
            unsigned digit = 0;
            if (c >= '0' && c <= '9')
                digit = static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f')
                digit = static_cast<unsigned>(10 + (c - 'a'));
            else
                return 0;
            val = (val << 4) | digit;
            if (val > 0xFF)
                return 0;
        }
        return static_cast<DWORD>(val);
    }
    return 0;
}

inline ParsedCustomHotkey ParseCustomHotkey(const std::string &spec)
{
    ParsedCustomHotkey parsed;
    if (spec.empty())
        return parsed;
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= spec.size())
    {
        const size_t plus = spec.find('+', start);
        const std::string_view raw = plus == std::string::npos ? std::string_view(spec).substr(start)
                                                               : std::string_view(spec).substr(start, plus - start);
        const std::string tok = NormalizeHotkeyToken(raw);
        if (!tok.empty())
            parts.push_back(tok);
        if (plus == std::string::npos)
            break;
        start = plus + 1;
    }
    if (parts.empty())
        return parsed;
    for (size_t i = 0; i + 1 < parts.size(); ++i)
    {
        const std::string &m = parts[i];
        if (m == "ctrl" || m == "control")
            parsed.mods |= kCustomModCtrl;
        else if (m == "alt" || m == "menu")
            parsed.mods |= kCustomModAlt;
        else if (m == "shift")
            parsed.mods |= kCustomModShift;
        else if (m == "win" || m == "meta" || m == "super")
            parsed.mods |= kCustomModWin;
        else
            return {};
    }
    parsed.vk = ParseVirtualKeyToken(parts.back());
    return parsed;
}

class HotkeyState
{
  public:
    HotkeyDecision OnKey(DWORD vk, bool down, bool up, const VoiceInputConfig &config, bool recording, bool ime_active)
    {
        const HoldShortcut active_before = active_hold_.load();
        const ParsedCustomHotkey custom_hold = ParseCustomHotkey(config.custom_hotkey_hold);
        const ParsedCustomHotkey custom_toggle = ParseCustomHotkey(config.custom_hotkey_toggle);
        TrackModifiers(vk, down, up, custom_hold);

        // 录音期间即使 TIP 已经失去激活，也必须还能用 Esc 收掉这次录音。提示条是
        // HWND_TOPMOST 的独立窗口，不随输入法激活状态消失；而长按热键的松手事件在
        // 切走输入法时就收不到了（下面的 !ime_active 分支会把它直接放行），
        // 这时 Esc 是唯一的兜底。
        if (vk == VK_ESCAPE && recording)
            return {down ? HotkeyAction::CancelRecording : HotkeyAction::None, true};

        if (!ime_active)
        {
            // A shortcut key-down already consumed while this TIP was active must
            // keep its matching key-up consumed, even if the user switches IMEs.
            return {HotkeyAction::None, ConsumeSuppressedKey(vk, up)};
        }

        if (custom_toggle.valid() && vk == custom_toggle.vk)
        {
            if (down && !custom_toggle_.exchange(true) && CustomModsSatisfied(custom_toggle.mods))
            {
                custom_toggle_consumed_ = true;
                return {HotkeyAction::ToggleRecording, true};
            }
            if (up)
            {
                custom_toggle_ = false;
                if (custom_toggle_consumed_.exchange(false))
                    return {HotkeyAction::None, true};
            }
        }

        if (vk == VK_F9 && config.hotkey_ctrl_f9)
        {
            if (down && !f9_.exchange(true) && CtrlPressed())
            {
                ctrl_f9_consumed_ = true;
                return {HotkeyAction::ToggleRecording, true};
            }
            if (up)
            {
                f9_ = false;
                if (ctrl_f9_consumed_.exchange(false))
                    return {HotkeyAction::None, true};
            }
        }
        else if (vk == VK_F9 && up)
        {
            f9_ = false;
            ctrl_f9_consumed_ = false;
        }

        HotkeyAction action = HotkeyAction::None;
        if (active_before == HoldShortcut::None && down)
        {
            const HoldShortcut shortcut = ShortcutStartedBy(vk, config, custom_hold);
            if (shortcut != HoldShortcut::None)
            {
                Activate(shortcut, custom_hold);
                action = HotkeyAction::StartHold;
            }
        }
        else if (active_before != HoldShortcut::None && up && !IsHeld(active_before))
        {
            if (active_before == HoldShortcut::Custom)
            {
                active_custom_hold_vk_ = 0;
                active_custom_hold_mods_ = 0;
            }
            active_hold_ = HoldShortcut::None;
            action = HotkeyAction::ReleaseHold;
        }

        if (vk == VK_SPACE && active_hold_.load() != HoldShortcut::None && config.hotkey_hold_space_lock)
            return {down ? HotkeyAction::RequestLock : action, true};

        // 组合键按书写顺序触发（先 Ctrl，后 Win/RAlt），只屏蔽第二个键的完整
        // 按下/抬起周期。这样既不会打开开始菜单或触发 Alt 行为，也不会制造粘键。
        return {action, ConsumeSuppressedKey(vk, up)};
    }

    bool SuppressingRAlt() const
    {
        return suppress_ralt_;
    }

    bool HasActiveHold() const
    {
        return active_hold_.load() != HoldShortcut::None;
    }

    void ForgetActiveHold()
    {
        active_hold_ = HoldShortcut::None;
        active_custom_hold_vk_ = 0;
        active_custom_hold_mods_ = 0;
    }

    void Reset()
    {
        lalt_ = false;
        ralt_ = false;
        lctrl_ = false;
        rctrl_ = false;
        lshift_ = false;
        rshift_ = false;
        lwin_ = false;
        rwin_ = false;
        f9_ = false;
        ctrl_f9_consumed_ = false;
        custom_hold_ = false;
        custom_toggle_ = false;
        custom_toggle_consumed_ = false;
        suppress_ralt_ = false;
        suppress_win_ = false;
        suppress_custom_vk_ = 0;
        active_custom_hold_vk_ = 0;
        active_custom_hold_mods_ = 0;
        active_hold_ = HoldShortcut::None;
    }

  private:
    static bool IsWinKey(DWORD vk)
    {
        return vk == VK_LWIN || vk == VK_RWIN;
    }

    static void Track(std::atomic<bool> &key, bool down, bool up)
    {
        if (down)
            key = true;
        else if (up)
            key = false;
    }

    void TrackModifiers(DWORD vk, bool down, bool up, const ParsedCustomHotkey &custom_hold)
    {
        if (vk == VK_LCONTROL || vk == VK_RCONTROL)
            Track(vk == VK_LCONTROL ? lctrl_ : rctrl_, down, up);
        else if (IsWinKey(vk))
            Track(vk == VK_LWIN ? lwin_ : rwin_, down, up);
        else if (vk == VK_LMENU || vk == VK_RMENU)
            Track(vk == VK_LMENU ? lalt_ : ralt_, down, up);
        else if (vk == VK_LSHIFT || vk == VK_RSHIFT)
            Track(vk == VK_LSHIFT ? lshift_ : rshift_, down, up);

        if (custom_hold.valid() && vk == custom_hold.vk)
            Track(custom_hold_, down, up);
        else if (active_custom_hold_vk_.load() != 0 && vk == active_custom_hold_vk_.load() && up)
            custom_hold_ = false;
    }

    bool CtrlPressed() const
    {
        return lctrl_ || rctrl_;
    }

    bool AltPressed() const
    {
        return lalt_ || ralt_;
    }

    bool ShiftPressed() const
    {
        return lshift_ || rshift_;
    }

    bool WinPressed() const
    {
        return lwin_ || rwin_;
    }

    bool CustomModsSatisfied(std::uint8_t mods) const
    {
        if ((mods & kCustomModCtrl) && !CtrlPressed())
            return false;
        if ((mods & kCustomModAlt) && !AltPressed())
            return false;
        if ((mods & kCustomModShift) && !ShiftPressed())
            return false;
        if ((mods & kCustomModWin) && !WinPressed())
            return false;
        return true;
    }

    bool IsHeld(HoldShortcut shortcut) const
    {
        switch (shortcut)
        {
        case HoldShortcut::RAlt:
            return ralt_;
        case HoldShortcut::CtrlWin:
            return CtrlPressed() && WinPressed();
        case HoldShortcut::RCtrlRAlt:
            return rctrl_ && ralt_;
        case HoldShortcut::Custom:
            return custom_hold_ && CustomModsSatisfied(active_custom_hold_mods_.load());
        default:
            return false;
        }
    }

    HoldShortcut ShortcutStartedBy(DWORD vk, const VoiceInputConfig &config,
                                   const ParsedCustomHotkey &custom_hold) const
    {
        if (custom_hold.valid() && vk == custom_hold.vk && CustomModsSatisfied(custom_hold.mods))
            return HoldShortcut::Custom;
        if (config.hotkey_rctrl_ralt && vk == VK_RMENU && rctrl_)
            return HoldShortcut::RCtrlRAlt;
        if (config.hotkey_ctrl_win && IsWinKey(vk) && CtrlPressed())
            return HoldShortcut::CtrlWin;
        if (config.hotkey_ralt && vk == VK_RMENU)
            return HoldShortcut::RAlt;
        return HoldShortcut::None;
    }

    void Activate(HoldShortcut shortcut, const ParsedCustomHotkey &custom_hold)
    {
        active_hold_ = shortcut;
        if (shortcut == HoldShortcut::Custom)
        {
            active_custom_hold_vk_ = custom_hold.vk;
            active_custom_hold_mods_ = custom_hold.mods;
            suppress_custom_vk_ = custom_hold.vk;
        }
        else if (shortcut == HoldShortcut::RAlt || shortcut == HoldShortcut::RCtrlRAlt)
        {
            suppress_ralt_ = true;
        }
        else if (shortcut == HoldShortcut::CtrlWin)
        {
            suppress_win_ = true;
        }
    }

    bool ConsumeSuppressedKey(DWORD vk, bool up)
    {
        const bool suppress_custom = vk != 0 && vk == suppress_custom_vk_.load();
        const bool consumed = (vk == VK_RMENU && suppress_ralt_) || (IsWinKey(vk) && suppress_win_) || suppress_custom;
        if (up && vk == VK_RMENU)
            suppress_ralt_ = false;
        if (up && IsWinKey(vk))
            suppress_win_ = false;
        if (up && suppress_custom)
            suppress_custom_vk_ = 0;
        return consumed;
    }

    std::atomic<bool> lalt_{false};
    std::atomic<bool> ralt_{false};
    std::atomic<bool> lctrl_{false};
    std::atomic<bool> rctrl_{false};
    std::atomic<bool> lshift_{false};
    std::atomic<bool> rshift_{false};
    std::atomic<bool> lwin_{false};
    std::atomic<bool> rwin_{false};
    std::atomic<bool> f9_{false};
    std::atomic<bool> ctrl_f9_consumed_{false};
    std::atomic<bool> custom_hold_{false};
    std::atomic<bool> custom_toggle_{false};
    std::atomic<bool> custom_toggle_consumed_{false};
    std::atomic<bool> suppress_ralt_{false};
    std::atomic<bool> suppress_win_{false};
    std::atomic<DWORD> suppress_custom_vk_{0};
    std::atomic<DWORD> active_custom_hold_vk_{0};
    std::atomic<std::uint8_t> active_custom_hold_mods_{0};
    std::atomic<HoldShortcut> active_hold_{HoldShortcut::None};
};
} // namespace VoiceInput
