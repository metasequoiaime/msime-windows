#include "direct_lattice.h"

#include "../quanpin/collocation_scoring.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string_view>
#include <unordered_map>

namespace direct_helpcode
{
namespace
{
constexpr double kNegInf = -std::numeric_limits<double>::infinity();

std::vector<std::string> split_utf8_chars(const std::string &text)
{
    std::vector<std::string> chars;
    for (std::size_t i = 0; i < text.size();)
    {
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t len = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : 4;
        chars.push_back(text.substr(i, len));
        i += len;
    }
    return chars;
}

// 以下三个打分函数与 word_lattice.cpp 同义，见那边的注释。
double heuristic_log_prob(std::int64_t weight, std::size_t syllables, const DecodeOptions &options)
{
    const double w = weight > 0 ? static_cast<double>(weight) : 1.0;
    const double z = options.unigram_z > 1.0 ? options.unigram_z : 1e6;
    const double lp = std::log(w);
    if (syllables <= 1)
        return lp - std::log(z);
    return lp + options.phrase_length_bonus * static_cast<double>(syllables);
}

double dictionary_tiebreak(std::int64_t weight, const DecodeOptions &options)
{
    const double w = weight > 0 ? static_cast<double>(weight) : 1.0;
    return options.dictionary_tiebreak * std::log10(w);
}

double reading_prior(std::int64_t weight, std::int64_t span_total, const DecodeOptions &options)
{
    if (options.reading_prior <= 0 || span_total <= 0)
        return 0;
    const double w = weight > 0 ? static_cast<double>(weight) : 0.0;
    const double share = (w + 1.0) / (static_cast<double>(span_total) + 1.0);
    const double threshold = options.reading_prior_share > 0 ? options.reading_prior_share : 1.0;
    if (share >= threshold)
        return 0;
    const double floor = options.reading_prior_floor > 0 ? -options.reading_prior_floor : kNegInf;
    return options.reading_prior * (std::max)(std::log10(share / threshold), floor);
}

const ngram::LanguageModel *active_model(const DecodeOptions &options)
{
    if (options.language_model && options.language_model->valid())
        return options.language_model;
    return nullptr;
}

struct WordEdge
{
    std::size_t end = 0;
    std::string word;
    std::string key;
    double base_score = 0;
    ngram::WordIndex index = 0;
    // 占位边：缩写声母或查不到字的音节，只为让切分走得通，不进语言模型。
    bool placeholder = false;
    std::vector<const SyllableSpelling *> spellings;
};

class WordGraphBuilder
{
  public:
    WordGraphBuilder(const SpellingGraph &graph, const SpanLookup &lookup, const CharAccept &accept,
                     const DecodeOptions &options, WordEdgeMemo *memo)
        : graph_(graph), lookup_(lookup), accept_(accept), options_(options), model_(active_model(options)), memo_(memo)
    {
    }

    std::vector<std::vector<WordEdge>> build()
    {
        std::vector<std::vector<WordEdge>> words(graph_.size);
        for (std::size_t start = 0; start < graph_.size; ++start)
        {
            if (graph_.edges[start].empty())
                continue;
            sequences_ = 0;
            std::vector<const SyllableSpelling *> sequence;
            extend(start, sequence, words[start]);
        }
        return words;
    }

  private:
    void extend(std::size_t pos, std::vector<const SyllableSpelling *> &sequence, std::vector<WordEdge> &out)
    {
        if (pos >= graph_.size)
            return;
        for (const auto &spelling : graph_.edges[pos])
        {
            if (sequences_ >= options_.max_sequences_per_start)
                return;
            if (spelling.kind == SpellingKind::Initial)
            {
                // 声母缩写只单独成边，不拼进多字词：词格查的是完整读音。
                if (sequence.empty())
                    out.push_back(placeholder(spelling));
                continue;
            }
            ++sequences_;
            sequence.push_back(&spelling);
            emit(sequence, out);
            if (static_cast<int>(sequence.size()) < options_.max_phrase_syllables)
                extend(next_spelling_position(graph_, spelling.end), sequence, out);
            sequence.pop_back();
        }
    }

    WordEdge placeholder(const SyllableSpelling &spelling) const
    {
        WordEdge edge;
        edge.end = spelling.end;
        edge.placeholder = true;
        edge.base_score = options_.initial_penalty;
        edge.spellings.push_back(&spelling);
        return edge;
    }

