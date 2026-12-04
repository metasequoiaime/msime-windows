#include "zhuyin_conversion.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <limits>
#include <utility>

namespace metasequoia::zhuyin
{
namespace
{
struct PathState
{
    bool reachable = false;
    PathScore score{};
    std::optional<Span> span;
};

std::int64_t SaturatingAdd(std::int64_t lhs, std::int64_t rhs) noexcept
{
    constexpr std::int64_t kMax = (std::numeric_limits<std::int64_t>::max)();
    constexpr std::int64_t kMin = (std::numeric_limits<std::int64_t>::min)();
    if (rhs > 0 && lhs > kMax - rhs)
        return kMax;
    if (rhs < 0 && lhs < kMin - rhs)
        return kMin;
    return lhs + rhs;
}

void ConsiderSpan(PathState *paths, PathScore score, Span span, std::int64_t weight)
{
    const PathScore arrival = score.add(span.len(), weight);
    const std::size_t end = span.end;
    if (!paths[end].reachable || arrival > paths[end].score)
    {
        paths[end].reachable = true;
        paths[end].score = arrival;
        paths[end].span = std::move(span);
    }
}
} // namespace

PathScore PathScore::add(std::size_t span_len, std::int64_t entry_weight) const noexcept
{
    const auto len_u64 = static_cast<std::uint64_t>(span_len);
    return PathScore{
        length + len_u64 * len_u64,
        SaturatingAdd(weight, entry_weight),
    };
}

const std::optional<ZhuyinEntry> &BestCache::lookup_best(const ZhuyinDictionary &dictionary, const std::string &key)
{
    const auto it = entries_.find(key);
    if (it != entries_.end())
        return it->second;
    auto inserted = entries_.emplace(key, dictionary.lookup_best(key));
    return inserted.first->second;
}

std::vector<Span> convert(std::size_t count, const std::vector<Span> &pins, const BestLookupFn &best,
                          const FallbackFn &fallback)
{
    return convert_filtered(
        count, pins,
        [&best](std::size_t start, std::size_t end, const std::function<bool(std::int64_t)> &can_improve) {
            auto found = best(start, end);
            if (!found.has_value())
                return FilteredLookupResult{LookupStatus::Missing, {}, {}};
            if (!can_improve(found->second.weight))
                return FilteredLookupResult{LookupStatus::Rejected, {}, {}};
            return FilteredLookupResult{LookupStatus::Found, std::move(found->first), std::move(found->second)};
        },
        fallback);
}

std::vector<Span> convert_filtered(std::size_t count, const std::vector<Span> &requested_pins,
                                   const FilteredBestLookupFn &best, const FallbackFn &fallback)
{
    if (count == 0)
        return {};

    // A pin that no longer fits (e.g. stale after a backspace shortened the syllables) is dropped up front. Left in,
    // it would still block every span it overlaps and make the positions behind it unreachable.
    std::vector<Span> pins;
    pins.reserve(requested_pins.size());
    std::copy_if(requested_pins.begin(), requested_pins.end(), std::back_inserter(pins),
                 [count](const Span &pin) { return pin.end <= count && pin.end > pin.start; });

    std::array<PathState, kMaxSyllables + 1> stack_paths{};
    std::vector<PathState> heap_paths;
    PathState *paths = nullptr;
    if (count <= kMaxSyllables)
    {
        paths = stack_paths.data();
    }
    else
    {
        heap_paths.resize(count + 1);
        paths = heap_paths.data();
    }

    paths[0].reachable = true;
    paths[0].score = PathScore{0, 0};

    for (std::size_t start = 0; start < count; ++start)
    {
        if (!paths[start].reachable)
            continue;
        const PathScore score = paths[start].score;

        const auto pin_it =
            std::find_if(pins.begin(), pins.end(), [start](const Span &pin) { return pin.start == start; });
        if (pin_it != pins.end())
        {
            ConsiderSpan(paths, score, *pin_it, 0);
            continue;
        }

        for (std::size_t end = start + 1; end <= count; ++end)
        {
            const bool crosses_pin = std::any_of(pins.begin(), pins.end(),
                                                 [start, end](const Span &pin) { return pin.overlaps(start, end); });
            if (crosses_pin)
                break;

            const auto can_improve = [paths, score, start, end](std::int64_t weight) {
                const PathScore arrival = score.add(end - start, weight);
                return !paths[end].reachable || arrival > paths[end].score;
            };

            FilteredLookupResult lookup = best(start, end, can_improve);
            if (lookup.status == LookupStatus::Found)
            {
                const std::int64_t weight = lookup.entry.weight;
                ConsiderSpan(paths, score, Span{start, end, std::move(lookup.key), std::move(lookup.entry.text)},
                             weight);
            }
            else if (lookup.status == LookupStatus::Missing && end == start + 1)
            {
                std::string reading = fallback(start);
                std::string key = reading;
                ConsiderSpan(paths, score, Span{start, end, std::move(key), std::move(reading)}, 0);
            }
        }
    }

    std::vector<Span> spans;
    spans.reserve(count);
    std::size_t end = count;
    while (end > 0)
    {
        if (!paths[end].reachable || !paths[end].span.has_value())
            break;
        Span span = std::move(*paths[end].span);
        end = span.start;
        spans.push_back(std::move(span));
    }
    std::reverse(spans.begin(), spans.end());
    return spans;
}

std::vector<std::string> split_syllables(std::string_view spaced_syllables)
{
    std::vector<std::string> syllables;
    std::size_t pos = 0;
    while (pos < spaced_syllables.size())
    {
        while (pos < spaced_syllables.size() &&
               (spaced_syllables[pos] == ' ' || spaced_syllables[pos] == '\t' || spaced_syllables[pos] == '\''))
        {
            ++pos;
        }
        const std::size_t start = pos;
        while (pos < spaced_syllables.size() && spaced_syllables[pos] != ' ' && spaced_syllables[pos] != '\t' &&
               spaced_syllables[pos] != '\'')
        {
            ++pos;
        }
        if (pos > start)
            syllables.emplace_back(spaced_syllables.substr(start, pos - start));
    }
    return syllables;
}

std::string join_syllables(const std::vector<std::string> &syllables, std::size_t start, std::size_t end)
{
    if (start >= end || end > syllables.size())
        return {};
    std::size_t total = (end - start) - 1;
    for (std::size_t i = start; i < end; ++i)
        total += syllables[i].size();
    std::string key;
    key.reserve(total);
    for (std::size_t i = start; i < end; ++i)
    {
        if (i > start)
            key.push_back(' ');
        key.append(syllables[i]);
    }
    return key;
}

std::string join_spans_text(const std::vector<Span> &spans)
{
    std::size_t total = 0;
    for (const auto &span : spans)
        total += span.text.size();
    std::string out;
    out.reserve(total);
    for (const auto &span : spans)
        out.append(span.text);
    return out;
}

std::vector<Span> convert_syllables(const std::vector<std::string> &syllables, const std::vector<Span> &pins,
                                    const ZhuyinDictionary &dictionary, BestCache *cache)
{
    if (syllables.empty())
        return {};
    return convert_filtered(
        syllables.size(), pins,
        [&syllables, &dictionary, cache](std::size_t start, std::size_t end,
                                         const std::function<bool(std::int64_t)> &can_improve) {
            std::string key = join_syllables(syllables, start, end);
            if (cache)
            {
                const auto &cached = cache->lookup_best(dictionary, key);
                if (!cached.has_value())
                    return FilteredLookupResult{LookupStatus::Missing, {}, {}};
                if (!can_improve(cached->weight))
                    return FilteredLookupResult{LookupStatus::Rejected, {}, {}};
                return FilteredLookupResult{LookupStatus::Found, std::move(key), *cached};
            }
            auto entry = dictionary.lookup_best(key);
            if (!entry.has_value())
                return FilteredLookupResult{LookupStatus::Missing, {}, {}};
            if (!can_improve(entry->weight))
                return FilteredLookupResult{LookupStatus::Rejected, {}, {}};
            return FilteredLookupResult{LookupStatus::Found, std::move(key), std::move(*entry)};
        },
        [&syllables](std::size_t index) { return syllables[index]; });
}
} // namespace metasequoia::zhuyin
