#pragma once

#include <cstdint>

namespace FanyImeUi
{
class LanguageSwitchHotkey
{
  public:
    struct Modifiers
    {
        bool ctrl, alt, shift, win;
    };
    struct Decision
    {
        bool consume = false;
        std::uint64_t toggle_client = 0;
    };

    template <class Target, class Claimed>
    Decision OnKeyDown(std::uint32_t vk, Modifiers modifiers, Target &&target, Claimed &&claimed)
    {
        if (vk != kSpace)
        {
            return {};
        }
        if (!modifiers.ctrl || !modifiers.alt || modifiers.shift || modifiers.win)
        {
            taken_ = false;
            return {};
        }
        if (taken_)
        {
            return {true, 0};
        }
        const std::uint64_t client = target();
        if (client == 0 || claimed())
        {
            return {};
        }
        taken_ = true;
        return {true, client};
    }

    void OnKeyUp(std::uint32_t vk)
    {
        if (vk == kSpace)
        {
            taken_ = false;
        }
    }

  private:
    static constexpr std::uint32_t kSpace = 0x20;
    bool taken_ = false;
};
} // namespace FanyImeUi
