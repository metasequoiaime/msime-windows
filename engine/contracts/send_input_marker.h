#pragma once

#include <cstdint>

namespace FanyImeSendInputMarker
{
// dwExtraInfo of text a product panel types with SendInput(KEYEVENTF_UNICODE). The text is already
// final: the TSF DLL hands it to the application instead of composing its letters or converting its
// punctuation. Released DLLs do not know the value and classify the keys as before.
inline constexpr std::uintptr_t kFinalText = 0x4D535052u;
} // namespace FanyImeSendInputMarker
