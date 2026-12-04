#include "core/data_path.h"
#include "core/query_request.h"
#include "core/runtime_paths.h"
#include "providers/provider_registry.h"
#include "providers/zhuyin_candidate_provider.h"
#include "zhuyin/zhuyin_conversion.h"
#include "zhuyin/zhuyin_dictionary.h"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
using namespace metasequoia::zhuyin;

void Require(bool condition, const char *expression, int line)
{
    if (!condition)
    {
        std::ostringstream oss;
        oss << "Assertion failed at line " << line << ": " << expression;
        throw std::runtime_error(oss.str());
    }
}

#define REQUIRE(expr) Require((expr), #expr, __LINE__)

struct TempDir
{
    std::filesystem::path path;

    explicit TempDir(const std::string &name)
    {
        // Unique per run so concurrent ctest invocations (parallel jobs, two build trees) never delete each other's
        // databases.
        std::random_device random;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("msime_zhuyin_test_" + name + "_" + std::to_string(stamp) + "_" + std::to_string(random()));
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }

    ~TempDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

struct RawEntry
{
    const char *key;
    const char *text;
    std::int64_t weight;
};

void BuildSampleDb(const std::filesystem::path &path, const std::string &format_version,
                   const std::vector<const char *> &syllables, const std::vector<RawEntry> &entries)
{
    sqlite3 *db = nullptr;
    REQUIRE(sqlite3_open_v2(metasequoia::path_to_utf8(path).c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                            nullptr) == SQLITE_OK);
    char *err = nullptr;
    REQUIRE(sqlite3_exec(db, kSchemaSql, nullptr, nullptr, &err) == SQLITE_OK);
    if (err)
        sqlite3_free(err);

    auto exec_meta = [&](const char *name, const std::string &value) {
        sqlite3_stmt *stmt = nullptr;
        REQUIRE(sqlite3_prepare_v2(db, "INSERT INTO metadata VALUES (?1, ?2)", -1, &stmt, nullptr) == SQLITE_OK);
        sqlite3_bind_text(stmt, 1, name, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, value.c_str(), -1, SQLITE_TRANSIENT);
        REQUIRE(sqlite3_step(stmt) == SQLITE_DONE);
        sqlite3_finalize(stmt);
    };
    if (!format_version.empty())
        exec_meta(kMetadataFormatVersion, format_version);
    exec_meta(kMetadataSourceCommit, "c44e81aef24b06f1509f19e1be54c99812d0c43f");
    exec_meta(kMetadataLicense, "LGPL-2.1-or-later AND BSD-3-Clause AND MIT");

    {
        sqlite3_stmt *stmt = nullptr;
        REQUIRE(sqlite3_prepare_v2(db, "INSERT INTO syllables VALUES (?1)", -1, &stmt, nullptr) == SQLITE_OK);
        for (const char *syl : syllables)
        {
            sqlite3_reset(stmt);
            sqlite3_bind_text(stmt, 1, syl, -1, SQLITE_TRANSIENT);
            REQUIRE(sqlite3_step(stmt) == SQLITE_DONE);
        }
        sqlite3_finalize(stmt);
    }

    {
        sqlite3_stmt *stmt = nullptr;
        REQUIRE(sqlite3_prepare_v2(db, "INSERT INTO entries VALUES (?1, ?2, ?3)", -1, &stmt, nullptr) == SQLITE_OK);
        for (const auto &entry : entries)
        {
            sqlite3_reset(stmt);
            sqlite3_bind_text(stmt, 1, entry.key, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 2, entry.text, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(stmt, 3, entry.weight);
            REQUIRE(sqlite3_step(stmt) == SQLITE_DONE);
        }
        sqlite3_finalize(stmt);
    }
    sqlite3_close(db);
}

std::string ReadBytes(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void TestDictionaryOpenValidationAndQueries()
{
    TempDir dir("dict_validation");
    const auto missing = dir.path / "missing.db";
    ZhuyinDictionary dict;
    std::string err;

    REQUIRE(!dict.open("", &err));
    REQUIRE(!dict.open(metasequoia::path_to_utf8(missing), &err));
    REQUIRE(!std::filesystem::exists(missing));

    const auto wrong_version = dir.path / "v2.db";
    BuildSampleDb(wrong_version, "2", {"ㄋㄧˇ"}, {{"ㄋㄧˇ", "你", 100}});
    REQUIRE(!dict.open(metasequoia::path_to_utf8(wrong_version), &err));
    REQUIRE(!dict.is_open());

    const auto no_version = dir.path / "noversion.db";
    BuildSampleDb(no_version, "", {"ㄋㄧˇ"}, {{"ㄋㄧˇ", "你", 100}});
    REQUIRE(!dict.open(metasequoia::path_to_utf8(no_version), &err));

    const auto valid = dir.path / kDefaultFilename;
    BuildSampleDb(valid, "1", {"ㄋㄧˇ", "ㄏㄠˇ", "ㄇㄚ˙", "ㄊㄞˊ", "ㄨㄢ"},
                  {
                      {"ㄋㄧˇ", "你", 89941},
                      {"ㄋㄧˇ", "妳", 16127},
                      {"ㄋㄧˇ", "擬", 16127},
                      {"ㄏㄠˇ", "好", 30909},
                      {"ㄋㄧˇ ㄏㄠˇ", "你好", 1227},
                      {"ㄋㄧˇ ㄏㄠˇ", "妳好", 427},
                      {"ㄇㄚ˙", "嗎", 8000},
                      {"ㄊㄞˊ", "臺", 400},
                      {"ㄨㄢ", "灣", 300},
                      {"ㄊㄞˊ ㄨㄢ", "台灣", 124258},
                      {"ㄊㄞˊ ㄨㄢ", "臺灣", 15908},
                  });

    REQUIRE(dict.open(metasequoia::path_to_utf8(valid), &err));
    REQUIRE(dict.is_open());
    REQUIRE(dict.metadata(kMetadataFormatVersion) == std::optional<std::string>("1"));
    REQUIRE(dict.metadata(kMetadataLicense) ==
            std::optional<std::string>("LGPL-2.1-or-later AND BSD-3-Clause AND MIT"));
    REQUIRE(!dict.metadata("nonexistent").has_value());

    REQUIRE(dict.has_syllable("ㄋㄧˇ"));
    REQUIRE(dict.has_syllable("ㄨㄢ"));
    REQUIRE(!dict.has_syllable("ˇ"));
    REQUIRE(dict.syllables().size() == 5);

    const auto ni = dict.lookup("ㄋㄧˇ", 10);
    REQUIRE(ni.size() == 3);
    REQUIRE(ni[0].text == "你");
    REQUIRE(ni[0].weight == 89941);
    // Tie broken by text ASC (U+59B3 妳 < U+64EC 擬)
    REQUIRE(ni[1].text == "妳");
    REQUIRE(ni[2].text == "擬");

    const auto top1 = dict.lookup("ㄊㄞˊ ㄨㄢ", 1);
    REQUIRE(top1.size() == 1);
    REQUIRE(top1[0].text == "台灣");
    REQUIRE(dict.contains("ㄊㄞˊ ㄨㄢ", "臺灣"));
    REQUIRE(!dict.contains("ㄊㄞˊ ㄨㄢ", "不存在"));
}

void TestViterbiConversionRules()
{
    const std::vector<RawEntry> sample_entries = {
        {"ㄋㄧˇ", "你", 1000}, {"ㄏㄠˇ", "好", 2000}, {"ㄋㄧˇ ㄏㄠˇ", "你好", 10}, {"ㄇㄚ˙", "嗎", 800},
        {"ㄊㄞˊ", "臺", 400},  {"ㄨㄢ", "灣", 300},   {"ㄊㄞˊ ㄨㄢ", "臺灣", 800},
    };

    auto run = [&](const std::vector<std::string> &syllables, const std::vector<Span> &pins,
                   const std::vector<RawEntry> &entries) {
        std::unordered_map<std::string, ZhuyinEntry> best;
        for (const auto &e : entries)
        {
            auto it = best.find(e.key);
            if (it == best.end() || it->second.weight < e.weight)
                best[e.key] = ZhuyinEntry{e.text, e.weight};
        }
        return convert(
            syllables.size(), pins,
            [&](std::size_t start, std::size_t end) -> std::optional<std::pair<std::string, ZhuyinEntry>> {
                const std::string key = join_syllables(syllables, start, end);
                auto it = best.find(key);
                if (it == best.end())
                    return std::nullopt;
                return std::make_pair(key, it->second);
            },
            [&](std::size_t index) { return syllables[index]; });
    };

    // 1. Longer words win over heavier single characters (span_len^2 scoring).
    {
        const auto spans = run({"ㄋㄧˇ", "ㄏㄠˇ", "ㄇㄚ˙"}, {}, sample_entries);
        REQUIRE(spans.size() == 2);
        REQUIRE(spans[0] == (Span{0, 2, "ㄋㄧˇ ㄏㄠˇ", "你好"}));
        REQUIRE(spans[1] == (Span{2, 3, "ㄇㄚ˙", "嗎"}));
        REQUIRE(join_spans_text(spans) == "你好嗎");
    }

    // 2. Equal-length paths decided by summed weight.
    {
        const std::vector<RawEntry> entries = {
            {"a", "A", 1},
            {"b c", "BC", 5},
            {"a b", "AB", 9},
            {"c", "C", 1},
        };
        const auto spans = run({"a", "b", "c"}, {}, entries);
        REQUIRE(spans.size() == 2);
        REQUIRE(spans[0].text == "AB");
        REQUIRE(spans[1].text == "C");
    }

    // 3. Rejected negative single rows do not turn into fallbacks.
    {
        const std::vector<RawEntry> entries = {
            {"a", "A", 0}, {"b", "B", 0}, {"c", "C", 0}, {"d", "D", -20}, {"b c", "BC", 0}, {"c d", "CD", -10},
        };
        const auto spans = run({"a", "b", "c", "d"}, {}, entries);
        REQUIRE(join_spans_text(spans) == "ABCD");
        REQUIRE(spans.size() == 3);
        REQUIRE(spans[2].text == "CD");
    }

    // 4. Equal & saturated (INT64_MAX) scores keep first arrival.
    for (const std::int64_t w : {std::int64_t{1}, (std::numeric_limits<std::int64_t>::max)()})
    {
        const std::vector<RawEntry> entries = {
            {"a", "A", w}, {"b", "B", w}, {"c", "C", w}, {"a b", "AB", w}, {"b c", "BC", w},
        };
        const auto spans = run({"a", "b", "c"}, {}, entries);
        REQUIRE(spans.size() == 2);
        REQUIRE(spans[0].text == "A");
        REQUIRE(spans[1].text == "BC");
    }

    // 5. Unknown syllables fall back to themselves.
    {
        const auto spans = run({"ㄅㄧㄤ", "ㄋㄧˇ"}, {}, sample_entries);
        REQUIRE(spans.size() == 2);
        REQUIRE(spans[0].text == "ㄅㄧㄤ");
        REQUIRE(spans[1].text == "你");
        REQUIRE(run({}, {}, sample_entries).empty());
    }

    // 6. Pins are preserved verbatim and never crossed by longer dictionary phrases.
    {
        const Span pin{1, 2, "ㄏㄠˇ", "郝"};
        const auto spans = run({"ㄋㄧˇ", "ㄏㄠˇ", "ㄇㄚ˙"}, {pin}, sample_entries);
        REQUIRE(spans.size() == 3);
        REQUIRE(spans[0].text == "你");
        REQUIRE(spans[1] == pin);
        REQUIRE(spans[2].text == "嗎");
    }

    // 6b. A stale or malformed pin (past the end, or empty) is ignored instead of emptying the conversion.
    {
        const auto past_end = run({"ㄋㄧˇ", "ㄏㄠˇ"}, {Span{1, 3, "ㄏㄠˇ ㄇㄚ˙", "好嗎"}}, sample_entries);
        REQUIRE(join_spans_text(past_end) == "你好");
        const auto empty_pin = run({"ㄋㄧˇ", "ㄏㄠˇ"}, {Span{1, 1, "", ""}}, sample_entries);
        REQUIRE(join_spans_text(empty_pin) == "你好");
    }

    // 7. Exceeding kMaxSyllables uses heap buffer cleanly.
    {
        std::vector<std::string> many(kMaxSyllables + 3, "ㄋㄧˇ");
        const auto spans = run(many, {}, sample_entries);
        REQUIRE(spans.size() == many.size());
        REQUIRE(spans.back().end == many.size());
    }
}

void TestProviderAndRegistryIntegration()
{
    TempDir dir("provider_registry");
    const auto db_path = dir.path / kDefaultFilename;
    BuildSampleDb(db_path, "1", {"ㄋㄧˇ", "ㄏㄠˇ", "ㄇㄚ˙", "ㄊㄞˊ", "ㄨㄢ"},
                  {
                      {"ㄋㄧˇ", "你", 89941},
                      {"ㄋㄧˇ", "妳", 16127},
                      {"ㄏㄠˇ", "好", 30909},
                      {"ㄋㄧˇ ㄏㄠˇ", "你好", 1227},
                      {"ㄋㄧˇ ㄏㄠˇ", "妳好", 427},
                      {"ㄇㄚ˙", "嗎", 8000},
                      {"ㄊㄞˊ", "臺", 400},
                      {"ㄨㄢ", "灣", 300},
                      {"ㄊㄞˊ ㄨㄢ", "台灣", 124258},
                      {"ㄊㄞˊ ㄨㄢ", "臺灣", 15908},
                  });
    const std::string before_bytes = ReadBytes(db_path);

    metasequoia::RuntimePaths paths{dir.path, dir.path, dir.path / "cache", dir.path};
    ProviderRegistry registry(GetXiaoheShuangpinProfile(), paths);

    ICandidateProvider &provider = registry.resolve(SchemeType::Zhuyin);
    REQUIRE(registry.zhuyin_provider().ready());
    REQUIRE(registry.zhuyin_provider().has_syllable("ㄋㄧˇ"));
    REQUIRE(!registry.zhuyin_provider().has_syllable("invalid"));

    // Multi-syllable Viterbi sentence composition
    QueryRequest sentence_req;
    sentence_req.scheme = SchemeType::Zhuyin;
    sentence_req.raw_input = "ㄋㄧˇ ㄏㄠˇ ㄇㄚ˙";
    sentence_req.normalized_input = sentence_req.raw_input;
    sentence_req.valid = true;

    const auto sentence_items = provider.query(sentence_req);
    REQUIRE(!sentence_items.empty());
    REQUIRE(sentence_items[0].word == "你好嗎");
    REQUIRE(sentence_items[0].scheme == SchemeType::Zhuyin);
    REQUIRE(sentence_items[0].canonical_pinyin == "ㄋㄧˇ ㄏㄠˇ ㄇㄚ˙");
    REQUIRE(sentence_items[0].source == CandidateSource::Generated);
    // Prefix phrase "你好" and single char "你" should also be offered.
    REQUIRE(std::any_of(sentence_items.begin(), sentence_items.end(),
                        [](const WordItem &item) { return item.word == "你好" && item.pinyin == "ㄋㄧˇ ㄏㄠˇ"; }));

    // Exact phrase lookup preserves native Traditional Taiwan spelling order.
    QueryRequest taiwan_req;
    taiwan_req.scheme = SchemeType::Zhuyin;
    taiwan_req.raw_input = "ㄊㄞˊ ㄨㄢ";
    taiwan_req.normalized_input = taiwan_req.raw_input;
    taiwan_req.valid = true;
    const auto taiwan_items = provider.query(taiwan_req);
    REQUIRE(taiwan_items.size() >= 2);
    REQUIRE(taiwan_items[0].word == "台灣");
    REQUIRE(taiwan_items[0].source == CandidateSource::Database);
    REQUIRE(taiwan_items[1].word == "臺灣");

    // Suffix candidate list (longest-first: 0..3, 1..3, 2..3)
    const auto suffix = registry.zhuyin_provider().query_suffix_candidates({"ㄊㄞˊ", "ㄨㄢ"});
    REQUIRE(suffix.size() >= 3);
    REQUIRE(suffix[0].word == "台灣");
    REQUIRE(suffix[1].word == "臺灣");
    REQUIRE(suffix[2].word == "灣");

    // find_candidate checks scheme and returns WordItem with SchemeType::Zhuyin
    const auto found = registry.find_candidate(SchemeType::Zhuyin, "ㄊㄞˊ ㄨㄢ", "臺灣");
    REQUIRE(found.has_value());
    REQUIRE(found->scheme == SchemeType::Zhuyin);
    REQUIRE(found->weight == 15908);
    REQUIRE(!provider.find_candidate(SchemeType::Quanpin, "ㄊㄞˊ ㄨㄢ", "臺灣").has_value());

    // Initial version uses kNoMutation (0) and never writes to msime-zhuyin.db
    REQUIRE(registry.create_word(SchemeType::Zhuyin, "ㄋㄧˇ ㄏㄠˇ", "你好") == 0);
    REQUIRE(registry.update_weight_by_pinyin_and_word(SchemeType::Zhuyin, "ㄋㄧˇ ㄏㄠˇ", "你好") == 0);
    REQUIRE(registry.delete_by_pinyin_and_word(SchemeType::Zhuyin, "ㄋㄧˇ ㄏㄠˇ", "你好") == 0);
    REQUIRE(ReadBytes(db_path) == before_bytes);

    // Wrong scheme query returns empty
    QueryRequest wrong_scheme = taiwan_req;
    wrong_scheme.scheme = SchemeType::Quanpin;
    REQUIRE(provider.query(wrong_scheme).empty());

    // A syllable missing from the dictionary must not leak into a sentence candidate as raw Bopomofo.
    QueryRequest unknown_req = sentence_req;
    unknown_req.raw_input = "ㄅㄧㄤ ㄋㄧˇ";
    unknown_req.normalized_input = unknown_req.raw_input;
    const auto unknown_items = provider.query(unknown_req);
    REQUIRE(std::none_of(unknown_items.begin(), unknown_items.end(),
                         [](const WordItem &item) { return item.word.find("ㄅㄧㄤ") != std::string::npos; }));
}

void TestMissingDictionaryIsRetriedOnlyAfterReset()
{
    TempDir dir("missing_dictionary");
    const auto db_path = dir.path / kDefaultFilename;
    ZhuyinCandidateProvider provider(metasequoia::path_to_utf8(db_path));
    REQUIRE(!provider.ready());

    // The failed open is remembered: a dictionary installed afterwards is picked up after reset_cache(), not on
    // every keystroke.
    BuildSampleDb(db_path, "1", {"ㄋㄧˇ"}, {{"ㄋㄧˇ", "你", 1}});
    REQUIRE(!provider.ready());
    provider.reset_cache();
    REQUIRE(provider.ready());
    REQUIRE(provider.has_syllable("ㄋㄧˇ"));
}

std::filesystem::path GetRealZhuyinDbPath()
{
#ifdef _WIN32
    wchar_t *env_db = nullptr;
    std::size_t len = 0;
    if (_wdupenv_s(&env_db, &len, L"METASEQUOIA_ZHUYIN_DB_PATH") == 0 && env_db != nullptr)
    {
        std::filesystem::path path(env_db);
        std::free(env_db);
        if (!path.empty())
            return path;
    }
#else
    if (const char *env_db = std::getenv("METASEQUOIA_ZHUYIN_DB_PATH"); env_db && *env_db != '\0')
        return std::filesystem::path(env_db);
#endif
    // Only an explicitly provided database is checked. Falling back to the data directory could pick up an
    // installed or stale copy and make the result depend on the machine.
    return {};
}

void TestRealDatabaseIfPresent()
{
    const std::filesystem::path real_db = GetRealZhuyinDbPath();

    if (real_db.empty() || !std::filesystem::is_regular_file(real_db))
    {
        std::cout << "[INFO] Skipping real msime-zhuyin.db checks (file not provisioned)\n";
        return;
    }

    ZhuyinDictionary dict;
    std::string err;
    REQUIRE(dict.open(metasequoia::path_to_utf8(real_db), &err));
    REQUIRE(dict.syllables().size() >= 1300);

    auto top_contains = [&](const std::string &key, const std::vector<std::string> &expected, std::size_t within) {
        const auto rows = dict.lookup(key, within);
        return std::any_of(rows.begin(), rows.end(), [&](const ZhuyinEntry &entry) {
            return std::find(expected.begin(), expected.end(), entry.text) != expected.end();
        });
    };

    REQUIRE(top_contains("ㄋㄧˇ ㄏㄠˇ", {"你好"}, 1));
    REQUIRE(top_contains("ㄊㄞˊ ㄨㄢ", {"臺灣", "台灣"}, 2));
    REQUIRE(top_contains("ㄒㄧㄢˋ", {"現"}, 1));
    REQUIRE(top_contains("ㄉㄨㄥˋ", {"動"}, 1));
    REQUIRE(top_contains("ㄓㄨˇ", {"主"}, 1));
    REQUIRE(top_contains("ㄒㄧㄥˊ", {"型"}, 3));

    ZhuyinCandidateProvider provider(metasequoia::path_to_utf8(real_db));
    const auto spans = provider.convert({"ㄊㄞˊ", "ㄨㄢ", "ㄋㄧˇ", "ㄏㄠˇ"});
    const std::string sentence = join_spans_text(spans);
    REQUIRE(sentence == "台灣你好" || sentence == "臺灣你好");

    QueryRequest req;
    req.scheme = SchemeType::Zhuyin;
    req.raw_input = "ㄊㄞˊ ㄨㄢ ㄋㄧˇ ㄏㄠˇ";
    req.normalized_input = req.raw_input;
    req.valid = true;
    const auto items = provider.query(req);
    REQUIRE(!items.empty());
    REQUIRE(items[0].word == "台灣你好" || items[0].word == "臺灣你好");
    REQUIRE(items[0].scheme == SchemeType::Zhuyin);

    std::cout << "[INFO] Verified real msime-zhuyin.db (" << dict.syllables().size() << " syllables)\n";
}
} // namespace

int main()
{
    try
    {
        TestDictionaryOpenValidationAndQueries();
        TestViterbiConversionRules();
        TestProviderAndRegistryIntegration();
        TestMissingDictionaryIsRetriedOnlyAfterReset();
        TestRealDatabaseIfPresent();
        std::cout << "test_zhuyin_provider passed\n";
        return 0;
    }
    catch (const std::exception &ex)
    {
        std::cerr << "test_zhuyin_provider FAILED: " << ex.what() << '\n';
        return 1;
    }
}
