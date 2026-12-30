#include "tests/includes/test_framework.h"
#include "voice-input/voice_hotkey_state.h"

#include <string>

namespace
{
using VoiceInput::HotkeyAction;
using VoiceInput::HotkeyDecision;
using VoiceInput::ParseCustomHotkey;

struct Keys
{
    VoiceInputConfig config;
    VoiceInput::HotkeyState state;
    bool ime_active = true;

    Keys(const std::string &hold, const std::string &toggle)
    {
        config.custom_hotkey_hold = hold;
        config.custom_hotkey_toggle = toggle;
        config.hotkey_ralt = false;
        config.hotkey_ctrl_f9 = false;
        config.hotkey_hold_space_lock = true;
    }
    HotkeyDecision Down(DWORD vk)
    {
        return state.OnKey(vk, true, false, config, false, ime_active);
    }
    HotkeyDecision Up(DWORD vk)
    {
        return state.OnKey(vk, false, true, config, false, ime_active);
    }
};

bool Is(const HotkeyDecision &decision, HotkeyAction action, bool swallow)
{
    return decision.action == action && decision.swallow == swallow;
}
} // namespace

TEST_CASE(voice_custom_hotkey_accepts_only_keys_that_leave_typing_alone)
{
    const auto combo = ParseCustomHotkey("ctrl + Alt+s");
    REQUIRE(combo.valid() && combo.vk == 'S');
    REQUIRE(combo.mods == (VoiceInput::kCustomModCtrl | VoiceInput::kCustomModAlt));
    REQUIRE(ParseCustomHotkey("F24").vk == VK_F24);
    REQUIRE(ParseCustomHotkey("Ctrl+-").vk == VK_OEM_MINUS);
    REQUIRE(ParseCustomHotkey("0x71").vk == VK_F2);
    REQUIRE(ParseCustomHotkey("scroll-lock").vk == VK_SCROLL);
    for (const char *accepted :
         {"F2", "RCtrl", "RAlt", "RShift", "RWin", "Pause", "Insert", "Win+H", "Alt+Space", "0xB3"})
        REQUIRE(ParseCustomHotkey(accepted).valid());
    for (const char *rejected :
         {"",      " ",        "+",     "S",           "Shift+S",  "Space",   "Enter",     "Delete", "Ctrl",
          "Ctrl+", "Ctrl+Alt", "LCtrl", "Ctrl+LShift", "CapsLock", "Esc",     "Ctrl+0x1B", "F0",     "F25",
          "0x01",  "0x11",     "0xE7",  "0xFF",        "0x141",    "Hyper+S", "S+Ctrl"})
        REQUIRE(!ParseCustomHotkey(rejected).valid());
}

TEST_CASE(voice_custom_hold_starts_on_exact_modifiers_and_stops_on_release)
{
    Keys keys("Ctrl+Alt+S", "");
    keys.Down(VK_LCONTROL);
    REQUIRE(Is(keys.Down('S'), HotkeyAction::None, false));
    keys.Up('S');
    keys.Down(VK_LMENU);
    keys.Down(VK_LSHIFT);
    REQUIRE(Is(keys.Down('S'), HotkeyAction::None, false));
    keys.Up('S');
    keys.Up(VK_LSHIFT);

    const auto started = keys.Down('S');
    REQUIRE(Is(started, HotkeyAction::StartHold, true) && started.mask_modifiers);
    REQUIRE(Is(keys.Down('S'), HotkeyAction::None, true));
    // 先松修饰键也算松手；主键剩下的重复按下和抬起仍要吃掉。
    REQUIRE(Is(keys.Up(VK_LMENU), HotkeyAction::ReleaseHold, false));
    REQUIRE(Is(keys.Down('S'), HotkeyAction::None, true));
    REQUIRE(Is(keys.Up('S'), HotkeyAction::None, true));
    keys.Up(VK_LCONTROL);
    REQUIRE(Is(keys.Down('S'), HotkeyAction::None, false));
}

TEST_CASE(voice_custom_hold_works_with_a_lone_right_modifier_and_with_space)
{
    Keys modifier("RCtrl", "");
    const auto started = modifier.Down(VK_RCONTROL);
    REQUIRE(Is(started, HotkeyAction::StartHold, true) && !started.mask_modifiers);
    REQUIRE(Is(modifier.Down(VK_SPACE), HotkeyAction::RequestLock, true));
    REQUIRE(Is(modifier.Up(VK_RCONTROL), HotkeyAction::ReleaseHold, true));

    // AltGr 布局上右 Alt 带着一个左 Ctrl。
    Keys alt_gr("RAlt", "");
    alt_gr.Down(VK_LCONTROL);
    REQUIRE(Is(alt_gr.Down(VK_RMENU), HotkeyAction::StartHold, true));

    Keys space("Ctrl+Space", "");
    space.Down(VK_LCONTROL);
    REQUIRE(Is(space.Down(VK_SPACE), HotkeyAction::StartHold, true));
    REQUIRE(Is(space.Down(VK_SPACE), HotkeyAction::None, true));
    REQUIRE(Is(space.Up(VK_SPACE), HotkeyAction::ReleaseHold, true));
}

TEST_CASE(voice_custom_toggle_fires_once_per_press_and_never_leaks_the_key)
{
    Keys keys("", "Ctrl+Shift+V");
    keys.Down(VK_LCONTROL);
    REQUIRE(Is(keys.Down('V'), HotkeyAction::None, false));
    keys.Up('V');
    keys.Down(VK_LSHIFT);
    const auto toggled = keys.Down('V');
    REQUIRE(Is(toggled, HotkeyAction::ToggleRecording, true) && toggled.mask_modifiers);
    REQUIRE(Is(keys.Down('V'), HotkeyAction::None, true));
    // 按着时切走输入法，抬起仍要吃掉，回来后还能再触发。
    keys.ime_active = false;
    REQUIRE(Is(keys.Up('V'), HotkeyAction::None, true));
    REQUIRE(Is(keys.Down('V'), HotkeyAction::None, false));
    keys.Up('V');
    keys.ime_active = true;
    REQUIRE(Is(keys.Down('V'), HotkeyAction::ToggleRecording, true));
}
