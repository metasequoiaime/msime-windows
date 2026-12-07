#include "contracts/zhuyin_key_policy.h"
#include "core/data_path.h"
#include "core/ime_session.h"
#include "core/input_session.h"
#include "core/runtime_paths.h"
#include "providers/zhuyin_candidate_provider.h"
#include "schemes/zhuyin_scheme.h"
#include "zhuyin/zhuyin_dictionary.h"

#include <sqlite3.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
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
        path = std::filesystem::temp_directory_path() / ("msime_zhuyin_scheme_test_" + name);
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

void BuildSampleDb(const std::filesystem::path &path, const std::vector<const char *> &syllables,
                   const std::vector<RawEntry> &entries)
{
    sqlite3 *db = nullptr;
    REQUIRE(sqlite3_open_v2(metasequoia::path_to_utf8(path).c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                            nullptr) == SQLITE_OK);
    char *err = nullptr;
    REQUIRE(sqlite3_exec(db, kSchemaSql, nullptr, nullptr, &err) == SQLITE_OK);
    if (err)
        sqlite3_free(err);

    auto meta = [&](const char *name, const char *val) {
        sqlite3_stmt *stmt = nullptr;
        REQUIRE(sqlite3_prepare_v2(db, "INSERT INTO metadata VALUES (?1, ?2)", -1, &stmt, nullptr) == SQLITE_OK);
        sqlite3_bind_text(stmt, 1, name, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, val, -1, SQLITE_TRANSIENT);
        REQUIRE(sqlite3_step(stmt) == SQLITE_DONE);
        sqlite3_finalize(stmt);
    };
    meta(kMetadataFormatVersion, "1");
    meta(kMetadataSourceCommit, "test");
    meta(kMetadataLicense, "LGPL-2.1-or-later AND BSD-3-Clause AND MIT");

    {
        sqlite3_stmt *stmt = nullptr;
        REQUIRE(sqlite3_prepare_v2(db, "INSERT INTO syllables VALUES (?1)", -1, &stmt, nullptr) == SQLITE_OK);
        for (const char *s : syllables)
        {
            sqlite3_reset(stmt);
            sqlite3_bind_text(stmt, 1, s, -1, SQLITE_TRANSIENT);
            REQUIRE(sqlite3_step(stmt) == SQLITE_DONE);
        }
        sqlite3_finalize(stmt);
    }
    {
        sqlite3_stmt *stmt = nullptr;
        REQUIRE(sqlite3_prepare_v2(db, "INSERT INTO entries VALUES (?1, ?2, ?3)", -1, &stmt, nullptr) == SQLITE_OK);
        for (const auto &e : entries)
        {
            sqlite3_reset(stmt);
            sqlite3_bind_text(stmt, 1, e.key, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 2, e.text, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(stmt, 3, e.weight);
            REQUIRE(sqlite3_step(stmt) == SQLITE_DONE);
        }
        sqlite3_finalize(stmt);
    }
    sqlite3_close(db);
}

void TestDachenLayoutInvariants()
{
    std::set<char> keys;
    std::set<char32_t> codepoints;
    int initials = 0, medials = 0, rimes = 0;
    for (const auto &entry : FanyImeZhuyin::kDachenKeys)
    {
        keys.insert(entry.key);
        codepoints.insert(entry.codepoint);
        if (entry.kind == FanyImeZhuyin::SlotKind::Initial)
            ++initials;
        else if (entry.kind == FanyImeZhuyin::SlotKind::Medial)
            ++medials;
        else
            ++rimes;
    }
    REQUIRE(keys.size() == 37);
    REQUIRE(codepoints.size() == 37);
    REQUIRE(initials == 21 && medials == 3 && rimes == 13);
    for (char32_t cp = U'\u3105'; cp <= U'\u3129'; ++cp)
    {
        REQUIRE(codepoints.count(cp) == 1);
    }
    for (const char tone : FanyImeZhuyin::kToneKeys)
    {
        REQUIRE(FanyImeZhuyin::LookupSymbol(tone) == nullptr);
        REQUIRE(FanyImeZhuyin::LookupToneMark(tone) != nullptr);
    }
}

void TestPendingSyllableThreeSlotRules()
{
    auto type_keys = [](const std::string &seq) {
        PendingSyllable p;
        for (char c : seq)
            REQUIRE(p.insert_key(c));
        return p;
    };
    // Order-independent slot filling
    REQUIRE(type_keys("su").bopomofo() == "ㄋㄧ");
    REQUIRE(type_keys("us").bopomofo() == "ㄋㄧ");
    REQUIRE(type_keys("lc").bopomofo() == "ㄏㄠ");
    REQUIRE(type_keys("lc").keys() == "cl");
    // Same-slot replacement
    REQUIRE(type_keys("sx").bopomofo() == "ㄌ");
    REQUIRE(type_keys("suj").bopomofo() == "ㄋㄨ");
    REQUIRE(type_keys("cul8").bopomofo() == "ㄏㄧㄚ");
    REQUIRE(type_keys("cul8").keys() == "cu8");
    // Fixed syllable-order Backspace (Rime -> Medial -> Initial)
    PendingSyllable p = type_keys("lcj");
    REQUIRE(p.bopomofo() == "ㄏㄨㄠ");
    REQUIRE(p.pop() && p.bopomofo() == "ㄏㄨ");
    REQUIRE(p.pop() && p.bopomofo() == "ㄏ");
    REQUIRE(p.pop() && p.empty());
    REQUIRE(!p.pop());
    // Toned reading
    REQUIRE(type_keys("su").toned("ˇ") == std::optional<std::string>("ㄋㄧˇ"));
    REQUIRE(type_keys("j0").toned("") == std::optional<std::string>("ㄨㄢ"));
    REQUIRE(!PendingSyllable{}.toned("ˇ").has_value());
}

void TestZhuyinSchemeCompositionSelectionAndPunctuation()
{
    TempDir dir("scheme_flow");
    const auto db_path = dir.path / kDefaultFilename;
    BuildSampleDb(db_path, {"ㄋㄧˇ", "ㄏㄠˇ", "ㄇㄚ˙", "ㄊㄞˊ", "ㄨㄢ", "ㄓ", "ㄨˋ"},
                  {
                      {"ㄋㄧˇ", "你", 89941},
                      {"ㄋㄧˇ", "妳", 16127},
                      {"ㄏㄠˇ", "好", 30909},
                      {"ㄏㄠˇ", "郝", 500},
                      {"ㄋㄧˇ ㄏㄠˇ", "你好", 1227},
                      {"ㄋㄧˇ ㄏㄠˇ", "妳好", 427},
                      {"ㄇㄚ˙", "嗎", 8000},
                      {"ㄊㄞˊ", "臺", 400},
                      {"ㄨㄢ", "灣", 300},
                      {"ㄊㄞˊ ㄨㄢ", "台灣", 124258},
                      {"ㄊㄞˊ ㄨㄢ", "臺灣", 15908},
                      {"ㄓ", "知", 5000},
                      {"ㄨˋ", "物", 4000},
                  });

    metasequoia::RuntimePaths paths{dir.path, dir.path, dir.path / "cache", dir.path};
    ImeSession session(SchemeType::Zhuyin, GetXiaoheShuangpinProfile(), paths);
    auto *scheme = session.zhuyin_scheme();
    REQUIRE(scheme != nullptr);
    REQUIRE(scheme->spelling_symbols() == FanyImeZhuyin::kIdleSymbols);

    // Idle tone keys and Space are NOT claimed.
    REQUIRE(!scheme->handle_char('3'));
    REQUIRE(!scheme->handle_char(' '));
    REQUIRE(!scheme->is_composing());

    // Type "su3cl3" -> ㄋㄧˇ ㄏㄠˇ -> "你好"
    for (char c : std::string("su3cl3"))
    {
        const ImeKeyCode vk =
            c == ' ' ? ImeKey::Space : static_cast<ImeKeyCode>(std::toupper(static_cast<unsigned char>(c)));
        session.handle_key(vk, 0, static_cast<ImeCharacter>(c));
    }
    REQUIRE(scheme->is_composing());
    REQUIRE(scheme->spelling_symbols() == FanyImeZhuyin::kDachenSymbols);
    REQUIRE(session.get_preedit() == "你好");
    REQUIRE(scheme->joined_syllables() == "ㄋㄧˇ ㄏㄠˇ");

    // Space with no pending syllable opens candidate list (LIST_OPEN_SYMBOLS).
    session.handle_key(ImeKey::Space, 0, L' ');
    REQUIRE(session.zhuyin_list_open());
    REQUIRE(scheme->spelling_symbols() == FanyImeZhuyin::kListOpenSymbols);
    REQUIRE(!session.get_candidates().empty());
    REQUIRE(session.get_candidates()[0].word == "你好");
    REQUIRE(session.get_candidates()[1].word == "妳好");

    // Selecting candidate #1 ("妳好") pins span and closes list WITHOUT committing!
    REQUIRE(session.select_zhuyin_candidate(1));
    REQUIRE(!session.zhuyin_list_open());
    REQUIRE(session.take_zhuyin_committed().empty());
    REQUIRE(session.get_preedit() == "妳好");

    // Enter commits converted Traditional Chinese (NOT raw ASCII "su3cl3")!
    session.handle_key(ImeKey::Return, 0, L'\r');
    REQUIRE(session.take_zhuyin_committed() == "妳好");
    REQUIRE(!scheme->is_composing());

    // Tone 1 via Space: "w96j0 " -> ㄊㄞˊ ㄨㄢ -> "台灣"
    for (char c : std::string("w96j0 "))
    {
        const ImeKeyCode vk =
            c == ' ' ? ImeKey::Space : static_cast<ImeKeyCode>(std::toupper(static_cast<unsigned char>(c)));
        session.handle_key(vk, 0, static_cast<ImeCharacter>(c));
    }
    REQUIRE(session.get_preedit() == "台灣");

    // Taiwan Shift punctuation commits converted text + full-width mark (including '[' -> '「').
    session.handle_key(ImeKey::OpenBracket, FanyImeZhuyin::kModShift, L'[');
    REQUIRE(session.take_zhuyin_committed() == "台灣「");
    REQUIRE(!scheme->is_composing());

    // Invalid syllable stays pending (libchewing behavior).
    session.handle_key('1', 0, L'1'); // ㄅ
    session.handle_key('3', 0, L'3'); // ㄅˇ not in sample syllable inventory
    REQUIRE(scheme->is_composing());
    REQUIRE(scheme->pending().bopomofo() == "ㄅ");
    session.reset();

    // Auto-shift past kMaxSyllables (20) commits leftmost word automatically.
    for (std::size_t i = 0; i < kMaxSyllables + 1; ++i)
    {
        session.handle_key('S', 0, L's');
        session.handle_key('U', 0, L'u');
        session.handle_key('3', 0, L'3');
    }
    const std::string auto_shifted = session.take_zhuyin_committed();
    REQUIRE(!auto_shifted.empty());
    REQUIRE(auto_shifted == "你");
}

void TestRealDbTypingIfPresent()
{
    std::filesystem::path real_db;
#ifdef _WIN32
    wchar_t *env_db = nullptr;
    std::size_t len = 0;
    if (_wdupenv_s(&env_db, &len, L"METASEQUOIA_ZHUYIN_DB_PATH") == 0 && env_db != nullptr)
    {
        real_db = std::filesystem::path(env_db);
        std::free(env_db);
    }
#else
    if (const char *env_db = std::getenv("METASEQUOIA_ZHUYIN_DB_PATH"); env_db && *env_db != '\0')
        real_db = std::filesystem::path(env_db);
#endif
    if (real_db.empty() || !std::filesystem::is_regular_file(real_db))
        return;

    metasequoia::RuntimePaths paths{real_db.parent_path(), real_db.parent_path(), real_db.parent_path(),
                                    real_db.parent_path()};
    ImeSession session(SchemeType::Zhuyin, GetXiaoheShuangpinProfile(), paths);
    for (char c : std::string("w96j0 su3cl3"))
    {
        const ImeKeyCode vk =
            c == ' ' ? ImeKey::Space : static_cast<ImeKeyCode>(std::toupper(static_cast<unsigned char>(c)));
        session.handle_key(vk, 0, static_cast<ImeCharacter>(c));
    }
    const std::string preedit = session.get_preedit();
    REQUIRE(preedit == "台灣你好" || preedit == "臺灣你好");
    session.handle_key(ImeKey::Return, 0, L'\r');
    const std::string committed = session.take_zhuyin_committed();
    REQUIRE(committed == "台灣你好" || committed == "臺灣你好");
    std::cout << "[INFO] Verified real-DB Dachen typing -> " << committed << "\n";
}
} // namespace

int main()
{
    try
    {
        TestDachenLayoutInvariants();
        TestPendingSyllableThreeSlotRules();
        TestZhuyinSchemeCompositionSelectionAndPunctuation();
        TestRealDbTypingIfPresent();
        std::cout << "test_zhuyin_scheme passed\n";
        return 0;
    }
    catch (const std::exception &ex)
    {
        std::cerr << "test_zhuyin_scheme FAILED: " << ex.what() << '\n';
        return 1;
    }
}
