#include "japanese_completion.h"
#include <algorithm>
#include <iterator>
#include <unordered_map>

namespace
{
struct Transition
{
    std::string_view context;
    std::string_view next;
};

constexpr Transition kModel[] = {
#include "japanese_completion_model.inc"
};

#include "japanese_loanword_model.inc"

template <size_t N>
std::string_view Follow(const Transition (&model)[N], std::string_view text, size_t minimum, size_t max_bytes)
{
    // Training retains contexts of at most ten Unicode characters.
    const size_t start = text.size() > max_bytes ? text.size() - max_bytes : 0;
    for (size_t i = start; i + minimum <= text.size(); ++i)
    {
        if ((static_cast<unsigned char>(text[i]) & 0xc0) == 0x80)
            continue;
        const auto suffix = text.substr(i);
        const auto entry =
            std::lower_bound(std::begin(model), std::end(model), suffix,
                             [](const Transition &row, std::string_view key) { return row.context < key; });
        if (entry != std::end(model) && entry->context == suffix)
            return entry->next;
    }
    return {};
}
} // namespace

namespace japanese
{
std::string_view ExpectedNextToken(std::string_view surface)
{
    // Lattice paths share the last few characters. Hash each suffix without
    // allocating a string or doing a binary search on the whole model.
    static const auto tokens = [] {
        std::unordered_map<std::string_view, std::string_view> index;
        index.reserve(std::size(kModel));
        for (const auto &row : kModel)
            index.emplace(row.context, row.next);
        return index;
    }();
    const size_t start = surface.size() > 40 ? surface.size() - 40 : 0;
    for (size_t i = start; i + 6 <= surface.size(); ++i)
    {
        if ((static_cast<unsigned char>(surface[i]) & 0xc0) == 0x80)
            continue;
        const auto found = tokens.find(surface.substr(i));
        if (found != tokens.end())
            return found->second;
    }
    return {};
}
std::string CompleteLoanword(std::string_view katakana, bool productive_ending)
{
    auto ending = Follow(kLoanwordPrefixes, katakana, katakana.size(), katakana.size());
    if (ending.empty() && productive_ending)
        ending = Follow(kLoanwordEndings, katakana, 6, 15);
    return ending.empty() ? std::string{} : std::string(katakana) + std::string(ending);
}

std::string CompleteSentence(std::string_view surface)
{
    std::string text(surface);
    for (int step = 0; step < 12; ++step)
    {
        const auto next = Follow(kModel, text, step == 0 ? 6 : 3, 40);
        if (next.empty())
            break;
        if (next == "。" || next == "？" || next == "！")
        {
            if (step == 0)
                break;
            text += next;
            return text;
        }
        text += next;
    }
    return {};
}
} // namespace japanese
