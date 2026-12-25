#include "Key/ModifierClickWatch.h"

#include <array>

namespace
{
struct Keyboard
{
    std::array<bool, 256> down{};
    std::array<bool, 256> pressedSinceRead{};
    std::array<bool, 256> toggled{};

    void Press(int key)
    {
        down[key] = true;
        pressedSinceRead[key] = true;
        toggled[key] = !toggled[key];
    }
    void Release(int key)
    {
        down[key] = false;
    }
    void Click(int key)
    {
        Press(key);
        Release(key);
    }
    void ClickOnAnotherThreadsWindow(int key)
    {
        pressedSinceRead[key] = true;
    }
    short Async(int key)
    {
        const int state = (down[key] ? 0x8000 : 0) | (pressedSinceRead[key] ? 1 : 0);
        pressedSinceRead[key] = false;
        return static_cast<short>(state);
    }
    short Thread(int key) const
    {
        return static_cast<short>((down[key] ? 0x8000 : 0) | (toggled[key] ? 1 : 0));
    }
};
} // namespace

int main()
{
    // Do not use assert: Release builds must execute these checks too.
    Keyboard keys;
    ModifierClickWatch watch;
    const auto async = [&keys](int key) { return keys.Async(key); };
    const auto thread = [&keys](int key) { return keys.Thread(key); };
    const auto begin = [&] { watch.Begin(async, thread); };
    const auto clicked = [&] { return watch.Clicked(async, thread); };

    for (const int button : {0x01, 0x02, 0x04, 0x05, 0x06})
    {
        keys.Click(button);
        begin();
        if (clicked())
            return 1;
        for (const int clicks : {1, 3})
        {
            begin();
            for (int i = 0; i < clicks; ++i)
                keys.Click(button);
            keys.Async(button);
            if (!clicked())
                return 2;
            if (!clicked())
                return 3;
        }
        begin();
        if (clicked())
            return 4;
        keys.ClickOnAnotherThreadsWindow(button);
        if (!clicked())
            return 5;
        if (!clicked())
            return 3;
        begin();
        keys.Press(button);
        begin();
        keys.Release(button);
        if (!clicked())
            return 6;
    }
    begin();
    keys.Click('A');
    keys.Click(0x03);
    if (clicked())
        return 7;
    return 0;
}
