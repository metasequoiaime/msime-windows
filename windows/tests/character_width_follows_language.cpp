#include "../src/Key/CharacterWidthFollowsLanguage.h"

#include <iostream>

int main()
{
    using FanyCharacterWidthFollowsLanguage::WidthModeForLanguage;
    // Off: leave whatever the user chose.
    if (WidthModeForLanguage(false, true, false, true, true) != -1 ||
        WidthModeForLanguage(false, false, true, true, true) != -1)
    {
        std::cerr << "disabled setting must not change the width\n";
        return 1;
    }
    // On: Chinese and Japanese use their own remembered values (both default
    // halfwidth); English always uses halfwidth.
    if (WidthModeForLanguage(true, true, false, true, false) != 1 ||
        WidthModeForLanguage(true, true, false, false, true) != 0 ||
        WidthModeForLanguage(true, true, true, true, false) != 0 ||
        WidthModeForLanguage(true, true, true, false, true) != 1 ||
        WidthModeForLanguage(true, false, false, true, true) != 0 ||
        WidthModeForLanguage(true, false, true, true, true) != 0)
    {
        std::cerr << "enabled setting must restore the remembered per-language width\n";
        return 2;
    }
    return 0;
}