    const std::vector<quanpin::LatticeLexeme> &rows_for(const quanpin::Segments &span, bool constrained)
    {
        std::string key = quanpin::join_segments(span);
        if (constrained)
            key.push_back('#');
        auto found = cache_.find(key);
        if (found == cache_.end())
            found = cache_
                        .emplace(std::move(key),
                                 lookup_ ? lookup_(span, constrained) : std::vector<quanpin::LatticeLexeme>{})
                        .first;
        return found->second;
    }

    // 这条拼写序列铺出来的词只取决于各音节的读音与辅码，跨按键记在 memo 里。
    static std::string memo_key(const std::vector<const SyllableSpelling *> &sequence)
    {
        std::string key;
        for (const auto *spelling : sequence)
        {
            key += spelling->quanpin;
            key.push_back(spelling->first ? spelling->first : '-');
            key.push_back(spelling->second ? spelling->second : '-');
            key.push_back('|');
        }
        return key;
    }

    void emit(const std::vector<const SyllableSpelling *> &sequence, std::vector<WordEdge> &out)
    {
        const std::vector<CachedWord> *words = nullptr;
        std::vector<CachedWord> local;
        if (memo_)
        {
            std::string key = memo_key(sequence);
            auto found = memo_->find(key);
            if (found == memo_->end())
                found = memo_->emplace(std::move(key), lookup_words(sequence)).first;
            words = &found->second;
        }
        else
        {
            local = lookup_words(sequence);
            words = &local;
        }

        if (words->empty())
        {
            // 单个音节查不到字时也留一条占位边，免得整条切分断掉；分数比声母缩写还低。
            if (sequence.size() == 1)
            {
                WordEdge edge = placeholder(*sequence.front());
                edge.base_score = options_.initial_penalty * 2;
                out.push_back(std::move(edge));
            }
            return;
        }
        for (const auto &word : *words)
        {
            WordEdge edge;
            edge.end = sequence.back()->end;
            edge.word = word.word;
            edge.key = word.key;
            edge.base_score = word.base_score;
            edge.index = word.index;
            edge.spellings = sequence;
            out.push_back(std::move(edge));
        }
    }

    std::vector<CachedWord> lookup_words(const std::vector<const SyllableSpelling *> &sequence)
    {
        quanpin::Segments span;
        bool constrained = false;
        for (const auto *spelling : sequence)
        {
            span.push_back(spelling->quanpin);
            constrained = constrained || spelling->has_aux();
        }
        const auto &rows = rows_for(span, constrained);

        std::vector<const quanpin::LatticeLexeme *> accepted;
        for (const auto &row : rows)
        {
            if (static_cast<int>(accepted.size()) >= options_.span_limit)
                break;
            if (row.value.empty())
                continue;
            const auto chars = split_utf8_chars(row.value);
            if (chars.size() != sequence.size())
                continue;
            bool ok = true;
            for (std::size_t i = 0; ok && i < sequence.size(); ++i)
            {
                if (sequence[i]->has_aux())
                    ok = accept_ && accept_(chars[i], sequence[i]->first, sequence[i]->second);
            }
            if (ok)
                accepted.push_back(&row);
        }

        std::vector<CachedWord> words;
        // 按读音分开求和，模糊读音的行不压低敲出读音的占比，见 quanpin::build_graph。
        std::unordered_map<std::string, std::int64_t> reading_totals;
        for (const auto *row : accepted)
            reading_totals[row->key] += row->weight > 0 ? row->weight : 0;
        const std::string span_key = quanpin::join_segments(span);
        for (const auto *row : accepted)
        {
            CachedWord word;
            word.word = row->value;
            word.key = row->key.empty() ? span_key : row->key;
            if (model_)
            {
                word.index = model_->index(word.word);
                word.base_score = dictionary_tiebreak(row->weight, options_) +
                                  reading_prior(row->weight, reading_totals[row->key], options_);
            }
            else
            {
                word.base_score = heuristic_log_prob(row->weight, sequence.size(), options_);
            }
            word.base_score -= row->penalty;
            words.push_back(std::move(word));
        }
        return words;
    }

