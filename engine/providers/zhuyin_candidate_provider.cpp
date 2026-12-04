#include "zhuyin_candidate_provider.h"

#include "../core/data_path.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <unordered_set>
#include <utility>

namespace
{
constexpr int kNoMutation = 0;
constexpr std::size_t kMaxExactLookup = 256;
constexpr std::size_t kMaxPrefixLookup = 64;

WordItem MakeZhuyinItem(const std::string &key, const std::string &word, std::int64_t weight, CandidateSource source)
{
    WordItem item(key, word, weight, source, key);
    item.scheme = SchemeType::Zhuyin;
    return item;
}

void AppendUnique(std::vector<WordItem> &items, std::unordered_set<std::string> &seen, const std::string &key,
                  const std::string &word, std::int64_t weight, CandidateSource source)
{
    if (!word.empty() && seen.insert(word).second)
    {
        items.push_back(MakeZhuyinItem(key, word, weight, source));
    }
}
} // namespace

ZhuyinCandidateProvider::ZhuyinCandidateProvider(std::string db_path)
    : db_path_(db_path.empty()
                   ? metasequoia::path_to_utf8(metasequoia::data_file_path(metasequoia::zhuyin::kDefaultFilename))
                   : std::move(db_path))
{
}

bool ZhuyinCandidateProvider::ensure_dictionary()
{
    if (dictionary_.is_open())
        return true;
    // 词库不在（例如安装包没带 msime-zhuyin.db）时只试一次，不在每个按键上反复打开 SQLite；
    // reset_cache() 清掉这个记忆，之后装上的词库仍能被打开。
    if (open_failed_)
        return false;
    open_failed_ = !dictionary_.open(db_path_);
    return !open_failed_;
}

bool ZhuyinCandidateProvider::ready()
{
    return ensure_dictionary();
}

bool ZhuyinCandidateProvider::has_syllable(std::string_view syllable)
{
    if (!ensure_dictionary())
        return false;
    return dictionary_.has_syllable(syllable);
}

std::vector<metasequoia::zhuyin::Span> ZhuyinCandidateProvider::convert(
    const std::vector<std::string> &syllables, const std::vector<metasequoia::zhuyin::Span> &pins)
{
    if (!ensure_dictionary() || syllables.empty())
        return {};
    return metasequoia::zhuyin::convert_syllables(syllables, pins, dictionary_, &best_cache_);
}

std::vector<WordItem> ZhuyinCandidateProvider::query_suffix_candidates(const std::vector<std::string> &syllables,
                                                                       std::size_t limit_per_span)
{
    if (!ensure_dictionary() || syllables.empty())
        return {};
    std::vector<WordItem> candidates;
    const std::size_t count = syllables.size();
    for (std::size_t start = 0; start < count; ++start)
    {
        const std::string key = metasequoia::zhuyin::join_syllables(syllables, start, count);
        const auto entries = dictionary_.lookup(key, limit_per_span);
        for (const auto &entry : entries)
        {
            candidates.push_back(MakeZhuyinItem(key, entry.text, entry.weight, CandidateSource::Database));
        }
    }
    return candidates;
}

