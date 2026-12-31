#pragma once

#include "config/ime_config.h"

#include "voice-input/voice_custom_hotkey.h"
#include <windows.h>

#include <atomic>
#include <cstdint>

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
    // 主键被吃掉后，前台软件只看到修饰键单独按下又松开，会当成「单按 Alt / Win / Shift」去打开菜单、开始菜单或
    // 切换语言。为真时钩子补发一个没有含义的键把它们隔开。
    bool mask_modifiers = false;
};

class HotkeyState
{
  public:
    HotkeyDecision OnKey(DWORD vk, bool down, bool up, const VoiceInputConfig &config, bool recording, bool ime_active)
    {
        const HoldShortcut active_before = active_hold_.load();
        const ParsedCustomHotkey custom_hold = ParseCustomHotkey(config.custom_hotkey_hold);
        const ParsedCustomHotkey custom_toggle = ParseCustomHotkey(config.custom_hotkey_toggle);
        const bool hold_key_was_down = custom_hold_;
        TrackModifiers(vk, down, up, custom_hold);

        // 点按键触发过的那一次按下，连同长按产生的重复按下和最后的抬起都要吃掉；中途切走输入法或改了设置也一样。
        if (vk == consumed_toggle_vk_.load())
        {
            if (up)
            {
                consumed_toggle_vk_ = 0;
                custom_toggle_ = false;
            }
            return {HotkeyAction::None, true};
        }
        bool toggle_pressed = false;
        if (custom_toggle.valid() && vk == custom_toggle.vk)
        {
            if (down)
                toggle_pressed = !custom_toggle_.exchange(true);
            else if (up)
                custom_toggle_ = false;
        }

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

        if (toggle_pressed && PressedMods(vk) == custom_toggle.mods)
        {
            consumed_toggle_vk_ = vk;
            return {HotkeyAction::ToggleRecording, true, custom_toggle.mods != 0};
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
        bool mask_modifiers = false;
        if (active_before == HoldShortcut::None && down)
        {
            const HoldShortcut shortcut = ShortcutStartedBy(vk, config, custom_hold, hold_key_was_down);
            if (shortcut != HoldShortcut::None)
            {
                Activate(shortcut, custom_hold);
                action = HotkeyAction::StartHold;
                mask_modifiers = shortcut == HoldShortcut::Custom && custom_hold.mods != 0;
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

        // 自定义长按键本身就是 Space（如 Ctrl+Space）时，它不再兼作锁定键。
        if (vk == VK_SPACE && active_hold_.load() != HoldShortcut::None && active_custom_hold_vk_.load() != VK_SPACE &&
            config.hotkey_hold_space_lock)
            return {down ? HotkeyAction::RequestLock : action, true};

        // 组合键按书写顺序触发（先 Ctrl，后 Win/RAlt），只屏蔽第二个键的完整
        // 按下/抬起周期。这样既不会打开开始菜单或触发 Alt 行为，也不会制造粘键。
        return {action, ConsumeSuppressedKey(vk, up), mask_modifiers};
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
        consumed_toggle_vk_ = 0;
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

    bool WinPressed() const
    {
        return lwin_ || rwin_;
    }

    // 按着的修饰键，不算主键自己（主键可以是右侧修饰键）。AltGr 布局上按右 Alt 会附带一个左 Ctrl，也不算。
    std::uint8_t PressedMods(DWORD main_vk) const
    {
        std::uint8_t mods = 0;
        if ((lctrl_ && main_vk != VK_RMENU) || (rctrl_ && main_vk != VK_RCONTROL))
            mods |= kCustomModCtrl;
        if (lalt_ || (ralt_ && main_vk != VK_RMENU))
            mods |= kCustomModAlt;
        if (lshift_ || (rshift_ && main_vk != VK_RSHIFT))
            mods |= kCustomModShift;
        if (lwin_ || (rwin_ && main_vk != VK_RWIN))
            mods |= kCustomModWin;
        return mods;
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
            // 开始时修饰键要一个不多一个不少；录音途中多按了别的修饰键不算松手。
            return custom_hold_ && (PressedMods(active_custom_hold_vk_.load()) & active_custom_hold_mods_.load()) ==
                                       active_custom_hold_mods_.load();
        default:
            return false;
        }
    }

    HoldShortcut ShortcutStartedBy(DWORD vk, const VoiceInputConfig &config, const ParsedCustomHotkey &custom_hold,
                                   bool hold_key_was_down) const
    {
        if (custom_hold.valid() && vk == custom_hold.vk && !hold_key_was_down && PressedMods(vk) == custom_hold.mods)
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
    std::atomic<DWORD> consumed_toggle_vk_{0};
    std::atomic<bool> suppress_ralt_{false};
    std::atomic<bool> suppress_win_{false};
    std::atomic<DWORD> suppress_custom_vk_{0};
    std::atomic<DWORD> active_custom_hold_vk_{0};
    std::atomic<std::uint8_t> active_custom_hold_mods_{0};
    std::atomic<HoldShortcut> active_hold_{HoldShortcut::None};
};
} // namespace VoiceInput