    const SpellingGraph &graph_;
    const SpanLookup &lookup_;
    const CharAccept &accept_;
    const DecodeOptions &options_;
    const ngram::LanguageModel *model_;
    WordEdgeMemo *memo_;
    std::unordered_map<std::string, std::vector<quanpin::LatticeLexeme>> cache_;
    int sequences_ = 0;
};

// 搭配打分的尾窗：每条状态转移都要生成一个新尾窗，定长缓冲免掉逐次堆分配，见 collocation_scoring.h。
using quanpin::CollocationTail;

struct Hyp
{
    double score = kNegInf;
    int prev_pos = -1;
    int prev_idx = -1;
    // 走到这个假设的那条边；分隔符直通时为空。
    const WordEdge *edge = nullptr;
    ngram::State state;
    CollocationTail collocation_tail;
};

// 推进到某列、尚未剪枝的候选：只带打分和语言模型状态，搭配尾窗等剪枝后幸存了再算。
// 剪枝只看分数，候选与完整假设的推入顺序、分数逐个相同，partial_sort 排出的幸存者和先后也就相同。
struct Cand
{
    double score = kNegInf;
    int prev_pos = -1;
    int prev_idx = -1;
    const WordEdge *edge = nullptr;
    ngram::State state;
};

template <typename T> void keep_beam(std::vector<T> &column, int beam)
{
    if (static_cast<int>(column.size()) <= beam)
        return;
    std::partial_sort(column.begin(), column.begin() + beam, column.end(),
                      [](const T &a, const T &b) { return a.score > b.score; });
    column.resize(static_cast<std::size_t>(beam));
}

using WordGraph = std::vector<std::vector<WordEdge>>;

// 影响打分、却不体现在词边内容里的选项。词边本身（分数、词、键）逐项比对，不进签名。
struct DecodeSignature
{
    int beam = 0;
    const ngram::LanguageModel *model = nullptr;
    bool collocation = false;
    double collocation_weight = 0;

    bool operator==(const DecodeSignature &other) const
    {
        return beam == other.beam && model == other.model && collocation == other.collocation &&
               collocation_weight == other.collocation_weight;
    }
};

bool same_scoring(const WordEdge &a, const WordEdge &b)
{
    // spellings 只决定输出的切分，不参与打分；复用时假设会改指到新图里位置相同的那条边，输出照新图来。
    return a.placeholder == b.placeholder && a.base_score == b.base_score && a.index == b.index && a.word == b.word &&
           a.key == b.key;
}

// 每个终点上的边按原顺序排好（稳定排序），终点相同的边的相对先后就是它们推进同一列的先后。
std::vector<std::size_t> order_by_end(const std::vector<WordEdge> &edges)
{
    std::vector<std::size_t> order(edges.size());
    for (std::size_t i = 0; i < order.size(); ++i)
        order[i] = i;
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return edges[a].end < edges[b].end; });
    return order;
}
} // namespace

struct DecodeCache::State
{
    bool valid = false;
    DecodeSignature signature;
    std::size_t n = 0;
    WordGraph words;
    std::vector<bool> skip;
    // rear[e]：终点 e 之后只剩分隔符（搭配打分的「句尾」）。
    std::vector<bool> rear;
    // 列 0..n-1 是剪枝后的完整假设；末列不剪枝，原样留成候选。
    std::vector<std::vector<Hyp>> columns;
    std::vector<Cand> final_column;
};

DecodeCache::DecodeCache() : state_(std::make_unique<State>())
{
}
DecodeCache::~DecodeCache() = default;
DecodeCache::DecodeCache(DecodeCache &&) noexcept = default;
DecodeCache &DecodeCache::operator=(DecodeCache &&) noexcept = default;

void DecodeCache::clear()
{
    if (state_)
        *state_ = State{};
}

