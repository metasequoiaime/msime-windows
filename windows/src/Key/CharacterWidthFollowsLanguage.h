#pragma once

// input.fullwidth_follows_language: restore the user's remembered width for
// Chinese or Japanese. English always uses halfwidth. -1 means "leave the
// user's current width untouched" (the setting is off).
namespace FanyCharacterWidthFollowsLanguage
{
inline constexpr int WidthModeForLanguage(bool enabled, bool imeOpen, bool japanese, bool chineseFullwidth,
                                          bool japaneseFullwidth)
{
    if (!enabled)
        return -1;
    if (!imeOpen)
        return 0;
    return japanese ? (japaneseFullwidth ? 1 : 0) : (chineseFullwidth ? 1 : 0);
}
} // namespace FanyCharacterWidthFollowsLanguage
