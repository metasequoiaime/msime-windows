#pragma once

// input.fullwidth_follows_language: choose the character-width mode from the
// active language state. -1 means "leave the user's current width untouched".
namespace FanyCharacterWidthFollowsLanguage
{
inline constexpr int WidthModeForLanguage(bool enabled, bool imeOpen)
{
    if (!enabled)
        return -1;
    return imeOpen ? 1 : 0;
}
} // namespace FanyCharacterWidthFollowsLanguage
