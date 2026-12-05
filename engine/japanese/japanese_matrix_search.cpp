#include "japanese_matrix_search.h"
#include "japanese_completion.h"
#include <algorithm>
#include <array>
#include <unordered_set>
#include <unordered_map>

namespace
{
constexpr std::int64_t kUnknownKanaCost = 12000;
constexpr int kUnseenKanaCost = 600;
std::vector<size_t> Utf8Boundaries(const std::string &text)
{
    std::vector<size_t> boundaries{0};
    size_t index = 0;
    while (index < text.size())
    {
        const unsigned char lead = static_cast<unsigned char>(text[index]);
        size_t length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : 4;
        index = (std::min)(text.size(), index + length);
        boundaries.push_back(index);
    }
    return boundaries;
}

struct Weight
{
    std::string_view context;
    std::string_view word;
    int bonus;
};

#include "japanese_ranking_model.inc"

class CorpusWeights
{
  public:
    template <size_t N> explicit CorpusWeights(const Weight (&rows)[N])
    {
        for (const auto &row : rows)
        {
            auto &range = groups_[row.context];
            if (!range.first)
                range.first = &row;
            range.second = &row + 1;
        }
    }

    int Bonus(std::string_view context, std::string_view word) const
    {
        const auto group = groups_.find(context);
        if (group == groups_.end())
            return 0;
        const auto [begin, end] = group->second;
        const auto row = std::lower_bound(begin, end, word,
                                          [](const Weight &item, std::string_view key) { return item.word < key; });
        return row != end && row->word == word ? row->bonus : 0;
    }

