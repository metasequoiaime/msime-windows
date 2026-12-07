#pragma once
#include "romaji_preedit.h"
#include <cstdint>

namespace japanese
{
// Windows Set 1 make codes. The JIS ろ and yen keys have separate physical positions.
constexpr wchar_t JisKanaKey(unsigned scan, bool shift)
{
    constexpr std::wstring_view top = L"ぬふあうえおやゆよわほへ";
    constexpr std::wstring_view shifted_top = L"ぬふぁぅぇぉゃゅょをほを";
    constexpr std::wstring_view upper = L"たていすかんなにらせ゛゜";
    constexpr std::wstring_view middle = L"ちとしはきくまのりれけ";
    constexpr std::wstring_view lower = L"つさそひこみもねるめ";
    constexpr std::wstring_view shifted_lower = L"っさそひこみも、。・";
    if (scan >= 0x02 && scan <= 0x0d)
        return (shift ? shifted_top : top)[scan - 2];
    if (scan >= 0x10 && scan <= 0x1b)
        return shift && scan == 0x12 ? L'ぃ' : shift && scan == 0x1b ? L'「' : upper[scan - 0x10];
    if (scan >= 0x1e && scan <= 0x28)
        return middle[scan - 0x1e];
    if (scan >= 0x2c && scan <= 0x35)
        return (shift ? shifted_lower : lower)[scan - 0x2c];
    if (scan == 0x2b)
        return shift ? L'」' : L'む';
    if (scan == 0x73)
        return L'ろ';
    return scan == 0x7d ? L'ー' : 0;
}

constexpr bool JisMark(wchar_t kana)
{
    return kana == L'、' || kana == L'。' || kana == L'・' || kana == L'「' || kana == L'」';
}

constexpr bool JisEditKey(unsigned key)
{
    return key == 0x08 || key == 0x2e || key == 0x25 || key == 0x27;
}

RomajiPreedit FormatKanaPreedit(std::string_view raw, bool temporary, std::wstring_view selected = {},
                                bool edit_by_kana = false);

// raw and caret use the engine's original roman spelling, without the temporary R.
// Returns a standalone voicing mark if it cannot combine with the preceding kana.
wchar_t EditJisKana(std::string &raw, std::size_t &caret, unsigned key, wchar_t kana);
} // namespace japanese
