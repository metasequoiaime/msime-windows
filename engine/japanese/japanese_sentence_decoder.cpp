#include "../contracts/assets/assets.h"
#include "japanese_sentence_decoder.h"
#include "../core/data_path.h"
#include "../shuangpin/shuangpin_utils.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string_view>
#include <unordered_set>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace
{
#pragma pack(push, 1)
struct ModelHeader
{
    char magic[8];
    std::uint32_t version;
    std::uint32_t token_count;
    std::uint32_t connection_size;
    std::uint32_t reserved;
    std::uint64_t token_offset;
    std::uint64_t connection_offset;
    std::uint64_t string_offset;
    std::uint64_t string_size;
};

struct ModelToken
{
    std::uint32_t reading_offset;
    std::uint16_t reading_length;
    std::uint32_t surface_offset;
    std::uint16_t surface_length;
    std::uint16_t left_id;
    std::uint16_t right_id;
    std::int32_t word_cost;
};
#pragma pack(pop)

constexpr char kMagic[8] = {'M', 'S', 'J', 'P', 'D', 'T', '1', '\0'};
constexpr std::int64_t kUnknownKanaCost = 12000;
constexpr size_t kShortPrefixCandidateCount = 64;

struct MorphRule
{
    unsigned short group;
    std::string_view remove_reading, add_reading, remove_surface, add_surface;
    int evidence;
    size_t terminal_start = 0;
};

#include "japanese_morphology_model.inc"

#include "japanese_predicate_model.inc"

constexpr auto kIsTerminalAuxiliary = [] {
    std::array<bool, std::size(kMorphClass)> flags{};
    for (auto id : kTerminalAuxiliaryIds)
        flags[id] = true;
    return flags;
}();

size_t FirstUtf8CodePointLength(std::string_view text)
{
    if (text.empty())
        return 0;
    const unsigned char lead = static_cast<unsigned char>(text.front());
    const size_t length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : 4;
    return (std::min)(length, text.size());
}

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
} // namespace

