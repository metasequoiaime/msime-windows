#include "traditional_spelling_index.h"

#include "chinese_converter.h"
#include "opencc_character_tables.h"

#include <algorithm>

namespace ChineseConverter
{
namespace
{
class OpenCcIndex final : public TraditionalSpellingIndex
{
  public:
    TraditionalForms FormsOf(const std::string &simplified) const override
    {
        return ToTraditionalForms(simplified);
    }

    std::vector<std::string> CharacterTableSpellingsOf(const std::string &character) const override
    {
        auto spellings = WithoutOtherIndependentSimplifiedCharacters(character, CharacterTableSpellings(character),
                                                                     IsIndependentSimplifiedCharacter);
        for (auto &traditional : CharactersSimplifiedTo(character))
        {
            if (std::find(spellings.begin(), spellings.end(), traditional) == spellings.end())
                spellings.push_back(std::move(traditional));
        }
        return spellings;
    }

    bool IsReverseOnlySpelling(const std::string &character, const std::string &spelling) const override
    {
        const auto contains = [&](const std::vector<std::string> &spellings) {
            return std::find(spellings.begin(), spellings.end(), spelling) != spellings.end();
        };
        if (!contains(CharactersSimplifiedTo(character)) || contains(CharacterTableSpellings(character)))
            return false;
        const TraditionalForms forms = ToTraditionalForms(character);
        return spelling != forms.standard && spelling != forms.taiwan && spelling != forms.hong_kong;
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
};
} // namespace

const TraditionalSpellingIndex &OpenCcTraditionalSpellingIndex()
{
    static const OpenCcIndex index;
    return index;
}
} // namespace ChineseConverter
