#include "../src/Key/CharacterWidthFollowsLanguage.h"

#include <iostream>

int main()
{
    using FanyCharacterWidthFollowsLanguage::WidthModeForLanguage;
    // Off: leave whatever the user chose; on: CJK input is fullwidth and English is halfwidth.
    if (WidthModeForLanguage(false, true) != -1 || WidthModeForLanguage(false, false) != -1)
    {
        std::cerr << "disabled setting must not change the width\n";
        return 1;
    }
    if (WidthModeForLanguage(true, true) != 1 || WidthModeForLanguage(true, false) != 0)
    {
        std::cerr << "enabled setting must follow the IME language mode\n";
        return 2;
    }
    return 0;
}