namespace japanese
{
JapaneseSentenceDecoder::JapaneseSentenceDecoder(std::string model_path)
{
    if (model_path.empty())
    {
        model_path = metasequoia::path_to_utf8(shuangpin::get_data_file_path(metasequoia::assets::japanese_model));
    }
    ready_ = Load(model_path);
}

bool JapaneseSentenceDecoder::Load(const std::string &path)
{
    std::shared_ptr<const char> storage;
    std::uint64_t size = 0;
#ifdef _WIN32
    // 与下面的 POSIX 分支一样只读映射，而不是整份读进堆：词典 60 多 MB，查询只碰到
    // 其中一部分，映射页属于文件缓存，内存紧张时系统可以直接丢弃再按需调回。
    const HANDLE file = CreateFileW(metasequoia::path_from_utf8(path.c_str()).c_str(), GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER file_size{};
    if (!GetFileSizeEx(file, &file_size) || file_size.QuadPart < static_cast<LONGLONG>(sizeof(ModelHeader)) ||
        static_cast<std::uint64_t>(file_size.QuadPart) > static_cast<std::uint64_t>(SIZE_MAX))
    {
        CloseHandle(file);
        return false;
    }
    size = static_cast<std::uint64_t>(file_size.QuadPart);
    // 视图建好后映射对象和文件句柄都可以关，视图自己持有对文件的引用。
    const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    CloseHandle(file);
    if (mapping == nullptr)
        return false;
    const void *view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(mapping);
    if (view == nullptr)
        return false;
    storage =
        std::shared_ptr<const char>(static_cast<const char *>(view), [](const char *data) { UnmapViewOfFile(data); });
#else
    const int descriptor = open(path.c_str(), O_RDONLY);
    if (descriptor < 0)
        return false;
    struct stat status
    {
    };
    if (fstat(descriptor, &status) != 0 || !S_ISREG(status.st_mode) ||
        status.st_size < static_cast<off_t>(sizeof(ModelHeader)))
    {
        close(descriptor);
        return false;
    }
    size = static_cast<std::uint64_t>(status.st_size);
    if (size > static_cast<std::uint64_t>(SIZE_MAX))
    {
        close(descriptor);
        return false;
    }
    void *mapping = mmap(nullptr, static_cast<size_t>(size), PROT_READ, MAP_PRIVATE, descriptor, 0);
    close(descriptor);
    if (mapping == MAP_FAILED)
        return false;
    storage = std::shared_ptr<const char>(static_cast<const char *>(mapping), [size](const char *data) {
        munmap(const_cast<char *>(data), static_cast<size_t>(size));
    });
#endif
    ModelHeader header{};
    std::memcpy(&header, storage.get(), sizeof(header));
    if (std::memcmp(header.magic, kMagic, sizeof(kMagic)) != 0 || header.version != 1 || header.connection_size == 0 ||
        header.token_count > 2000000 || header.string_size > (1ull << 32))
        return false;
    const std::uint64_t connection_count = static_cast<std::uint64_t>(header.connection_size) * header.connection_size;
    const auto contains = [size](std::uint64_t offset, std::uint64_t length) {
        return offset >= sizeof(ModelHeader) && offset <= size && length <= size - offset;
    };
    if (connection_count > 20000000 ||
        !contains(header.token_offset, static_cast<std::uint64_t>(header.token_count) * sizeof(ModelToken)) ||
        !contains(header.connection_offset, connection_count * sizeof(std::int16_t)) ||
        !contains(header.string_offset, header.string_size))
        return false;
    model_data_ = std::move(storage);
    token_data_ = model_data_.get() + header.token_offset;
    connection_data_ = model_data_.get() + header.connection_offset;
    string_data_ = model_data_.get() + header.string_offset;
    token_count_ = header.token_count;
    connection_size_ = header.connection_size;
    for (size_t index = 0; index < token_count_; ++index)
    {
        const auto token = TokenAt(index);
        if (static_cast<std::uint64_t>(token.reading_offset) + token.reading_length > header.string_size ||
            static_cast<std::uint64_t>(token.surface_offset) + token.surface_length > header.string_size ||
            token.left_id >= connection_size_ || token.right_id >= connection_size_)
            return false;
        // A compound can end with the same right ID as an auxiliary. Index atomic
        // dictionary entries only and share their mapped readings with the prefix table.
        if (connection_size_ == kIsTerminalAuxiliary.size() && token.left_id == token.right_id &&
            kIsTerminalAuxiliary[token.right_id])
        {
            const auto reading = Reading(token);
            for (size_t end = FirstUtf8CodePointLength(reading); end < reading.size();
                 end += FirstUtf8CodePointLength(reading.substr(end)))
                terminal_auxiliaries_[reading.substr(0, end)].push_back(static_cast<std::uint32_t>(index));
        }
        // The file's reading order is the search index; reject corrupt or unsorted input.
        if (index > 0 && Reading(token) < Reading(TokenAt(index - 1)))
            return false;
    }

    // Pending romaji such as "k" expands to several one-kana prefix queries. Those
    // ranges are by far the largest, so cache their best token IDs while the model is
    // already being warmed in the background. Readings are sorted, making each group
    // contiguous and keeping this pass linear with only a tiny permanent index.
    size_t group_start = 0;
    while (group_start < token_count_)
    {
        const auto first_reading = Reading(TokenAt(group_start));
        const auto prefix_length = FirstUtf8CodePointLength(first_reading);
        if (prefix_length == 0)
            return false;
        const std::string prefix(first_reading.substr(0, prefix_length));
        std::vector<std::uint32_t> best;
        best.reserve(kShortPrefixCandidateCount);
        size_t group_end = group_start;
        for (; group_end < token_count_; ++group_end)
        {
            const auto reading = Reading(TokenAt(group_end));
            if (reading.size() < prefix_length || reading.compare(0, prefix_length, prefix) != 0)
                break;
            KeepBestToken(best, static_cast<std::uint32_t>(group_end), kShortPrefixCandidateCount);
        }
        SortTokenIds(best);
        short_prefix_index_.emplace(prefix, std::move(best));
        group_start = group_end;
    }
    return token_count_ != 0;
}

JapaneseSentenceDecoder::Token JapaneseSentenceDecoder::TokenAt(size_t index) const
{
    // ModelToken is packed on disk; memcpy also supports unaligned offsets safely.
    ModelToken record{};
    std::memcpy(&record, token_data_ + index * sizeof(record), sizeof(record));
    return {record.reading_offset, record.surface_offset, record.reading_length, record.surface_length,
            record.left_id,        record.right_id,       record.word_cost};
}

int JapaneseSentenceDecoder::ConnectionCost(std::uint16_t right_id, std::uint16_t left_id) const
{
    if (!ready_ || right_id >= connection_size_ || left_id >= connection_size_)
        return 10000;
    std::int16_t cost = 0;
    const auto index = static_cast<size_t>(right_id) * connection_size_ + left_id;
    std::memcpy(&cost, connection_data_ + index * sizeof(cost), sizeof(cost));
    return cost;
}

JapaneseLemma JapaneseSentenceDecoder::MakeLemma(std::uint32_t token_id) const
{
    const Token &token = TokenAt(token_id);
    return {std::string(Reading(token)),
            std::string(Surface(token)),
            token.left_id,
            token.right_id,
            token.word_cost,
            token_id};
}

std::string_view JapaneseSentenceDecoder::Reading(const Token &token) const
{
    return {string_data_ + token.reading_offset, token.reading_length};
}

std::string_view JapaneseSentenceDecoder::Surface(const Token &token) const
{
    return {string_data_ + token.surface_offset, token.surface_length};
}

size_t JapaneseSentenceDecoder::LowerBoundReading(std::string_view reading) const
{
    size_t first = 0, last = token_count_;
    while (first < last)
    {
        const auto middle = first + (last - first) / 2;
        if (Reading(TokenAt(middle)) < reading)
            first = middle + 1;
        else
            last = middle;
    }
    return first;
}

bool JapaneseSentenceDecoder::TokenCheaper(std::uint32_t a, std::uint32_t b) const
{
    if (TokenAt(a).word_cost != TokenAt(b).word_cost)
        return TokenAt(a).word_cost < TokenAt(b).word_cost;
    return a < b;
}

void JapaneseSentenceDecoder::KeepBestToken(std::vector<std::uint32_t> &best, std::uint32_t token_id,
                                            size_t limit) const
{
    const auto cheaper = [this](std::uint32_t a, std::uint32_t b) { return TokenCheaper(a, b); };
    if (best.size() < limit)
    {
        best.push_back(token_id);
        if (best.size() == limit)
            std::make_heap(best.begin(), best.end(), cheaper);
    }
    else if (TokenCheaper(token_id, best.front()))
    {
        std::pop_heap(best.begin(), best.end(), cheaper);
        best.back() = token_id;
        std::push_heap(best.begin(), best.end(), cheaper);
    }
}

void JapaneseSentenceDecoder::SortTokenIds(std::vector<std::uint32_t> &token_ids) const
{
    std::sort(token_ids.begin(), token_ids.end(),
              [this](std::uint32_t a, std::uint32_t b) { return TokenCheaper(a, b); });
}

std::vector<JapaneseLemma> JapaneseSentenceDecoder::MakeLemmas(const std::vector<std::uint32_t> &token_ids,
                                                               size_t limit) const
{
    std::vector<JapaneseLemma> result;
    const size_t count = (std::min)(limit, token_ids.size());
    result.reserve(count);
    for (size_t index = 0; index < count; ++index)
        result.push_back(MakeLemma(token_ids[index]));
    return result;
}

std::vector<JapaneseLemma> JapaneseSentenceDecoder::BestLemmas(const std::vector<std::uint32_t> &token_ids,
                                                               size_t limit) const
{
    std::vector<std::uint32_t> best;
    best.reserve((std::min)(limit, token_ids.size()));
    for (const auto token_id : token_ids)
        KeepBestToken(best, token_id, limit);
    SortTokenIds(best);
    return MakeLemmas(best, limit);
}

std::vector<JapaneseLemma> JapaneseSentenceDecoder::ExactLemmas(const std::string &reading, size_t limit) const
{
    if (!ready_ || reading.empty() || limit == 0)
        return {};
    std::vector<std::uint32_t> matches;
    for (size_t index = LowerBoundReading(reading); index < token_count_; ++index)
    {
        if (Reading(TokenAt(index)) != reading)
            break;
        matches.push_back(static_cast<std::uint32_t>(index));
    }
    struct Alias
    {
        std::string_view reading, surface, base;
    };
    static constexpr Alias aliases[] = {
#include "japanese_reading_aliases.inc"
    };
    auto lemmas = BestLemmas(matches, limit);
    auto alias = std::lower_bound(std::begin(aliases), std::end(aliases), reading,
                                  [](const Alias &a, const std::string &key) { return a.reading < key; });
    if (alias == std::end(aliases) || alias->reading != reading)
        return lemmas;
    for (; alias != std::end(aliases) && alias->reading == reading; ++alias)
    {
        if (std::any_of(lemmas.begin(), lemmas.end(),
                        [&](const auto &lemma) { return lemma.surface == alias->surface; }))
            continue;
        for (size_t i = LowerBoundReading(alias->base); i < token_count_; ++i)
        {
            const auto token = TokenAt(i);
            if (Reading(token) != alias->base)
                break;
            if (Surface(token) == alias->surface)
            {
                auto lemma = MakeLemma(static_cast<std::uint32_t>(i));
                lemma.reading = reading;
                // The primary pronunciation remains stronger than an equally
                // frequent alternate for a different word with the same reading.
                lemma.word_cost += 900;
                lemmas.push_back(std::move(lemma));
            }
        }
    }
    std::stable_sort(lemmas.begin(), lemmas.end(),
                     [](const auto &a, const auto &b) { return a.word_cost < b.word_cost; });
    if (lemmas.size() > limit)
        lemmas.resize(limit);
    return lemmas;
}

std::vector<JapaneseLemma> JapaneseSentenceDecoder::PrefixLemmas(const std::string &reading_prefix, size_t limit) const
{
    if (!ready_ || reading_prefix.empty() || limit == 0)
        return {};
    const auto cached = short_prefix_index_.find(reading_prefix);
    if (cached != short_prefix_index_.end() && limit <= kShortPrefixCandidateCount)
        return MakeLemmas(cached->second, limit);

    std::vector<std::uint32_t> matches;
    for (size_t index = LowerBoundReading(reading_prefix); index < token_count_; ++index)
    {
        const auto token_reading = Reading(TokenAt(index));
        if (token_reading.size() < reading_prefix.size() ||
            token_reading.compare(0, reading_prefix.size(), reading_prefix) != 0)
            break;
        matches.push_back(static_cast<std::uint32_t>(index));
    }
    return BestLemmas(matches, limit);
}

std::vector<JapaneseLemma> JapaneseSentenceDecoder::LongerPrefixLemmas(const std::string &reading_prefix,
                                                                       size_t limit) const
{
    return RankContinuations(reading_prefix, {""}, limit);
}

std::vector<JapaneseLemma> JapaneseSentenceDecoder::PrefixLemmasContinuing(const std::string &reading_prefix,
                                                                           const std::vector<std::string> &next_kana,
                                                                           size_t limit) const
{
    return RankContinuations(reading_prefix, next_kana, limit);
}

std::vector<JapaneseLemma> JapaneseSentenceDecoder::RankContinuations(const std::string &reading_prefix,
                                                                      const std::vector<std::string> &next_kana,
                                                                      size_t limit) const
{
    if (!ready_ || limit == 0)
        return {};
    std::vector<std::pair<std::int64_t, std::uint32_t>> ranked;
    std::string previous;
    for (const auto &kana : next_kana)
    {
        // The sorted range for き already contains きゃ/きゅ/きょ.
        if (!previous.empty() && kana.compare(0, previous.size(), previous) == 0)
            continue;
        previous = kana;
        const std::string prefix = reading_prefix + kana;
        if (prefix.empty())
            continue;
        for (size_t index = LowerBoundReading(prefix); index < token_count_; ++index)
        {
            const auto token = TokenAt(index);
            const auto reading = Reading(token);
            if (reading.compare(0, prefix.size(), prefix) != 0)
                break;
            if (kana.empty() && reading.size() == prefix.size())
                continue;
            // Byte lengths are in UTF-8. Each kana in the reading occupies three bytes.
            const auto extra_kana = kana.empty() ? 0 : static_cast<int>((reading.size() - prefix.size()) / 3);
            const auto cost = static_cast<std::int64_t>(token.word_cost) + ConnectionCost(0, token.left_id) +
                              ConnectionCost(token.right_id, 0) + 160 * extra_kana;
            ranked.emplace_back(cost, static_cast<std::uint32_t>(index));
        }
    }
    const size_t count = (std::min)(ranked.size(), limit);
    std::partial_sort(ranked.begin(), ranked.begin() + count, ranked.end());
    std::vector<JapaneseLemma> lemmas;
    for (size_t i = 0; i < count; ++i)
        lemmas.push_back(MakeLemma(ranked[i].second));
    return lemmas;
}

namespace
{
template <size_t N> auto IndexRules(const MorphRule (&rules)[N])
{
    std::unordered_map<std::string_view, std::vector<const MorphRule *>> index;
    for (const auto &rule : rules)
        for (size_t end = 3; end <= rule.add_reading.size(); end += 3)
            index[rule.add_reading.substr(0, end)].push_back(&rule);
    return index;
}
} // namespace

std::vector<SentenceCandidate> JapaneseSentenceDecoder::PredictWordForms(const std::string &reading,
                                                                         const std::vector<std::string> &next_kana,
                                                                         bool predict_terminal) const
{
    if (reading.empty() || connection_size_ != std::size(kMorphClass))
        return {};
    std::unordered_map<std::string, std::vector<JapaneseLemma>> bases;
    // Prefer forms supported by a typed auxiliary or a multi-mora lexical stem.
    using Score = std::pair<bool, std::int64_t>;
    std::unordered_map<std::string, Score> scores;
    static const auto morphology = IndexRules(kMorphRules);
    static const auto terminals = IndexRules(kPredicateRules);
    const auto &index = predict_terminal ? terminals : morphology;
    const auto match = [&](const std::string &typed, bool complete) {
        for (size_t cut : Utf8Boundaries(reading))
        {
            if ((!predict_terminal && cut == 0) || cut >= typed.size())
                continue;
            const auto suffix = std::string_view(typed).substr(cut);
            const auto found = index.find(suffix);
            if (found == index.end())
                continue;
            const auto root = typed.substr(0, cut);
            for (const auto *rule : found->second)
            {
                const auto extra = (rule->add_reading.size() - suffix.size()) / 3;
                if ((complete && extra) || extra > 3 ||
                    (predict_terminal &&
                     (suffix.size() < 6 || rule->evidence < 900 || (extra == 0 && next_kana.empty()))))
                    continue;
                // With fully typed kana, promote only prefixes already inside the last auxiliary.
                // A complete connecting form can start a new word or another auxiliary.
                // A short stem alone is weak evidence when none of the auxiliary
                // has been typed. This applies to every lexical class and spelling.
                const bool uncertain = predict_terminal && cut < 6 && reading.size() <= cut + rule->terminal_start * 3;
                if (predict_terminal && next_kana.empty() && suffix.size() < (rule->terminal_start + 2) * 3)
                    continue;
                auto [base, inserted] = bases.try_emplace(root + std::string(rule->remove_reading));
                if (inserted)
                    base->second = ExactLemmas(base->first, 48);
                for (const auto &lemma : base->second)
                {
                    const auto remove = rule->remove_surface.size();
                    if (kMorphClass[lemma.right_id] != rule->group || remove > lemma.surface.size() ||
                        std::string_view(lemma.surface).substr(lemma.surface.size() - remove) != rule->remove_surface)
                        continue;
                    const auto word =
                        lemma.surface.substr(0, lemma.surface.size() - remove) + std::string(rule->add_surface);
                    const std::int64_t cost = lemma.word_cost + ConnectionCost(0, lemma.left_id) +
                                              ConnectionCost(lemma.right_id, 0) +
                                              (predict_terminal ? 180 : 500) * static_cast<int>(extra) - rule->evidence;
                    const Score score{uncertain, cost};
                    auto [it, fresh] = scores.try_emplace(word, score);
                    if (!fresh && score < it->second)
                        it->second = score;
                }
            }
        }
    };
    if (next_kana.empty())
        match(reading, !predict_terminal);
    else
        for (const auto &next : next_kana)
            match(reading + next, false);
    std::vector<SentenceCandidate> forms;
    for (const auto &[word, score] : scores)
        forms.push_back({word, score.second, 0, false, score.first});
    const auto count = (std::min)(size_t{4}, forms.size());
    std::partial_sort(forms.begin(), forms.begin() + count, forms.end(), [](const auto &a, const auto &b) {
        if (a.uncertain_form != b.uncertain_form)
            return !a.uncertain_form;
        return a.cost != b.cost ? a.cost < b.cost : a.text < b.text;
    });
    forms.resize(count);
    return forms;
}

std::vector<SentenceCandidate> JapaneseSentenceDecoder::Decode(const std::string &reading, size_t limit) const
{
    if (!ready_ || reading.empty() || limit == 0)
        return {};
    struct Path
    {
        std::string text;
        std::int64_t cost;
        std::uint16_t right_id;
    };
    const auto boundaries = Utf8Boundaries(reading);
    std::vector<std::vector<Path>> paths(reading.size() + 1);
    paths[0].push_back({{}, 0, 0});
    const size_t beam = (std::max)(size_t{16}, limit * 4);

    for (size_t boundary_index = 0; boundary_index + 1 < boundaries.size(); ++boundary_index)
    {
        const size_t start = boundaries[boundary_index];
        if (paths[start].empty())
            continue;
        for (size_t end_index = boundary_index + 1; end_index < boundaries.size(); ++end_index)
        {
            const size_t end = boundaries[end_index];
            const std::string key = reading.substr(start, end - start);
            const auto lemmas = ExactLemmas(key, 24);
            for (const auto &lemma : lemmas)
            {
                for (const auto &previous : paths[start])
                {
                    paths[end].push_back(
                        {previous.text + lemma.surface,
                         previous.cost + lemma.word_cost + ConnectionCost(previous.right_id, lemma.left_id),
                         lemma.right_id});
                }
            }
        }

        const size_t next = boundaries[boundary_index + 1];
        const std::string kana = reading.substr(start, next - start);
        for (const auto &previous : paths[start])
            paths[next].push_back({previous.text + kana, previous.cost + kUnknownKanaCost, 0});

        for (size_t end_index = boundary_index + 1; end_index < boundaries.size(); ++end_index)
        {
            auto &bucket = paths[boundaries[end_index]];
            if (bucket.size() > beam)
            {
                std::partial_sort(bucket.begin(), bucket.begin() + beam, bucket.end(),
                                  [](const Path &a, const Path &b) { return a.cost < b.cost; });
                bucket.resize(beam);
            }
        }
    }

    auto finals = std::move(paths[reading.size()]);
    for (auto &path : finals)
        path.cost += ConnectionCost(path.right_id, 0);
    std::sort(finals.begin(), finals.end(), [](const Path &a, const Path &b) { return a.cost < b.cost; });
    std::vector<SentenceCandidate> result;
    std::unordered_set<std::string> seen;
    for (auto &path : finals)
    {
        if (seen.insert(path.text).second)
            result.push_back({std::move(path.text), path.cost});
        if (result.size() == limit)
            break;
    }
    return result;
}
} // namespace japanese
