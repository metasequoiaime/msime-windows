#pragma once

#include "config/ime_config.h"

#include <windows.h>

#include <atomic>

namespace VoiceInput
{
enum class HoldShortcut
{
    None,
    RAlt,
    CtrlWin,
    RCtrlRAlt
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

class HotkeyState
{
  public:
    HotkeyDecision OnKey(DWORD vk, bool down, bool up, const VoiceInputConfig &config, bool recording, bool ime_active)
    {
        const HoldShortcut active_before = active_hold_.load();
        TrackModifiers(vk, down, up);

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
            const HoldShortcut shortcut = ShortcutStartedBy(vk, config);
            if (shortcut != HoldShortcut::None)
            {
                Activate(shortcut);
                action = HotkeyAction::StartHold;
            }
        }
        else if (active_before != HoldShortcut::None && up && !IsHeld(active_before))
        {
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
    }

    void Reset()
    {
        ralt_ = false;
        lctrl_ = false;
        rctrl_ = false;
        lwin_ = false;
        rwin_ = false;
        f9_ = false;
        ctrl_f9_consumed_ = false;
        suppress_ralt_ = false;
        suppress_win_ = false;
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

    void TrackModifiers(DWORD vk, bool down, bool up)
    {
        if (vk == VK_LCONTROL || vk == VK_RCONTROL)
            Track(vk == VK_LCONTROL ? lctrl_ : rctrl_, down, up);
        else if (IsWinKey(vk))
            Track(vk == VK_LWIN ? lwin_ : rwin_, down, up);
        else if (vk == VK_RMENU)
            Track(ralt_, down, up);
    }

    bool CtrlPressed() const
    {
        return lctrl_ || rctrl_;
    }

    bool WinPressed() const
    {
        return lwin_ || rwin_;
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
        default:
            return false;
        }
    }

    HoldShortcut ShortcutStartedBy(DWORD vk, const VoiceInputConfig &config) const
    {
        if (config.hotkey_rctrl_ralt && vk == VK_RMENU && rctrl_)
            return HoldShortcut::RCtrlRAlt;
        if (config.hotkey_ctrl_win && IsWinKey(vk) && CtrlPressed())
            return HoldShortcut::CtrlWin;
        if (config.hotkey_ralt && vk == VK_RMENU)
            return HoldShortcut::RAlt;
        return HoldShortcut::None;
    }

    void Activate(HoldShortcut shortcut)
    {
        active_hold_ = shortcut;
        if (shortcut == HoldShortcut::RAlt || shortcut == HoldShortcut::RCtrlRAlt)
            suppress_ralt_ = true;
        else if (shortcut == HoldShortcut::CtrlWin)
            suppress_win_ = true;
    }

    bool ConsumeSuppressedKey(DWORD vk, bool up)
    {
        const bool consumed = (vk == VK_RMENU && suppress_ralt_) || (IsWinKey(vk) && suppress_win_);
        if (up && vk == VK_RMENU)
            suppress_ralt_ = false;
        if (up && IsWinKey(vk))
            suppress_win_ = false;
        return consumed;
    }

    std::atomic<bool> ralt_{false};
    std::atomic<bool> lctrl_{false};
    std::atomic<bool> rctrl_{false};
    std::atomic<bool> lwin_{false};
    std::atomic<bool> rwin_{false};
    std::atomic<bool> f9_{false};
    std::atomic<bool> ctrl_f9_consumed_{false};
    std::atomic<bool> suppress_ralt_{false};
    std::atomic<bool> suppress_win_{false};
    std::atomic<HoldShortcut> active_hold_{HoldShortcut::None};
};
} // namespace VoiceInput
