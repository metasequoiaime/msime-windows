#include "tests/includes/test_framework.h"
#include "window/hotkey_claim.h"
#include "window/language_switch_hotkey_policy.h"

#include <cstdint>
#include <thread>

namespace
{
constexpr std::uint32_t kSpace = 0x20;
constexpr std::uint32_t kReturn = 0x0D;

struct Keyboard
{
    FanyImeUi::LanguageSwitchHotkey hotkey;
    std::uint64_t target = 7;
    bool claimed = false;
    int asked = 0;
    int probed = 0;

    FanyImeUi::LanguageSwitchHotkey::Decision Down(std::uint32_t vk, bool ctrl, bool alt, bool shift = false,
                                                   bool win = false)
    {
        return hotkey.OnKeyDown(
            vk, {ctrl, alt, shift, win},
            [this] {
                ++asked;
                return target;
            },
            [this] {
                ++probed;
                return claimed;
            });
    }
    void Up(std::uint32_t vk)
    {
        hotkey.OnKeyUp(vk);
    }
};
} // namespace

TEST_CASE(language_switch_hotkey_toggles_the_owning_client_and_takes_the_key)
{
    Keyboard keyboard;
    const auto decision = keyboard.Down(kSpace, true, true);
    REQUIRE(decision.consume);
    REQUIRE_EQ(decision.toggle_client, std::uint64_t{7});
}

TEST_CASE(language_switch_hotkey_toggles_once_per_press_while_space_repeats)
{
    Keyboard keyboard;
    keyboard.Down(kSpace, true, true);
    for (int i = 0; i < 3; ++i)
    {
        const auto repeat = keyboard.Down(kSpace, true, true);
        REQUIRE(repeat.consume);
        REQUIRE_EQ(repeat.toggle_client, std::uint64_t{0});
    }
    keyboard.Up(kSpace);
    REQUIRE_EQ(keyboard.Down(kSpace, true, true).toggle_client, std::uint64_t{7});
}

TEST_CASE(language_switch_hotkey_leaves_the_chord_alone_without_a_target)
{
    Keyboard keyboard;
    keyboard.target = 0;
    for (int i = 0; i < 2; ++i)
    {
        const auto decision = keyboard.Down(kSpace, true, true);
        REQUIRE(!decision.consume);
        REQUIRE_EQ(decision.toggle_client, std::uint64_t{0});
    }
}

TEST_CASE(language_switch_hotkey_ignores_every_other_chord_without_looking_for_a_client)
{
    Keyboard keyboard;
    REQUIRE(!keyboard.Down(kSpace, false, false).consume);
    REQUIRE(!keyboard.Down(kSpace, true, false).consume);
    REQUIRE(!keyboard.Down(kSpace, false, true).consume);
    REQUIRE(!keyboard.Down(kSpace, true, true, true).consume);
    REQUIRE(!keyboard.Down(kSpace, true, true, false, true).consume);
    REQUIRE(!keyboard.Down(kReturn, true, true).consume);
    REQUIRE_EQ(keyboard.asked, 0);
}

TEST_CASE(language_switch_hotkey_passes_space_again_once_a_modifier_is_up)
{
    Keyboard keyboard;
    keyboard.Down(kSpace, true, true);
    REQUIRE(!keyboard.Down(kSpace, false, false).consume);
    REQUIRE_EQ(keyboard.Down(kSpace, true, true).toggle_client, std::uint64_t{7});
}

TEST_CASE(language_switch_hotkey_release_of_another_key_does_not_end_the_press)
{
    Keyboard keyboard;
    keyboard.Down(kSpace, true, true);
    keyboard.Up(kReturn);
    REQUIRE_EQ(keyboard.Down(kSpace, true, true).toggle_client, std::uint64_t{0});
}

TEST_CASE(language_switch_hotkey_yields_to_a_program_that_registered_the_chord)
{
    Keyboard keyboard;
    keyboard.claimed = true;
    for (int i = 0; i < 2; ++i)
    {
        const auto decision = keyboard.Down(kSpace, true, true);
        REQUIRE(!decision.consume);
        REQUIRE_EQ(decision.toggle_client, std::uint64_t{0});
    }
    keyboard.claimed = false;
    REQUIRE_EQ(keyboard.Down(kSpace, true, true).toggle_client, std::uint64_t{7});
}

TEST_CASE(language_switch_hotkey_probes_the_chord_only_when_it_would_take_it)
{
    Keyboard keyboard;
    keyboard.target = 0;
    keyboard.Down(kSpace, true, true);
    keyboard.Down(kSpace, true, false);
    REQUIRE_EQ(keyboard.probed, 0);
    keyboard.target = 7;
    keyboard.Down(kSpace, true, true);
    keyboard.Down(kSpace, true, true);
    REQUIRE_EQ(keyboard.probed, 1);
}

TEST_CASE(hotkey_claim_sees_a_chord_another_thread_registered)
{
    constexpr UINT modifiers = MOD_CONTROL | MOD_ALT | MOD_SHIFT;
    REQUIRE(!IsHotKeyClaimed(modifiers, VK_F23));
    bool registered = false;
    bool claimed = false;
    std::thread([&] {
        registered = RegisterHotKey(nullptr, 1, modifiers, VK_F23) != FALSE;
        std::thread([&] { claimed = IsHotKeyClaimed(modifiers, VK_F23); }).join();
        UnregisterHotKey(nullptr, 1);
    }).join();
    REQUIRE(registered);
    REQUIRE(claimed);
    REQUIRE(!IsHotKeyClaimed(modifiers, VK_F23));
}
