#pragma once

#include "japanese_preedit_style.h"
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace japanese
{
// Offsets in the displayed text, before the candidate window inserts its caret slot.
struct PreeditRange
{
    std::size_t start = 0;
    std::size_t length = 0;
};

struct RomajiPreedit
{
    std::wstring text;
    std::vector<std::size_t> caret;
    PreeditRange confirmed;
};

// Raw ASCII keystrokes including the visible R marker in temporary mode.
// Separators added for display never become editing or candidate boundaries.
// Positions in the displayed text include the selected word and count wchar_t units.
RomajiPreedit FormatRomajiPreedit(std::string_view raw, bool temporary, std::wstring_view selected = {});
RomajiPreedit FormatJapanesePreedit(std::string_view raw, bool temporary, std::wstring_view selected,
                                    PreeditStyle style, bool jis, bool edit_by_kana = false);
// Enter commits the kana shown by the inline kana preedit, with selected text
// first and unresolved romaji preserved. The temporary mode's display-only R
// marker and display separators are not part of the committed text.
std::wstring FormatKanaCommit(std::string_view raw, bool temporary, std::wstring_view selected = {});
// Edits the original spelling. Motion never rewrites it; a cut through a kana
// spelling rewrites only the detached pieces. The caret counts raw keystrokes.
inline constexpr std::size_t JapaneseRawCapacity = 64;
void EditRomajiUnits(std::string &raw, std::size_t &caret, unsigned key, wchar_t ch,
                     std::size_t capacity = JapaneseRawCapacity);
} // namespace japanese
