#include "../../core/candidate_traits.h"

#include <cstddef>
#include <cstdio>
#include <iterator>

namespace
{
struct Row
{
    CandidateSource source;
    const char *name;
    bool dictionary_row;
    bool guessed_sentence;
    bool online_suggestion;
    bool ordinary_slot;
    bool synthesized;
    bool mixed_insert;
};

constexpr Row kRows[] = {
    {CandidateSource::Database, "Database", true, false, false, true, false, false},
    {CandidateSource::UserDatabase, "UserDatabase", true, false, false, true, false, false},
    {CandidateSource::CloudSuggestion, "CloudSuggestion", false, false, true, false, false, false},
    {CandidateSource::AiSuggestion, "AiSuggestion", false, false, true, false, false, false},
    {CandidateSource::EnglishDictionary, "EnglishDictionary", false, false, false, false, true, false},
    {CandidateSource::QuickPhrase, "QuickPhrase", false, false, false, false, true, false},
    {CandidateSource::Emoji, "Emoji", false, false, false, false, true, true},
    {CandidateSource::Kaomoji, "Kaomoji", false, false, false, false, true, true},
    {CandidateSource::Generated, "Generated", false, true, false, true, true, false},
    {CandidateSource::Fallback, "Fallback", false, true, false, true, false, false},
    {CandidateSource::NeuralDesktop, "NeuralDesktop", false, true, false, true, false, false},
    {CandidateSource::NeuralKeyboard, "NeuralKeyboard", false, true, false, true, false, false},
    {CandidateSource::DateTime, "DateTime", false, false, false, false, true, true},
    {CandidateSource::Collocation, "Collocation", false, true, false, true, false, false},
    {CandidateSource::Symbol, "Symbol", false, false, false, false, true, true},
};

static_assert(std::size(kRows) == static_cast<std::size_t>(CandidateSource::Symbol) + 1);

bool check(const Row &row, const char *question, bool actual, bool expected)
{
    if (actual == expected)
        return true;
    std::fprintf(stderr, "%s: %s expected %d, got %d\n", row.name, question, expected, actual);
    return false;
}
} // namespace

int main()
{
    bool passed = true;
    for (std::size_t index = 0; index < std::size(kRows); ++index)
    {
        const Row &row = kRows[index];
        passed &= check(row, "listed in declaration order", static_cast<std::size_t>(row.source) == index, true);
        passed &= check(row, "dictionary row", is_dictionary_row_source(row.source), row.dictionary_row);
        passed &= check(row, "guessed sentence", is_guessed_sentence_source(row.source), row.guessed_sentence);
        passed &= check(row, "online suggestion", is_online_suggestion_source(row.source), row.online_suggestion);
        passed &= check(row, "ordinary slot", takes_ordinary_slot_source(row.source), row.ordinary_slot);
        passed &= check(row, "synthesized", is_synthesized_source(row.source), row.synthesized);
        passed &= check(row, "mixed insert", is_mixed_insert_source(row.source), row.mixed_insert);
    }
    return passed ? 0 : 1;
}
