#pragma once

#include <Windows.h>

// Whether RegisterHotKey refuses the chord because somebody already holds it. The trial registration is dropped at
// once; hotkeys are matched only after low-level hooks return, so calling this from the keyboard hook cannot turn the
// key being processed into a WM_HOTKEY of our own.
inline bool IsHotKeyClaimed(UINT modifiers, UINT vk)
{
    constexpr int kProbeId = 0x4D53;
    if (RegisterHotKey(nullptr, kProbeId, modifiers, vk))
    {
        UnregisterHotKey(nullptr, kProbeId);
        return false;
    }
    return GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED;
}