  private:
    std::unordered_map<std::string_view, std::pair<const Weight *, const Weight *>> groups_;
};

// Lookup tables contain only aggregate frequencies from independent sentences.
template <typename Key> struct Evidence
{
    Key key;
    std::int16_t score;
};

#include "japanese_context_model.inc"
#include "japanese_ranking_pos.inc"
#include "japanese_rank_coefficients.inc"

template <typename Key, size_t N> int LookupEvidence(const Evidence<Key> (&rows)[N], Key key)
{
    const auto it = std::lower_bound(std::begin(rows), std::end(rows), key,
                                     [](const auto &entry, Key value) { return entry.key < value; });
    return it != std::end(rows) && it->key == key ? it->score : 0;
}

std::uint64_t HashBytes(std::uint64_t seed, std::string_view text)
{
    for (unsigned char byte : text)
        seed = (seed ^ byte) * 1099511628211ULL;
    return seed;
}

int Scale(int value, int weight)
{
    return value * weight / 1024;
}
size_t Group(std::uint16_t id)
{
    return id < std::size(kRankPos) ? kRankPos[id] : kBoundaryGroup;
}
int PosOffset(size_t group)
{
    return group < kBoundaryGroup ? kPosOffset[group] : 0;
}
int PosTransition(size_t before, size_t after)
{
    return kPosTransition[before][after];
}

int AdjacentEvidence(std::uint32_t left, std::uint32_t right)
{
    if (!left || !right)
        return 0;
    // Each left character occupies a contiguous range, including an empty
    // range for unseen characters. Avoid a whole-table search at every edge.
    static const auto offsets = [] {
        std::array<std::uint32_t, 65537> result{};
        size_t row = 0;
        for (size_t ch = 0; ch < result.size(); ++ch)
        {
            while (row < std::size(kCharacterPairs) && (kCharacterPairs[row].key >> 16) < ch)
                ++row;
            result[ch] = static_cast<std::uint32_t>(row);
        }
        return result;
    }();
    const auto end = kCharacterPairs + offsets[left + 1];
    const auto key = (left << 16) | right;
    const auto it = std::lower_bound(kCharacterPairs + offsets[left], end, key,
                                     [](const auto &entry, auto value) { return entry.key < value; });
    return it != end && it->key == key ? it->score : 0;
}

struct SurfaceContext
{
    std::uint32_t first = 0;
    std::uint32_t last = 0;
    int internal = 0;
    int kanji = 0, katakana = 0, ascii = 0;
};

SurfaceContext AnalyzeSurface(std::string_view text)
{
    SurfaceContext context;
    for (size_t i = 0; i < text.size();)
    {
        const unsigned char ch = text[i];
        const size_t length = ch < 128 ? 1 : ch < 224 ? 2 : ch < 240 ? 3 : 4;
        std::uint32_t code = 0;
        if (length == 3 && i + 3 <= text.size())
            code = ((ch & 15u) << 12) | ((text[i + 1] & 63u) << 6) | (text[i + 2] & 63u);
        if (i == 0)
            context.first = code;
        context.kanji += code >= 0x4e00 && code <= 0x9fff;
        context.katakana += code >= 0x30a0 && code <= 0x30ff;
        context.ascii += ch < 128;
        context.internal += AdjacentEvidence(context.last, code);
        context.last = code;
        i += length;
    }
    return context;
}

struct MatrixNode
{
    std::string text;
    std::int64_t cost = 0;
    std::uint16_t right_id = 0;
    bool isolated_long_vowel = false;
    size_t last_word_bytes = 0;
    std::uint32_t last_character = 0;
    std::string_view expected_next;
};

void KeepBest(std::vector<MatrixNode> &row, size_t limit, bool terminal = false)
{
    if (row.size() <= limit)
        return;
    // Equivalent paths feed the same next transition. Keeping them all can
    // fill the beam with duplicate spellings before the next word arrives.
    const auto cheaper = [](const MatrixNode &a, const MatrixNode &b) { return a.cost > b.cost; };
    std::make_heap(row.begin(), row.end(), cheaper);
    std::vector<MatrixNode> best;
    best.reserve(limit);
    while (!row.empty() && best.size() < limit)
    {
        std::pop_heap(row.begin(), row.end(), cheaper);
        auto &next = row.back();
        const bool duplicate = std::any_of(best.begin(), best.end(), [&](const MatrixNode &node) {
            return (terminal || (node.right_id == next.right_id && node.last_word_bytes == next.last_word_bytes)) &&
                   node.text == next.text && node.isolated_long_vowel == next.isolated_long_vowel;
        });
        if (!duplicate)
            best.push_back(std::move(next));
        row.pop_back();
    }
    row = std::move(best);
}

void AppendUnique(std::vector<japanese::SentenceCandidate> &out, std::unordered_set<std::string> &seen,
                  std::string text, std::int64_t cost, size_t limit, size_t reading_length = 0,
                  bool isolated_long_vowel = false)
{
    if (text.empty() || out.size() >= limit)
        return;
    if (seen.insert(text).second)
        out.push_back({std::move(text), cost, reading_length, isolated_long_vowel});
}

// Only construct a string for a path that can make the two prediction slots.
void OfferEnding(std::vector<japanese::SentenceCandidate> &best, const std::string &prefix, const std::string &suffix,
                 std::int64_t cost, size_t reading_length)
{
    constexpr size_t limit = 2;
    if (best.size() == limit && cost >= best.back().cost)
        return;
    auto text = prefix + suffix;
    const auto same = std::find_if(best.begin(), best.end(), [&](const auto &path) { return path.text == text; });
    if (same != best.end())
    {
        if (same->cost <= cost)
            return;
        best.erase(same);
    }
    else if (best.size() == limit)
        best.pop_back();
    const auto pos = std::find_if(best.begin(), best.end(), [&](const auto &path) { return cost < path.cost; });
    best.insert(pos, {std::move(text), cost, reading_length});
}
} // namespace

