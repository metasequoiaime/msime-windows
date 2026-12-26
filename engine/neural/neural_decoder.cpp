#include "neural_decoder.h"

#include "sentence_model.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <numeric>
#include <optional>

namespace neural
{
namespace
{

std::atomic<void (*)() noexcept> out_of_memory_handler{nullptr};

// The lattice reports log10 (kenlm's unit); the model reports natural log. Interpolating the two
// without this would silently scale lambda by 2.3.
constexpr double kLog10ToNats = 2.302585092994046;

} // namespace

std::string last_characters(const std::string &text, std::size_t count)
{
    if (count == 0)
    {
        return {};
    }
    std::size_t seen = 0;
    std::size_t start = text.size();
    for (std::size_t i = text.size(); i-- > 0;)
    {
        if ((static_cast<unsigned char>(text[i]) & 0xC0) == 0x80)
        {
            continue; // continuation byte
        }
        start = i;
        if (++seen == count)
        {
            break;
        }
    }
    return text.substr(start);
}

void set_sentence_model_out_of_memory_handler(void (*handler)() noexcept)
{
    out_of_memory_handler.store(handler);
}

const SentenceModel *shared_sentence_model(const std::string &path, const std::chrono::steady_clock::time_point now)
{
    struct Entry
    {
        std::unique_ptr<SentenceModel> model;
        int attempts = 0;
        std::optional<std::chrono::steady_clock::time_point> retry_at;
    };
    static std::mutex mutex;
    // An entry without a model records that loading `path` was attempted, so a missing file is not re-read on every
    // keystroke.
    static std::map<std::string, Entry> cache;

    std::lock_guard<std::mutex> lock(mutex);
    const auto [it, first_time] = cache.try_emplace(path);
    Entry &entry = it->second;
    if (!first_time && !(entry.retry_at && now >= *entry.retry_at))
    {
        return entry.model.get();
    }
    entry.retry_at.reset();
    ++entry.attempts;
    try
    {
        entry.model = SentenceModel::load_file(path);
    }
    catch (const std::bad_alloc &)
    {
        // Loading is optional; letting this reach the key thread ends the process.
        if (entry.attempts < kOutOfMemoryLoadAttempts)
        {
            entry.retry_at = now + kOutOfMemoryRetryInterval;
        }
        if (const auto handler = out_of_memory_handler.load())
        {
            handler();
        }
    }
    return entry.model.get();
}

std::vector<std::size_t> rerank_order(const SentenceModel &model, const std::string &context,
                                      const std::vector<std::string> &sentences,
                                      const std::vector<double> &static_scores, const RerankOptions &options)
{
    if (sentences.size() < 2 || sentences.size() != static_scores.size() || options.lambda == 0.0)
    {
        return {};
    }

    const std::size_t scored_count = std::min(sentences.size(), options.max_paths);
    if (scored_count < 2)
    {
        return {};
    }

    const std::vector<std::string> texts(sentences.begin(),
                                         sentences.begin() + static_cast<std::ptrdiff_t>(scored_count));
    const std::vector<double> neural = model.score_sentences(last_characters(context, options.context_chars), texts);
    if (neural.size() != scored_count)
    {
        // The model failed or was inconsistent. Half a reranking is worse than none, so the caller
        // keeps its own order.
        return {};
    }

    std::vector<double> combined(scored_count, 0.0);
    for (std::size_t i = 0; i < scored_count; ++i)
    {
        const double statik = static_scores[i] * kLog10ToNats;
        combined[i] = statik + options.lambda * (neural[i] - statik);
    }

    std::vector<std::size_t> order(sentences.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    // Stable so that sentences the two models score identically keep the lattice's ordering, and so
    // that the unscored tail past max_paths stays as it was.
    std::stable_sort(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(scored_count),
                     [&](std::size_t a, std::size_t b) { return combined[a] > combined[b]; });
    return order;
}

} // namespace neural
