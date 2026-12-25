#pragma once

#include "engine/core/word_item.h"
#include "ipc/candidate_selection_policy.h"
#include "ipc/traditional_variant_expansion_policy.h"
#include "mixed/mixed_candidates.h"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace typing
{
using Placement = std::function<FanyImeIpc::EnglishPlacement(const std::vector<WordItem> &)>;

struct OnlineSlot
{
    std::size_t index = 0;
    std::size_t local_prefix_slots = 1;
};

inline constexpr std::size_t kCloudSlot = 1;
inline constexpr std::size_t kAiSlot = 2;

struct OnlineCandidate
{
    std::string pinyin;
    std::string word;
    CandidateSource source = CandidateSource::CloudSuggestion;
};

struct OnlineRules
{
    std::function<std::optional<WordItem>()> accept;
    Placement placement;
};

bool MergeOnlineCandidate(std::vector<WordItem> &items, const OnlineCandidate &candidate, OnlineSlot slot,
                          const FanyImeIpc::CandidateSpellingSettings &spelling, const OnlineRules &rules);

struct EnglishAnswerRules
{
    std::function<void(const std::string &key, std::vector<WordItem> &candidates)> fix_positions;
};

std::vector<WordItem> EnglishAnswerList(std::vector<WordItem> candidates, const std::string &input, bool y_mode,
                                        const EnglishAnswerRules &rules);

struct MixedSwitches
{
    bool date_time = false;
    bool date_time_menu = false;
    bool english = false;
    bool emoji = false;
    bool kaomoji = false;
    bool symbol = false;
};

struct MixedRules
{
    std::function<void(std::vector<WordItem> &english)> fix_english_positions;
    std::function<void(std::vector<WordItem> &one_item_per_word)> fix_listed_positions;
    std::function<std::vector<WordItem>(std::vector<WordItem>)> expand_spellings;
    Placement placement;
};

bool MergeMixedCandidates(std::vector<WordItem> &items, MixedCandidates::Result result, const MixedSwitches &switches,
                          const MixedRules &rules);
} // namespace typing
