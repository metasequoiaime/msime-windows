#pragma once
#include "../core/fuzzy_pinyin_options.h"
#include "../core/word_item.h"
#include "quanpin_utils.h"
#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace quanpin
{
// 模糊读音的折扣。开模糊音等于说「这个音我可能没分清」，模糊读音应当与敲出的读音按词频混排，
// 而不是整组垫在后面：min 下的「明」（286 万）该排在「敏」（20 万）前，更该排在 min 那几十个
// 权重为 0 的生僻字前。折扣保证敲出读音的常用字（「民」90 万）仍压得住模糊读音。
constexpr double kFuzzyWeightRatio = 0.2;
// 词格里路径每走一个模糊音节扣的分（log10）。拿 eval_quanpin_sentence 的合法输入集加模糊音
// 例句标定：只开 in/ing 时 0.7~1.0 都不改变合法输入的首选，lin'yi'bian 照样解出「另一边」；
// 规则全开时 wo'xiang 要 1.5 才不被 ian/iang 读成「我先」，但那时 an/ang 的「晚宴上买」又会
// 压过「蜿蜒山脉的另一边」。取 1.0（模糊读音的句概率要高出 10 倍才翻盘），按常见的只开几条
// 规则调。
constexpr double kFuzzyLatticePenaltyLog = 1.0;
// 词格每个跨度最多再查几条模糊变体。跨度最长 7 个音节，规则全开时变体按乘积增长。
constexpr std::size_t kFuzzyLatticeVariantLimit = 16;
constexpr std::size_t kMaxFuzzyResegmentInputLength = 64;

inline std::pair<std::string, std::string> split_initial_final(const std::string &syllable)
{
    std::string initial;
    if (syllable.rfind("zh", 0) == 0 || syllable.rfind("ch", 0) == 0 || syllable.rfind("sh", 0) == 0)
        initial = syllable.substr(0, 2);
    else if (!syllable.empty() && std::string("bpmfdtnlgkhjqxrzcsyw").find(syllable[0]) != std::string::npos)
        initial = syllable.substr(0, 1);
    return {initial, syllable.substr(initial.size())};
}

inline std::size_t fuzzy_max_spelling_length()
{
    static const std::size_t length =
        std::max_element(intact_pinyin_list().begin(), intact_pinyin_list().end(),
                         [](const std::string &lhs, const std::string &rhs) { return lhs.size() < rhs.size(); })
            ->size();
    return length;
}

inline std::vector<std::string> fuzzy_syllables(const std::string &syllable, metasequoia::FuzzyPinyinOptions options)
{
    using R = metasequoia::FuzzyPinyinRule;
    struct Pair
    {
        const char *a;
        const char *b;
        R rule;
    };
    static const std::array<Pair, 6> initials = {{{"z", "zh", R::Z_ZH},
                                                  {"c", "ch", R::C_CH},
                                                  {"s", "sh", R::S_SH},
                                                  {"n", "l", R::N_L},
                                                  {"f", "h", R::F_H},
                                                  {"r", "l", R::R_L}}};
    static const std::array<Pair, 5> finals = {{{"an", "ang", R::AN_ANG},
                                                {"en", "eng", R::EN_ENG},
                                                {"in", "ing", R::IN_ING},
                                                {"ian", "iang", R::IAN_IANG},
                                                {"uan", "uang", R::UAN_UANG}}};
    const auto &legal = intact_pinyin_set();
    if (!options.rules)
        return {syllable};
    // 不做「不合法但又是合法音节前缀就不展开」的过滤：sua/zua/cua 既是 suan/cuan/zuan 的前缀，
    // 也是 shua/chua/zhua 的模糊写法；len、nia 等同理。精确前缀补全由查询侧另行给出，
    // 模糊层在这里一律按规则翻转，否则这些拼写永远匹配不到目标读音（#1827、#1797）。
    const auto [initial, final] = split_initial_final(syllable);
    std::vector<std::string> starts{initial}, ends{final}, result;
    for (const auto &pair : initials)
        if (options.enabled(pair.rule))
        {
            if (initial == pair.a)
                starts.push_back(pair.b);
            else if (initial == pair.b)
                starts.push_back(pair.a);
        }
    for (const auto &pair : finals)
        if (options.enabled(pair.rule))
        {
            if (final == pair.a)
                ends.push_back(pair.b);
            else if (final == pair.b)
                ends.push_back(pair.a);
        }
    for (const auto &start : starts)
        for (const auto &end : ends)
        {
            const auto candidate = start + end;
            if (legal.count(candidate) && candidate != syllable &&
                split_initial_final(candidate) == std::make_pair(start, end) &&
                std::find(result.begin(), result.end(), candidate) == result.end())
                result.push_back(candidate);
        }
    if (legal.count(syllable))
    {
        result.insert(result.begin(), syllable);
        return result;
    }
    if (result.empty())
        return {syllable};
    return result;
}

// A bounded beam prevents exponential queries for phrases with many enabled rules.
inline std::vector<Segments> fuzzy_segmentations(const Segments &segments, metasequoia::FuzzyPinyinOptions options,
                                                 std::size_t limit = 64)
{
    if (!options.rules || segments.empty() || limit == 0)
        return {};
    std::vector<Segments> paths{{}};
    for (const auto &syllable : segments)
    {
        const auto alternatives = fuzzy_syllables(syllable, options);
        std::vector<Segments> next;
        for (const auto &path : paths)
            for (const auto &alternative : alternatives)
            {
                if (next.size() == limit)
                    break;
                auto copy = path;
                copy.push_back(alternative);
                next.push_back(std::move(copy));
            }
        paths = std::move(next);
    }
    paths.erase(std::remove(paths.begin(), paths.end(), segments), paths.end());
    return paths;
}

inline bool fuzzy_spelling_accepted(const std::string &piece, metasequoia::FuzzyPinyinOptions options)
{
    if (intact_pinyin_set().count(piece))
        return true;
    const auto alternatives = fuzzy_syllables(piece, options);
    return alternatives.size() != 1 || alternatives.front() != piece;
}

inline std::vector<std::vector<bool>> fuzzy_piece_table(const std::string &text,
                                                        metasequoia::FuzzyPinyinOptions options)
{
    const auto max_length = fuzzy_max_spelling_length();
    const auto size = text.size();
    std::vector<std::vector<bool>> table(size + 1, std::vector<bool>(size + 1, false));
    for (std::size_t start = 0; start < size; ++start)
        for (std::size_t end = start + 1; end <= std::min(size, start + max_length); ++end)
            table[start][end] = fuzzy_spelling_accepted(text.substr(start, end - start), options);
    return table;
}

inline std::optional<Segments> fuzzy_min_cut(const std::string &text, const std::vector<std::vector<bool>> &table,
                                             std::size_t length)
{
    const auto max_length = fuzzy_max_spelling_length();
    std::vector<std::optional<Segments>> best(length + 1);
    best[length] = Segments{};
    for (std::size_t start = length; start-- > 0;)
        for (std::size_t end = start + 1; end <= std::min(length, start + max_length); ++end)
        {
            if (!table[start][end] || !best[end])
                continue;
            Segments candidate{text.substr(start, end - start)};
            candidate.insert(candidate.end(), best[end]->begin(), best[end]->end());
            if (!best[start] || candidate.size() < best[start]->size() ||
                (candidate.size() == best[start]->size() && candidate.front().size() < best[start]->front().size()))
                best[start] = std::move(candidate);
        }
    return best[0];
}

inline Segments fuzzy_resegment(const std::string &typed, metasequoia::FuzzyPinyinOptions options)
{
    if (!options.rules || typed.size() > kMaxFuzzyResegmentInputLength)
        return {};
    std::vector<std::string> parts(1);
    for (const char c : typed)
    {
        if (c == '\'')
            parts.emplace_back();
        else
            parts.back() += c;
    }
    const auto max_length = fuzzy_max_spelling_length();
    Segments result;
    bool has_fuzzy_only = false;
    const auto append = [&](const Segments &cut) {
        for (const auto &piece : cut)
        {
            has_fuzzy_only = has_fuzzy_only || intact_pinyin_set().count(piece) == 0;
            result.push_back(piece);
        }
    };
    for (std::size_t index = 0; index < parts.size(); ++index)
    {
        const auto &text = parts[index];
        const auto table = fuzzy_piece_table(text, options);
        if (index + 1 < parts.size())
        {
            const auto cut = fuzzy_min_cut(text, table, text.size());
            if (!cut)
                return {};
            append(*cut);
            continue;
        }
        // 最后一段可能还没敲完：取能整段切开的最长前缀，只做一次正向可达扫描和一次最少切分，
        // 不对每个长度各跑一遍 DP（每次按键都会走到这里）。
        std::vector<bool> reachable(text.size() + 1, false);
        reachable[0] = true;
        for (std::size_t end = 1; end <= text.size(); ++end)
            for (std::size_t start = end > max_length ? end - max_length : 0; start < end && !reachable[end]; ++start)
                reachable[end] = reachable[start] && table[start][end];
        std::size_t length = text.size();
        while (length > 0 && !reachable[length])
            --length;
        if (length > 0)
        {
            if (const auto cut = fuzzy_min_cut(text, table, length))
                append(*cut);
        }
    }
    return has_fuzzy_only ? result : Segments{};
}

inline bool is_exact_dictionary_row(const WordItem &item)
{
    return !item.fuzzy && (item.source == CandidateSource::Database || item.source == CandidateSource::UserDatabase);
}

// 词格、Google 整句、搭配和神经网络猜出来的整句：权重是路径分，不是词频。
inline bool is_guessed_sentence(const WordItem &item)
{
    return item.sentence_association && !item.fuzzy &&
           (item.source == CandidateSource::Fallback || item.source == CandidateSource::Generated ||
            item.source == CandidateSource::Collocation || item.source == CandidateSource::NeuralKeyboard ||
            item.source == CandidateSource::NeuralDesktop);
}

template <typename Group>
std::vector<WordItem> place_whole_fuzzy_candidates(std::vector<WordItem> merged, std::vector<WordItem> whole,
                                                   std::size_t letters, Group group)
{
    const auto covers_whole_input = [&](const WordItem &item) {
        return is_exact_dictionary_row(item) && group(item) == letters;
    };
    // 模糊行、猜出来的整句，以及同词但只覆盖部分输入的词库前缀行（如 sei 在 s'ei 切分下
    // 先落出的单字母初始候选 谁[s]）可以让位给覆盖整串的模糊行：后者才是完整解释，选中时
    // 才能把敲入的字母全部消化掉。用户词、纠错裁决、固定位与云候选代表真实选择，保持不删。
    const auto yields_to_whole_fuzzy = [&](const WordItem &item) {
        return item.fuzzy || is_guessed_sentence(item) ||
               (group(item) < letters && is_exact_dictionary_row(item) && item.source == CandidateSource::Database &&
                item.corrected_from.empty() && item.fixed_position == 0);
    };
    // 纠错裁决和固定位不让整串模糊行插到前面，和 merge_fuzzy_candidates 一样保持原位。
    const auto keeps_position = [](const WordItem &item) {
        return item.fixed_position > 0 || !item.corrected_from.empty();
    };
    std::stable_sort(whole.begin(), whole.end(),
                     [](const WordItem &a, const WordItem &b) { return a.weight > b.weight; });
    std::unordered_set<std::string> seen;
    std::vector<WordItem> placed_rows;
    for (auto &row : whole)
    {
        if (!seen.insert(row.word).second)
            continue;
        const bool kept_row_present = std::any_of(merged.begin(), merged.end(), [&](const WordItem &item) {
            return item.word == row.word && !yields_to_whole_fuzzy(item);
        });
        if (!kept_row_present)
            placed_rows.push_back(std::move(row));
    }
    for (const auto &row : placed_rows)
        merged.erase(
            std::remove_if(merged.begin(), merged.end(),
                           [&](const WordItem &item) { return item.word == row.word && yields_to_whole_fuzzy(item); }),
            merged.end());
    std::size_t next = 0;
    for (auto &row : placed_rows)
    {
        std::size_t position = next;
        while (position < merged.size() &&
               (keeps_position(merged[position]) ||
                (covers_whole_input(merged[position]) &&
                 static_cast<double>(merged[position].weight) >= static_cast<double>(row.weight) * kFuzzyWeightRatio)))
            ++position;
        merged.insert(merged.begin() + static_cast<std::ptrdiff_t>(position), std::move(row));
        next = position + 1;
    }
    return merged;
}

// 把模糊候选归并进精确候选。group 是候选覆盖的输入长度，大的在前。精确列表的次序原样保留：
// 整句、保护位、调频与纠错裁决的结果都留在原处（不能按 group 重排它——纠错读法的字母比敲的少，
// 重排会把 jiuzheeyang 裁决出的「就这样」压到字面读法下面）。模糊行按 group、权重排好后
// 逐个插到第一个「比它短」或「同长而权重低于它折后权重」的精确词库行前面。
template <typename Group>
std::vector<WordItem> merge_fuzzy_candidates(std::vector<WordItem> exact, std::vector<WordItem> fuzzy, Group group)
{
    // 词格和 Google 整句会猜出模糊读音的整词：qingdian 打开 in/ing 时，词格可能把
    // 「亲电」当整句先生成出来，而词库里 qin'dian 本来就有这一行。原来按词去重保留先到的
    // 那一项，留下的是猜出来的整句（权重是路径分，不是词频），真正带频率的词库行被删掉。
    // 选它时 adjust_candidate_ranking 只认 Database/UserDatabase，一行权重都写不进去，
    // 用户怎么选都调不动（#1172）。同一条整句的 canonical 是猜出来的读音，和词库行的
    // 模糊读音本来就可能不同（zhixin 的「执行」猜成 zhi'xin，词库行在 zhi'xing），所以
    // 只按词比对：同词时让出猜出来的整句，留下词库行，调频才能落到真实的权重上。
    // 精确读音的词库行不算猜出来的整句，照旧由它去重掉模糊行。
    std::unordered_set<std::string> fuzzy_dictionary_words;
    for (const auto &item : fuzzy)
    {
        if (item.source == CandidateSource::Database || item.source == CandidateSource::UserDatabase)
        {
            fuzzy_dictionary_words.insert(item.word);
        }
    }
    if (!fuzzy_dictionary_words.empty())
    {
        exact.erase(std::remove_if(exact.begin(), exact.end(),
                                   [&](const WordItem &item) {
                                       return is_guessed_sentence(item) && fuzzy_dictionary_words.count(item.word) != 0;
                                   }),
                    exact.end());
    }
    std::unordered_set<std::string> seen;
    for (const auto &item : exact)
        seen.insert(item.word);
    fuzzy.erase(std::remove_if(fuzzy.begin(), fuzzy.end(),
                               [&](const WordItem &item) { return !seen.insert(item.word).second; }),
                fuzzy.end());
    std::stable_sort(fuzzy.begin(), fuzzy.end(), [&](const WordItem &a, const WordItem &b) {
        const auto ga = group(a), gb = group(b);
        return ga != gb ? ga > gb : a.weight > b.weight;
    });
    const auto ranked_by_weight = [](const WordItem &item) { return is_exact_dictionary_row(item); };
    std::vector<WordItem> merged;
    merged.reserve(exact.size() + fuzzy.size());
    std::size_t i = 0, j = 0;
    while (i < exact.size() || j < fuzzy.size())
    {
        bool take_fuzzy = i == exact.size();
        if (!take_fuzzy && j < fuzzy.size() && ranked_by_weight(exact[i]))
        {
            const auto ge = group(exact[i]), gf = group(fuzzy[j]);
            take_fuzzy = ge != gf ? gf > ge
                                  : static_cast<double>(exact[i].weight) <
                                        static_cast<double>(fuzzy[j].weight) * kFuzzyWeightRatio;
        }
        merged.push_back(std::move(take_fuzzy ? fuzzy[j++] : exact[i++]));
    }
    return merged;
}
} // namespace quanpin
