#pragma once

#include "zhuyin_dictionary.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace metasequoia::zhuyin
{
// Mirrors upstream `crates/engine/src/zhuyin/conversion.rs`:
// maximum composition length before libchewing-style auto-shift commits the leftmost word.
inline constexpr std::size_t kMaxSyllables = 20;

// Converted text covering syllable indices [start, end).
struct Span
{
    std::size_t start = 0;
    std::size_t end = 0;
    // Dictionary key matched for this span (space-joined toned Zhuyin syllables).
    std::string key;
    std::string text;

    std::size_t len() const noexcept
    {
        return end - start;
    }

    bool empty() const noexcept
    {
        return start == end;
    }

    bool overlaps(std::size_t other_start, std::size_t other_end) const noexcept
    {
        return start < other_end && other_start < end;
    }

    bool operator==(const Span &other) const noexcept
    {
        return start == other.start && end == other.end && key == other.key && text == other.text;
    }
    bool operator!=(const Span &other) const noexcept
    {
        return !(*this == other);
    }
};

// Path score compared lexicographically: sum of squared span lengths first (so a two-syllable
// word scoring 4 always beats two single characters scoring 2), then saturated sum of weights.
struct PathScore
{
    std::uint64_t length = 0;
    std::int64_t weight = 0;

    PathScore add(std::size_t span_len, std::int64_t entry_weight) const noexcept;

    bool operator==(const PathScore &other) const noexcept
    {
        return length == other.length && weight == other.weight;
    }
    bool operator>(const PathScore &other) const noexcept
    {
        return length > other.length || (length == other.length && weight > other.weight);
    }
};

enum class LookupStatus
{
    Missing,
    Rejected,
    Found,
};

struct FilteredLookupResult
{
    LookupStatus status = LookupStatus::Missing;
    std::string key;
    ZhuyinEntry entry;
};

using BestLookupFn = std::function<std::optional<std::pair<std::string, ZhuyinEntry>>(std::size_t, std::size_t)>;
using FilteredBestLookupFn =
    std::function<FilteredLookupResult(std::size_t, std::size_t, const std::function<bool(std::int64_t)> &)>;
using FallbackFn = std::function<std::string(std::size_t)>;

// Memoizes `lookup_best(key)` across repeated Viterbi passes while composing against a read-only dictionary.
class BestCache
{
  public:
    void clear() noexcept
    {
        entries_.clear();
    }

    const std::optional<ZhuyinEntry> &lookup_best(const ZhuyinDictionary &dictionary, const std::string &key);

  private:
    std::unordered_map<std::string, std::optional<ZhuyinEntry>> entries_;
};

// Viterbi DP over `count` syllables respecting non-overlapping `pins`.
// Any single syllable missing from the dictionary falls back to `fallback(index)` with weight 0.
std::vector<Span> convert(std::size_t count, const std::vector<Span> &pins, const BestLookupFn &best,
                          const FallbackFn &fallback);

std::vector<Span> convert_filtered(std::size_t count, const std::vector<Span> &pins, const FilteredBestLookupFn &best,
                                   const FallbackFn &fallback);

// Convenience helpers for space-separated toned Zhuyin syllable sequences (e.g. "ㄋㄧˇ ㄏㄠˇ ㄇㄚ˙").
std::vector<std::string> split_syllables(std::string_view spaced_syllables);
std::string join_syllables(const std::vector<std::string> &syllables, std::size_t start, std::size_t end);
std::string join_spans_text(const std::vector<Span> &spans);

// Runs Viterbi conversion on `syllables` using `dictionary` (and optional `BestCache`).
std::vector<Span> convert_syllables(const std::vector<std::string> &syllables, const std::vector<Span> &pins,
                                    const ZhuyinDictionary &dictionary, BestCache *cache = nullptr);
} // namespace metasequoia::zhuyin