namespace japanese
{
JapaneseMatrixSearch::JapaneseMatrixSearch(const JapaneseSentenceDecoder &decoder) : decoder_(decoder)
{
}

std::vector<SentenceCandidate> JapaneseMatrixSearch::Search(std::string_view romaji, size_t limit) const
{
    return SearchConverted(ConvertRomaji(romaji), limit);
}

std::vector<SentenceCandidate> JapaneseMatrixSearch::SearchConverted(const RomajiConversion &conversion,
                                                                     size_t limit) const
{
    return SearchReading(conversion.hiragana, conversion.pending, limit);
}

std::vector<SentenceCandidate> JapaneseMatrixSearch::SearchReading(
    const std::string &reading, const std::string &pending, size_t limit,
    std::unordered_map<size_t, std::string> *best_prefixes, std::vector<SentenceCandidate> *continuations) const
{
    if (!decoder_.ready() || limit == 0)
        return {};
    const auto pending_kana = KanaForRomajiPrefix(pending);
    if (reading.empty())
    {
        std::vector<SentenceCandidate> result;
        std::unordered_set<std::string> seen;
        for (const auto &lemma : decoder_.PrefixLemmasContinuing({}, pending_kana, 48))
            AppendUnique(result, seen, lemma.surface, lemma.word_cost, limit);
        return result;
    }

    static const CorpusWeights readings(kReadings);
    static const CorpusWeights pairs(kPairs);
    const bool compatible_pos = decoder_.connection_size_ == std::size(kRankPos);
    const auto boundaries = Utf8Boundaries(reading);
    const size_t mora_count = boundaries.size() - 1;
    std::vector<std::vector<MatrixNode>> rows(mora_count + 1);
    rows[0].push_back({{}, 0, 0});

    const auto end_cost = [&](std::uint16_t right) {
        return Scale(decoder_.ConnectionCost(right, 0), kTransitionScale) +
               (compatible_pos ? PosTransition(Group(right), kBoundaryGroup) : 0);
    };
    const auto connection = [&](const MatrixNode &previous, const JapaneseLemma &lemma, const SurfaceContext &surface,
                                bool first) {
        const auto last_word = std::string_view(previous.text).substr(previous.text.size() - previous.last_word_bytes);
        const auto predicted = previous.expected_next;
        const int supported = !predicted.empty() && predicted == lemma.surface ? kTransitionScale : 0;
        return Scale(decoder_.ConnectionCost(previous.right_id, lemma.left_id), kTransitionScale) +
               (compatible_pos ? PosTransition(first ? kBoundaryGroup : Group(previous.right_id), Group(lemma.right_id))
                               : 0) -
               Scale(pairs.Bonus(last_word, lemma.surface) / 2, kObservedWordScale) -
               Scale(AdjacentEvidence(previous.last_character, surface.first), kPairScale) - supported;
    };
    for (size_t start_mora = 0; start_mora < mora_count; ++start_mora)
    {
        KeepBest(rows[start_mora], kMaxNodeARow);
        if (rows[start_mora].empty())
            continue;
        for (auto &node : rows[start_mora])
            node.expected_next = ExpectedNextToken(node.text);
        const size_t start_byte = boundaries[start_mora];
        const size_t max_end = (std::min)(mora_count, start_mora + kMaxLemmaMora);
        for (size_t end_mora = start_mora + 1; end_mora <= max_end; ++end_mora)
        {
            const std::string key = reading.substr(start_byte, boundaries[end_mora] - start_byte);
            const bool whole = pending.empty() && start_mora == 0 && end_mora == mora_count;
            auto lemmas = decoder_.ExactLemmas(key, 32);
            const auto exact_count = lemmas.size();
            // A complete kana at the cursor can still be the first part of an auxiliary.
            // Extend live stem paths before the end-of-sentence cost prunes them.
            if (continuations && pending.empty() && start_mora && end_mora == mora_count)
            {
                const auto found = decoder_.terminal_auxiliaries_.find(key);
                if (found != decoder_.terminal_auxiliaries_.end())
                    for (auto id : found->second)
                        lemmas.push_back(decoder_.MakeLemma(id));
            }
            if (lemmas.empty())
                continue;
            const auto reading_hash = (HashBytes(14695981039346656037ULL, key) ^ 255ULL) * 1099511628211ULL;
            std::vector<int> spelling;
            spelling.reserve(lemmas.size());
            int best_spelling = 0;
            for (size_t i = 0; i < exact_count; ++i)
            {
                const auto &lemma = lemmas[i];
                const int score = exact_count == 1 ? 0
                                                   : LookupEvidence(kSpellings, static_cast<std::uint64_t>(HashBytes(
                                                                                    reading_hash, lemma.surface)));
                spelling.push_back(score);
                best_spelling = (std::max)(best_spelling, score);
            }
            for (size_t index = 0; index < lemmas.size(); ++index)
            {
                const auto &lemma = lemmas[index];
                const bool predicted = index >= exact_count;
                const auto surface = AnalyzeSurface(lemma.surface);
                // A unigram discount at every split rewards cutting recognised
                // compounds into common fragments. Apply that prior only when
                // the word covers the entire reading; clauses use pair evidence.
                const int standalone_bonus =
                    start_mora == 0 && end_mora == mora_count ? readings.Bonus(key, lemma.surface) / 2 : 0;
                const auto group = Group(lemma.right_id);
                const auto lexical_cost =
                    lemma.word_cost + (compatible_pos ? PosOffset(group) : 0) + kWordOffset +
                    (lemma.reading.size() == 3 ? kSingleMoraOffset : 0) + (whole ? kWholeWordOffset : 0) +
                    kKanjiOffset * surface.kanji + kKatakanaOffset * surface.katakana + kAsciiOffset * surface.ascii +
                    (predicted ? 0 : Scale(best_spelling - spelling[index], kSpellingScale)) -
                    Scale(surface.internal, kPairScale) - Scale(standalone_bonus, kObservedWordScale);
                const auto missing = predicted ? (lemma.reading.size() - key.size()) / 3 : 0;
                const auto prediction_cost =
                    predicted ? end_cost(lemma.right_id) + kUnseenKanaCost * static_cast<int>(missing) : 0;
                for (const auto &previous : rows[start_mora])
                {
                    if (predicted && previous.right_id == 0)
                        continue;
                    const auto context_cost = connection(previous, lemma, surface, start_mora == 0);
                    const auto cost = previous.cost + lexical_cost + context_cost;
                    if (predicted)
                    {
                        OfferEnding(*continuations, previous.text, lemma.surface, cost + prediction_cost,
                                    reading.size());
                        continue;
                    }
                    rows[end_mora].push_back({previous.text + lemma.surface, cost, lemma.right_id,
                                              previous.isolated_long_vowel || key == "ー", lemma.surface.size(),
                                              surface.last});
                }
            }
        }

        const size_t next_mora = start_mora + 1;
        const std::string kana = reading.substr(start_byte, boundaries[next_mora] - start_byte);
        const auto literal = AnalyzeSurface(kana);
        for (const auto &previous : rows[start_mora])
            rows[next_mora].push_back({previous.text + kana,
                                       previous.cost + kUnknownKanaCost -
                                           Scale(AdjacentEvidence(previous.last_character, literal.first), kPairScale),
                                       0, previous.isolated_long_vowel || kana == "ー", 0, literal.last});
    }

    std::vector<SentenceCandidate> result;
    std::unordered_set<std::string> seen;
    if (continuations && !pending_kana.empty() && mora_count >= 2)
    {
        // Extend the open beam, including paths ending in a verb stem that would lose at EOS.
        // Only suffixes touching the cursor can consume the unfinished romaji.
        std::vector<MatrixNode> tail;
        auto at_cursor = rows.back();
        KeepBest(at_cursor, kMaxNodeARow);
        for (auto &node : at_cursor)
            node.expected_next = ExpectedNextToken(node.text);
        const auto first = mora_count >= kMaxLemmaMora ? mora_count - kMaxLemmaMora + 1 : 1;
        for (size_t start = first; start <= mora_count; ++start)
        {
            const auto suffix = reading.substr(boundaries[start]);
            const auto &parents = start == mora_count ? at_cursor : rows[start];
            for (const auto &next : pending_kana)
            {
                const auto key = suffix + next;
                auto lemmas = decoder_.ExactLemmas(key, 24);
                const auto longer = decoder_.PrefixLemmas(key, 12);
                for (const auto &lemma : longer)
                    if (lemma.reading.size() > key.size() && lemma.reading.size() <= key.size() + 9)
                        lemmas.push_back(lemma);
                for (const auto &lemma : lemmas)
                {
                    const auto surface = AnalyzeSurface(lemma.surface);
                    const auto extra = static_cast<int>((lemma.reading.size() - key.size()) / 3);
                    const auto cost = lemma.word_cost + end_cost(lemma.right_id) + kWordOffset +
                                      (compatible_pos ? PosOffset(Group(lemma.right_id)) : 0) +
                                      (lemma.reading.size() == 3 ? kSingleMoraOffset : 0) +
                                      kKanjiOffset * surface.kanji + kKatakanaOffset * surface.katakana +
                                      kAsciiOffset * surface.ascii - Scale(surface.internal, kPairScale) +
                                      extra * kUnseenKanaCost;
                    for (const auto &previous : parents)
                        tail.push_back({previous.text + lemma.surface,
                                        previous.cost + cost + connection(previous, lemma, surface, false)});
                }
            }
            KeepBest(tail, limit);
        }
        std::stable_sort(tail.begin(), tail.end(), [](const auto &a, const auto &b) { return a.cost < b.cost; });
        std::unordered_set<std::string> projected;
        for (auto &node : tail)
            AppendUnique(*continuations, projected, std::move(node.text), node.cost, limit);
    }
    auto finals = std::move(rows[mora_count]);
    for (auto &node : finals)
        node.cost += end_cost(node.right_id);
    KeepBest(finals, kMaxNodeARow, true);
    // Terminal connection costs were included before pruning the final beam.
    std::sort(finals.begin(), finals.end(), [](const MatrixNode &a, const MatrixNode &b) { return a.cost < b.cost; });
    if (!finals.empty())
    {
        AppendUnique(result, seen, finals.front().text, finals.front().cost, limit, reading.size(),
                     finals.front().isolated_long_vowel);
        result.front().single_lemma = finals.front().last_word_bytes == finals.front().text.size();
        result.front().final_pos_group = static_cast<std::uint16_t>(Group(finals.front().right_id));
    }

    if (!continuations && !pending.empty())
    {
        for (const auto &kana : pending_kana)
        {
            for (const auto &lemma : decoder_.ExactLemmas(reading + kana, 16))
                AppendUnique(result, seen, lemma.surface, lemma.word_cost, limit);
        }
        for (const auto &lemma : decoder_.PrefixLemmasContinuing(reading, pending_kana, 48))
            AppendUnique(result, seen, lemma.surface, lemma.word_cost, limit);
    }

    for (size_t index = 1; index < finals.size(); ++index)
        AppendUnique(result, seen, std::move(finals[index].text), finals[index].cost, limit, reading.size());

    // Prefix selection can reuse the rows already decoded for the full reading.
    if (best_prefixes)
    {
        for (size_t i = 1; i < mora_count; ++i)
        {
            const auto &row = rows[i];
            const auto terminal_cost = [&](const MatrixNode &node) { return node.cost + end_cost(node.right_id); };
            const auto best = std::min_element(row.begin(), row.end(), [&](const auto &a, const auto &b) {
                return terminal_cost(a) < terminal_cost(b);
            });
            if (best != row.end())
                best_prefixes->emplace(boundaries[i], best->text);
        }
    }
    size_t lemma_mora = mora_count;
    while (lemma_mora > 0 && result.size() < limit)
    {
        const std::string key = reading.substr(0, boundaries[lemma_mora]);
        for (const auto &lemma : decoder_.ExactLemmas(key, 16))
        {
            AppendUnique(result, seen, lemma.surface, lemma.word_cost, limit, key.size());
            if (result.size() == limit)
                break;
        }
        if (best_prefixes)
            break; // Proper prefixes have their own budget in the provider.
        --lemma_mora;
    }
    return result;
}
} // namespace japanese