namespace
{
// 能原样复用的最大列号 P：列 0..P 的全部入边与上次相同。列 p 的入边来自所有 q < p 的列：
// q 的分隔符直通（只到 q+1）和 q 上终点为 p 的词边（内容、先后、句尾标记）。返回 0 表示只有起点列可用。
std::size_t reusable_prefix(const DecodeCache::State &old, const WordGraph &words, const std::vector<bool> &skip,
                            const std::vector<bool> &rear, std::size_t n,
                            std::unordered_map<const WordEdge *, const WordEdge *> &remap)
{
    std::size_t limit = (std::min)(old.n, n);
    // 上次的末列没剪枝，这次若不是末列就要剪：只在两次长度相同时才可能整列复用到末列。
    if (old.n != n && limit == n)
        limit = n - 1;
    for (std::size_t q = 0; q < limit; ++q)
    {
        if (old.skip[q] != skip[q])
        {
            limit = q;
            break;
        }
        const auto &old_edges = old.words[q];
        const auto &new_edges = words[q];
        const auto old_order = order_by_end(old_edges);
        const auto new_order = order_by_end(new_edges);
        std::size_t i = 0;
        std::size_t j = 0;
        // 逐个终点比对，终点超过 limit 的边推进的是要重算的列，不必比。
        while (true)
        {
            const std::size_t old_end = i < old_order.size() ? old_edges[old_order[i]].end : SIZE_MAX;
            const std::size_t new_end = j < new_order.size() ? new_edges[new_order[j]].end : SIZE_MAX;
            const std::size_t end = (std::min)(old_end, new_end);
            if (end > limit)
                break;
            bool same = old_end == new_end && old.rear[end] == rear[end];
            std::size_t i2 = i;
            std::size_t j2 = j;
            while (i2 < old_order.size() && old_edges[old_order[i2]].end == end)
                ++i2;
            while (j2 < new_order.size() && new_edges[new_order[j2]].end == end)
                ++j2;
            same = same && i2 - i == j2 - j;
            for (std::size_t k = 0; same && k < i2 - i; ++k)
                same = same_scoring(old_edges[old_order[i + k]], new_edges[new_order[j + k]]);
            if (!same)
            {
                // 终点 end 这一列的入边变了：它和它之后的列都要重算。
                limit = end - 1;
                break;
            }
            for (std::size_t k = 0; k < i2 - i; ++k)
                remap[&old_edges[old_order[i + k]]] = &new_edges[new_order[j + k]];
            i = i2;
            j = j2;
        }
    }
    return limit;
}
} // namespace