std::vector<WordItem> ZhuyinCandidateProvider::query(const QueryRequest &request)
{
    if (!request.valid || request.scheme != SchemeType::Zhuyin)
        return {};
    if (!ensure_dictionary())
        return {};

    const std::string &raw_key = !request.normalized_input.empty() ? request.normalized_input : request.raw_input;
    const auto syllables = metasequoia::zhuyin::split_syllables(raw_key);
    if (syllables.empty())
        return {};

    const std::string full_key = metasequoia::zhuyin::join_syllables(syllables, 0, syllables.size());
    std::vector<WordItem> candidates;
    std::unordered_set<std::string> seen;

    if (syllables.size() == 1)
    {
        const auto exact = dictionary_.lookup(full_key, kMaxExactLookup);
        candidates.reserve(exact.size());
        for (const auto &entry : exact)
        {
            AppendUnique(candidates, seen, full_key, entry.text, entry.weight, CandidateSource::Database);
        }
    }
    else
    {
        // 1. Exact full-span entries first (or Viterbi sentence first if no single full-span entry beats it).
        const auto exact = dictionary_.lookup(full_key, kMaxExactLookup);
        const auto spans = metasequoia::zhuyin::convert_syllables(syllables, {}, dictionary_, &best_cache_);
        const std::string sentence = metasequoia::zhuyin::join_spans_text(spans);
        // A syllable missing from the dictionary comes back as itself (key == text). That is right for the preedit,
        // but as a candidate it would commit raw Bopomofo, so such a sentence is not offered.
        const bool has_unconverted_span =
            std::any_of(spans.begin(), spans.end(), [](const auto &span) { return span.text == span.key; });

        if (!sentence.empty() && !has_unconverted_span)
        {
            const bool is_exact_top = !exact.empty() && exact.front().text == sentence;
            const std::int64_t sentence_weight = is_exact_top ? exact.front().weight : 0;
            const CandidateSource sentence_source =
                is_exact_top ? CandidateSource::Database : CandidateSource::Generated;
            AppendUnique(candidates, seen, full_key, sentence, sentence_weight, sentence_source);
        }

        for (const auto &entry : exact)
        {
            AppendUnique(candidates, seen, full_key, entry.text, entry.weight, CandidateSource::Database);
        }

        // 2. Shorter prefix phrases (longest-first) so partial selection / candidate browsing works naturally.
        for (std::size_t end = syllables.size() - 1; end >= 1; --end)
        {
            const std::string prefix_key = metasequoia::zhuyin::join_syllables(syllables, 0, end);
            const auto entries = dictionary_.lookup(prefix_key, kMaxPrefixLookup);
            for (const auto &entry : entries)
            {
                AppendUnique(candidates, seen, prefix_key, entry.text, entry.weight, CandidateSource::Database);
            }
            if (end == 1)
                break;
        }
    }

    const auto dynamic = dynamic_candidates_.get(full_key);
    if (dynamic.has_value())
    {
        std::size_t insertion = std::min<std::size_t>(1, candidates.size());
        for (const auto &item : *dynamic)
        {
            if (seen.insert(item.word).second)
            {
                candidates.insert(candidates.begin() + static_cast<std::ptrdiff_t>(insertion), item);
                ++insertion;
            }
        }
    }
    return candidates;
}

std::optional<WordItem> ZhuyinCandidateProvider::find_candidate(SchemeType scheme, const std::string &key,
                                                                const std::string &value)
{
    if (scheme != SchemeType::Zhuyin || key.empty() || value.empty() || !ensure_dictionary())
        return std::nullopt;
    const auto entries = dictionary_.lookup(key, kMaxExactLookup);
    for (const auto &entry : entries)
    {
        if (entry.text == value)
            return MakeZhuyinItem(key, entry.text, entry.weight, CandidateSource::Database);
    }
    return std::nullopt;
}

void ZhuyinCandidateProvider::reset_cache()
{
    best_cache_.clear();
    dynamic_candidates_.clear();
    dictionary_.close();
    open_failed_ = false;
}

int ZhuyinCandidateProvider::create_word(SchemeType, std::string, std::string)
{
    return kNoMutation;
}

int ZhuyinCandidateProvider::update_weight_by_pinyin_and_word(SchemeType, std::string, std::string)
{
    return kNoMutation;
}

int ZhuyinCandidateProvider::delete_by_pinyin_and_word(SchemeType, std::string, std::string)
{
    return kNoMutation;
}

int ZhuyinCandidateProvider::cache_dynamic_candidate(SchemeType scheme, const std::string &pinyin,
                                                     const std::string &word, CandidateSource source)
{
    if (scheme != SchemeType::Zhuyin || pinyin.empty() || word.empty() || source != CandidateSource::CloudSuggestion)
    {
        return -1;
    }
    auto items = dynamic_candidates_.get(pinyin).value_or(std::vector<WordItem>{});
    items.erase(
        std::remove_if(items.begin(), items.end(), [source](const WordItem &item) { return item.source == source; }),
        items.end());
    items.push_back(MakeZhuyinItem(pinyin, word, 1, source));
    dynamic_candidates_.insert(pinyin, items);
    return kNoMutation;
}

int ZhuyinCandidateProvider::cache_dynamic_candidate_for_request(const QueryRequest &request, const std::string &word,
                                                                 CandidateSource source)
{
    const std::string &key = !request.normalized_input.empty() ? request.normalized_input : request.raw_input;
    return cache_dynamic_candidate(request.scheme, key, word, source);
}
