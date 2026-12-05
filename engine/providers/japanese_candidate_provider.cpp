#include "japanese_candidate_provider.h"
#include "../japanese/japanese_matrix_search.h"
#include "../japanese/japanese_completion.h"
#include "../japanese/romaji_converter.h"
#include "../quanpin/quanpin_query.h"
#include <algorithm>
#include <mutex>
#include <iterator>
#include <unordered_map>
#include "../core/data_path.h"
#include "../contracts/assets/assets.h"
#include <unordered_set>
#include <utility>

namespace
{
constexpr int kNoMutation = 0;

using SharedDecoder = std::shared_ptr<const japanese::JapaneseSentenceDecoder>;

SharedDecoder SharedSentenceDecoder(const std::string &path)
{
    static std::mutex mutex;
    static std::unordered_map<std::string, std::weak_ptr<const japanese::JapaneseSentenceDecoder>> models;
    std::lock_guard lock(mutex);
    for (auto it = models.begin(); it != models.end();)
        it = it->second.expired() ? models.erase(it) : std::next(it);
    auto &entry = models[path];
    if (auto existing = entry.lock())
        return existing;
    auto model = std::make_shared<const japanese::JapaneseSentenceDecoder>(path);
    if (model->ready())
        entry = model;
    return model;
}

// WordItem 默认带 Quanpin。日文候选必须标上自己的方案，否则调频、置顶、造词会把罗马音当拼音键，
// 把日文词写进拼音词库的日志，升级回放时它们就成了中文候选（#869）。
WordItem JapaneseItem(const std::string &code, const std::string &value, std::int64_t weight, CandidateSource source)
{
    WordItem item(code, value, weight, source, code);
    item.scheme = SchemeType::JapaneseRomaji;
    return item;
}

void AppendUnique(std::vector<WordItem> &items, std::unordered_set<std::string> &seen, const std::string &code,
                  const std::string &value, std::int64_t weight, CandidateSource source = CandidateSource::Database)
{
    if (!value.empty() && seen.insert(value).second)
    {
        items.push_back(JapaneseItem(code, value, weight, source));
    }
}

std::string EscapeLikePrefix(const std::string &code)
{
    std::string escaped;
    escaped.reserve(code.size() + 1);
    for (const char ch : code)
    {
        if (ch == '%' || ch == '_' || ch == '#')
            escaped.push_back('#');
        escaped.push_back(ch);
    }
    escaped.push_back('%');
    return escaped;
}
// For a long-vowel reading, a shared katakana prefix followed by competing
// transcriptions is evidence for trying the corpus loanword model. A stable
// mixed-script clause retains its conversion.
bool CompetingLoanwordTails(const std::string &katakana, const std::vector<japanese::SentenceCandidate> &paths)
{
    if (paths.size() < 2)
        return false;
    const auto &first = paths.front();
    size_t prefix = 0;
    while (prefix + 3 <= katakana.size() && first.text.compare(prefix, 3, katakana, prefix, 3) == 0)
        prefix += 3;
    if (prefix < 6 || prefix == katakana.size())
        return false;
    return std::any_of(paths.begin() + 1, paths.end(), [&](const auto &path) {
        return path.reading_length == first.reading_length && path.cost <= first.cost + 1800 &&
               path.text.size() > prefix && path.text.compare(0, prefix, first.text, 0, prefix) == 0 &&
               path.text.compare(prefix, 3, first.text, prefix, 3) != 0;
    });
}
} // namespace

JapaneseCandidateProvider::JapaneseCandidateProvider(std::string db_path, std::string model_path)
    : db_path_(db_path.empty() ? quanpin::get_default_db_path() : std::move(db_path)),
      model_path_(model_path.empty()
                      ? metasequoia::path_to_utf8(metasequoia::data_file_path(metasequoia::assets::japanese_model))
                      : std::move(model_path))
{
}

JapaneseCandidateProvider::~JapaneseCandidateProvider()
{
    close_database();
}