std::optional<DecodedPath> decode_best_path(const SpellingGraph &graph, const SpanLookup &lookup,
                                            const CharAccept &accept, const DecodeOptions &options, WordEdgeMemo *memo,
                                            DecodeCache *cache)
{
    if (graph.empty() || graph.size == 0)
        return std::nullopt;

    const std::size_t n = graph.size;
    const ngram::LanguageModel *model = active_model(options);
    const bool collocation = options.collocation_scorer && options.collocation_weight > 0.0;
    WordGraph words = WordGraphBuilder(graph, lookup, accept, options, memo).build();

    DecodeSignature signature;
    signature.beam = options.beam;
    signature.model = model;
    signature.collocation = collocation;
    signature.collocation_weight = collocation ? options.collocation_weight : 0.0;
    std::vector<bool> skip(graph.skip.begin(), graph.skip.begin() + static_cast<std::ptrdiff_t>(n));
    std::vector<bool> rear(n + 1);
    for (std::size_t end = 0; end <= n; ++end)
        rear[end] = next_spelling_position(graph, end) == n;

    // columns[p]：列 p 剪枝后的完整假设；pending[p]：推进到列 p、还没剪枝的候选。
    // 每列在轮到它推进出边之前剪枝并补全，任一时刻一列只在其中一边有内容。
    std::vector<std::vector<Hyp>> columns(n + 1);
    std::vector<std::vector<Cand>> pending(n + 1);
    // 列 0..reused 原样取自上次解码，不再推进它们之间的转移。
    std::size_t reused = 0;
    DecodeCache::State *state = cache ? cache->state_.get() : nullptr;
    if (state && state->valid && state->signature == signature)
    {
        std::unordered_map<const WordEdge *, const WordEdge *> remap;
        reused = reusable_prefix(*state, words, skip, rear, n, remap);
        bool remapped = true;
        const auto relink = [&](const WordEdge *&edge) {
            if (!edge)
                return;
            const auto found = remap.find(edge);
            if (found == remap.end())
            {
                remapped = false;
                return;
            }
            edge = found->second;
        };
        for (std::size_t pos = 0; reused > 0 && remapped && pos <= reused; ++pos)
        {
            // 上次的末列没剪枝、留的是候选；它只可能是复用前缀的最后一列。
            if (pos == state->n)
            {
                pending[pos] = std::move(state->final_column);
                for (auto &cand : pending[pos])
                    relink(cand.edge);
            }
            else
            {
                columns[pos] = std::move(state->columns[pos]);
                for (auto &hyp : columns[pos])
                    relink(hyp.edge);
            }
        }
        if (!remapped)
        {
            // 按构造不会发生；万一发生就放弃复用，整句照常从头解。
            reused = 0;
            for (auto &column : columns)
                column.clear();
            for (auto &column : pending)
                column.clear();
        }
    }
    if (state)
        state->valid = false;
    if (reused == 0)
    {
        Hyp start;
        start.score = 0.0;
        // 与 decode_word_lattice 一样从空上下文起步，见那边的注释。
        if (model)
            start.state = model->null_state();
        columns[0].push_back(std::move(start));
    }

    for (std::size_t pos = 0; pos < n; ++pos)
    {
        // 剪枝并补全：幸存的候选才拷贝搭配尾窗（复用来的已剪枝列 pending 为空，原样不动）。
        if (!pending[pos].empty())
        {
            keep_beam(pending[pos], options.beam);
            auto &column = columns[pos];
            column.reserve(pending[pos].size());
            for (auto &cand : pending[pos])
            {
                const Hyp &parent =
                    columns[static_cast<std::size_t>(cand.prev_pos)][static_cast<std::size_t>(cand.prev_idx)];
                Hyp hyp;
                hyp.score = cand.score;
                hyp.prev_pos = cand.prev_pos;
                hyp.prev_idx = cand.prev_idx;
                hyp.edge = cand.edge;
                hyp.state = cand.state;
                // 关闭搭配项时尾窗始终为空，不为每个假设白拷一次。
                if (!cand.edge || (collocation && cand.edge->placeholder))
                    hyp.collocation_tail = parent.collocation_tail;
                else if (collocation)
                    hyp.collocation_tail = parent.collocation_tail.extended(cand.edge->word);
                column.push_back(std::move(hyp));
            }
            pending[pos].clear();
        }
        if (columns[pos].empty())
            continue;
        for (int hi = 0; hi < static_cast<int>(columns[pos].size()); ++hi)
        {
            const Hyp &hyp = columns[pos][static_cast<std::size_t>(hi)];
            if (graph.skip[pos] && pos + 1 > reused)
            {
                Cand next;
                next.score = hyp.score;
                next.prev_pos = static_cast<int>(pos);
                next.prev_idx = hi;
                next.state = hyp.state;
                pending[pos + 1].push_back(next);
            }
            for (const auto &edge : words[pos])
            {
                // 推进复用列的转移上次已经做过，结果就在那些列里。
                if (edge.end <= reused)
                    continue;
                Cand next;
                next.score = hyp.score + edge.base_score;
                if (edge.placeholder || !model)
                    next.state = hyp.state;
                if (!edge.placeholder)
                {
                    if (model)
                        next.score += model->score(hyp.state, edge.index, next.state);
                    if (collocation)
                        next.score +=
                            options.collocation_weight *
                            options.collocation_scorer(hyp.collocation_tail.view(), edge.word, rear[edge.end]);
                }
                next.prev_pos = static_cast<int>(pos);
                next.prev_idx = hi;
                next.edge = &edge;
                pending[edge.end].push_back(next);
            }
        }
    }

    const auto &final_col = pending[n];
    if (final_col.empty())
        return std::nullopt;
    const auto best = std::max_element(final_col.begin(), final_col.end(),
                                       [](const Cand &a, const Cand &b) { return a.score < b.score; });

    DecodedPath path;
    path.log_prob = best->score;
    std::vector<const WordEdge *> edges;
    if (best->edge)
        edges.push_back(best->edge);
    int pos = best->prev_pos;
    int idx = best->prev_idx;
    while (pos > 0 && idx >= 0)
    {
        const Hyp &hyp = columns[static_cast<std::size_t>(pos)][static_cast<std::size_t>(idx)];
        if (hyp.edge)
            edges.push_back(hyp.edge);
        pos = hyp.prev_pos;
        idx = hyp.prev_idx;
    }
    std::reverse(edges.begin(), edges.end());
    for (const auto *edge : edges)
    {
        path.complete = path.complete && !edge->placeholder;
        path.sentence += edge->word;
        if (!edge->placeholder)
        {
            if (!path.key.empty())
                path.key.push_back('\'');
            path.key += edge->key;
            path.words.push_back(edge->word);
        }
        for (const auto *spelling : edge->spellings)
            path.syllables.push_back(*spelling);
    }

    if (state)
    {
        // 外层 vector 整体移交，内层的词边不搬家，假设里指向它们的指针在缓存里仍然有效。
        state->signature = signature;
        state->n = n;
        state->words = std::move(words);
        state->skip = std::move(skip);
        state->rear = std::move(rear);
        state->columns = std::move(columns);
        state->final_column = std::move(pending[n]);
        state->valid = true;
    }
    return path;
}

} // namespace direct_helpcode
