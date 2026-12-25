#pragma once

class ModifierClickWatch
{
  public:
    template <typename AsyncKeyState, typename ThreadKeyState>
    void Begin(AsyncKeyState &&asyncKeyState, ThreadKeyState &&threadKeyState)
    {
        _clicked = (ReadMouseButtons(asyncKeyState) & kHeldNow) != 0;
        _toggles = ReadToggles(threadKeyState);
    }

    template <typename AsyncKeyState, typename ThreadKeyState>
    bool Clicked(AsyncKeyState &&asyncKeyState, ThreadKeyState &&threadKeyState)
    {
        if ((ReadMouseButtons(asyncKeyState) & (kHeldNow | kPressedSinceLastRead)) != 0 ||
            ReadToggles(threadKeyState) != _toggles)
        {
            _clicked = true;
        }
        return _clicked;
    }

  private:
    static constexpr int kHeldNow = 0x8000;
    static constexpr int kPressedSinceLastRead = 0x0001;
    static constexpr int kToggled = 0x0001;
    static constexpr int kMouseButtons[] = {0x01, 0x02, 0x04, 0x05, 0x06};

    template <typename KeyState> static int ReadMouseButtons(KeyState &keyState)
    {
        int combined = 0;
        for (const int button : kMouseButtons)
        {
            combined |= keyState(button);
        }
        return combined;
    }

    template <typename KeyState> static int ReadToggles(KeyState &keyState)
    {
        int toggles = 0;
        for (const int button : kMouseButtons)
        {
            toggles = (toggles << 1) | (keyState(button) & kToggled);
        }
        return toggles;
    }

    bool _clicked = false;
    int _toggles = 0;
};