std::vector<WordItem> JapaneseCandidateProvider::query(const QueryRequest &request)
{
    if (!request.valid || request.scheme != SchemeType::JapaneseRomaji)
    {
        return {};
    }

    const auto segment = japanese::FirstRomajiSegment(request.raw_input);
    if (segment.empty())
        return {};
    if (segment.size() == request.raw_input.size())
        return query_segment(request, false);

    const size_t start = static_cast<size_t>(segment.data() - request.raw_input.data());
    QueryRequest active = request;
    active.raw_input = std::string(segment);
    active.raw_input_with_cases = request.raw_input_with_cases.substr(start, segment.size());
    auto items = query_segment(active, start + segment.size() < request.raw_input.size());
    for (auto &item : items)
        item.pinyin.insert(0, request.raw_input_with_cases, 0, start);
    return items;
}

std::vector<WordItem> JapaneseCandidateProvider::query_segment(const QueryRequest &request, bool closed)
{
    std::vector<WordItem> candidates;
    std::unordered_set<std::string> seen;

    // 单独按 '-' 时给出两个候选：长音符 ー 在前，普通连字符 '-' 在后。
    // 这里直接返回，避免句子搜索在两项之间插进无关候选。
    if (request.raw_input == "-")
    {
        AppendUnique(candidates, seen, request.raw_input_with_cases, "ー", 1000000, CandidateSource::Generated);
        AppendUnique(candidates, seen, request.raw_input_with_cases, "-", 999999, CandidateSource::Generated);
        return candidates;
    }

    const auto conversion = japanese::ConvertRomaji(request.raw_input);
    const bool kana_first = japanese::IsSingleKanaConversion(conversion);

    if (kana_first)
    {
        AppendUnique(candidates, seen, request.raw_input_with_cases, conversion.hiragana, 1000000,
                     CandidateSource::Generated);
        AppendUnique(candidates, seen, request.raw_input_with_cases, japanese::HiraganaToKatakana(conversion.hiragana),
                     999999, CandidateSource::Generated);
    }

    std::string completion_base;
    bool exact_word = false;
    bool prefer_katakana = conversion.complete && request.raw_input.find('-') != std::string::npos;
    if (!sentence_decoder_)
        sentence_decoder_ = SharedSentenceDecoder(model_path_);
    if (sentence_decoder_ && sentence_decoder_->ready())
    {
        if (!closed && !conversion.hiragana.empty() && !conversion.pending.empty())
        {
            const auto next_kana = japanese::KanaForRomajiPrefix(conversion.pending);
            const auto words = sentence_decoder_->PrefixLemmasContinuing(conversion.hiragana, next_kana, 48);
            // If the first page only extends beyond the pending mora, offer short
            // grammatical continuations before those longer dictionary compounds.
            const auto page_end = words.begin() + (std::min)(words.size(), size_t{5});
            const bool has_short = std::any_of(words.begin(), page_end, [&](const auto &word) {
                return std::binary_search(next_kana.begin(), next_kana.end(),
                                          word.reading.substr(conversion.hiragana.size()));
            });
            // Keep well-supported short dictionary words at the front, then
            // give productive forms a place before speculative longer compounds.
            if (has_short)
                for (auto it = words.begin(); it != page_end; ++it)
                    AppendUnique(candidates, seen, request.raw_input_with_cases, it->surface, 980000 - it->word_cost,
                                 CandidateSource::Database);
            const auto forms = sentence_decoder_->PredictWordForms(conversion.hiragana, next_kana);
            const auto append_form = [&](const auto &form) {
                AppendUnique(candidates, seen, request.raw_input_with_cases, form.text, 980000 - form.cost,
                             CandidateSource::Generated);
            };
            for (size_t i = 0; i < (std::min)(forms.size(), size_t{2}); ++i)
                append_form(forms[i]);
            // Also offer the best complete conversion one mora ahead. Decode
            // the whole reading, preserving normal word boundaries and POS costs.
            if (!has_short && !forms.empty() && conversion.hiragana.size() <= 36)
            {
                std::vector<japanese::SentenceCandidate> literal;
                for (const auto &next : next_kana)
                {
                    const auto paths = sentence_decoder_->Decode(conversion.hiragana + next, 2);
                    literal.insert(literal.end(), paths.begin(), paths.end());
                }
                std::stable_sort(literal.begin(), literal.end(),
                                 [](const auto &a, const auto &b) { return a.cost < b.cost; });
                for (size_t i = 0; i < (std::min)(literal.size(), size_t{2}); ++i)
                    append_form(literal[i]);
            }
            for (size_t i = 2; i < forms.size(); ++i)
                append_form(forms[i]);
            for (const auto &lemma : words)
                AppendUnique(candidates, seen, request.raw_input_with_cases, lemma.surface, 980000 - lemma.word_cost,
                             CandidateSource::Database);
        }
        japanese::JapaneseMatrixSearch search(*sentence_decoder_);
        // The prefix lookup above already handled the unfinished mora. For the
        // remaining candidates search only the kana that were actually typed.
        const auto sentences = conversion.hiragana.empty() ? search.SearchConverted(conversion, 12)
                                                           : search.SearchReading(conversion.hiragana, {}, 12);
        size_t next_sentence = 0;
        // Once the reading is complete, convert what was typed before predicting
        // longer words: the best whole-reading path and exact lemmas, then
        // predictions, then the remaining sentence tail (other paths, kana
        // fallbacks and lemmas covering only a prefix of the reading). Keep the
        // prediction-first path above for pending romaji.
        if (conversion.pending.empty() && conversion.hiragana.size() >= 6)
        {
            std::int64_t weight_floor = 980000;
            const auto append_exact = [&](const std::string &text, std::int64_t weight) {
                const size_t before = candidates.size();
                AppendUnique(candidates, seen, request.raw_input_with_cases, text, weight, CandidateSource::Database);
                if (candidates.size() != before)
                    weight_floor = (std::min)(weight_floor, weight);
            };
            if (!sentences.empty())
            {
                if (prefer_katakana && !sentences.front().isolated_long_vowel)
                {
                    const auto literal = japanese::HiraganaToKatakana(conversion.hiragana);
                    prefer_katakana = !closed && CompetingLoanwordTails(literal, sentences) &&
                                      !japanese::CompleteLoanword(literal, true).empty();
                }
                completion_base = sentences.front().text;
                append_exact(sentences[next_sentence++].text, 900000 - sentences.front().cost);
            }
            for (const auto &lemma : sentence_decoder_->ExactLemmas(conversion.hiragana, 16))
            {
                exact_word = true;
                prefer_katakana = false;
                append_exact(lemma.surface, 900000 - lemma.word_cost);
            }
            // A single terminal n can still introduce a na-row syllable.
            // Keep the exact nasal conversion above it; nn is unambiguous.
            if (!closed && conversion.hiragana.size() > 3 && request.raw_input.back() == 'n' &&
                request.raw_input[request.raw_input.size() - 2] != 'n')
            {
                const auto base = conversion.hiragana.substr(0, conversion.hiragana.size() - 3);
                for (const auto &form : sentence_decoder_->PredictWordForms(base, japanese::KanaForRomajiPrefix("n")))
                    append_exact(form.text, 900000 - form.cost);
            }
            if (!exact_word)
                for (const auto &form : sentence_decoder_->PredictWordForms(conversion.hiragana, {}))
                    append_exact(form.text, 900000 - form.cost);
            // A second, plausible full reading is more useful than a guess
            // that consumes kana the user has not typed.
            while (next_sentence < sentences.size() && next_sentence < 4 &&
                   sentences[next_sentence].reading_length == conversion.hiragana.size() &&
                   sentences[next_sentence].cost <= sentences.front().cost + 1800)
            {
                const auto &alternative = sentences[next_sentence++];
                append_exact(alternative.text, 900000 - alternative.cost);
            }
            // Predictions must not outweigh the conversions above them, or a
            // weight-based re-sort would undo this order.
            if (!closed)
                for (const auto &lemma : sentence_decoder_->LongerPrefixLemmas(conversion.hiragana, 16))
                    AppendUnique(candidates, seen, request.raw_input_with_cases, lemma.surface,
                                 (std::min)(weight_floor, 980000 - static_cast<std::int64_t>(lemma.word_cost)),
                                 CandidateSource::Database);
        }
        for (; next_sentence < sentences.size(); ++next_sentence)
        {
            const auto &sentence = sentences[next_sentence];
            size_t input_length = request.raw_input_with_cases.size();
            if (sentence.reading_length != 0)
            {
                const auto length = conversion.InputLengthForHiragana(sentence.reading_length);
                // きゃ 等一次输入的假名组合不能从中间切开，否则会丢失后半个假名。
                if (!length)
                    continue;
                input_length = *length;
            }
            AppendUnique(candidates, seen, request.raw_input_with_cases.substr(0, input_length), sentence.text,
                         900000 - sentence.cost, CandidateSource::Database);
        }
    }

    if (ensure_query_statement())
    {
        sqlite3_reset(query_statement_);
        sqlite3_clear_bindings(query_statement_);
        sqlite3_bind_text(query_statement_, 1, request.raw_input_with_cases.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(query_statement_, 2, request.raw_input.c_str(), -1, SQLITE_TRANSIENT);
        const std::string like_raw = EscapeLikePrefix(request.raw_input);
        const std::string like_q = EscapeLikePrefix(std::string("q") + request.raw_input);
        sqlite3_bind_text(query_statement_, 3, like_raw.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(query_statement_, 4, like_q.c_str(), -1, SQLITE_TRANSIENT);
        while (sqlite3_step(query_statement_) == SQLITE_ROW)
        {
            const auto *code = reinterpret_cast<const char *>(sqlite3_column_text(query_statement_, 0));
            const auto *value = reinterpret_cast<const char *>(sqlite3_column_text(query_statement_, 1));
            if (code && value && (!closed || code == request.raw_input || code == "q" + request.raw_input))
            {
                if (code == request.raw_input || code == "q" + request.raw_input)
                {
                    exact_word = true;
                    prefer_katakana = false;
                    if (completion_base.empty() || completion_base == conversion.hiragana)
                        completion_base = value;
                }
                AppendUnique(candidates, seen, request.raw_input_with_cases, value,
                             sqlite3_column_int64(query_statement_, 2));
            }
        }
    }

    if (!conversion.hiragana.empty() && !kana_first)
    {
        // 和整句候选用同一份按键边界，hiragana 非空时 segments 一定有末段。
        const std::string converted_input =
            request.raw_input_with_cases.substr(0, conversion.segments.back().input_end);
        AppendUnique(candidates, seen, converted_input, conversion.hiragana, 1000000, CandidateSource::Generated);
        AppendUnique(candidates, seen, converted_input, japanese::HiraganaToKatakana(conversion.hiragana), 999999,
                     CandidateSource::Generated);
    }

    if (conversion.complete && !kana_first)
    {
        const auto katakana = japanese::HiraganaToKatakana(conversion.hiragana);
        if (prefer_katakana)
        {
            // An isolated ー between unrelated dictionary fragments is weak
            // evidence. A literal loanword reading preserves every typed mora.
            const auto script = std::find_if(candidates.begin(), candidates.end(),
                                             [&](const WordItem &item) { return item.word == katakana; });
            if (script != candidates.end())
                std::rotate(candidates.begin(), script, std::next(script));
            completion_base = katakana;
        }
        if (!closed && (!exact_word || completion_base == katakana || completion_base == conversion.hiragana))
        {
            const auto loanword = japanese::CompleteLoanword(katakana, prefer_katakana);
            if (!loanword.empty())
            {
                const auto existing = std::find_if(candidates.begin(), candidates.end(),
                                                   [&](const auto &item) { return item.word == loanword; });
                if (existing != candidates.end())
                    std::rotate(candidates.begin(), existing, std::next(existing));
                else
                {
                    candidates.insert(candidates.begin(), JapaneseItem(request.raw_input_with_cases, loanword, 1000000,
                                                                       CandidateSource::Generated));
                    seen.insert(loanword);
                }
            }
        }
        // Reserve the first five slots for competing full words. When a
        // loanword completion wins, keep its literal spelling within reach.
        const auto keep = prefer_katakana ? size_t{1} : (std::min)(size_t{5}, candidates.size());
        const auto after_kana =
            std::stable_partition(candidates.begin() + keep, candidates.end(), [&](const WordItem &item) {
                return item.word == conversion.hiragana || item.word == katakana;
            });
        if (!closed)
        {
            auto completion = japanese::CompleteSentence(completion_base);
            if (completion.empty() && completion_base != conversion.hiragana)
                completion = japanese::CompleteSentence(conversion.hiragana);
            if (!completion.empty() && seen.insert(completion).second)
                candidates.insert(
                    after_kana, JapaneseItem(request.raw_input_with_cases, completion, 1, CandidateSource::Generated));
        }
    }
    if (closed)
        return candidates;
    const auto dynamic = dynamic_candidates_.get(request.raw_input);
    if (dynamic.has_value())
    {
        std::size_t insertion = std::min<std::size_t>(kana_first ? 2 : 1, candidates.size());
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

std::optional<WordItem> JapaneseCandidateProvider::find_candidate(SchemeType scheme, const std::string &key,
                                                                  const std::string &value)
{
    if (scheme != SchemeType::JapaneseRomaji || !ensure_query_statement())
        return std::nullopt;
    sqlite3_reset(query_statement_);
    sqlite3_clear_bindings(query_statement_);
    sqlite3_bind_text(query_statement_, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(query_statement_, 2, key.c_str(), -1, SQLITE_TRANSIENT);
    const std::string like_raw = EscapeLikePrefix(key);
    const std::string like_q = EscapeLikePrefix(std::string("q") + key);
    sqlite3_bind_text(query_statement_, 3, like_raw.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(query_statement_, 4, like_q.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(query_statement_) == SQLITE_ROW)
    {
        const auto *code = reinterpret_cast<const char *>(sqlite3_column_text(query_statement_, 0));
        const auto *candidate = reinterpret_cast<const char *>(sqlite3_column_text(query_statement_, 1));
        if (code && candidate && value == candidate)
            return JapaneseItem(code, candidate, sqlite3_column_int64(query_statement_, 2), CandidateSource::Database);
    }
    return std::nullopt;
}

void JapaneseCandidateProvider::reset_cache()
{
    close_database();
    dynamic_candidates_.clear();
    // The sentence model is immutable and shared process-wide. Keep it warm when
    // SQLite/user-dictionary caches are reset.
}

int JapaneseCandidateProvider::create_word(SchemeType, std::string, std::string)
{
    return kNoMutation;
}
int JapaneseCandidateProvider::update_weight_by_pinyin_and_word(SchemeType, std::string, std::string)
{
    return kNoMutation;
}
int JapaneseCandidateProvider::delete_by_pinyin_and_word(SchemeType, std::string, std::string)
{
    return kNoMutation;
}
int JapaneseCandidateProvider::cache_dynamic_candidate(SchemeType scheme, const std::string &code,
                                                       const std::string &word, CandidateSource source)
{
    if (scheme != SchemeType::JapaneseRomaji || code.empty() || word.empty() ||
        source != CandidateSource::CloudSuggestion)
    {
        return -1;
    }
    auto items = dynamic_candidates_.get(code).value_or(std::vector<WordItem>{});
    items.erase(
        std::remove_if(items.begin(), items.end(), [source](const WordItem &item) { return item.source == source; }),
        items.end());
    items.push_back(JapaneseItem(code, word, 1, source));
    dynamic_candidates_.insert(code, items);
    return kNoMutation;
}

int JapaneseCandidateProvider::cache_dynamic_candidate_for_request(const QueryRequest &request, const std::string &word,
                                                                   CandidateSource source)
{
    return cache_dynamic_candidate(request.scheme, request.raw_input, word, source);
}

bool JapaneseCandidateProvider::ensure_query_statement()
{
    if (query_statement_)
        return true;
    if (!db_ &&
        sqlite3_open_v2(db_path_.c_str(), &db_, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK)
    {
        close_database();
        return false;
    }
    constexpr const char *sql =
        "SELECT code, value, weight FROM japanese_lexicon "
        "WHERE code=?1 OR code=?2 OR code LIKE ?3 ESCAPE '#' OR code LIKE ?4 ESCAPE '#' "
        "ORDER BY (code=?1 OR code=?2 OR code=('q' || ?2)) DESC, weight DESC, rowid ASC LIMIT 64";
    if (sqlite3_prepare_v2(db_, sql, -1, &query_statement_, nullptr) != SQLITE_OK)
    {
        close_database();
        return false;
    }
    return true;
}

void JapaneseCandidateProvider::close_database()
{
    if (query_statement_)
    {
        sqlite3_finalize(query_statement_);
        query_statement_ = nullptr;
    }
    if (db_)
    {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}
