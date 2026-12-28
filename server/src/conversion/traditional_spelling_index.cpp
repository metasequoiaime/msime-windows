#include "traditional_spelling_index.h"

#include "chinese_converter.h"
#include "opencc_character_tables.h"

#include <windows.h>

namespace ChineseConverter
{
namespace
{
constexpr UINT kBig5CodePage = 950;

bool IsBig5Character(const std::string &character)
{
    wchar_t wide[2];
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, character.data(),
                                           static_cast<int>(character.size()), wide, 2);
    if (length != 1)
        return false;
    char encoded[2];
    BOOL used_default_character = FALSE;
    return WideCharToMultiByte(kBig5CodePage, WC_NO_BEST_FIT_CHARS, wide, length, encoded, 2, nullptr,
                               &used_default_character) > 0 &&
           !used_default_character;
}

class OpenCcIndex final : public TraditionalSpellingIndex
{
  public:
    TraditionalForms FormsOf(const std::string &simplified) const override
    {
        return ToTraditionalForms(simplified);
    }

    std::vector<std::string> CharacterTableSpellingsOf(const std::string &character) const override
    {
        return WithoutOtherIndependentSimplifiedCharacters(character, CharacterTableSpellings(character),
                                                           IsIndependentSimplifiedCharacter);
    }

    bool IsSimplifiedSpelling(const std::string &text) const override
    {
        return ChineseConverter::IsSimplifiedSpelling(text);
    }

    std::string PreferredWordOf(const std::string &spelling) const override
    {
        if (!IsSingleUtf8CodePoint(spelling))
            return {};
        const std::string simplified = TraditionalToSimplifiedCharacter(spelling);
        return simplified.empty() ? spelling : simplified;
    }

    bool IsAlsoTraditionalForm(const std::string &character) const override
    {
        return IsSingleUtf8CodePoint(character) &&
               (IsBig5Character(character) || !TraditionalToSimplifiedCharacter(character).empty());
    }
};
} // namespace

const TraditionalSpellingIndex &OpenCcTraditionalSpellingIndex()
{
    static const OpenCcIndex index;
    return index;
}
} // namespace ChineseConverter
