#include "../contracts/assets/assets.h"
#include "../core/candidate_traits.h"
#include "../contracts/dictionary/format.h"
#include "user_dictionary_journal.h"
#include <metasequoia/personal_dictionary.h>

#include <sqlite3.h>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <vector>
#include <algorithm>
#include <limits>
#include <mutex>
#include <numeric>
#include "../core/data_path.h"
#include "../english/english_dictionary.h"
#include "../local_modes/local_database.h"
#include "../neural/json.h"
#include "../quanpin/latin_words.h"
#include "../quanpin/quanpin_query.h"
#include "../quanpin/quanpin_utils.h"

namespace user_dictionary
{
namespace
{
struct DbCloser
{
    void operator()(sqlite3 *db) const
    {
        if (db != nullptr)
            sqlite3_close(db);
    }
};
using Db = std::unique_ptr<sqlite3, DbCloser>;

struct StmtCloser
{
    void operator()(sqlite3_stmt *stmt) const
    {
        if (stmt != nullptr)
            sqlite3_finalize(stmt);
    }
};
using Stmt = std::unique_ptr<sqlite3_stmt, StmtCloser>;

const char *kind_name(DictionaryKind kind)
{
    return dictionary_kind_name(kind);
}

Db open_database(const std::string &path, int flags)
{
    sqlite3 *raw = nullptr;
    if (sqlite3_open_v2(path.c_str(), &raw, flags | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK)
    {
        if (raw != nullptr)
            sqlite3_close(raw);
        return {};
    }
    sqlite3_busy_timeout(raw, kJournalBusyTimeoutMs);
    return Db(raw);
}

Stmt prepare(sqlite3 *db, const std::string &sql)
{
    sqlite3_stmt *raw = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &raw, nullptr) != SQLITE_OK)
        return {};
    return Stmt(raw);
}

bool execute_sql(sqlite3 *db, const char *sql)
{
    return db != nullptr && sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
}

// Learning writes run on the dictionary writer thread while the key thread reads
// the same files. In the default rollback-journal mode every commit takes an
// exclusive lock, so a read on the key path waits out the whole commit and its
// fsync -- seconds on a busy disk or under an antivirus scan of the -journal
// file, and long enough for the client's commit-reply wait to time out and drop
// the composition. WAL lets readers proceed against the last committed snapshot.
// The mode is persistent; switching needs a moment with no other connection
// mid-transaction, so a busy database simply stays as it is until the next try.
bool use_write_ahead_log(sqlite3 *db)
{
    auto stmt = prepare(db, "PRAGMA journal_mode=WAL");
    if (!stmt || sqlite3_step(stmt.get()) != SQLITE_ROW)
        return false;
    const unsigned char *mode = sqlite3_column_text(stmt.get(), 0);
    return mode != nullptr && std::string(reinterpret_cast<const char *>(mode)) == "wal";
}

// WAL on its own does not stop a commit from paying for durability. SQLite defaults to synchronous=FULL, which fsyncs
// the WAL on every COMMIT, and on the spinning disks #1012 reports that fsync queues behind whatever else is reading
// the disk: measured at 14.4 ms median and 38.8 ms peak for a single 4 KiB write on that machine. Learning writes run
// at a rate the user controls by typing, so a burst of selections is a burst of fsyncs, and the read on the key path
// that lands in one of them waits.
//
// NORMAL keeps the database consistent and never corrupt, and only gives up durability of the last commits if the
// machine loses power: a process crash still leaves them on disk. What can be lost is the last few frequency
// adjustments, which are learning data, not the text the user typed; the text was committed through the pipe long
// before this write started. Trading that for a twentyfold cut in commit cost is the right way round.
//
// The cost moves to the checkpoint, which runs on whichever connection completes the commit that crosses the
// threshold. The default threshold is 1000 pages, and the WAL of a real install was already sitting at 4,132,392
// bytes, i.e. the threshold itself, so that checkpoint was landing inside an ordinary keystroke's write. The
// threshold is lowered so each one copies less, and the writer drains the rest explicitly when it is idle instead
// (see the checkpoint the dictionary writer runs after its queue empties).
bool tune_wal(sqlite3 *db)
{
    // Both pragmas are cheap and idempotent, and a database that refuses one is still usable at the default, so this
    // retries once rather than escalating: the engine has no logging channel, and a failure here costs the #1012
    // optimisation rather than correctness. The retry covers a transient lock the caller cannot do anything about.
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        if (execute_sql(db, "PRAGMA synchronous=NORMAL") &&
            execute_sql(db, ("PRAGMA wal_autocheckpoint=" + std::to_string(kWalAutocheckpointPages)).c_str()))
            return true;
    }
    return false;
}

bool bind_text(sqlite3_stmt *stmt, int index, const std::string &value)
{
    return sqlite3_bind_text(stmt, index, value.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK;
}

Stmt prepare_upsert_journal(sqlite3 *db)
{
    // 调频写下的权重会覆盖设置页改过的权重，这一行从此按自动调频对待（见 replay）。
    return prepare(db, "INSERT INTO user_dictionary_operations(dictionary,key,value,operation,weight,display)"
                       " VALUES(?1,?2,?3,'upsert',?4,?5)"
                       " ON CONFLICT(dictionary,key,value) DO UPDATE SET operation='upsert',weight=excluded.weight,"
                       " display=excluded.display,weight_edited=0,updated_at=unixepoch()");
}

bool write_upsert_journal(sqlite3_stmt *stmt, DictionaryKind kind, const std::string &key, const std::string &value,
                          std::int64_t weight, const std::string &display = {})
{
    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);
    return bind_text(stmt, 1, kind_name(kind)) && bind_text(stmt, 2, key) && bind_text(stmt, 3, value) &&
           sqlite3_bind_int64(stmt, 4, weight) == SQLITE_OK && bind_text(stmt, 5, display) &&
           sqlite3_step(stmt) == SQLITE_DONE;
}

// 旧版日文模式的调频把罗马音当拼音键写进了拼音日志（#869），回放会把这些日文词插进拼音表。
// 拼音的自动学习不会产生带假名的词，带假名的非手动条目一律视为这类残留。SQLite 的 GLOB
// 字符类按码位比较 UTF-8：平假名、片假名、片假名音标扩展、半角片假名。
constexpr const char *kLearnedKanaPinyinCondition =
    "dictionary='pinyin' AND operation='upsert' AND user_inserted=0 AND value GLOB '*[ぁ-ゖァ-ヺㇰ-ㇿｦ-ﾝ]*'";

bool has_column(sqlite3 *db, const std::string &table, const std::string &column)
{
    auto columns = prepare(db, "PRAGMA table_info(\"" + table + "\")");
    if (!columns)
        return false;
    while (sqlite3_step(columns.get()) == SQLITE_ROW)
    {
        const unsigned char *name = sqlite3_column_text(columns.get(), 1);
        if (name != nullptr && column == reinterpret_cast<const char *>(name))
            return true;
    }
    return false;
}

// main 库里有没有这张表。查不出来时当作有，交给随后的写入去报告。
bool table_exists(sqlite3 *db, const std::string &table)
{
    auto stmt = prepare(db, "SELECT EXISTS(SELECT 1 FROM main.sqlite_master WHERE type='table' AND name=?1)");
    if (!stmt || !bind_text(stmt.get(), 1, table) || sqlite3_step(stmt.get()) != SQLITE_ROW)
        return true;
    return sqlite3_column_int(stmt.get(), 0) != 0;
}

bool ensure_schema(sqlite3 *db)
{
    constexpr const char *sql =
        "CREATE TABLE IF NOT EXISTS user_dictionary_operations("
        "dictionary TEXT NOT NULL,"
        "key TEXT NOT NULL,"
        "value TEXT NOT NULL,"
        "operation TEXT NOT NULL CHECK(operation IN ('upsert','delete')),"
        "weight INTEGER NOT NULL DEFAULT 0,"
        "display TEXT NOT NULL DEFAULT '',"
        "user_inserted INTEGER NOT NULL DEFAULT 0,"
        "weight_edited INTEGER NOT NULL DEFAULT 0,"
        "learning_count INTEGER NOT NULL DEFAULT 0,"
        "last_learned_at INTEGER NOT NULL DEFAULT 0,"
        "updated_at INTEGER NOT NULL DEFAULT(unixepoch()),"
        "PRIMARY KEY(dictionary,key,value));"
        "CREATE TABLE IF NOT EXISTS personal_dictionary_receipts( request_id TEXT PRIMARY KEY, payload TEXT NOT NULL);"
        "CREATE TABLE IF NOT EXISTS candidate_selection_state("
        "context_key TEXT NOT NULL,entry_key TEXT NOT NULL,value TEXT NOT NULL,"
        "selection_count INTEGER NOT NULL DEFAULT 0,"
        "PRIMARY KEY(context_key,entry_key,value));"
        "CREATE TABLE IF NOT EXISTS fixed_candidate_positions("
        "context_key TEXT NOT NULL,entry_key TEXT NOT NULL,value TEXT NOT NULL,"
        "position INTEGER NOT NULL CHECK(position BETWEEN 1 AND 5),"
        "PRIMARY KEY(context_key,entry_key,value),UNIQUE(context_key,position));"
        "CREATE TABLE IF NOT EXISTS quick_phrase_slots("
        "code TEXT PRIMARY KEY,slot INTEGER NOT NULL CHECK(slot>=0));"
        "CREATE TABLE IF NOT EXISTS english_slots("
        "code TEXT PRIMARY KEY,slot INTEGER NOT NULL CHECK(slot>=0));"
        "CREATE TABLE IF NOT EXISTS date_time_format_order("
        "category TEXT NOT NULL,format TEXT NOT NULL,position INTEGER NOT NULL CHECK(position>=0),"
        "PRIMARY KEY(category,format));"
        // 繁体写法记录。updated_at 只写不读：没有按时间淘汰或排序的逻辑依赖它，留作排障时看记录是何时改的。
        "CREATE TABLE IF NOT EXISTS traditional_variant_choices("
        "key TEXT NOT NULL,base_word TEXT NOT NULL,spelling TEXT NOT NULL,"
        "updated_at INTEGER NOT NULL DEFAULT(unixepoch()),"
        "PRIMARY KEY(key,base_word));"
        "CREATE INDEX IF NOT EXISTS traditional_variant_choices_by_base_word "
        "ON traditional_variant_choices(base_word);"
        "CREATE TABLE IF NOT EXISTS dictionary_state(name TEXT PRIMARY KEY,value TEXT NOT NULL);"
        // 用户加的字母词，见 add_user_latin_words。
        "CREATE TABLE IF NOT EXISTS user_latin_words("
        "key TEXT NOT NULL,value TEXT NOT NULL,weight INTEGER NOT NULL DEFAULT 0,"
        "exact_only INTEGER NOT NULL DEFAULT 0,updated_at INTEGER NOT NULL DEFAULT(unixepoch()),"
        "PRIMARY KEY(key,value));";
    if (sqlite3_exec(db, sql, nullptr, nullptr, nullptr) != SQLITE_OK ||
        sqlite3_exec(db, kSeedJournalTablesSql, nullptr, nullptr, nullptr) != SQLITE_OK)
        return false;

    if (!has_column(db, "user_dictionary_operations", "user_inserted") &&
        sqlite3_exec(db,
                     "ALTER TABLE user_dictionary_operations "
                     "ADD COLUMN user_inserted INTEGER NOT NULL DEFAULT 0",
                     nullptr, nullptr, nullptr) != SQLITE_OK)
        return false;
    if (!has_column(db, "user_dictionary_operations", "weight_edited") &&
        sqlite3_exec(db,
                     "ALTER TABLE user_dictionary_operations "
                     "ADD COLUMN weight_edited INTEGER NOT NULL DEFAULT 0",
                     nullptr, nullptr, nullptr) != SQLITE_OK)
        return false;
    if (!has_column(db, "user_dictionary_operations", "learning_count") &&
        sqlite3_exec(db,
                     "ALTER TABLE user_dictionary_operations "
                     "ADD COLUMN learning_count INTEGER NOT NULL DEFAULT 0",
                     nullptr, nullptr, nullptr) != SQLITE_OK)
        return false;
    if (!has_column(db, "user_dictionary_operations", "last_learned_at") &&
        sqlite3_exec(db,
                     "ALTER TABLE user_dictionary_operations "
                     "ADD COLUMN last_learned_at INTEGER NOT NULL DEFAULT 0",
                     nullptr, nullptr, nullptr) != SQLITE_OK)
        return false;
    if (!execute_sql(db, "CREATE INDEX IF NOT EXISTS temporary_pinyin_words_expiry "
                         "ON user_dictionary_operations(dictionary,learning_count,last_learned_at)"))
        return false;
    // Setting user_version is a write, even to the same value. Skip it when it is
    // already current, so opening a connection never waits for another writer.
    auto version = prepare(db, "PRAGMA user_version");
    // 5：种子词库（dictionary_sources、seed_entries）。4：临时新词的 learning_count / last_learned_at。
    if (version && sqlite3_step(version.get()) == SQLITE_ROW && sqlite3_column_int(version.get(), 0) == 5)
        return true;
    version.reset();
    return sqlite3_exec(db, "PRAGMA user_version=5", nullptr, nullptr, nullptr) == SQLITE_OK;
}

std::vector<std::string> pinyin_segments(const std::string &key)
{
    std::vector<std::string> segments;
    size_t start = 0;
    while (start <= key.size())
    {
        const size_t delimiter = key.find('\'', start);
        const std::string segment =
            key.substr(start, delimiter == std::string::npos ? std::string::npos : delimiter - start);
        if (segment.empty())
            return {};
        segments.push_back(segment);
        if (delimiter == std::string::npos)
            break;
        start = delimiter + 1;
    }
    return segments;
}

std::string pinyin_table(const std::string &key)
{
    const auto segments = pinyin_segments(key);
    if (segments.empty())
        return {};
    return metasequoia::dictionary_format::quanpin_table(segments.size(), segments.front().front());
}

constexpr std::int64_t kManagedWeightCeiling = 100000000LL;
constexpr std::int64_t kManagedWeightFloor = 1LL;
constexpr std::int64_t kRebalanceGap = 1000LL;
constexpr size_t kRebalanceCount = 16;

std::int64_t clamp_managed_weight(std::int64_t weight)
{
    if (weight < kManagedWeightFloor)
        return kManagedWeightFloor;
    if (weight > kManagedWeightCeiling)
        return kManagedWeightCeiling;
    return weight;
}

size_t utf8_char_count(const std::string &text)
{
    return static_cast<size_t>(
        std::count_if(text.begin(), text.end(), [](unsigned char ch) { return (ch & 0xC0) != 0x80; }));
}

std::string candidate_dictionary_key(const WordItem &item, const std::string &context_key)
{
    if (!item.canonical_pinyin.empty())
        return item.canonical_pinyin;
    std::string item_key = item.pinyin;
    const auto context_segments = pinyin_segments(context_key);
    if (context_segments.size() <= 1)
        return item_key;
    auto item_segments = context_segments;
    const size_t char_count = utf8_char_count(item.word);
    if (char_count > 0 && item_segments.size() > char_count)
        item_segments.resize(char_count);
    item_key.clear();
    for (size_t j = 0; j < item_segments.size(); ++j)
    {
        if (j)
            item_key += '\'';
        item_key += item_segments[j];
    }
    return item_key;
}

bool update_pinyin_weight(sqlite3 *main_db, sqlite3_stmt *journal_upsert, const std::string &key,
                          const std::string &value, std::int64_t weight)
{
    weight = clamp_managed_weight(weight);
    const std::string table = pinyin_table(key);
    if (table.empty() || main_db == nullptr || journal_upsert == nullptr)
        return false;
    auto stmt = prepare(main_db, "UPDATE \"" + table + "\" SET weight=?1 WHERE key=?2 AND value=?3");
    if (!stmt || sqlite3_bind_int64(stmt.get(), 1, weight) != SQLITE_OK || !bind_text(stmt.get(), 2, key) ||
        !bind_text(stmt.get(), 3, value) || sqlite3_step(stmt.get()) != SQLITE_DONE)
        return false;
    // 调频只改已有的行。没改到行时不能记日志：回放的 apply_pinyin 找不到行就插入，
    // 词库里本不存在的词（如日文候选，#869）会在升级后凭空出现。
    if (sqlite3_changes(main_db) == 0)
        return true;
    return write_upsert_journal(journal_upsert, DictionaryKind::Pinyin, key, value, weight);
}

bool update_wubi_weight(sqlite3 *main_db, sqlite3_stmt *journal_upsert, DictionaryKind kind, const std::string &key,
                        const std::string &value, std::int64_t weight)
{
    weight = clamp_managed_weight(weight);
    const char *table = wubi_table(kind);
    if (main_db == nullptr || journal_upsert == nullptr || table == nullptr || key.empty() || value.empty())
        return false;
    auto stmt = prepare(main_db, std::string("UPDATE \"") + table + "\" SET weight=?1 WHERE key=?2 AND value=?3");
    return stmt && sqlite3_bind_int64(stmt.get(), 1, weight) == SQLITE_OK && bind_text(stmt.get(), 2, key) &&
           bind_text(stmt.get(), 3, value) && sqlite3_step(stmt.get()) == SQLITE_DONE && sqlite3_changes(main_db) > 0 &&
           write_upsert_journal(journal_upsert, kind, key, value, weight);
}

bool update_ranked_weight(sqlite3 *main_db, sqlite3_stmt *journal_upsert, DictionaryKind kind, const std::string &key,
                          const std::string &value, std::int64_t weight)
{
    if (kind == DictionaryKind::Japanese)
        return write_upsert_journal(journal_upsert, kind, key, value, weight);
    if (is_wubi_kind(kind))
        return update_wubi_weight(main_db, journal_upsert, kind, key, value, weight);
    return update_pinyin_weight(main_db, journal_upsert, key, value, weight);
}

size_t ranking_target(size_t rank, const std::string &mode, int linear_step, bool force_top)
{
    if (force_top)
        return 0;
    if (mode == "halve")
        return rank / 2;
    if (mode == "linear")
        return rank > static_cast<size_t>(linear_step) ? rank - static_cast<size_t>(linear_step) : 0;
    if (mode == "promote")
        return rank > 4 ? 4 : rank - 1;
    return 0;
}

std::string jianpin(const std::vector<std::string> &segments)
{
    std::string result;
    result.reserve(segments.size());
    for (const auto &segment : segments)
        result.push_back(segment.front());
    return result;
}

bool apply_pinyin(sqlite3 *db, const std::string &key, const std::string &value, const std::string &operation,
                  std::int64_t weight, bool insert_missing = true)
{
    const auto segments = pinyin_segments(key);
    if (segments.empty())
        return false;
    const std::string table = pinyin_table(key);
    if (operation == "delete")
    {
        auto stmt = prepare(db, "DELETE FROM \"" + table + "\" WHERE key=?1 AND value=?2");
        return stmt && bind_text(stmt.get(), 1, key) && bind_text(stmt.get(), 2, value) &&
               sqlite3_step(stmt.get()) == SQLITE_DONE;
    }

    auto update = prepare(db, "UPDATE \"" + table + "\" SET jp=?1,weight=?2 WHERE key=?3 AND value=?4");
    if (!update || !bind_text(update.get(), 1, jianpin(segments)) ||
        sqlite3_bind_int64(update.get(), 2, weight) != SQLITE_OK || !bind_text(update.get(), 3, key) ||
        !bind_text(update.get(), 4, value) || sqlite3_step(update.get()) != SQLITE_DONE)
        return false;
    if (sqlite3_changes(db) > 0 || !insert_missing)
        return true;

    auto insert = prepare(db, "INSERT INTO \"" + table + "\"(key,jp,value,weight) VALUES(?1,?2,?3,?4)");
    return insert && bind_text(insert.get(), 1, key) && bind_text(insert.get(), 2, jianpin(segments)) &&
           bind_text(insert.get(), 3, value) && sqlite3_bind_int64(insert.get(), 4, weight) == SQLITE_OK &&
           sqlite3_step(insert.get()) == SQLITE_DONE;
}

bool apply_simple(sqlite3 *db, const std::string &table, const std::string &key_column, const std::string &value_column,
                  const std::string &key, const std::string &value, const std::string &operation, std::int64_t weight)
{
    if (operation == "delete")
    {
        auto stmt = prepare(db, "DELETE FROM \"" + table + "\" WHERE \"" + key_column + "\"=?1 AND \"" + value_column +
                                    "\"=?2");
        return stmt && bind_text(stmt.get(), 1, key) && bind_text(stmt.get(), 2, value) &&
               sqlite3_step(stmt.get()) == SQLITE_DONE;
    }
    auto update = prepare(db, "UPDATE \"" + table + "\" SET weight=?1 WHERE \"" + key_column + "\"=?2 AND \"" +
                                  value_column + "\"=?3");
    if (!update || sqlite3_bind_int64(update.get(), 1, weight) != SQLITE_OK || !bind_text(update.get(), 2, key) ||
        !bind_text(update.get(), 3, value) || sqlite3_step(update.get()) != SQLITE_DONE)
        return false;
    if (sqlite3_changes(db) > 0)
        return true;
    auto insert = prepare(db, "INSERT INTO \"" + table + "\"(\"" + key_column + "\",\"" + value_column +
                                  "\",weight) VALUES(?1,?2,?3)");
    return insert && bind_text(insert.get(), 1, key) && bind_text(insert.get(), 2, value) &&
           sqlite3_bind_int64(insert.get(), 3, weight) == SQLITE_OK && sqlite3_step(insert.get()) == SQLITE_DONE;
}

bool apply_english(sqlite3 *db, const std::string &key, const std::string &value, const std::string &operation,
                   std::int64_t weight, const std::string &display)
{
    const std::string effective_display = display.empty() ? value : display;
    if (operation == "delete")
    {
        auto stmt = prepare(db, "DELETE FROM replay_english.english_words WHERE word=?1 AND display=?2");
        return stmt && bind_text(stmt.get(), 1, key) && bind_text(stmt.get(), 2, effective_display) &&
               sqlite3_step(stmt.get()) == SQLITE_DONE;
    }
    auto upsert = prepare(db, "INSERT INTO replay_english.english_words(word,display,weight) VALUES(?1,?2,?3) "
                              "ON CONFLICT(word,display) DO UPDATE SET weight=excluded.weight");
    return upsert && bind_text(upsert.get(), 1, key) && bind_text(upsert.get(), 2, effective_display) &&
           sqlite3_bind_int64(upsert.get(), 3, weight) == SQLITE_OK && sqlite3_step(upsert.get()) == SQLITE_DONE;
}
} // namespace

std::string default_user_db_path()
{
    return metasequoia::path_to_utf8(metasequoia::data_file_path(metasequoia::assets::user_journal));
}

namespace
{
// Opening the journal costs a file open plus a full ensure_schema() pass, and
// callers on the hot path pay it per keystroke: apply_fixed_positions runs while
// the candidate list for every input is being built. Measured on Windows with a
// busy disk, that open dominated the candidate build -- 90% of its time, with
// single calls reaching 737 ms -- which stalled the IME server's task thread long
// enough for the client's in-edit-session reply wait to time out and drop the
// commit key. Keep the connection alive instead -- one per thread. FULLMUTEX makes
// a shared handle safe for single calls, but not for transactions: a connection
// has one transaction state, so a thread writing BEGIN IMMEDIATE..COMMIT on it
// would have another thread's reads land inside that transaction, and the other
// thread's UserDatabase destructor would roll it back. Separate connections keep
// the transactions apart and leave the concurrency to SQLite's file locking and
// the busy timeout.
struct CachedDatabase
{
    std::string path;
    std::uint64_t generation = 0;
    std::shared_ptr<sqlite3> connection;
};

// Bumped by close_default_user_database(); every thread drops its cached
// connection the next time it sees a newer generation.
std::atomic<std::uint64_t> &database_cache_generation()
{
    static std::atomic<std::uint64_t> generation{0};
    return generation;
}

CachedDatabase &default_database_cache()
{
    thread_local CachedDatabase cache;
    return cache;
}

// The handle is shared rather than borrowed so that close_default_user_database()
// can drop the cache entry at any time without invalidating a connection an
// operation is still running on; the file is released once the last user is done.
std::shared_ptr<sqlite3> open_shared_database(const std::string &path)
{
    Db opened = open_database(path, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
    if (!opened)
        return {};
    if (use_write_ahead_log(opened.get()))
        (void)tune_wal(opened.get());
    if (!ensure_schema(opened.get()))
        return {};
    return std::shared_ptr<sqlite3>(opened.release(), [](sqlite3 *db) { sqlite3_close(db); });
}

std::shared_ptr<sqlite3> acquire_database(const std::string &path)
{
    // Only the default journal is worth caching, and only it is safe to cache:
    // every other path belongs to an import tool or a test that works on a
    // database and then deletes the directory holding it, which on Windows fails
    // while a connection is still open. Those keep the original one-per-call
    // connection, so nothing but the hot path changes behaviour.
    if (path != default_user_db_path())
        return open_shared_database(path);

    auto &cache = default_database_cache();
    const std::uint64_t generation = database_cache_generation().load(std::memory_order_acquire);
    if (cache.connection && cache.path == path && cache.generation == generation)
        return cache.connection;
    // Release a connection cached for an earlier data directory or generation
    // before opening, so a thread never holds two journal files open.
    cache = {};
    auto connection = open_shared_database(path);
    if (!connection)
        return {};
    cache.path = path;
    cache.generation = generation;
    cache.connection = connection;
    return connection;
}

class UserDatabase
{
  public:
    explicit UserDatabase(const std::string &path) : db_(acquire_database(path))
    {
    }

    // A caller that returns between BEGIN IMMEDIATE and COMMIT used to be rescued
    // by its private connection closing, which rolls back implicitly. A cached
    // connection outlives the call, so an abandoned transaction would keep its
    // write lock and fail every later operation. End it here instead.
    ~UserDatabase()
    {
        if (db_ && sqlite3_get_autocommit(db_.get()) == 0)
            sqlite3_exec(db_.get(), "ROLLBACK", nullptr, nullptr, nullptr);
    }

    UserDatabase(const UserDatabase &) = delete;
    UserDatabase &operator=(const UserDatabase &) = delete;

    explicit operator bool() const
    {
        return db_ != nullptr;
    }
    sqlite3 *get() const
    {
        return db_.get();
    }

  private:
    std::shared_ptr<sqlite3> db_;
};
} // namespace

void close_default_user_database()
{
    // Callers use this to let go of the journal before deleting or replacing the
    // data directory; a connection left open would block that on Windows. The
    // calling thread's connection closes now (once no operation still holds it);
    // other threads' connections close on their next journal access.
    database_cache_generation().fetch_add(1, std::memory_order_acq_rel);
    default_database_cache() = {};
    // The local-mode queries share connections to the dictionaries in the same
    // data directory; they have to let go too.
    metasequoia::local_modes::close_cached_local_databases();
}

void open_default_user_database()
{
    (void)acquire_database(default_user_db_path());
}

bool enable_write_ahead_log(const std::string &db_path)
{
    auto db = open_database(db_path, SQLITE_OPEN_READWRITE);
    if (!db || !use_write_ahead_log(db.get()))
        return false;
    // The same durability setting the journal uses: this connection is opened by the writer, and its commits are the
    // other half of what a selection costs on a slow disk. A database that refuses the setting is still usable, so the
    // failure is not reported as "not in WAL".
    (void)tune_wal(db.get());
    return true;
}

void checkpoint_user_journal_if_needed()
{
    auto db = open_database(default_user_db_path(), SQLITE_OPEN_READWRITE);
    if (!db)
        return;
    // Ask first: this runs every time the writer drains, which is every time the user stops typing, and checkpointing a
    // log that is already small would still walk its frames for nothing.
    auto progress = prepare(db.get(), "PRAGMA wal_checkpoint(PASSIVE)");
    if (!progress || sqlite3_step(progress.get()) != SQLITE_ROW)
        return;
    const int blocked = sqlite3_column_int(progress.get(), 0);
    const int logged = sqlite3_column_int(progress.get(), 1);
    progress.reset();
    if (blocked != 0 || logged < kWalAutocheckpointPages)
        return;
    // PASSIVE did not manage to move everything, which happens while a read is in progress. TRUNCATE gives the log back
    // its starting size, which is the point of running this at all; it returns without doing so if a reader is still
    // holding a frame, and the next drain tries again.
    (void)execute_sql(db.get(), "PRAGMA wal_checkpoint(TRUNCATE)");
}

bool ensure_user_database(const std::string &user_db_path)
{
    UserDatabase db(user_db_path);
    if (!db)
        return false;
    // Drop ranking rows left by the old rebalance staircase so installer replay
    // cannot bury shipped frequencies such as 先/xian under negative weights.
    sqlite3_exec(db.get(),
                 "DELETE FROM user_dictionary_operations "
                 "WHERE dictionary='pinyin' AND operation='upsert' AND weight < 1",
                 nullptr, nullptr, nullptr);
    sqlite3_exec(db.get(),
                 (std::string("DELETE FROM user_dictionary_operations WHERE ") + kLearnedKanaPinyinCondition).c_str(),
                 nullptr, nullptr, nullptr);
    return true;
}

DictionaryKind wubi_dictionary_kind(metasequoia::WubiProfile profile)
{
    switch (profile)
    {
    case metasequoia::WubiProfile::Wubi98:
        return DictionaryKind::Wubi98;
    case metasequoia::WubiProfile::WubiXsj:
        return DictionaryKind::WubiXsj;
    case metasequoia::WubiProfile::Wubi86:
        break;
    }
    return DictionaryKind::Wubi;
}

bool is_wubi_kind(DictionaryKind kind)
{
    return wubi_table(kind) != nullptr;
}

const char *wubi_table(DictionaryKind kind)
{
    switch (kind)
    {
    case DictionaryKind::Wubi:
        return "wubi86";
    case DictionaryKind::Wubi98:
        return "wubi98";
    case DictionaryKind::WubiXsj:
        return "wubixsj";
    case DictionaryKind::Pinyin:
    case DictionaryKind::QuickPhrase:
    case DictionaryKind::English:
    case DictionaryKind::Japanese:
        break;
    }
    return nullptr;
}

const char *dictionary_kind_name(DictionaryKind kind)
{
    switch (kind)
    {
    case DictionaryKind::Pinyin:
        return "pinyin";
    case DictionaryKind::Wubi:
        return "wubi";
    case DictionaryKind::QuickPhrase:
        return "quick";
    case DictionaryKind::English:
        return "english";
    case DictionaryKind::Wubi98:
        return "wubi98";
    case DictionaryKind::WubiXsj:
        return "wubixsj";
    case DictionaryKind::Japanese:
        return "japanese";
    }
    return "";
}

std::optional<DictionaryKind> dictionary_kind_from_name(const std::string &name)
{
    for (const auto kind :
         {DictionaryKind::Pinyin, DictionaryKind::Wubi, DictionaryKind::QuickPhrase, DictionaryKind::English,
          DictionaryKind::Wubi98, DictionaryKind::WubiXsj, DictionaryKind::Japanese})
    {
        if (name == dictionary_kind_name(kind))
            return kind;
    }
    return std::nullopt;
}

bool record_upsert(const std::string &user_db_path, DictionaryKind kind, const std::string &key,
                   const std::string &value, std::int64_t weight, const std::string &display)
{
    UserDatabase db(user_db_path);
    if (!db)
        return false;
    auto stmt = prepare_upsert_journal(db.get());
    return stmt && write_upsert_journal(stmt.get(), kind, key, value, weight, display);
}

std::vector<JapaneseEntry> japanese_entries(const std::string &path, const std::string &reading)
{
    std::vector<JapaneseEntry> rows;
    if (path.empty() || reading.empty())
        return rows;
    UserDatabase db(path);
    if (!db)
        return rows;
    auto stmt =
        prepare(db.get(), "WITH RECURSIVE prefixes(k) AS (VALUES(?1) UNION ALL SELECT substr(k,1,length(k)-1) FROM "
                          "prefixes WHERE length(k)>1) "
                          "SELECT key,value,weight,operation='delete' FROM prefixes JOIN user_dictionary_operations "
                          "ON dictionary='japanese' AND key=k");
    if (stmt && bind_text(stmt.get(), 1, reading))
        while (sqlite3_step(stmt.get()) == SQLITE_ROW)
            rows.push_back({reinterpret_cast<const char *>(sqlite3_column_text(stmt.get(), 0)),
                            reinterpret_cast<const char *>(sqlite3_column_text(stmt.get(), 1)),
                            sqlite3_column_int64(stmt.get(), 2), sqlite3_column_int(stmt.get(), 3) != 0});
    return rows;
}

bool write_weight_edit(sqlite3 *db, const std::string &schema, DictionaryKind kind, const std::string &key,
                       const std::string &value, std::int64_t weight, const std::string &display)
{
    auto stmt =
        prepare(db, "INSERT INTO " + schema +
                        ".user_dictionary_operations("
                        "dictionary,key,value,operation,weight,display,weight_edited)"
                        " VALUES(?1,?2,?3,'upsert',?4,?5,1)"
                        " ON CONFLICT(dictionary,key,value) DO UPDATE SET operation='upsert',weight=excluded.weight,"
                        " display=excluded.display,weight_edited=1,learning_count=0,last_learned_at=0,"
                        "updated_at=unixepoch()");
    return stmt && bind_text(stmt.get(), 1, kind_name(kind)) && bind_text(stmt.get(), 2, key) &&
           bind_text(stmt.get(), 3, value) && sqlite3_bind_int64(stmt.get(), 4, weight) == SQLITE_OK &&
           bind_text(stmt.get(), 5, display) && sqlite3_step(stmt.get()) == SQLITE_DONE;
}

bool record_weight_edit(const std::string &user_db_path, DictionaryKind kind, const std::string &key,
                        const std::string &value, std::int64_t weight, const std::string &display)
{
    UserDatabase db(user_db_path);
    return db && write_weight_edit(db.get(), "main", kind, key, value, weight, display);
}

bool write_user_insert(sqlite3 *db, const std::string &schema, DictionaryKind kind, const std::string &key,
                       const std::string &value, std::int64_t weight, const std::string &display)
{
    auto stmt =
        prepare(db, "INSERT INTO " + schema +
                        ".user_dictionary_operations("
                        "dictionary,key,value,operation,weight,display,user_inserted)"
                        " VALUES(?1,?2,?3,'upsert',?4,?5,1)"
                        " ON CONFLICT(dictionary,key,value) DO UPDATE SET operation='upsert',weight=excluded.weight,"
                        " display=excluded.display,user_inserted=1,learning_count=0,last_learned_at=0,"
                        "updated_at=unixepoch()");
    return stmt && bind_text(stmt.get(), 1, kind_name(kind)) && bind_text(stmt.get(), 2, key) &&
           bind_text(stmt.get(), 3, value) && sqlite3_bind_int64(stmt.get(), 4, weight) == SQLITE_OK &&
           bind_text(stmt.get(), 5, display) && sqlite3_step(stmt.get()) == SQLITE_DONE;
}

bool record_user_insert(const std::string &user_db_path, DictionaryKind kind, const std::string &key,
                        const std::string &value, std::int64_t weight, const std::string &display)
{
    UserDatabase db(user_db_path);
    return db && write_user_insert(db.get(), "main", kind, key, value, weight, display);
}

bool record_automatic_pinyin_insert(const std::string &user_db_path, const std::string &key, const std::string &value,
                                    const std::int64_t now, std::int64_t *main_weight)
{
    if (key.empty() || value.empty() || now <= 0)
        return false;
    UserDatabase db(user_db_path);
    if (!db)
        return false;
    auto stmt =
        prepare(db.get(), "INSERT INTO user_dictionary_operations(dictionary,key,value,operation,weight,display,"
                          "user_inserted,learning_count,last_learned_at) VALUES('pinyin',?1,?2,'upsert',?3,'',1,1,?4)"
                          " ON CONFLICT(dictionary,key,value) DO UPDATE SET operation='upsert',weight=excluded.weight,"
                          " display='',user_inserted=1,weight_edited=0,learning_count=1,last_learned_at=?4,"
                          " updated_at=unixepoch() WHERE learning_count=1 OR operation='delete'");
    if (!stmt || !bind_text(stmt.get(), 1, key) || !bind_text(stmt.get(), 2, value) ||
        sqlite3_bind_int64(stmt.get(), 3, kTemporaryPinyinWordWeight) != SQLITE_OK ||
        sqlite3_bind_int64(stmt.get(), 4, now) != SQLITE_OK || sqlite3_step(stmt.get()) != SQLITE_DONE)
        return false;
    if (sqlite3_changes(db.get()) == 1)
    {
        if (main_weight)
            *main_weight = kTemporaryPinyinWordWeight;
        return true;
    }
    stmt.reset();
    // 冲突行是正式词条（例如词库重建后主库少了这一行，日志里仍记着它）：保持正式，不降级成临时词。
    // 调用方据返回的权重把刚插入主库的那一行改回日志记的正式权重。
    auto formal = prepare(db.get(), "SELECT weight FROM user_dictionary_operations WHERE dictionary='pinyin'"
                                    " AND key=?1 AND value=?2 AND operation='upsert' AND learning_count=0");
    if (!formal || !bind_text(formal.get(), 1, key) || !bind_text(formal.get(), 2, value) ||
        sqlite3_step(formal.get()) != SQLITE_ROW)
        return false;
    if (main_weight)
        *main_weight = std::max<std::int64_t>(sqlite3_column_int64(formal.get(), 0), 1);
    return true;
}

bool write_delete(sqlite3 *db, const std::string &schema, DictionaryKind kind, const std::string &key,
                  const std::string &value)
{
    auto stmt =
        prepare(db, "INSERT INTO " + schema +
                        ".user_dictionary_operations(dictionary,key,value,operation)"
                        " VALUES(?1,?2,?3,'delete')"
                        " ON CONFLICT(dictionary,key,value) DO UPDATE SET operation='delete',weight=0,display='',"
                        " learning_count=0,last_learned_at=0,updated_at=unixepoch()");
    return stmt && bind_text(stmt.get(), 1, kind_name(kind)) && bind_text(stmt.get(), 2, key) &&
           bind_text(stmt.get(), 3, value) && sqlite3_step(stmt.get()) == SQLITE_DONE;
}

bool record_delete(const std::string &user_db_path, DictionaryKind kind, const std::string &key,
                   const std::string &value)
{
    UserDatabase db(user_db_path);
    return db && write_delete(db.get(), "main", kind, key, value);
}

std::optional<bool> read_user_inserted(sqlite3 *db, const std::string &schema, DictionaryKind kind,
                                       const std::string &key, const std::string &value)
{
    auto stmt = prepare(db, "SELECT user_inserted FROM " + schema +
                                ".user_dictionary_operations "
                                "WHERE dictionary=?1 AND key=?2 AND value=?3 LIMIT 1");
    if (!stmt || !bind_text(stmt.get(), 1, kind_name(kind)) || !bind_text(stmt.get(), 2, key) ||
        !bind_text(stmt.get(), 3, value))
        return std::nullopt;
    const int step = sqlite3_step(stmt.get());
    if (step == SQLITE_DONE)
        return false;
    if (step != SQLITE_ROW)
        return std::nullopt;
    return sqlite3_column_int(stmt.get(), 0) != 0;
}

bool is_user_inserted(const std::string &user_db_path, DictionaryKind kind, const std::string &key,
                      const std::string &value)
{
    UserDatabase db(user_db_path);
    return db && read_user_inserted(db.get(), "main", kind, key, value).value_or(false);
}

bool has_user_upsert_for_key(const std::string &user_db_path, DictionaryKind kind, const std::string &key)
{
    UserDatabase db(user_db_path);
    if (!db)
        return false;
    auto stmt = prepare(db.get(), "SELECT 1 FROM user_dictionary_operations "
                                  "WHERE dictionary=?1 AND key=?2 AND operation='upsert' LIMIT 1");
    return stmt && bind_text(stmt.get(), 1, kind_name(kind)) && bind_text(stmt.get(), 2, key) &&
           sqlite3_step(stmt.get()) == SQLITE_ROW;
}

bool record_pinyin_upsert_from_database(const std::string &main_db_path, const std::string &key,
                                        const std::string &value, const std::string &user_db_path)
{
    auto db = open_database(main_db_path, SQLITE_OPEN_READONLY);
    const std::string table = pinyin_table(key);
    if (!db || table.empty())
        return false;
    auto stmt = prepare(db.get(), "SELECT weight FROM \"" + table + "\" WHERE key=?1 AND value=?2 LIMIT 1");
    if (!stmt || !bind_text(stmt.get(), 1, key) || !bind_text(stmt.get(), 2, value) ||
        sqlite3_step(stmt.get()) != SQLITE_ROW)
        return false;
    return record_upsert(user_db_path, DictionaryKind::Pinyin, key, value, sqlite3_column_int64(stmt.get(), 0));
}

bool set_fixed_position(const std::string &user_db_path, const std::string &context_key, const std::string &entry_key,
                        const std::string &value, int position)
{
    if (position < 1 || position > 5 || context_key.empty() || entry_key.empty() || value.empty())
        return false;
    UserDatabase db(user_db_path);
    if (!db)
        return false;
    // Checked, not assumed: a short busy timeout means the write lock can be unavailable, and carrying on without a
    // transaction would apply the two statements as separately auto-committed changes.
    if (!execute_sql(db.get(), "BEGIN IMMEDIATE"))
        return false;
    auto clear_slot = prepare(db.get(), "DELETE FROM fixed_candidate_positions WHERE context_key=?1 AND position=?2");
    auto upsert = prepare(
        db.get(), "INSERT INTO fixed_candidate_positions(context_key,entry_key,value,position) VALUES(?1,?2,?3,?4)"
                  " ON CONFLICT(context_key,entry_key,value) DO UPDATE SET position=excluded.position");
    const bool ok = clear_slot && upsert && bind_text(clear_slot.get(), 1, context_key) &&
                    sqlite3_bind_int(clear_slot.get(), 2, position) == SQLITE_OK &&
                    sqlite3_step(clear_slot.get()) == SQLITE_DONE && bind_text(upsert.get(), 1, context_key) &&
                    bind_text(upsert.get(), 2, entry_key) && bind_text(upsert.get(), 3, value) &&
                    sqlite3_bind_int(upsert.get(), 4, position) == SQLITE_OK &&
                    sqlite3_step(upsert.get()) == SQLITE_DONE;
    sqlite3_exec(db.get(), ok ? "COMMIT" : "ROLLBACK", nullptr, nullptr, nullptr);
    return ok;
}

bool adjust_english_candidate_ranking(const std::string &english_db_path, const std::string &user_db_path,
                                      const std::string &context_key, const std::vector<WordItem> &ordered_candidates,
                                      const std::string &entry_key, const std::string &value, const std::string &mode,
                                      int linear_step, int trigger_count, bool force_top, bool *ranking_changed)
{
    if (ranking_changed)
        *ranking_changed = false;
    if (entry_key.empty() || value.empty() || ordered_candidates.empty() ||
        is_fixed(user_db_path, context_key, entry_key, value))
        return false;
    if (!force_top && mode == "disabled")
        return true;

    UserDatabase user_db(user_db_path);
    if (!user_db)
        return false;
    auto journal = prepare_upsert_journal(user_db.get());
    if (!journal)
        return false;
    if (!execute_sql(user_db.get(), "BEGIN IMMEDIATE"))
        return false;
    const auto rollback_user = [&]() { (void)execute_sql(user_db.get(), "ROLLBACK"); };
    trigger_count = (std::max)(1, (std::min)(10, trigger_count));
    if (!force_top)
    {
        auto counter = prepare(
            user_db.get(),
            "INSERT INTO candidate_selection_state(context_key,entry_key,value,selection_count) VALUES(?1,?2,?3,1)"
            " ON CONFLICT(context_key,entry_key,value) DO UPDATE SET selection_count=selection_count+1"
            " RETURNING selection_count");
        if (!counter || !bind_text(counter.get(), 1, context_key) || !bind_text(counter.get(), 2, entry_key) ||
            !bind_text(counter.get(), 3, value) || sqlite3_step(counter.get()) != SQLITE_ROW)
        {
            rollback_user();
            return false;
        }
        if (sqlite3_column_int(counter.get(), 0) < trigger_count)
        {
            counter.reset();
            const bool committed = execute_sql(user_db.get(), "COMMIT");
            if (!committed)
                rollback_user();
            return committed;
        }
    }

    // 只和英文候选比。混输列表里还有中文，它们的权重是另一个词库的量纲：拿「全表最高 + 1000」
    // 当新权重，选一次英文就会压过「在」这种一千多万的高频字，而且权重按词全局生效，之后凡是
    // 前缀能查出它的输入都受影响。英文排在中文的第几位由按输入记的英文槽位决定（english_slot）。
    std::vector<WordItem> english_candidates;
    std::copy_if(ordered_candidates.begin(), ordered_candidates.end(), std::back_inserter(english_candidates),
                 [](const WordItem &item) { return item.source == CandidateSource::EnglishDictionary; });
    const auto selected = std::find_if(english_candidates.begin(), english_candidates.end(), [&](const WordItem &item) {
        return item.pinyin == entry_key && item.word == value;
    });
    if (selected == english_candidates.end())
    {
        rollback_user();
        return false;
    }
    const size_t rank = static_cast<size_t>(selected - english_candidates.begin());
    if (rank == 0)
    {
        const bool committed = execute_sql(user_db.get(), "COMMIT");
        if (!committed)
            rollback_user();
        return committed;
    }
    size_t target = 0;
    if (!force_top && mode == "halve")
        target = rank / 2;
    else if (!force_top && mode == "linear")
        target = rank > static_cast<size_t>((std::max)(1, linear_step))
                     ? rank - static_cast<size_t>((std::max)(1, linear_step))
                     : 0;
    else if (!force_top && mode == "promote")
        target = rank > 4 ? 4 : rank - 1;
    const std::int64_t maximum_weight =
        std::accumulate(english_candidates.begin(), english_candidates.end(), std::int64_t{0},
                        [](std::int64_t maximum, const WordItem &item) { return (std::max)(maximum, item.weight); });
    const std::int64_t new_weight =
        target == 0 ? (std::max)(maximum_weight, selected->weight) + 1000 : english_candidates[target - 1].weight + 1;

    auto english_db = open_database(english_db_path, SQLITE_OPEN_READWRITE);
    auto update = english_db
                      ? prepare(english_db.get(), "UPDATE english_words SET weight=?1 WHERE word=?2 AND display=?3")
                      : Stmt{};
    auto existing =
        english_db ? prepare(english_db.get(), "SELECT 1 FROM english_words WHERE word=?1 AND display=?2") : Stmt{};
    // Journal the new weight before english.db carries it. The journal upsert is idempotent and replay reapplies it, so
    // a journal row one step ahead of the dictionary is recoverable, while a boosted weight that never reached the
    // journal is silently reverted at the next dictionary upgrade. The row must already exist, otherwise replay would
    // insert a word the user never learned.
    if (!update || !existing || !bind_text(existing.get(), 1, entry_key) || !bind_text(existing.get(), 2, value) ||
        sqlite3_step(existing.get()) != SQLITE_ROW ||
        !write_upsert_journal(journal.get(), DictionaryKind::English, entry_key, value, new_weight, value))
    {
        rollback_user();
        return false;
    }
    existing.reset();
    auto reset = prepare(user_db.get(),
                         "DELETE FROM candidate_selection_state WHERE context_key=?1 AND entry_key=?2 AND value=?3");
    const bool reset_ok = reset && bind_text(reset.get(), 1, context_key) && bind_text(reset.get(), 2, entry_key) &&
                          bind_text(reset.get(), 3, value) && sqlite3_step(reset.get()) == SQLITE_DONE;
    reset.reset();
    if (!reset_ok || !execute_sql(user_db.get(), "COMMIT"))
    {
        rollback_user();
        return false;
    }
    const bool ok = sqlite3_bind_int64(update.get(), 1, new_weight) == SQLITE_OK &&
                    bind_text(update.get(), 2, entry_key) && bind_text(update.get(), 3, value) &&
                    sqlite3_step(update.get()) == SQLITE_DONE && sqlite3_changes(english_db.get()) > 0;
    if (ok && ranking_changed)
        *ranking_changed = true;
    return ok;
}

namespace
{
// 选词路径上绝大多数候选都不是临时词。先用只读连接查一次，命中了才去迁移日志、开写事务，
// 免得每次上屏都在 msime.db 和日志上各拿一次写锁。
bool has_temporary_pinyin_word(const std::string &user_db_path, const std::string &key, const std::string &value)
{
    // 日志库尚不存在就不可能有临时词，不能因此创建一个空库。
    if (!std::filesystem::exists(metasequoia::path_from_utf8(user_db_path.c_str())))
        return false;
    auto journal = open_database(user_db_path, SQLITE_OPEN_READONLY);
    if (!journal || !has_column(journal.get(), "user_dictionary_operations", "learning_count"))
        return false;
    auto temporary = prepare(journal.get(), "SELECT 1 FROM user_dictionary_operations WHERE dictionary='pinyin'"
                                            " AND key=?1 AND value=?2 AND operation='upsert' AND learning_count=1");
    return temporary && bind_text(temporary.get(), 1, key) && bind_text(temporary.get(), 2, value) &&
           sqlite3_step(temporary.get()) == SQLITE_ROW;
}

// promote_even_if_expired 为 true 时（用户在造词模式里亲手造出这个词）直接转正，不看保留期。
bool settle_temporary_pinyin_word(const std::string &main_db_path, const std::string &user_db_path,
                                  const std::string &key, const std::string &value, bool promote_even_if_expired)
{
    if (key.empty() || value.empty() || !has_temporary_pinyin_word(user_db_path, key, value) ||
        !ensure_user_database(user_db_path))
        return false;
    const std::string table = pinyin_table(key);
    if (table.empty())
        return false;
    auto database = open_database(main_db_path, SQLITE_OPEN_READWRITE);
    auto attach = database ? prepare(database.get(), "ATTACH DATABASE ?1 AS candidate_journal") : Stmt{};
    if (!attach || !bind_text(attach.get(), 1, user_db_path) || sqlite3_step(attach.get()) != SQLITE_DONE)
        return false;
    attach.reset();
    if (!execute_sql(database.get(), "BEGIN IMMEDIATE"))
        return false;
    const auto rollback = [&]() {
        (void)execute_sql(database.get(), "ROLLBACK");
        return false;
    };
    auto temporary = prepare(database.get(), "SELECT last_learned_at FROM candidate_journal.user_dictionary_operations"
                                             " WHERE dictionary='pinyin' AND key=?1 AND value=?2 AND operation='upsert'"
                                             " AND learning_count=1");
    if (!temporary || !bind_text(temporary.get(), 1, key) || !bind_text(temporary.get(), 2, value) ||
        sqlite3_step(temporary.get()) != SQLITE_ROW)
    {
        rollback();
        return false;
    }
    const std::int64_t learned_at = sqlite3_column_int64(temporary.get(), 0);
    temporary.reset();
    const std::int64_t now = static_cast<std::int64_t>(std::time(nullptr));
    if (!promote_even_if_expired && learned_at <= now - kTemporaryWordRetentionSeconds)
    {
        auto refresh =
            prepare(database.get(), "UPDATE candidate_journal.user_dictionary_operations SET last_learned_at=?1,"
                                    "updated_at=unixepoch() WHERE dictionary='pinyin' AND key=?2 AND value=?3"
                                    " AND operation='upsert' AND learning_count=1");
        const bool refreshed = refresh && sqlite3_bind_int64(refresh.get(), 1, now) == SQLITE_OK &&
                               bind_text(refresh.get(), 2, key) && bind_text(refresh.get(), 3, value) &&
                               sqlite3_step(refresh.get()) == SQLITE_DONE && sqlite3_changes(database.get()) == 1;
        refresh.reset();
        if (!refreshed || !execute_sql(database.get(), "COMMIT"))
            return rollback();
        // 本次仍按临时学习处理；调用方据此跳过普通调频，避免重新开始保留期时权重先突破 1000。
        return true;
    }
    // 临时期间这一行可能已被前缀补全加权或邻居调频抬过正式权重，转正只补到正式权重，不往下压。
    auto promote =
        prepare(database.get(), "UPDATE main.\"" + table + "\" SET weight=MAX(weight,?1) WHERE key=?2 AND value=?3");
    if (!promote || sqlite3_bind_int64(promote.get(), 1, kFormalPinyinWordWeight) != SQLITE_OK ||
        !bind_text(promote.get(), 2, key) || !bind_text(promote.get(), 3, value) ||
        sqlite3_step(promote.get()) != SQLITE_DONE || sqlite3_changes(database.get()) == 0)
        return rollback();
    promote.reset();
    auto promoted = prepare(database.get(), "SELECT MAX(weight) FROM main.\"" + table + "\" WHERE key=?1 AND value=?2");
    if (!promoted || !bind_text(promoted.get(), 1, key) || !bind_text(promoted.get(), 2, value) ||
        sqlite3_step(promoted.get()) != SQLITE_ROW)
        return rollback();
    const std::int64_t promoted_weight = sqlite3_column_int64(promoted.get(), 0);
    promoted.reset();
    auto journal = prepare(database.get(),
                           "UPDATE candidate_journal.user_dictionary_operations SET weight=?1,learning_count=0,"
                           "last_learned_at=0,updated_at=unixepoch() WHERE dictionary='pinyin' AND key=?2 AND value=?3"
                           " AND operation='upsert' AND learning_count=1");
    if (!journal || sqlite3_bind_int64(journal.get(), 1, promoted_weight) != SQLITE_OK ||
        !bind_text(journal.get(), 2, key) || !bind_text(journal.get(), 3, value) ||
        sqlite3_step(journal.get()) != SQLITE_DONE || sqlite3_changes(database.get()) != 1)
        return rollback();
    journal.reset();
    if (!execute_sql(database.get(), "COMMIT"))
        return rollback();
    return true;
}
} // namespace

bool confirm_temporary_pinyin_word(const std::string &main_db_path, const std::string &user_db_path,
                                   const std::string &key, const std::string &value)
{
    return settle_temporary_pinyin_word(main_db_path, user_db_path, key, value, false);
}

bool promote_temporary_pinyin_word(const std::string &main_db_path, const std::string &user_db_path,
                                   const std::string &key, const std::string &value)
{
    return settle_temporary_pinyin_word(main_db_path, user_db_path, key, value, true);
}

PinyinWordStore store_pinyin_word(const std::string &main_db_path, const std::string &user_db_path,
                                  const PinyinWord &word, const bool permanent, const std::int64_t now)
{
    auto database = open_database(main_db_path, SQLITE_OPEN_READWRITE);
    if (!database)
        return PinyinWordStore::Failed;
    sqlite3_busy_timeout(database.get(), quanpin::kDictionaryBusyTimeoutMs);
    const std::string table = quanpin::build_table_name(quanpin::split_segments(word.key));
    const auto run = [&](const std::string &sql, std::optional<std::int64_t> weight, bool with_jp) {
        auto stmt = prepare(database.get(), sql);
        int index = 0;
        if (!stmt || !bind_text(stmt.get(), ++index, word.key) || !bind_text(stmt.get(), ++index, word.value))
            return SQLITE_ERROR;
        if (with_jp && !bind_text(stmt.get(), ++index, word.jp))
            return SQLITE_ERROR;
        if (weight && sqlite3_bind_int64(stmt.get(), ++index, *weight) != SQLITE_OK)
            return SQLITE_ERROR;
        return sqlite3_step(stmt.get());
    };
    if (run("SELECT 1 FROM " + table + " WHERE key=?1 AND value=?2", std::nullopt, false) == SQLITE_ROW)
    {
        // 已经在词库里。亲手造出的词如果还是一个临时自动新词，就地转正。
        const bool promoted =
            permanent && promote_temporary_pinyin_word(main_db_path, user_db_path, word.key, word.value);
        return promoted ? PinyinWordStore::Changed : PinyinWordStore::Unchanged;
    }
    const std::int64_t weight = permanent ? kFormalPinyinWordWeight : kTemporaryPinyinWordWeight;
    if (run("INSERT INTO " + table + "(key,value,jp,weight) VALUES(?1,?2,?3,?4)", weight, true) != SQLITE_DONE)
        return PinyinWordStore::Failed;
    if (permanent)
    {
        (void)record_user_insert(user_db_path, DictionaryKind::Pinyin, word.key, word.value, kFormalPinyinWordWeight);
        return PinyinWordStore::Changed;
    }
    std::int64_t main_weight = kTemporaryPinyinWordWeight;
    if (!record_automatic_pinyin_insert(user_db_path, word.key, word.value, now, &main_weight))
    {
        // 日志写不进就不留这一行：主库里有、日志里没有的词下次装新词库时会无声消失，也永远不会过期。
        (void)run("DELETE FROM " + table + " WHERE key=?1 AND value=?2", std::nullopt, false);
        return PinyinWordStore::Failed;
    }
    // 日志里已是正式词条（主库被重建过、少了这一行）：主库这一行按日志记的正式权重写，不留成临时权重。
    if (main_weight != kTemporaryPinyinWordWeight)
        (void)run("UPDATE " + table + " SET weight=?3 WHERE key=?1 AND value=?2", main_weight, false);
    return PinyinWordStore::Changed;
}

int expire_temporary_pinyin_words(const std::string &main_db_path, const std::string &user_db_path,
                                  const std::int64_t now)
{
    if (now <= kTemporaryWordRetentionSeconds)
        return 0;
    auto database = open_database(main_db_path, SQLITE_OPEN_READWRITE);
    auto attach = database ? prepare(database.get(), "ATTACH DATABASE ?1 AS candidate_journal") : Stmt{};
    if (!attach || !bind_text(attach.get(), 1, user_db_path) || sqlite3_step(attach.get()) != SQLITE_DONE)
        return 0;
    attach.reset();
    if (!execute_sql(database.get(), "BEGIN IMMEDIATE") ||
        !execute_sql(database.get(), "UPDATE candidate_journal.user_dictionary_operations"
                                     " SET learning_count=learning_count WHERE 0"))
        return 0;
    const auto rollback = [&]() { (void)execute_sql(database.get(), "ROLLBACK"); };
    auto expired = prepare(database.get(), "SELECT key,value FROM candidate_journal.user_dictionary_operations"
                                           " WHERE dictionary='pinyin' AND operation='upsert' AND learning_count=1"
                                           " AND last_learned_at>0 AND last_learned_at<=?1");
    if (!expired || sqlite3_bind_int64(expired.get(), 1, now - kTemporaryWordRetentionSeconds) != SQLITE_OK)
    {
        rollback();
        return 0;
    }
    std::vector<std::pair<std::string, std::string>> words;
    while (sqlite3_step(expired.get()) == SQLITE_ROW)
    {
        const unsigned char *key = sqlite3_column_text(expired.get(), 0);
        const unsigned char *value = sqlite3_column_text(expired.get(), 1);
        if (key && value)
            words.emplace_back(reinterpret_cast<const char *>(key), reinterpret_cast<const char *>(value));
    }
    expired.reset();

    int removed = 0;
    for (const auto &[key, value] : words)
    {
        auto journal =
            prepare(database.get(), "DELETE FROM candidate_journal.user_dictionary_operations WHERE dictionary='pinyin'"
                                    " AND key=?1 AND value=?2 AND operation='upsert' AND learning_count=1"
                                    " AND last_learned_at>0 AND last_learned_at<=?3");
        if (!journal || !bind_text(journal.get(), 1, key) || !bind_text(journal.get(), 2, value) ||
            sqlite3_bind_int64(journal.get(), 3, now - kTemporaryWordRetentionSeconds) != SQLITE_OK ||
            sqlite3_step(journal.get()) != SQLITE_DONE)
        {
            rollback();
            return 0;
        }
        removed += sqlite3_changes(database.get());
        journal.reset();
        // 读音解析不出分表（同步或导入来的坏行）时主库里不可能有这一行，只清日志。
        // 不能让它中止整批：回滚后下次还会先挑到它，所有临时词就再也清不掉了。
        const std::string table = pinyin_table(key);
        if (table.empty())
            continue;
        auto remove = prepare(database.get(), "DELETE FROM main.\"" + table + "\" WHERE key=?1 AND value=?2");
        if (!remove || !bind_text(remove.get(), 1, key) || !bind_text(remove.get(), 2, value) ||
            sqlite3_step(remove.get()) != SQLITE_DONE)
        {
            rollback();
            return 0;
        }
        remove.reset();
    }
    if (!execute_sql(database.get(), "COMMIT"))
    {
        rollback();
        return 0;
    }
    return removed;
}

bool delete_dictionary_candidate(const std::string &dictionary_db_path, const std::string &user_db_path,
                                 DictionaryKind kind, const std::string &entry_key, const std::string &value)
{
    if (entry_key.empty() || value.empty())
        return false;
    std::string table;
    switch (kind)
    {
    case DictionaryKind::Japanese:
        return record_delete(user_db_path, kind, entry_key, value);
    case DictionaryKind::Pinyin:
        table = pinyin_table(entry_key);
        break;
    case DictionaryKind::Wubi:
    case DictionaryKind::Wubi98:
    case DictionaryKind::WubiXsj:
        table = wubi_table(kind);
        break;
    case DictionaryKind::English:
        table = "english_words";
        break;
    default:
        return false;
    }
    if (table.empty())
        return false;
    // Initialize the journal before attaching it; every operation owns its connections.
    if (!ensure_user_database(user_db_path))
        return false;
    auto database = open_database(dictionary_db_path, SQLITE_OPEN_READWRITE);
    auto attach = database ? prepare(database.get(), "ATTACH DATABASE ?1 AS candidate_journal") : Stmt{};
    if (!attach || !bind_text(attach.get(), 1, user_db_path) || sqlite3_step(attach.get()) != SQLITE_DONE)
        return false;
    attach.reset();
    if (!execute_sql(database.get(), "BEGIN IMMEDIATE"))
        return false;
    const auto rollback = [&]() {
        (void)execute_sql(database.get(), "ROLLBACK");
        return false;
    };
    const std::string columns = kind == DictionaryKind::English ? "word=?1 AND display=?2" : "key=?1 AND value=?2";
    auto remove = prepare(database.get(), "DELETE FROM main.\"" + table + "\" WHERE " + columns);
    if (!remove || !bind_text(remove.get(), 1, entry_key) || !bind_text(remove.get(), 2, value) ||
        sqlite3_step(remove.get()) != SQLITE_DONE || sqlite3_changes(database.get()) == 0)
        return rollback();
    remove.reset();
    if (!write_delete(database.get(), "candidate_journal", kind, entry_key, value))
        return rollback();
    if (!execute_sql(database.get(), "COMMIT"))
        return rollback();
    return true;
}

bool delete_english_candidate(const std::string &english_db_path, const std::string &user_db_path,
                              const std::string &entry_key, const std::string &value)
{
    return delete_dictionary_candidate(english_db_path, user_db_path, DictionaryKind::English, entry_key, value);
}

namespace
{
// 选中的词升到它自己那个码组的首位（组内最高权重 + 1），新权重与日志的 upsert 在同一个挂库事务里写。
// 只改已有的行：(key, value) 不存在时返回 false，不造行。
bool bump_weight_in_table(const std::string &main_db_path, const std::string &user_db_path, const std::string &table,
                          DictionaryKind kind, const std::string &key, const std::string &value)
{
    if (key.empty() || value.empty() || table.empty())
        return false;
    // Initialize the journal before attaching it; every operation owns its connections.
    if (!ensure_user_database(user_db_path))
        return false;
    auto database = open_database(main_db_path, SQLITE_OPEN_READWRITE);
    auto attach = database ? prepare(database.get(), "ATTACH DATABASE ?1 AS candidate_journal") : Stmt{};
    if (!attach || !bind_text(attach.get(), 1, user_db_path) || sqlite3_step(attach.get()) != SQLITE_DONE)
        return false;
    attach.reset();
    if (!execute_sql(database.get(), "BEGIN IMMEDIATE"))
        return false;
    const auto rollback = [&]() {
        (void)execute_sql(database.get(), "ROLLBACK");
        return false;
    };
    // 增量语义对齐全拼侧 build_sql_for_updating_word：新权重 = 同码组当前最高权重 + 1，
    // 选中候选升到组内首位，而不是固定 +1（同码组有更高权重行时固定 +1 不会改变排序）。
    auto current = prepare(database.get(), "SELECT MAX(weight) FROM main.\"" + table + "\" WHERE \"key\"=?1");
    if (!current || !bind_text(current.get(), 1, key) || sqlite3_step(current.get()) != SQLITE_ROW)
        return rollback();
    const std::int64_t new_weight = clamp_managed_weight(sqlite3_column_int64(current.get(), 0) + 1);
    current.reset();
    auto bump =
        prepare(database.get(), "UPDATE main.\"" + table + "\" SET weight=?1 WHERE \"key\"=?2 AND \"value\"=?3");
    // changes()==0 表示目标行不存在：与 update_wubi_weight 一致，不造行。
    if (!bump || sqlite3_bind_int64(bump.get(), 1, new_weight) != SQLITE_OK || !bind_text(bump.get(), 2, key) ||
        !bind_text(bump.get(), 3, value) || sqlite3_step(bump.get()) != SQLITE_DONE ||
        sqlite3_changes(database.get()) == 0)
        return rollback();
    bump.reset();
    auto journal =
        prepare(database.get(), "INSERT INTO candidate_journal.user_dictionary_operations(dictionary,key,value,"
                                "operation,weight,display) VALUES(?1,?2,?3,'upsert',?4,'')"
                                " ON CONFLICT(dictionary,key,value) DO UPDATE SET operation='upsert',"
                                "weight=excluded.weight,display='',updated_at=unixepoch()");
    if (!journal || !bind_text(journal.get(), 1, kind_name(kind)) || !bind_text(journal.get(), 2, key) ||
        !bind_text(journal.get(), 3, value) || sqlite3_bind_int64(journal.get(), 4, new_weight) != SQLITE_OK ||
        sqlite3_step(journal.get()) != SQLITE_DONE)
        return rollback();
    journal.reset();
    if (!execute_sql(database.get(), "COMMIT"))
        return rollback();
    return true;
}
} // namespace

bool bump_wubi_weight(const std::string &main_db_path, const std::string &user_db_path, const std::string &key,
                      const std::string &value, DictionaryKind kind)
{
    const char *table = wubi_table(kind);
    if (table == nullptr)
        return false;
    return bump_weight_in_table(main_db_path, user_db_path, table, kind, key, value);
}

bool bump_pinyin_weight(const std::string &main_db_path, const std::string &user_db_path, const std::string &key,
                        const std::string &value)
{
    return bump_weight_in_table(main_db_path, user_db_path, pinyin_table(key), DictionaryKind::Pinyin, key, value);
}

namespace
{
// 词库里的 latin_words 可写：没有就建（还没收字母词的旧词库）；没有 exact_only 列（本地建过的早期
// 字母词表）就补上。db 是词库的连接，写在它当前的事务里。
bool ensure_latin_words_table(sqlite3 *db)
{
    if (!execute_sql(db, quanpin::kLatinWordsTableSql))
        return false;
    auto columns = prepare(db, "PRAGMA main.table_info(latin_words)");
    if (!columns)
        return false;
    while (sqlite3_step(columns.get()) == SQLITE_ROW)
    {
        const unsigned char *name = sqlite3_column_text(columns.get(), 1);
        if (name != nullptr && std::string(reinterpret_cast<const char *>(name)) == "exact_only")
            return true;
    }
    columns.reset();
    return execute_sql(db, "ALTER TABLE main.latin_words ADD COLUMN exact_only INTEGER NOT NULL DEFAULT 0");
}

std::int64_t clamp_latin_weight(std::int64_t weight)
{
    return (std::min)((std::max)(weight, std::int64_t{0}), kManagedWeightCeiling);
}

bool latin_row_exists(sqlite3 *db, const char *table, const std::string &key, const std::string &value)
{
    auto stmt = prepare(db, std::string("SELECT 1 FROM ") + table + " WHERE \"key\"=?1 AND \"value\"=?2 LIMIT 1");
    return stmt && bind_text(stmt.get(), 1, key) && bind_text(stmt.get(), 2, value) &&
           sqlite3_step(stmt.get()) == SQLITE_ROW;
}

// 先 UPDATE 再 INSERT，不用 ON CONFLICT：不同来源建的 latin_words 未必都有主键。
bool write_latin_row(sqlite3 *db, const UserLatinWord &word)
{
    const std::int64_t weight = clamp_latin_weight(word.weight);
    auto update =
        prepare(db, "UPDATE main.latin_words SET \"weight\"=?3,\"exact_only\"=?4 WHERE \"key\"=?1 AND \"value\"=?2");
    if (!update || !bind_text(update.get(), 1, word.key) || !bind_text(update.get(), 2, word.value) ||
        sqlite3_bind_int64(update.get(), 3, weight) != SQLITE_OK ||
        sqlite3_bind_int(update.get(), 4, word.exact_only ? 1 : 0) != SQLITE_OK ||
        sqlite3_step(update.get()) != SQLITE_DONE)
        return false;
    if (sqlite3_changes(db) > 0)
        return true;
    auto insert = prepare(db, "INSERT INTO main.latin_words(\"key\",\"value\",\"weight\",\"exact_only\")"
                              " VALUES(?1,?2,?3,?4)");
    return insert && bind_text(insert.get(), 1, word.key) && bind_text(insert.get(), 2, word.value) &&
           sqlite3_bind_int64(insert.get(), 3, weight) == SQLITE_OK &&
           sqlite3_bind_int(insert.get(), 4, word.exact_only ? 1 : 0) == SQLITE_OK &&
           sqlite3_step(insert.get()) == SQLITE_DONE;
}

bool delete_row(sqlite3 *db, const char *table, const std::string &key, const std::string &value)
{
    auto stmt = prepare(db, std::string("DELETE FROM ") + table + " WHERE \"key\"=?1 AND \"value\"=?2");
    return stmt && bind_text(stmt.get(), 1, key) && bind_text(stmt.get(), 2, value) &&
           sqlite3_step(stmt.get()) == SQLITE_DONE;
}

bool journal_latin_word(sqlite3 *db, const UserLatinWord &word)
{
    auto stmt = prepare(db, "INSERT INTO latin_journal.user_latin_words(key,value,weight,exact_only)"
                            " VALUES(?1,?2,?3,?4) ON CONFLICT(key,value) DO UPDATE SET weight=excluded.weight,"
                            " exact_only=excluded.exact_only,updated_at=unixepoch()");
    return stmt && bind_text(stmt.get(), 1, word.key) && bind_text(stmt.get(), 2, word.value) &&
           sqlite3_bind_int64(stmt.get(), 3, clamp_latin_weight(word.weight)) == SQLITE_OK &&
           sqlite3_bind_int(stmt.get(), 4, word.exact_only ? 1 : 0) == SQLITE_OK &&
           sqlite3_step(stmt.get()) == SQLITE_DONE;
}

// 打开词库、挂上日志、开写事务、确保 latin_words 可写。失败返回空连接，什么也没写。
Db begin_latin_transaction(const std::string &main_db_path, const std::string &user_db_path)
{
    // 先把日志建好（含 user_latin_words）再挂上去；每次操作用自己的连接，同 delete_dictionary_candidate。
    if (!ensure_user_database(user_db_path))
        return {};
    auto database = open_database(main_db_path, SQLITE_OPEN_READWRITE);
    auto attach = database ? prepare(database.get(), "ATTACH DATABASE ?1 AS latin_journal") : Stmt{};
    if (!attach || !bind_text(attach.get(), 1, user_db_path) || sqlite3_step(attach.get()) != SQLITE_DONE)
        return {};
    attach.reset();
    if (!execute_sql(database.get(), "BEGIN IMMEDIATE"))
        return {};
    if (!ensure_latin_words_table(database.get()))
    {
        (void)execute_sql(database.get(), "ROLLBACK");
        return {};
    }
    return database;
}

bool valid_latin_word(const UserLatinWord &word)
{
    return !word.key.empty() && !word.value.empty();
}
} // namespace

std::vector<LatinWordWrite> add_user_latin_words(const std::string &main_db_path, const std::string &user_db_path,
                                                 const std::vector<UserLatinWord> &words)
{
    std::vector<LatinWordWrite> results(words.size(), LatinWordWrite::Failed);
    if (words.empty())
        return results;
    auto database = begin_latin_transaction(main_db_path, user_db_path);
    if (!database)
        return results;
    for (std::size_t i = 0; i < words.size(); ++i)
    {
        const auto &word = words[i];
        if (!valid_latin_word(word))
            continue;
        // 同一批里重复的行，第二条按已存在算。
        if (latin_row_exists(database.get(), "main.latin_words", word.key, word.value))
        {
            results[i] = LatinWordWrite::Exists;
            continue;
        }
        if (!write_latin_row(database.get(), word) || !journal_latin_word(database.get(), word))
        {
            (void)execute_sql(database.get(), "ROLLBACK");
            return std::vector<LatinWordWrite>(words.size(), LatinWordWrite::Failed);
        }
        results[i] = LatinWordWrite::Written;
    }
    if (!execute_sql(database.get(), "COMMIT"))
    {
        (void)execute_sql(database.get(), "ROLLBACK");
        return std::vector<LatinWordWrite>(words.size(), LatinWordWrite::Failed);
    }
    return results;
}

LatinWordWrite update_user_latin_word(const std::string &main_db_path, const std::string &user_db_path,
                                      const std::string &old_key, const std::string &old_value,
                                      const UserLatinWord &word)
{
    if (!valid_latin_word(word) || old_key.empty() || old_value.empty())
        return LatinWordWrite::Failed;
    auto database = begin_latin_transaction(main_db_path, user_db_path);
    if (!database)
        return LatinWordWrite::Failed;
    const auto finish = [&](LatinWordWrite result) {
        (void)execute_sql(database.get(), result == LatinWordWrite::Written ? "COMMIT" : "ROLLBACK");
        return result;
    };
    if (!latin_row_exists(database.get(), "latin_journal.user_latin_words", old_key, old_value))
        return finish(LatinWordWrite::Missing);
    const bool renamed = old_key != word.key || old_value != word.value;
    if (renamed && latin_row_exists(database.get(), "main.latin_words", word.key, word.value))
        return finish(LatinWordWrite::Exists);
    if (renamed && (!delete_row(database.get(), "main.latin_words", old_key, old_value) ||
                    !delete_row(database.get(), "latin_journal.user_latin_words", old_key, old_value)))
        return finish(LatinWordWrite::Failed);
    if (!write_latin_row(database.get(), word) || !journal_latin_word(database.get(), word))
        return finish(LatinWordWrite::Failed);
    if (!execute_sql(database.get(), "COMMIT"))
    {
        (void)execute_sql(database.get(), "ROLLBACK");
        return LatinWordWrite::Failed;
    }
    return LatinWordWrite::Written;
}

LatinWordWrite delete_user_latin_word(const std::string &main_db_path, const std::string &user_db_path,
                                      const std::string &key, const std::string &value)
{
    if (key.empty() || value.empty())
        return LatinWordWrite::Failed;
    auto database = begin_latin_transaction(main_db_path, user_db_path);
    if (!database)
        return LatinWordWrite::Failed;
    const auto rollback = [&](LatinWordWrite result) {
        (void)execute_sql(database.get(), "ROLLBACK");
        return result;
    };
    if (!latin_row_exists(database.get(), "latin_journal.user_latin_words", key, value))
        return rollback(LatinWordWrite::Missing);
    if (!delete_row(database.get(), "main.latin_words", key, value) ||
        !delete_row(database.get(), "latin_journal.user_latin_words", key, value))
        return rollback(LatinWordWrite::Failed);
    if (!execute_sql(database.get(), "COMMIT"))
        return rollback(LatinWordWrite::Failed);
    return LatinWordWrite::Written;
}

std::vector<UserLatinWord> user_latin_words(const std::string &user_db_path)
{
    std::vector<UserLatinWord> words;
    std::error_code error;
    if (!std::filesystem::exists(metasequoia::path_from_utf8(user_db_path.c_str()), error))
        return words;
    auto journal = open_database(user_db_path, SQLITE_OPEN_READONLY);
    // 还没有这张表的旧日志 prepare 失败，即没有用户字母词。
    auto stmt = journal ? prepare(journal.get(), "SELECT key,value,weight,exact_only FROM user_latin_words "
                                                 "ORDER BY key,value")
                        : Stmt{};
    if (!stmt)
        return words;
    while (sqlite3_step(stmt.get()) == SQLITE_ROW)
    {
        const unsigned char *key = sqlite3_column_text(stmt.get(), 0);
        const unsigned char *value = sqlite3_column_text(stmt.get(), 1);
        if (key == nullptr || value == nullptr)
            continue;
        UserLatinWord word;
        word.key = reinterpret_cast<const char *>(key);
        word.value = reinterpret_cast<const char *>(value);
        word.weight = sqlite3_column_int64(stmt.get(), 2);
        word.exact_only = sqlite3_column_int(stmt.get(), 3) != 0;
        words.push_back(std::move(word));
    }
    return words;
}

namespace
{
// 快捷短语组的选择计数借用 candidate_selection_state，context 按编码区分，promote / bypass
// 两个方向各数各的。value 写编码本身：状态导出要求它非空。
const std::string kQuickPhraseSelectionContext = "quick_phrase:";

bool read_quick_phrase_slot(sqlite3 *db, const std::string &schema, const std::string &code, int &slot)
{
    auto stmt = prepare(db, "SELECT slot FROM " + schema + "quick_phrase_slots WHERE code=?1");
    if (!stmt || !bind_text(stmt.get(), 1, code))
        return false;
    const int status = sqlite3_step(stmt.get());
    if (status == SQLITE_ROW)
    {
        slot = (std::max)(0, sqlite3_column_int(stmt.get(), 0));
        return true;
    }
    slot = 0;
    return status == SQLITE_DONE;
}

bool write_quick_phrase_slot(sqlite3 *db, const std::string &schema, const std::string &code, int slot)
{
    auto stmt = slot <= 0 ? prepare(db, "DELETE FROM " + schema + "quick_phrase_slots WHERE code=?1")
                          : prepare(db, "INSERT INTO " + schema +
                                            "quick_phrase_slots(code,slot) VALUES(?1,?2)"
                                            " ON CONFLICT(code) DO UPDATE SET slot=excluded.slot");
    return stmt && bind_text(stmt.get(), 1, code) &&
           (slot <= 0 || sqlite3_bind_int(stmt.get(), 2, slot) == SQLITE_OK) && sqlite3_step(stmt.get()) == SQLITE_DONE;
}

// 计一次数；到 trigger_count 时置 reached 并清零，计数不会越过状态导出允许的上限。
// context_prefix 区分快捷短语组和英文槽位，两者的计数互不干扰。
bool count_slot_selection(sqlite3 *db, const std::string &schema, const std::string &context_prefix,
                          const std::string &code, const char *direction, int trigger_count, bool &reached)
{
    reached = false;
    const std::string context = context_prefix + code;
    {
        auto counter = prepare(db, "INSERT INTO " + schema +
                                       "candidate_selection_state(context_key,entry_key,value,selection_count)"
                                       " VALUES(?1,?2,?3,1) ON CONFLICT(context_key,entry_key,value)"
                                       " DO UPDATE SET selection_count=selection_count+1 RETURNING selection_count");
        if (!counter || !bind_text(counter.get(), 1, context) || !bind_text(counter.get(), 2, direction) ||
            !bind_text(counter.get(), 3, code) || sqlite3_step(counter.get()) != SQLITE_ROW)
            return false;
        reached = sqlite3_column_int(counter.get(), 0) >= (std::max)(1, (std::min)(10, trigger_count));
    }
    if (!reached)
        return true;
    auto reset = prepare(db, "DELETE FROM " + schema +
                                 "candidate_selection_state WHERE context_key=?1 AND entry_key=?2 AND value=?3");
    return reset && bind_text(reset.get(), 1, context) && bind_text(reset.get(), 2, direction) &&
           bind_text(reset.get(), 3, code) && sqlite3_step(reset.get()) == SQLITE_DONE;
}
} // namespace

int quick_phrase_slot(const std::string &user_db_path, const std::string &code)
{
    if (code.empty())
        return 0;
    UserDatabase db(user_db_path);
    int slot = 0;
    if (!db || !read_quick_phrase_slot(db.get(), "", code, slot))
        return 0;
    return slot;
}

bool learn_quick_phrase_selection(const std::string &main_db_path, const std::string &user_db_path,
                                  const std::string &code, const std::string &value, bool first_in_group,
                                  const std::string &mode, int linear_step, int trigger_count)
{
    if (code.empty() || value.empty())
        return false;
    if (mode == "disabled")
        return true;
    // Initialize the journal before attaching it; every operation owns its connections.
    if (!ensure_user_database(user_db_path))
        return false;
    auto database = open_database(main_db_path, SQLITE_OPEN_READWRITE);
    auto attach = database ? prepare(database.get(), "ATTACH DATABASE ?1 AS candidate_journal") : Stmt{};
    if (!attach || !bind_text(attach.get(), 1, user_db_path) || sqlite3_step(attach.get()) != SQLITE_DONE)
        return false;
    attach.reset();
    if (!execute_sql(database.get(), "BEGIN IMMEDIATE"))
        return false;
    const auto rollback = [&]() {
        (void)execute_sql(database.get(), "ROLLBACK");
        return false;
    };
    const auto commit = [&]() { return execute_sql(database.get(), "COMMIT") || rollback(); };
    const std::string schema = "candidate_journal.";
    int slot = 0;
    if (!read_quick_phrase_slot(database.get(), schema, code, slot))
        return rollback();
    // 组在首位、选的又是组内第一条：这就是默认上屏的那一个，没有可学的。
    if (slot == 0 && first_in_group)
        return commit();
    bool reached = false;
    if (!count_slot_selection(database.get(), schema, kQuickPhraseSelectionContext, code, "promote", trigger_count,
                              reached))
        return rollback();
    if (!reached)
        return commit();
    if (slot > 0 && !write_quick_phrase_slot(database.get(), schema, code,
                                             static_cast<int>(ranking_target(static_cast<size_t>(slot), mode,
                                                                             (std::max)(1, linear_step), false))))
        return rollback();
    if (!first_in_group)
    {
        // 组内顺序按权重走，语义同 bump_wubi_weight：选中的那条升到同码最高 + 1。
        auto current = prepare(database.get(), "SELECT MAX(weight) FROM main.quick_parases WHERE key=?1");
        if (!current || !bind_text(current.get(), 1, code) || sqlite3_step(current.get()) != SQLITE_ROW)
            return rollback();
        const std::int64_t new_weight = clamp_managed_weight(sqlite3_column_int64(current.get(), 0) + 1);
        current.reset();
        auto bump = prepare(database.get(), "UPDATE main.quick_parases SET weight=?1 WHERE key=?2 AND value=?3");
        if (!bump || sqlite3_bind_int64(bump.get(), 1, new_weight) != SQLITE_OK || !bind_text(bump.get(), 2, code) ||
            !bind_text(bump.get(), 3, value) || sqlite3_step(bump.get()) != SQLITE_DONE ||
            sqlite3_changes(database.get()) == 0)
            return rollback();
        bump.reset();
        auto journal =
            prepare(database.get(), "INSERT INTO candidate_journal.user_dictionary_operations(dictionary,key,value,"
                                    "operation,weight,display) VALUES(?1,?2,?3,'upsert',?4,'')"
                                    " ON CONFLICT(dictionary,key,value) DO UPDATE SET operation='upsert',"
                                    "weight=excluded.weight,display='',updated_at=unixepoch()");
        if (!journal || !bind_text(journal.get(), 1, kind_name(DictionaryKind::QuickPhrase)) ||
            !bind_text(journal.get(), 2, code) || !bind_text(journal.get(), 3, value) ||
            sqlite3_bind_int64(journal.get(), 4, new_weight) != SQLITE_OK || sqlite3_step(journal.get()) != SQLITE_DONE)
            return rollback();
    }
    return commit();
}

bool learn_quick_phrase_bypass(const std::string &user_db_path, const std::string &code, int ordinary_rank,
                               const std::string &mode, int linear_step, int trigger_count, int max_slot)
{
    if (code.empty() || ordinary_rank < 0)
        return false;
    if (mode == "disabled" || max_slot <= 0)
        return true;
    UserDatabase db(user_db_path);
    if (!db || !execute_sql(db.get(), "BEGIN IMMEDIATE"))
        return false;
    const auto rollback = [&]() {
        (void)execute_sql(db.get(), "ROLLBACK");
        return false;
    };
    const auto commit = [&]() { return execute_sql(db.get(), "COMMIT") || rollback(); };
    int slot = 0;
    if (!read_quick_phrase_slot(db.get(), "", code, slot))
        return rollback();
    // 选中的候选本来就在组前面，或者组已经退到首页最后一位。
    if (ordinary_rank < slot || slot >= max_slot)
        return commit();
    // 整组算作它前面的一个位置：它的目标位置落在组的位置或更前，才算越过了这一组。
    const size_t target =
        ranking_target(static_cast<size_t>(ordinary_rank) + 1, mode, (std::max)(1, linear_step), false);
    if (target > static_cast<size_t>(slot))
        return commit();
    bool reached = false;
    if (!count_slot_selection(db.get(), "", kQuickPhraseSelectionContext, code, "bypass", trigger_count, reached))
        return rollback();
    if (reached && !write_quick_phrase_slot(db.get(), "", code, (std::min)(slot + 1, max_slot)))
        return rollback();
    return commit();
}

namespace
{
const std::string kEnglishSlotSelectionContext = "english_slot:";

bool write_english_slot(sqlite3 *db, const std::string &code, int slot)
{
    auto stmt = prepare(db, "INSERT INTO english_slots(code,slot) VALUES(?1,?2)"
                            " ON CONFLICT(code) DO UPDATE SET slot=excluded.slot");
    return stmt && bind_text(stmt.get(), 1, code) &&
           sqlite3_bind_int(stmt.get(), 2, (std::max)(0, slot)) == SQLITE_OK && sqlite3_step(stmt.get()) == SQLITE_DONE;
}

// 选择计数与写槽位放在一个事务里；write_slot 只在计数到 trigger_count 时调用。
template <typename WriteSlot>
bool count_and_write_english_slot(const std::string &user_db_path, const std::string &code, const char *direction,
                                  int trigger_count, WriteSlot write_slot)
{
    UserDatabase db(user_db_path);
    if (!db || !execute_sql(db.get(), "BEGIN IMMEDIATE"))
        return false;
    const auto rollback = [&]() {
        (void)execute_sql(db.get(), "ROLLBACK");
        return false;
    };
    bool reached = false;
    if (!count_slot_selection(db.get(), "", kEnglishSlotSelectionContext, code, direction, trigger_count, reached))
        return rollback();
    if (reached && !write_slot(db.get()))
        return rollback();
    return execute_sql(db.get(), "COMMIT") || rollback();
}
} // namespace

std::optional<int> english_slot(const std::string &user_db_path, const std::string &code)
{
    if (code.empty())
        return std::nullopt;
    UserDatabase db(user_db_path);
    auto stmt = db ? prepare(db.get(), "SELECT slot FROM english_slots WHERE code=?1") : Stmt{};
    if (!stmt || !bind_text(stmt.get(), 1, code) || sqlite3_step(stmt.get()) != SQLITE_ROW)
        return std::nullopt;
    return (std::max)(0, sqlite3_column_int(stmt.get(), 0));
}

bool set_english_slot(const std::string &user_db_path, const std::string &code, int slot)
{
    if (code.empty())
        return false;
    UserDatabase db(user_db_path);
    return db && write_english_slot(db.get(), code, slot);
}

bool learn_english_slot_selection(const std::string &user_db_path, const std::string &code, int english_index,
                                  const std::string &mode, int linear_step, int trigger_count)
{
    if (code.empty() || english_index < 0)
        return false;
    // 已经在首位就是默认上屏的那一个，没有可学的。
    if (mode == "disabled" || english_index == 0)
        return true;
    // 和中文调频同一套名次规则：按它此刻在列表里的名次算目标位置。
    const int target =
        static_cast<int>(ranking_target(static_cast<size_t>(english_index), mode, (std::max)(1, linear_step), false));
    return count_and_write_english_slot(user_db_path, code, "promote", trigger_count,
                                        [&](sqlite3 *db) { return write_english_slot(db, code, target); });
}

bool learn_english_slot_bypass(const std::string &user_db_path, const std::string &code, int english_index,
                               int selected_index, const std::string &mode, int linear_step, int trigger_count,
                               int max_slot)
{
    if (code.empty() || english_index < 0 || selected_index <= english_index)
        return false;
    if (mode == "disabled" || english_index >= max_slot)
        return true;
    // 和快捷短语组同一个判据：选中的候选按调频模式的目标位置落在英文的位置或更前，才算越过了它。
    const size_t target = ranking_target(static_cast<size_t>(selected_index), mode, (std::max)(1, linear_step), false);
    if (target > static_cast<size_t>(english_index))
        return true;
    return count_and_write_english_slot(user_db_path, code, "bypass", trigger_count, [&](sqlite3 *db) {
        return write_english_slot(db, code, (std::min)(english_index + 1, max_slot));
    });
}

namespace
{
const std::string kDateTimeSelectionContext = "date_time_order:";

// 学到的顺序合进出厂顺序：表里记过的按记下的先后排，没记过的（后来新增的格式）插回它出厂时的下标。
// 表里有、default_ids 里没有的（已经删掉的格式）直接丢掉。
bool read_date_time_order(sqlite3 *db, const std::string &category, const std::vector<std::string> &default_ids,
                          std::vector<std::string> &order)
{
    order.clear();
    auto stmt = prepare(db, "SELECT format FROM date_time_format_order WHERE category=?1 ORDER BY position");
    if (!stmt || !bind_text(stmt.get(), 1, category))
        return false;
    int status;
    while ((status = sqlite3_step(stmt.get())) == SQLITE_ROW)
    {
        const unsigned char *format = sqlite3_column_text(stmt.get(), 0);
        if (format == nullptr)
            continue;
        std::string id(reinterpret_cast<const char *>(format));
        if (std::find(default_ids.begin(), default_ids.end(), id) != default_ids.end() &&
            std::find(order.begin(), order.end(), id) == order.end())
            order.push_back(std::move(id));
    }
    if (status != SQLITE_DONE)
        return false;
    for (size_t index = 0; index < default_ids.size(); ++index)
    {
        if (std::find(order.begin(), order.end(), default_ids[index]) == order.end())
            order.insert(order.begin() + static_cast<std::ptrdiff_t>((std::min)(index, order.size())),
                         default_ids[index]);
    }
    return true;
}

bool write_date_time_order(sqlite3 *db, const std::string &category, const std::vector<std::string> &order)
{
    auto clear = prepare(db, "DELETE FROM date_time_format_order WHERE category=?1");
    if (!clear || !bind_text(clear.get(), 1, category) || sqlite3_step(clear.get()) != SQLITE_DONE)
        return false;
    auto insert = prepare(db, "INSERT INTO date_time_format_order(category,format,position) VALUES(?1,?2,?3)");
    if (!insert)
        return false;
    for (size_t index = 0; index < order.size(); ++index)
    {
        sqlite3_reset(insert.get());
        if (!bind_text(insert.get(), 1, category) || !bind_text(insert.get(), 2, order[index]) ||
            sqlite3_bind_int(insert.get(), 3, static_cast<int>(index)) != SQLITE_OK ||
            sqlite3_step(insert.get()) != SQLITE_DONE)
            return false;
    }
    return true;
}

// force_top 置顶：不计数，直接挪到首位。否则按调频模式从它此刻的名次算目标位置，计数到 trigger_count 才挪。
bool move_date_time_format(const std::string &user_db_path, const std::string &category,
                           const std::vector<std::string> &default_ids, const std::string &format_id,
                           const std::string &mode, int linear_step, int trigger_count, bool force_top)
{
    if (category.empty() || format_id.empty())
        return false;
    if (!force_top && mode == "disabled")
        return true;
    UserDatabase db(user_db_path);
    if (!db || !execute_sql(db.get(), "BEGIN IMMEDIATE"))
        return false;
    const auto rollback = [&]() {
        (void)execute_sql(db.get(), "ROLLBACK");
        return false;
    };
    const auto commit = [&]() { return execute_sql(db.get(), "COMMIT") || rollback(); };
    std::vector<std::string> order;
    if (!read_date_time_order(db.get(), category, default_ids, order))
        return rollback();
    const auto selected = std::find(order.begin(), order.end(), format_id);
    // 已经在首位就是默认上屏的那一个，没有可学的。
    if (selected == order.end() || selected == order.begin())
        return commit();
    const size_t rank = static_cast<size_t>(selected - order.begin());
    if (!force_top)
    {
        bool reached = false;
        if (!count_slot_selection(db.get(), "", kDateTimeSelectionContext, format_id, "promote", trigger_count,
                                  reached))
            return rollback();
        if (!reached)
            return commit();
    }
    const size_t target = ranking_target(rank, mode, (std::max)(1, linear_step), force_top);
    std::string moved = std::move(order[rank]);
    order.erase(order.begin() + static_cast<std::ptrdiff_t>(rank));
    order.insert(order.begin() + static_cast<std::ptrdiff_t>((std::min)(target, order.size())), std::move(moved));
    if (!write_date_time_order(db.get(), category, order))
        return rollback();
    return commit();
}
} // namespace

std::string date_time_fixed_position_context(const std::string &category)
{
    return "date_time:" + category;
}

void apply_date_time_order(const std::string &user_db_path, const std::string &category,
                           std::vector<WordItem> &candidates, bool learned_order)
{
    if (category.empty() || candidates.empty())
        return;
    UserDatabase db(user_db_path);
    if (!db)
        return;
    std::vector<std::string> default_ids;
    default_ids.reserve(candidates.size());
    for (const auto &candidate : candidates)
        default_ids.push_back(candidate.pinyin);
    std::vector<std::string> order;
    if (learned_order && read_date_time_order(db.get(), category, default_ids, order))
    {
        const auto rank = [&](const WordItem &item) {
            return std::find(order.begin(), order.end(), item.pinyin) - order.begin();
        };
        std::stable_sort(candidates.begin(), candidates.end(),
                         [&](const WordItem &left, const WordItem &right) { return rank(left) < rank(right); });
    }

    // 固定位置借用 fixed_candidate_positions，entry_key 和 value 都写格式 ID：apply_fixed_positions
    // 按文字认候选，日期文本每天都变，所以这里按格式 ID 自己摆。
    auto fixed = prepare(db.get(), "SELECT entry_key,position FROM fixed_candidate_positions WHERE context_key=?1"
                                   " ORDER BY position");
    if (!fixed || !bind_text(fixed.get(), 1, date_time_fixed_position_context(category)))
        return;
    std::vector<WordItem> rows;
    while (sqlite3_step(fixed.get()) == SQLITE_ROW)
    {
        const unsigned char *key = sqlite3_column_text(fixed.get(), 0);
        if (key == nullptr)
            continue;
        const std::string format_id(reinterpret_cast<const char *>(key));
        const auto existing = std::find_if(candidates.begin(), candidates.end(),
                                           [&](const WordItem &item) { return item.pinyin == format_id; });
        if (existing == candidates.end())
            continue;
        WordItem item = std::move(*existing);
        candidates.erase(existing);
        item.fixed_position = sqlite3_column_int(fixed.get(), 1);
        rows.push_back(std::move(item));
    }
    for (auto &row : rows)
    {
        const size_t index = (std::min)(static_cast<size_t>((std::max)(row.fixed_position, 1) - 1), candidates.size());
        candidates.insert(candidates.begin() + static_cast<std::ptrdiff_t>(index), std::move(row));
    }
}

bool learn_date_time_selection(const std::string &user_db_path, const std::string &category,
                               const std::vector<std::string> &default_ids, const std::string &format_id,
                               const std::string &mode, int linear_step, int trigger_count)
{
    return move_date_time_format(user_db_path, category, default_ids, format_id, mode, linear_step, trigger_count,
                                 false);
}

bool pin_date_time_format(const std::string &user_db_path, const std::string &category,
                          const std::vector<std::string> &default_ids, const std::string &format_id)
{
    return move_date_time_format(user_db_path, category, default_ids, format_id, "pin", 1, 1, true);
}

bool learn_entered_english_word(const std::string &english_db_path, const std::string &user_db_path,
                                const std::string &display, std::int64_t weight)
{
    constexpr size_t kMaximumLearnedEnglishWordLength = 64;
    if (display.empty() || display.size() > kMaximumLearnedEnglishWordLength ||
        !std::all_of(display.begin(), display.end(),
                     [](unsigned char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'); }))
        return false;

    std::string word = display;
    std::transform(word.begin(), word.end(), word.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    weight = (std::max)(std::int64_t{0}, weight);
    if (!EnglishDictionary::ensure_schema(english_db_path))
        return false;

    auto database = open_database(english_db_path, SQLITE_OPEN_READWRITE);
    auto insert =
        database ? prepare(database.get(), "INSERT OR IGNORE INTO english_words(word,display,weight) VALUES(?1,?2,?3)")
                 : Stmt{};
    if (!insert || !bind_text(insert.get(), 1, word) || !bind_text(insert.get(), 2, display) ||
        sqlite3_bind_int64(insert.get(), 3, weight) != SQLITE_OK || sqlite3_step(insert.get()) != SQLITE_DONE)
        return false;
    if (sqlite3_changes(database.get()) == 0)
        return true;

    if (record_user_insert(user_db_path, DictionaryKind::English, word, display, weight, display))
        return true;

    // Do not leave an entry that cannot survive a dictionary upgrade.
    auto rollback_insert = prepare(database.get(), "DELETE FROM english_words WHERE word=?1 AND display=?2");
    if (rollback_insert && bind_text(rollback_insert.get(), 1, word) && bind_text(rollback_insert.get(), 2, display))
        (void)sqlite3_step(rollback_insert.get());
    return false;
}

bool remember_traditional_variant(const std::string &user_db_path, const std::string &key, const std::string &base_word,
                                  const std::string &spelling)
{
    if (key.empty() || base_word.empty() || spelling.empty())
        return false;
    UserDatabase db(user_db_path);
    if (!db)
        return false;
    auto stmt = prepare(db.get(), "INSERT INTO traditional_variant_choices(key,base_word,spelling) VALUES(?1,?2,?3)"
                                  " ON CONFLICT(key,base_word) DO UPDATE SET spelling=excluded.spelling,"
                                  "updated_at=unixepoch()");
    return stmt && bind_text(stmt.get(), 1, key) && bind_text(stmt.get(), 2, base_word) &&
           bind_text(stmt.get(), 3, spelling) && sqlite3_step(stmt.get()) == SQLITE_DONE;
}

bool forget_traditional_variant(const std::string &user_db_path, const std::string &key, const std::string &base_word)
{
    if (key.empty() || base_word.empty())
        return false;
    UserDatabase db(user_db_path);
    if (!db)
        return false;
    auto stmt = prepare(db.get(), "DELETE FROM traditional_variant_choices WHERE key=?1 AND base_word=?2");
    return stmt && bind_text(stmt.get(), 1, key) && bind_text(stmt.get(), 2, base_word) &&
           sqlite3_step(stmt.get()) == SQLITE_DONE;
}

bool forget_traditional_variants_of_word(const std::string &user_db_path, const std::string &base_word)
{
    if (base_word.empty())
        return false;
    UserDatabase db(user_db_path);
    if (!db)
        return false;
    auto stmt = prepare(db.get(), "DELETE FROM traditional_variant_choices WHERE base_word=?1");
    return stmt && bind_text(stmt.get(), 1, base_word) && sqlite3_step(stmt.get()) == SQLITE_DONE;
}

namespace
{
// 作用域内这条连接的查询遇到锁时不等待，离开作用域时恢复 kJournalBusyTimeoutMs。连接按线程缓存，别的读写还要等。
class NoBusyWaitScope
{
  public:
    explicit NoBusyWaitScope(sqlite3 *db) : db_(db)
    {
        if (db_ != nullptr)
            sqlite3_busy_timeout(db_, 0);
    }
    ~NoBusyWaitScope()
    {
        if (db_ != nullptr)
            sqlite3_busy_timeout(db_, kJournalBusyTimeoutMs);
    }

    NoBusyWaitScope(const NoBusyWaitScope &) = delete;
    NoBusyWaitScope &operator=(const NoBusyWaitScope &) = delete;

  private:
    sqlite3 *db_;
};
} // namespace

std::optional<std::string> traditional_variant_choice(const std::string &user_db_path, const std::string &key,
                                                      const std::string &base_word)
{
    if (key.empty() || base_word.empty())
        return std::nullopt;
    UserDatabase db(user_db_path);
    // 展开候选时每个候选查一次，在按键路径上；等锁会撑爆 TSF 在编辑会话内的等待，查不到只是按地区默认排。
    const NoBusyWaitScope no_busy_wait(db.get());
    auto stmt = db ? prepare(db.get(), "SELECT spelling FROM traditional_variant_choices WHERE key=?1 AND base_word=?2")
                   : Stmt{};
    if (!stmt || !bind_text(stmt.get(), 1, key) || !bind_text(stmt.get(), 2, base_word) ||
        sqlite3_step(stmt.get()) != SQLITE_ROW)
        return std::nullopt;
    const unsigned char *spelling = sqlite3_column_text(stmt.get(), 0);
    if (spelling == nullptr)
        return std::nullopt;
    return std::string(reinterpret_cast<const char *>(spelling));
}

std::unordered_set<std::string> user_upsert_entries_with_key_prefix(const std::string &user_db_path,
                                                                    DictionaryKind kind, const std::string &prefix)
{
    std::unordered_set<std::string> entries;
    if (prefix.empty())
        return entries;
    UserDatabase db(user_db_path);
    const NoBusyWaitScope no_busy_wait(db.get());
    auto stmt = db ? prepare(db.get(), "SELECT key,value FROM user_dictionary_operations "
                                       "WHERE dictionary=?1 AND key>=?2 AND key<?3 AND operation='upsert'")
                   : Stmt{};
    if (!stmt || !bind_text(stmt.get(), 1, kind_name(kind)) || !bind_text(stmt.get(), 2, prefix) ||
        !bind_text(stmt.get(), 3, prefix + "{"))
        return entries;
    while (sqlite3_step(stmt.get()) == SQLITE_ROW)
    {
        const auto *key = reinterpret_cast<const char *>(sqlite3_column_text(stmt.get(), 0));
        const auto *value = reinterpret_cast<const char *>(sqlite3_column_text(stmt.get(), 1));
        if (key != nullptr && value != nullptr)
            entries.insert(std::string(key) + '\0' + value);
    }
    return entries;
}

bool clear_fixed_position(const std::string &user_db_path, const std::string &context_key, const std::string &entry_key,
                          const std::string &value)
{
    UserDatabase db(user_db_path);
    if (!db)
        return false;
    auto stmt =
        prepare(db.get(), "DELETE FROM fixed_candidate_positions WHERE context_key=?1 AND entry_key=?2 AND value=?3");
    return stmt && bind_text(stmt.get(), 1, context_key) && bind_text(stmt.get(), 2, entry_key) &&
           bind_text(stmt.get(), 3, value) && sqlite3_step(stmt.get()) == SQLITE_DONE;
}

bool is_fixed(const std::string &user_db_path, const std::string &context_key, const std::string &entry_key,
              const std::string &value)
{
    UserDatabase db(user_db_path);
    if (!db)
        return false;
    auto stmt =
        prepare(db.get(), "SELECT 1 FROM fixed_candidate_positions WHERE context_key=?1 AND entry_key=?2 AND value=?3");
    return stmt && bind_text(stmt.get(), 1, context_key) && bind_text(stmt.get(), 2, entry_key) &&
           bind_text(stmt.get(), 3, value) && sqlite3_step(stmt.get()) == SQLITE_ROW;
}

void apply_fixed_positions(
    const std::string &user_db_path, const std::string &context_key, std::vector<WordItem> &candidates,
    bool include_missing,
    const std::function<std::optional<WordItem>(const std::string &, const std::string &)> &find_candidate,
    bool keep_dynamic_candidate_positions)
{
    if (context_key.empty() || candidates.empty())
        return;
    UserDatabase user_db(user_db_path);
    if (!user_db)
        return;
    auto fixed = prepare(
        user_db.get(),
        "SELECT entry_key,value,position FROM fixed_candidate_positions WHERE context_key=?1 ORDER BY position");
    if (!fixed || !bind_text(fixed.get(), 1, context_key))
        return;
    std::vector<WordItem> dynamic_candidates;
    if (!keep_dynamic_candidate_positions)
    {
        candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                        [&](const WordItem &item) {
                                            if (!is_online_suggestion_source(item.source))
                                                return false;
                                            dynamic_candidates.push_back(item);
                                            return true;
                                        }),
                         candidates.end());
    }

    struct Fixed
    {
        WordItem item;
        int position;
    };
    std::vector<Fixed> rows;
    while (sqlite3_step(fixed.get()) == SQLITE_ROW)
    {
        const std::string key = reinterpret_cast<const char *>(sqlite3_column_text(fixed.get(), 0));
        const std::string value = reinterpret_cast<const char *>(sqlite3_column_text(fixed.get(), 1));
        const int position = sqlite3_column_int(fixed.get(), 2);
        const auto existing = std::find_if(candidates.begin(), candidates.end(),
                                           [&](const WordItem &item) { return item.word == value; });
        if (existing != candidates.end())
        {
            WordItem item = *existing;
            item.fixed_position = position;
            rows.push_back({std::move(item), position});
        }
        else if (include_missing && find_candidate)
        {
            if (auto found = find_candidate(key, value))
            {
                WordItem item = std::move(*found);
                item.fixed_position = position;
                rows.push_back({std::move(item), position});
            }
        }
    }
    for (const auto &row : rows)
        candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                        [&](const WordItem &item) { return item.word == row.item.word; }),
                         candidates.end());
    for (const auto &row : rows)
    {
        const size_t index = (std::min)(static_cast<size_t>(row.position - 1), candidates.size());
        candidates.insert(candidates.begin() + index, row.item);
    }
    for (const auto &item : dynamic_candidates)
    {
        const size_t preferred_index = item.source == CandidateSource::CloudSuggestion ? 1 : 2;
        const size_t index = (std::min)(preferred_index, candidates.size());
        candidates.insert(candidates.begin() + index, item);
    }
}

bool adjust_candidate_ranking(const std::string &main_db_path, const std::string &user_db_path,
                              const std::string &context_key, const std::vector<WordItem> &ordered_candidates,
                              const std::string &entry_key, const std::string &value, const std::string &mode,
                              int linear_step, int trigger_count, bool force_top, bool *ranking_changed,
                              DictionaryKind kind)
{
    if (ranking_changed)
        *ranking_changed = false;
    if (entry_key.empty() || value.empty() || ordered_candidates.empty() ||
        is_fixed(user_db_path, context_key, entry_key, value))
        return false;
    if (!force_top && mode == "disabled")
        return true;
    UserDatabase user_db(user_db_path);
    if (!user_db)
        return false;
    auto journal_upsert = prepare_upsert_journal(user_db.get());
    if (!journal_upsert)
        return false;
    if (!execute_sql(user_db.get(), "BEGIN IMMEDIATE"))
        return false;
    const auto rollback_user = [&]() { (void)execute_sql(user_db.get(), "ROLLBACK"); };
    trigger_count = (std::max)(1, (std::min)(10, trigger_count));
    if (!force_top)
    {
        auto counter = prepare(
            user_db.get(),
            "INSERT INTO candidate_selection_state(context_key,entry_key,value,selection_count) VALUES(?1,?2,?3,1)"
            " ON CONFLICT(context_key,entry_key,value) DO UPDATE SET selection_count=selection_count+1"
            " RETURNING selection_count");
        if (!counter || !bind_text(counter.get(), 1, context_key) || !bind_text(counter.get(), 2, entry_key) ||
            !bind_text(counter.get(), 3, value) || sqlite3_step(counter.get()) != SQLITE_ROW)
        {
            rollback_user();
            return false;
        }
        if (sqlite3_column_int(counter.get(), 0) < trigger_count)
        {
            counter.reset();
            const bool committed = execute_sql(user_db.get(), "COMMIT");
            if (!committed)
                rollback_user();
            return committed;
        }
    }

    // One list mixes several entry keys: single-letter and jianpin contexts show
    // 一/yi next to 有/you, and a re-segmentation shows 吉安 (ji'an) inside the jian list. All of them have to
    // share one scale, because the user's 调频 is "move this above what I can see".
    //
    // The midpoint math below assumes this vector is sorted by weight, descending:
    // it brackets the target position between its neighbours' weights and splits
    // the gap. The displayed order does NOT satisfy that -- an alternative
    // segmentation takes a protected slot near the top and pinned candidates are
    // hoisted to fixed positions, both regardless of weight. Ranking on display
    // order is what wrote 写 as 506 (= 西鄂's weight 6 + 500) in #400. Sorting by
    // weight fixes that at its source, so no weight basis can ever come from a row
    // sitting above its own weight.
    //
    // #400 instead restricted the set to keys with the same syllable count. That
    // also kept 西鄂 out, but it walled every candidate into its own group: 吉安
    // (ji'an, w=1) could only ever be compared against 积案/几案/急案/即按, so its
    // learnable weight was capped around 10k and it could never pass 见 (jian,
    // w=3460998) no matter how many times the user picked it. Weight order removes
    // the wall without bringing the bug back. Writes still go to entry_key rows
    // only, so a rebalance cannot land on another key's row the way it did in #36.
    std::vector<WordItem> database_candidates;
    for (const auto &item : ordered_candidates)
    {
        if (kind == DictionaryKind::Japanese)
        {
            if (item.scheme != SchemeType::JapaneseRomaji || item.canonical_pinyin != entry_key)
                continue;
        }
        else if (!is_dictionary_row_source(item.source))
            continue;
        if (kind == DictionaryKind::Pinyin && item.scheme == SchemeType::Wubi)
            continue;
        database_candidates.push_back(item);
    }
    // 单打 a/e/o 时音节本身的字（啊、饿：读音正好是敲的字母）排在权重更高、未调过频的字前面。
    // 用户选了那个权重最高、却没排第一的字（而 er），下面按权重算出的名次是 0，但它还没到
    // 用户看得见的首位，仍要写一次权重让它进入日志、排到前面。只认这一种形态：备选切分词
    // （xie 页上的西鄂）坐在首位时，名次 0 的词照旧不写。
    const bool lead_reads_context = !database_candidates.empty() && !is_wubi_kind(kind) &&
                                    candidate_dictionary_key(database_candidates.front(), context_key) == context_key &&
                                    database_candidates.front().word != value;
    std::stable_sort(database_candidates.begin(), database_candidates.end(),
                     [](const WordItem &lhs, const WordItem &rhs) { return lhs.weight > rhs.weight; });
    std::vector<bool> owns_entry_key;
    owns_entry_key.reserve(database_candidates.size());
    for (const auto &item : database_candidates)
    {
        const std::string item_key = is_wubi_kind(kind) ? item.pinyin : candidate_dictionary_key(item, context_key);
        owns_entry_key.push_back(item_key == entry_key);
    }
    const auto selected = std::find_if(database_candidates.begin(), database_candidates.end(),
                                       [&](const WordItem &item) { return item.word == value; });
    if (selected == database_candidates.end())
    {
        rollback_user();
        return false;
    }
    const size_t rank = static_cast<size_t>(selected - database_candidates.begin());
    const bool promote_from_rank_zero =
        rank == 0 && lead_reads_context && candidate_dictionary_key(*selected, context_key) != context_key;
    if (rank == 0 && !promote_from_rank_zero)
    {
        auto reset = prepare(
            user_db.get(), "DELETE FROM candidate_selection_state WHERE context_key=?1 AND entry_key=?2 AND value=?3");
        const bool reset_ok = reset && bind_text(reset.get(), 1, context_key) && bind_text(reset.get(), 2, entry_key) &&
                              bind_text(reset.get(), 3, value) && sqlite3_step(reset.get()) == SQLITE_DONE;
        reset.reset();
        const bool committed = reset_ok && execute_sql(user_db.get(), "COMMIT");
        if (!committed)
            rollback_user();
        return committed;
    }
    // 名次已是 0 但没排在首位：目标仍是 0，下面的 upper/lower 落在它自己的权重和 +1000 之间。
    const size_t target = rank == 0 ? 0 : ranking_target(rank, mode, linear_step, force_top);
    // The weight arithmetic below is pure computation over the candidate list already in memory, so it runs before the
    // main database's write lock is taken. It used to sit inside the transaction, which held the lock across the whole
    // sort and midpoint search and made every concurrent read wait for work that never touched the disk.
    // Keep learned weights in the same general range as the shipped dictionary
    // (currently below 77 million). Large spacing is unnecessary and previously
    // caused local rebalances to create values around 10^12. A later bug used a
    // tiny `upper` (weight=1 rare words) as the staircase base and wrote
    // negative weights onto neighboring keys from query_series().
    std::int64_t new_weight = 0;
    const bool top_near_limit =
        target == 0 && database_candidates[0].weight > (std::numeric_limits<std::int64_t>::max)() - 1000;
    const std::int64_t upper = target == 0 && !top_near_limit ? database_candidates[0].weight + 1000
                                                              : (target == 0 ? database_candidates[0].weight
                                                                             : database_candidates[target - 1].weight);
    const std::int64_t lower = database_candidates[target].weight;
    const bool oversized = upper > kManagedWeightCeiling || lower > kManagedWeightCeiling;
    bool need_rebalance =
        top_near_limit || lower == (std::numeric_limits<std::int64_t>::max)() || upper <= lower || oversized;
    if (!need_rebalance)
    {
        if (upper == lower + 1)
        {
            // There is no integer midpoint. Move one point above the upper
            // candidate and skip a short run of occupied weights. This may
            // advance one extra position, but keeps ordering deterministic
            // without paying for a rebalance in the common case.
            new_weight = upper + 1;
            size_t conflicts = 0;
            for (size_t i = target; i-- > 0;)
            {
                const std::int64_t occupied = database_candidates[i].weight;
                if (occupied < new_weight)
                    continue;
                if (occupied > new_weight)
                    break;
                if (++conflicts >= 16 || new_weight >= kManagedWeightCeiling)
                {
                    need_rebalance = true;
                    break;
                }
                ++new_weight;
            }
        }
        else
        {
            new_weight = lower + (upper - lower) / 2;
        }
    }
    if (need_rebalance && !oversized && !top_near_limit && target != 0)
    {
        const size_t rebalance_end = (std::min)(database_candidates.size(), target + kRebalanceCount);
        const std::int64_t last_index = static_cast<std::int64_t>(rebalance_end - 1);
        const std::int64_t last_weight =
            upper - kRebalanceGap - (last_index - static_cast<std::int64_t>(target)) * kRebalanceGap;
        if (last_weight < kManagedWeightFloor)
        {
            // Equal/low weights have no room for a 16-slot descending staircase.
            // Promote only the selected row instead of writing negatives onto
            // neighbors (and onto shorter-syllable singles mixed into the UI list).
            const std::int64_t cluster = (std::max)(upper, lower);
            if (cluster > (std::numeric_limits<std::int64_t>::max)() - kRebalanceGap)
            {
                // Fall through to the ceiling compact path below.
            }
            else
            {
                new_weight = clamp_managed_weight(cluster + kRebalanceGap);
                need_rebalance = false;
            }
        }
    }
    const bool journal_only = kind == DictionaryKind::Japanese;
    auto main_db = journal_only ? Db{} : open_database(main_db_path, SQLITE_OPEN_READWRITE);
    if (!journal_only && (!main_db || !execute_sql(main_db.get(), "BEGIN IMMEDIATE")))
    {
        rollback_user();
        return false;
    }
    const auto rollback_main = [&]() { (void)execute_sql(main_db.get(), "ROLLBACK"); };
    if (need_rebalance)
    {
        const size_t rebalance_begin = target;
        const size_t rebalance_end = (std::min)(database_candidates.size(), rebalance_begin + kRebalanceCount);
        std::int64_t base = target == 0 ? kManagedWeightCeiling - kRebalanceGap : kManagedWeightCeiling;
        if (target != 0 && !top_near_limit && !oversized)
        {
            const std::int64_t requested_base =
                upper + static_cast<std::int64_t>(target) * kRebalanceGap - kRebalanceGap;
            base = (std::min)(requested_base, kManagedWeightCeiling);
        }
        bool rebalance_ok = true;
        for (size_t i = rebalance_begin; i < rebalance_end && rebalance_ok; ++i)
        {
            if (!owns_entry_key[i])
                continue;
            const std::int64_t weight = clamp_managed_weight(base - static_cast<std::int64_t>(i) * kRebalanceGap);
            rebalance_ok = update_ranked_weight(main_db.get(), journal_upsert.get(), kind, entry_key,
                                                database_candidates[i].word, weight);
        }
        if (!rebalance_ok)
        {
            rollback_main();
            rollback_user();
            return false;
        }
        new_weight = target == 0 ? base + kRebalanceGap
                                 : base - static_cast<std::int64_t>(target) * kRebalanceGap + kRebalanceGap / 2;
    }
    new_weight = clamp_managed_weight(new_weight);
    const bool ok = update_ranked_weight(main_db.get(), journal_upsert.get(), kind, entry_key, value, new_weight);
    if (!ok)
    {
        rollback_main();
        rollback_user();
        return false;
    }
    auto reset = prepare(user_db.get(),
                         "DELETE FROM candidate_selection_state WHERE context_key=?1 AND entry_key=?2 AND value=?3");
    const bool reset_ok = reset && bind_text(reset.get(), 1, context_key) && bind_text(reset.get(), 2, entry_key) &&
                          bind_text(reset.get(), 3, value) && sqlite3_step(reset.get()) == SQLITE_DONE;
    reset.reset();
    if (!reset_ok || !execute_sql(user_db.get(), "COMMIT"))
    {
        rollback_main();
        rollback_user();
        return false;
    }
    if (!journal_only && !execute_sql(main_db.get(), "COMMIT"))
    {
        rollback_main();
        return false;
    }
    if (ranking_changed)
        *ranking_changed = true;
    return true;
}

namespace
{
// dictionary_state 里记「日志上次回放到的出厂词库」的那一行。
constexpr const char *kReplayedDictionaryState = "replayed_dictionary_sha256";

// 出厂 msime.db 的身份：与它一起装进数据目录的 dictionary-manifest.json 记下的 SHA-256。
// msime.db 一经调频就不再等于出厂字节，所以不能拿文件本身算；清单缺失或读不懂时返回空，
// 回放按原样写回日志里的权重。
std::optional<std::string> shipped_dictionary_identity(const std::string &main_db_path)
{
    const auto manifest_path =
        metasequoia::path_from_utf8(main_db_path.c_str()).parent_path() / metasequoia::assets::dictionary_manifest;
    std::ifstream input(manifest_path, std::ios::binary);
    if (!input)
        return std::nullopt;
    const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    try
    {
        const auto manifest = neural::json::parse(text);
        const auto *files = manifest.find("files");
        const auto *dictionary = files != nullptr ? files->find(metasequoia::assets::main_dictionary) : nullptr;
        const auto *sha256 = dictionary != nullptr ? dictionary->find("sha256") : nullptr;
        if (sha256 == nullptr || !sha256->is_string() || sha256->string.empty())
            return std::nullopt;
        return sha256->string;
    }
    catch (const std::exception &)
    {
        return std::nullopt;
    }
}

std::optional<std::string> replayed_dictionary_identity(sqlite3 *journal)
{
    // 只读打开的旧日志可能还没有 dictionary_state 表，prepare 失败即视为没有记录。
    auto stmt = prepare(journal, "SELECT value FROM dictionary_state WHERE name=?1");
    if (!stmt || !bind_text(stmt.get(), 1, kReplayedDictionaryState) || sqlite3_step(stmt.get()) != SQLITE_ROW)
        return std::nullopt;
    const unsigned char *value = sqlite3_column_text(stmt.get(), 0);
    return value == nullptr ? std::nullopt : std::optional<std::string>(reinterpret_cast<const char *>(value));
}

// 回放开始前目标词库里这一行的权重，即新装出厂词库的权重；没有这一行时为空。
std::optional<std::int64_t> shipped_weight(sqlite3 *main_db, const std::string &kind, const std::string &key,
                                           const std::string &value)
{
    const auto dictionary_kind = dictionary_kind_from_name(kind);
    const char *wubi = dictionary_kind ? wubi_table(*dictionary_kind) : nullptr;
    const std::string table = wubi != nullptr ? std::string(wubi) : pinyin_table(key);
    if (table.empty())
        return std::nullopt;
    auto stmt = prepare(main_db, "SELECT MAX(weight) FROM \"" + table + "\" WHERE key=?1 AND value=?2");
    if (!stmt || !bind_text(stmt.get(), 1, key) || !bind_text(stmt.get(), 2, value) ||
        sqlite3_step(stmt.get()) != SQLITE_ROW || sqlite3_column_type(stmt.get(), 0) == SQLITE_NULL)
        return std::nullopt;
    return sqlite3_column_int64(stmt.get(), 0);
}

bool is_wubi_residue_row(sqlite3 *main_db, const std::vector<std::string> &wubi_tables, const std::string &dictionary,
                         const std::string &operation, bool user_owned, const std::string &key,
                         const std::string &value)
{
    if (dictionary != "pinyin" || operation != "upsert" || user_owned)
        return false;
    if (shipped_weight(main_db, dictionary, key, value))
        return false;
    for (const auto &table : wubi_tables)
    {
        auto stmt = prepare(main_db, "SELECT 1 FROM \"" + table + "\" WHERE key=?1 AND value=?2 LIMIT 1");
        if (stmt && bind_text(stmt.get(), 1, key) && bind_text(stmt.get(), 2, value) &&
            sqlite3_step(stmt.get()) == SQLITE_ROW)
            return true;
    }
    return false;
}

// 删除比跳过要求更硬的证据：这个字（词）在出厂拼音表里有别的读音。五笔残留的 key 是五笔码，
// 字本身（「工」gong）照样在拼音表里；用户自动学到、只是碰巧与五笔同码同字的拼音行，
// 拼音表里往往根本没有这个词，删了就永久丢掉。只按同字数的表查，读音键不同于这一行。
bool has_other_shipped_pinyin_reading(sqlite3 *main_db, const std::string &key, const std::string &value)
{
    const size_t syllables = utf8_char_count(value);
    if (syllables == 0)
        return false;
    for (char letter = 'a'; letter <= 'z'; ++letter)
    {
        const std::string table = metasequoia::dictionary_format::quanpin_table(syllables, letter);
        if (!table_exists(main_db, table))
            continue;
        auto stmt = prepare(main_db, "SELECT 1 FROM \"" + table + "\" WHERE value=?1 AND key<>?2 LIMIT 1");
        if (stmt && bind_text(stmt.get(), 1, value) && bind_text(stmt.get(), 2, key) &&
            sqlite3_step(stmt.get()) == SQLITE_ROW)
            return true;
    }
    return false;
}

struct JournalRowKey
{
    std::string dictionary;
    std::string key;
    std::string value;
};

bool delete_wubi_residue_rows(sqlite3 *journal, const std::vector<JournalRowKey> &rows, int &removed)
{
    auto remove = prepare(journal, "DELETE FROM user_dictionary_operations WHERE dictionary=?1 AND key=?2 AND value=?3"
                                   " AND operation='upsert' AND user_inserted=0 AND weight_edited=0");
    if (!remove)
        return false;
    for (const auto &row : rows)
    {
        sqlite3_reset(remove.get());
        if (!bind_text(remove.get(), 1, row.dictionary) || !bind_text(remove.get(), 2, row.key) ||
            !bind_text(remove.get(), 3, row.value) || sqlite3_step(remove.get()) != SQLITE_DONE)
            return false;
        removed += sqlite3_changes(journal);
    }
    return true;
}

// 删掉的行数；日志打不开、等锁超时或删除被拒时为空，由调用方报告，下次回放再删。
std::optional<int> remove_wubi_residue_rows(const std::string &user_db_path, const std::vector<JournalRowKey> &rows)
{
    if (rows.empty())
        return 0;
    auto journal = open_database(user_db_path, SQLITE_OPEN_READWRITE);
    if (!journal || !execute_sql(journal.get(), "BEGIN IMMEDIATE"))
        return std::nullopt;
    int removed = 0;
    if (delete_wubi_residue_rows(journal.get(), rows, removed) && execute_sql(journal.get(), "COMMIT"))
        return removed;
    execute_sql(journal.get(), "ROLLBACK");
    return std::nullopt;
}

struct RebasedOperation
{
    std::string kind;
    std::string key;
    std::string value;
    std::int64_t weight = 0;
    // 新词库已经收录了这个临时自动新词：日志里的临时行作废，删掉它，免得到期清理把出厂词一起删了。
    bool absorbed_temporary = false;
};

// 把改记到新词库上的调频写回日志，并记下这次回放到的词库。写不成只是下次回放再改记一遍，
// 不影响已经提交的 msime.db，所以不算回放失败。
bool save_rebased_journal(const std::string &user_db_path, const std::string &dictionary_identity,
                          const std::vector<RebasedOperation> &rebased)
{
    UserDatabase user_db(user_db_path);
    if (!user_db || !execute_sql(user_db.get(), "BEGIN IMMEDIATE"))
        return false;
    auto update =
        prepare(user_db.get(), "UPDATE user_dictionary_operations SET weight=?4 WHERE dictionary=?1 AND "
                               "key=?2 AND value=?3 AND operation='upsert' AND user_inserted=0 AND weight_edited=0");
    auto absorb = prepare(user_db.get(), "DELETE FROM user_dictionary_operations WHERE dictionary=?1 AND key=?2"
                                         " AND value=?3 AND operation='upsert' AND learning_count=1");
    if (!update || !absorb)
        return false;
    for (const auto &operation : rebased)
    {
        if (operation.absorbed_temporary)
        {
            sqlite3_reset(absorb.get());
            if (!bind_text(absorb.get(), 1, operation.kind) || !bind_text(absorb.get(), 2, operation.key) ||
                !bind_text(absorb.get(), 3, operation.value) || sqlite3_step(absorb.get()) != SQLITE_DONE)
                return false;
            continue;
        }
        sqlite3_reset(update.get());
        if (!bind_text(update.get(), 1, operation.kind) || !bind_text(update.get(), 2, operation.key) ||
            !bind_text(update.get(), 3, operation.value) ||
            sqlite3_bind_int64(update.get(), 4, operation.weight) != SQLITE_OK ||
            sqlite3_step(update.get()) != SQLITE_DONE)
            return false;
    }
    update.reset();
    absorb.reset();
    auto state = prepare(user_db.get(), "INSERT INTO dictionary_state(name,value) VALUES(?1,?2)"
                                        " ON CONFLICT(name) DO UPDATE SET value=excluded.value");
    if (!state || !bind_text(state.get(), 1, kReplayedDictionaryState) ||
        !bind_text(state.get(), 2, dictionary_identity) || sqlite3_step(state.get()) != SQLITE_DONE)
        return false;
    state.reset();
    return execute_sql(user_db.get(), "COMMIT");
}

// 用户加的字母词写回新装的词库（见 add_user_latin_words），与其余回放同一个事务：写不成就算失败、整批
// 回滚，和别的用户词一样不悄悄丢。还没有 user_latin_words 的旧日志 prepare 失败，即没有可写回的。
void replay_user_latin_words(sqlite3 *journal, sqlite3 *main_db, ReplayResult &result)
{
    auto rows = prepare(journal, "SELECT key,value,weight,exact_only FROM user_latin_words ORDER BY key,value");
    if (!rows)
        return;
    std::vector<UserLatinWord> words;
    int row_result = SQLITE_ROW;
    while ((row_result = sqlite3_step(rows.get())) == SQLITE_ROW)
    {
        const unsigned char *key = sqlite3_column_text(rows.get(), 0);
        const unsigned char *value = sqlite3_column_text(rows.get(), 1);
        UserLatinWord word;
        word.key = key != nullptr ? reinterpret_cast<const char *>(key) : "";
        word.value = value != nullptr ? reinterpret_cast<const char *>(value) : "";
        word.weight = sqlite3_column_int64(rows.get(), 2);
        word.exact_only = sqlite3_column_int(rows.get(), 3) != 0;
        if (valid_latin_word(word))
            words.push_back(std::move(word));
        else
            ++result.skipped;
    }
    rows.reset();
    if (row_result != SQLITE_DONE)
    {
        ++result.failed;
        return;
    }
    if (words.empty())
        return;
    if (!ensure_latin_words_table(main_db))
    {
        result.failed += static_cast<int>(words.size());
        return;
    }
    for (const auto &word : words)
        write_latin_row(main_db, word) ? ++result.applied : ++result.failed;
}

struct SeedRow
{
    std::string dictionary;
    std::string key;
    std::string value;
    std::int64_t weight = 0;
    bool flag = false; // 撤下时：用户已接管、只丢标记；插入时：exact_only
};

std::string column_string(sqlite3_stmt *stmt, int column)
{
    const unsigned char *text = sqlite3_column_text(stmt, column);
    return text != nullptr ? reinterpret_cast<const char *>(text) : std::string{};
}

bool read_seed_rows(sqlite3 *db, const std::string &sql, std::vector<SeedRow> &rows, std::string &error)
{
    auto stmt = prepare(db, sql);
    if (!stmt)
    {
        error = sqlite3_errmsg(db);
        return false;
    }
    int status = SQLITE_ROW;
    while ((status = sqlite3_step(stmt.get())) == SQLITE_ROW)
        rows.push_back({column_string(stmt.get(), 0), column_string(stmt.get(), 1), column_string(stmt.get(), 2),
                        sqlite3_column_int64(stmt.get(), 3), sqlite3_column_int(stmt.get(), 4) != 0});
    if (status != SQLITE_DONE)
    {
        error = sqlite3_errmsg(db);
        return false;
    }
    return true;
}

bool schema_has_table(sqlite3 *db, const std::string &schema, const char *table)
{
    auto stmt = prepare(db, "SELECT 1 FROM \"" + schema + "\".sqlite_master WHERE type='table' AND name=?1");
    return stmt && sqlite3_bind_text(stmt.get(), 1, table, -1, SQLITE_STATIC) == SQLITE_OK &&
           sqlite3_step(stmt.get()) == SQLITE_ROW;
}
} // namespace

bool reconcile_seed_dictionaries(sqlite3 *main_db, const std::string &journal_schema, std::string &error)
{
    if (main_db == nullptr)
    {
        error = "no dictionary database";
        return false;
    }
    if (!schema_has_table(main_db, journal_schema, "seed_entries") ||
        !schema_has_table(main_db, journal_schema, "dictionary_sources"))
        return true;
    if (!execute_sql(main_db, kSeedMaterializedTableSql))
    {
        error = sqlite3_errmsg(main_db);
        return false;
    }
    const std::string j = "\"" + journal_schema + "\".";
    // 用户接管：设置页亲手加过或改过权重。自动调频的行不算，它只调权重，不决定词在不在。
    const auto owned = [&](const char *alias) {
        const std::string a = alias;
        return "(CASE WHEN " + a + ".dictionary='pinyin' THEN EXISTS(SELECT 1 FROM " + j +
               "user_dictionary_operations o WHERE o.dictionary='pinyin' AND o.key=" + a + ".key AND o.value=" + a +
               ".value AND o.operation='upsert' AND (o.user_inserted<>0 OR o.weight_edited<>0)) ELSE EXISTS(SELECT 1 "
               "FROM " +
               j + "user_latin_words l WHERE l.key=" + a + ".key AND l.value=" + a + ".value) END)";
    };
    const auto deleted = [&](const char *alias) {
        const std::string a = alias;
        return "(" + a + ".dictionary='pinyin' AND EXISTS(SELECT 1 FROM " + j +
               "user_dictionary_operations o WHERE o.dictionary='pinyin' AND o.key=" + a + ".key AND o.value=" + a +
               ".value AND o.operation='delete'))";
    };
    const std::string active_source =
        "JOIN " + j + "dictionary_sources s ON s.id=e.source_id AND s.enabled<>0 AND s.deleted=0";

    // 1. 撤下：标记还在，但已没有启用的来源要它、用户删了它，或用户已经接管。
    std::vector<SeedRow> stale;
    if (!read_seed_rows(main_db,
                        "SELECT m.dictionary,m.key,m.value,0," + owned("m") + " FROM main.seed_materialized m WHERE " +
                            owned("m") + " OR " + deleted("m") + " OR NOT EXISTS(SELECT 1 FROM " + j +
                            "seed_entries e " + active_source +
                            " WHERE e.dictionary=m.dictionary AND e.key=m.key AND e.value=m.value)",
                        stale, error))
        return false;
    auto unmark = prepare(main_db, "DELETE FROM main.seed_materialized WHERE dictionary=?1 AND key=?2 AND value=?3");
    if (!unmark)
    {
        error = sqlite3_errmsg(main_db);
        return false;
    }
    const bool has_latin = table_exists(main_db, "latin_words");
    for (const auto &row : stale)
    {
        bool ok = true;
        if (!row.flag)
        {
            if (row.dictionary == "pinyin")
            {
                const std::string table = pinyin_table(row.key);
                ok = table.empty() || !table_exists(main_db, table) ||
                     apply_pinyin(main_db, row.key, row.value, "delete", 0);
            }
            else if (has_latin)
            {
                ok = delete_row(main_db, "main.latin_words", row.key, row.value);
            }
        }
        ok = ok && bind_text(unmark.get(), 1, row.dictionary) && bind_text(unmark.get(), 2, row.key) &&
             bind_text(unmark.get(), 3, row.value) && sqlite3_step(unmark.get()) == SQLITE_DONE;
        sqlite3_reset(unmark.get());
        if (!ok)
        {
            error = sqlite3_errmsg(main_db);
            return false;
        }
    }

    // 2. 插入：启用来源要、还没标记、用户没删也没接管的词。多个来源都有时取较大的权重。
    std::vector<SeedRow> missing;
    if (!read_seed_rows(main_db,
                        "SELECT e.dictionary,e.key,e.value,MAX(e.weight),MAX(e.exact_only) FROM " + j +
                            "seed_entries e " + active_source +
                            " WHERE NOT EXISTS(SELECT 1 FROM main.seed_materialized m WHERE m.dictionary=e.dictionary "
                            "AND m.key=e.key AND m.value=e.value) AND NOT " +
                            owned("e") + " AND NOT " + deleted("e") + " GROUP BY e.dictionary,e.key,e.value",
                        missing, error))
        return false;
    if (std::any_of(missing.begin(), missing.end(), [](const SeedRow &row) { return row.dictionary == "latin"; }) &&
        !ensure_latin_words_table(main_db))
    {
        error = sqlite3_errmsg(main_db);
        return false;
    }
    auto mark = prepare(main_db, "INSERT OR IGNORE INTO main.seed_materialized(dictionary,key,value) VALUES(?1,?2,?3)");
    auto latin_insert = prepare(main_db, "INSERT INTO main.latin_words(\"key\",\"value\",\"weight\",\"exact_only\") "
                                         "SELECT ?1,?2,?3,?4 WHERE NOT EXISTS(SELECT 1 FROM main.latin_words "
                                         "WHERE \"key\"=?1 AND \"value\"=?2)");
    if (!mark)
    {
        error = sqlite3_errmsg(main_db);
        return false;
    }
    // 几十万条的来源：每张拼音表只准备一次语句。
    std::map<std::string, Stmt> pinyin_inserts;
    for (const auto &row : missing)
    {
        sqlite3_stmt *insert = nullptr;
        if (row.dictionary == "pinyin")
        {
            const auto segments = pinyin_segments(row.key);
            const std::string table = pinyin_table(row.key);
            if (segments.empty() || !table_exists(main_db, table))
                continue; // 词库里没有这么长的拼音表：留在来源里，换上有这张表的词库后再物化
            auto found = pinyin_inserts.find(table);
            if (found == pinyin_inserts.end())
                found = pinyin_inserts
                            .emplace(table, prepare(main_db, "INSERT INTO \"" + table +
                                                                 "\"(key,jp,value,weight) SELECT ?1,?2,?3,?4 WHERE "
                                                                 "NOT EXISTS(SELECT 1 FROM \"" +
                                                                 table + "\" WHERE key=?1 AND value=?3)"))
                            .first;
            insert = found->second.get();
            if (insert == nullptr || !bind_text(insert, 1, row.key) || !bind_text(insert, 2, jianpin(segments)) ||
                !bind_text(insert, 3, row.value) || sqlite3_bind_int64(insert, 4, row.weight) != SQLITE_OK)
            {
                error = sqlite3_errmsg(main_db);
                return false;
            }
        }
        else
        {
            insert = latin_insert.get();
            if (insert == nullptr || !bind_text(insert, 1, row.key) || !bind_text(insert, 2, row.value) ||
                sqlite3_bind_int64(insert, 3, clamp_latin_weight(row.weight)) != SQLITE_OK ||
                sqlite3_bind_int(insert, 4, row.flag ? 1 : 0) != SQLITE_OK)
            {
                error = sqlite3_errmsg(main_db);
                return false;
            }
        }
        const bool inserted = sqlite3_step(insert) == SQLITE_DONE;
        sqlite3_reset(insert);
        if (!inserted)
        {
            error = sqlite3_errmsg(main_db);
            return false;
        }
        // 主库里本来就有（出厂词条）时没插进去，也就不标记：停用来源不能删出厂词。
        if (sqlite3_changes(main_db) == 0)
            continue;
        const bool marked = bind_text(mark.get(), 1, row.dictionary) && bind_text(mark.get(), 2, row.key) &&
                            bind_text(mark.get(), 3, row.value) && sqlite3_step(mark.get()) == SQLITE_DONE;
        sqlite3_reset(mark.get());
        if (!marked)
        {
            error = sqlite3_errmsg(main_db);
            return false;
        }
    }
    return true;
}

ReplayResult replay(const std::string &user_db_path, const std::string &main_db_path,
                    const std::string &english_db_path)
{
    ReplayResult result;
    if (!std::filesystem::exists(metasequoia::path_from_utf8(user_db_path.c_str())))
        return result;
    auto journal = open_database(user_db_path, SQLITE_OPEN_READONLY);
    if (!journal)
    {
        result.error = "cannot open user dictionary database";
        return result;
    }
    if (!EnglishDictionary::ensure_schema(english_db_path))
    {
        result.error = "cannot migrate English dictionary database";
        return result;
    }
    auto main_db = open_database(main_db_path, SQLITE_OPEN_READWRITE);
    if (!main_db)
    {
        result.error = "cannot open target dictionary database";
        return result;
    }
    auto attach_english = prepare(main_db.get(), "ATTACH DATABASE ?1 AS replay_english");
    if (!attach_english || !bind_text(attach_english.get(), 1, english_db_path) ||
        sqlite3_step(attach_english.get()) != SQLITE_DONE)
    {
        result.error = "cannot attach English dictionary database";
        return result;
    }
    attach_english.reset();
    // 种子词库要在主库连接上对着日志做集合运算，把日志再附加一份（只读，ATTACH 不能放进事务里）。
    // 还没有种子表的旧日志不附加，回放照旧。
    const bool has_seeds =
        table_exists(journal.get(), "seed_entries") && table_exists(journal.get(), "dictionary_sources");
    if (has_seeds)
    {
        auto attach_journal = prepare(main_db.get(), "ATTACH DATABASE ?1 AS replay_journal");
        if (!attach_journal || !bind_text(attach_journal.get(), 1, user_db_path) ||
            sqlite3_step(attach_journal.get()) != SQLITE_DONE)
        {
            result.error = "cannot attach user dictionary database";
            return result;
        }
    }
    // 自动调频碰到种子词时只改权重、不插入：词在不在由来源的启停决定，不能让调频记录把停用来源的词带回来。
    auto seed_known = has_seeds ? prepare(journal.get(), "SELECT 1 FROM seed_entries WHERE dictionary='pinyin' AND "
                                                         "key=?1 AND value=?2 LIMIT 1")
                                : Stmt{};
    // 回放以只读方式打开日志，不做 schema 迁移；没有 user_inserted 列的旧日志里也不会有手动加的词。
    const bool has_user_inserted = has_column(journal.get(), "user_dictionary_operations", "user_inserted");
    const std::string learned_kana =
        has_user_inserted ? std::string("(") + kLearnedKanaPinyinCondition + ")" : std::string("0");
    // 旧日志没有 weight_edited 列，设置页改过的权重在那时与自动调频分不开，按自动调频对待。
    const bool has_weight_edited = has_column(journal.get(), "user_dictionary_operations", "weight_edited");
    const std::string user_owned =
        std::string(has_user_inserted ? "user_inserted" : "0") + (has_weight_edited ? " OR weight_edited" : "");
    const bool residue_removable = has_user_inserted && has_weight_edited;
    std::vector<JournalRowKey> wubi_residue_rows;
    // 日志记的是调频写下的绝对权重，按的是当时那份出厂词库的量级。出厂词库没变时原样写回，
    // 调频提上去的词和为它让位的邻居都回到原处。词库换过（或日志还没记过回放到哪份词库）时，
    // 旧量级的权重会把新词库的词频压下去：新词库里「了 le」是 5200 万，日志里还是旧词库上
    // 调出来的 650 万。这时自动调频的行只在高过新出厂权重时写回，其余保留新权重，
    // 并把日志里的这一行改记成新权重，免得下次回放又写回旧值。用户手动加的词、在设置页
    // 亲手改的权重和删除照旧。
    // 词库里有哪几张五笔表。还没有 98、新世纪表的旧词库上，这两版的日志行没有能写的表：计入 skipped，
    // 行留在日志里，换上带这张表的词库后的那次回放再写，不能算失败让整批回滚、中止安装。
    std::vector<std::string> wubi_tables;
    for (const auto kind : {DictionaryKind::Wubi, DictionaryKind::Wubi98, DictionaryKind::WubiXsj})
    {
        if (table_exists(main_db.get(), wubi_table(kind)))
            wubi_tables.emplace_back(wubi_table(kind));
    }
    const auto dictionary_identity = shipped_dictionary_identity(main_db_path);
    const bool rebase =
        dictionary_identity.has_value() && replayed_dictionary_identity(journal.get()) != dictionary_identity;
    std::vector<RebasedOperation> rebased;
    const bool has_learning_count = has_column(journal.get(), "user_dictionary_operations", "learning_count");
    const bool has_last_learned_at = has_column(journal.get(), "user_dictionary_operations", "last_learned_at");
    const std::string learning_count = has_learning_count ? "learning_count" : "0";
    const std::string last_learned_at = has_last_learned_at ? "last_learned_at" : "0";
    auto rows = prepare(journal.get(), "SELECT dictionary,key,value,operation,weight,display," + learned_kana + ",(" +
                                           user_owned + ")," + learning_count + "," + last_learned_at +
                                           " FROM user_dictionary_operations ORDER BY updated_at,rowid");
    if (!rows)
    {
        result.error = "invalid user dictionary database";
        return result;
    }

    if (!execute_sql(main_db.get(), "BEGIN IMMEDIATE"))
    {
        result.error = "cannot start replay transaction";
        return result;
    }
    // 先把种子层对齐，再回放日志：调频行要改的种子词这时已经在主库里，换库后的调频结果不会丢。
    if (has_seeds)
    {
        std::string seed_error;
        if (!reconcile_seed_dictionaries(main_db.get(), "replay_journal", seed_error))
        {
            result.error = execute_sql(main_db.get(), "ROLLBACK")
                               ? "cannot materialize seed dictionaries; changes were rolled back: " + seed_error
                               : "cannot materialize seed dictionaries and rollback also failed: " + seed_error;
            return result;
        }
    }
    int row_result = SQLITE_ROW;
    while ((row_result = sqlite3_step(rows.get())) == SQLITE_ROW)
    {
        const std::string kind = reinterpret_cast<const char *>(sqlite3_column_text(rows.get(), 0));
        const std::string key = reinterpret_cast<const char *>(sqlite3_column_text(rows.get(), 1));
        const std::string value = reinterpret_cast<const char *>(sqlite3_column_text(rows.get(), 2));
        const std::string operation = reinterpret_cast<const char *>(sqlite3_column_text(rows.get(), 3));
        const std::int64_t weight = sqlite3_column_int64(rows.get(), 4);
        const std::string display = reinterpret_cast<const char *>(sqlite3_column_text(rows.get(), 5));
        const bool learned_kana_pinyin = sqlite3_column_int(rows.get(), 6) != 0;
        const bool user_owned_row = sqlite3_column_int(rows.get(), 7) != 0;
        const int learning_state = sqlite3_column_int(rows.get(), 8);
        const std::int64_t learned_at = sqlite3_column_int64(rows.get(), 9);
        // 换了词库时主库是新出厂的那份，这时查得到就是出厂词。临时行不写回（写回会把出厂权重压成
        // 临时权重），并从日志里删掉；放在过期判断之前，已过期的临时行也一样，否则到期清理会删掉出厂词。
        if (rebase && kind == "pinyin" && operation == "upsert" && learning_state == 1 &&
            shipped_weight(main_db.get(), kind, key, value))
        {
            rebased.push_back({kind, key, value, 0, true});
            ++result.applied;
            continue;
        }
        const bool expired_temporary =
            kind == "pinyin" && operation == "upsert" && learning_state == 1 && learned_at > 0 &&
            learned_at <= static_cast<std::int64_t>(std::time(nullptr)) - kTemporaryWordRetentionSeconds;
        if (expired_temporary || (kind == "pinyin" && operation == "upsert" && weight < 1) || learned_kana_pinyin)
        {
            ++result.skipped;
            continue;
        }
        if (is_wubi_residue_row(main_db.get(), wubi_tables, kind, operation, user_owned_row, key, value))
        {
            // 跳过不丢数据，日志行还在；删除要另有出厂读音为证，见 has_other_shipped_pinyin_reading。
            if (residue_removable && has_other_shipped_pinyin_reading(main_db.get(), key, value))
                wubi_residue_rows.push_back({kind, key, value});
            ++result.skipped;
            continue;
        }
        const auto dictionary_kind = dictionary_kind_from_name(kind);
        const char *wubi = dictionary_kind ? wubi_table(*dictionary_kind) : nullptr;
        if (wubi != nullptr && *dictionary_kind != DictionaryKind::Wubi &&
            std::find(wubi_tables.begin(), wubi_tables.end(), wubi) == wubi_tables.end())
        {
            ++result.skipped;
            continue;
        }
        if (rebase && operation == "upsert" && !user_owned_row && (kind == "pinyin" || wubi != nullptr))
        {
            const auto shipped = shipped_weight(main_db.get(), kind, key, value);
            if (shipped && *shipped >= weight)
            {
                if (*shipped != weight)
                    rebased.push_back({kind, key, value, *shipped});
                ++result.applied;
                continue;
            }
        }
        bool ok = false;
        if (kind == "pinyin")
        {
            bool insert_missing = true;
            if (seed_known && operation == "upsert" && !user_owned_row)
            {
                insert_missing = !(bind_text(seed_known.get(), 1, key) && bind_text(seed_known.get(), 2, value) &&
                                   sqlite3_step(seed_known.get()) == SQLITE_ROW);
                sqlite3_reset(seed_known.get());
            }
            ok = apply_pinyin(main_db.get(), key, value, operation, weight, insert_missing);
        }
        else if (wubi != nullptr)
            ok = apply_simple(main_db.get(), wubi, "key", "value", key, value, operation, weight);
        else if (kind == "japanese")
            ok = true; // Japanese candidates read the journal directly.
        else if (kind == "quick")
            ok = apply_simple(main_db.get(), "quick_parases", "key", "value", key, value, operation, weight);
        else if (kind == "english")
            ok = apply_english(main_db.get(), key, value, operation, weight, display);
        ok ? ++result.applied : ++result.failed;
    }
    rows.reset();
    seed_known.reset();
    if (row_result != SQLITE_DONE)
    {
        result.error = execute_sql(main_db.get(), "ROLLBACK")
                           ? "cannot read the complete user dictionary journal; changes were rolled back"
                           : "cannot read the complete user dictionary journal and rollback also failed";
        return result;
    }
    replay_user_latin_words(journal.get(), main_db.get(), result);
    if (result.failed == 0)
    {
        if (!execute_sql(main_db.get(), "COMMIT"))
        {
            result.error = execute_sql(main_db.get(), "ROLLBACK")
                               ? "cannot commit replay transaction; changes were rolled back"
                               : "cannot commit or roll back replay transaction";
        }
        else
        {
            journal.reset();
            if (rebase && save_rebased_journal(user_db_path, *dictionary_identity, rebased))
                result.rebased = static_cast<int>(rebased.size());
            if (const auto removed = remove_wubi_residue_rows(user_db_path, wubi_residue_rows))
                result.wubi_residue_removed = *removed;
            else
                result.wubi_residue_remove_failed = static_cast<int>(wubi_residue_rows.size());
        }
    }
    else
    {
        result.error = execute_sql(main_db.get(), "ROLLBACK")
                           ? "one or more operations failed; changes were rolled back"
                           : "one or more operations failed and rollback also failed";
    }
    return result;
}
} // namespace user_dictionary

namespace metasequoia
{
namespace
{
user_dictionary::DictionaryKind journal_kind(PersonalDictionaryKind kind)
{
    switch (kind)
    {
    case PersonalDictionaryKind::Pinyin:
        return user_dictionary::DictionaryKind::Pinyin;
    case PersonalDictionaryKind::Wubi:
        return user_dictionary::DictionaryKind::Wubi;
    case PersonalDictionaryKind::QuickPhrase:
        return user_dictionary::DictionaryKind::QuickPhrase;
    case PersonalDictionaryKind::English:
        return user_dictionary::DictionaryKind::English;
    case PersonalDictionaryKind::Wubi98:
        return user_dictionary::DictionaryKind::Wubi98;
    case PersonalDictionaryKind::WubiXsj:
        return user_dictionary::DictionaryKind::WubiXsj;
    }
    return user_dictionary::DictionaryKind::Pinyin;
}
bool apply_personal_edit(sqlite3 *db, const PersonalDictionaryEntry &entry, bool remove)
{
    using namespace user_dictionary;
    const std::string operation = remove ? "delete" : "upsert";
    bool applied = false;
    switch (entry.kind)
    {
    case PersonalDictionaryKind::Pinyin:
        applied = apply_pinyin(db, entry.key, entry.value, operation, entry.weight);
        break;
    case PersonalDictionaryKind::Wubi:
    case PersonalDictionaryKind::Wubi98:
    case PersonalDictionaryKind::WubiXsj:
        applied = apply_simple(db, wubi_table(journal_kind(entry.kind)), "key", "value", entry.key, entry.value,
                               operation, entry.weight);
        break;
    case PersonalDictionaryKind::QuickPhrase:
        applied = apply_simple(db, "quick_parases", "key", "value", entry.key, entry.value, operation, entry.weight);
        break;
    case PersonalDictionaryKind::English:
        applied = apply_english(db, entry.key, entry.value, operation, entry.weight, entry.value);
        break;
    }
    if (!applied)
        return false;
    auto journal = prepare(
        db, "INSERT INTO "
            "personal_journal.user_dictionary_operations(dictionary,key,value,operation,weight,display,user_inserted)"
            " VALUES(?1,?2,?3,?4,?5,?6,1) ON CONFLICT(dictionary,key,value) DO UPDATE SET operation=excluded.operation,"
            " weight=excluded.weight,display=excluded.display,user_inserted=1,learning_count=0,last_learned_at=0,"
            " updated_at=unixepoch()");
    return journal && bind_text(journal.get(), 1, kind_name(journal_kind(entry.kind))) &&
           bind_text(journal.get(), 2, entry.key) && bind_text(journal.get(), 3, entry.value) &&
           bind_text(journal.get(), 4, operation) &&
           sqlite3_bind_int64(journal.get(), 5, remove ? 0 : entry.weight) == SQLITE_OK &&
           bind_text(journal.get(), 6, entry.kind == PersonalDictionaryKind::English ? entry.value : "") &&
           sqlite3_step(journal.get()) == SQLITE_DONE;
}
} // namespace
PersonalDictionaryEditResult edit_personal_dictionary(const RuntimePaths &paths,
                                                      const std::optional<PersonalDictionaryEntry> &previous,
                                                      const std::optional<PersonalDictionaryEntry> &replacement,
                                                      const std::string &request_id)
{
    using namespace user_dictionary;
    if (request_id.size() > 128 || !std::all_of(request_id.begin(), request_id.end(), [](unsigned char ch) {
            return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' ||
                   ch == '_';
        }))
        return {false, "Invalid personal dictionary request ID"};
    if (!previous && !replacement)
        return {false, "An entry is required"};
    std::optional<PersonalDictionaryEntry> old_entry, new_entry;
    if (previous)
    {
        auto checked = validate_personal_dictionary_entry(*previous);
        if (!checked.entry)
            return {false, checked.error};
        old_entry = std::move(checked.entry);
    }
    if (replacement)
    {
        auto checked = validate_personal_dictionary_entry(*replacement);
        if (!checked.entry)
            return {false, checked.error};
        new_entry = std::move(checked.entry);
        // 只归一新写入的词：查询会把 xvan、lue 先改成 xuan、lve 再查库，照原样存的行永远查不到。
        // 被替换的旧词保留原键，旧版本存下的 lue、jve 行才删得掉。
        if (new_entry->kind == PersonalDictionaryKind::Pinyin)
        {
            std::string key;
            std::size_t start = 0;
            while (true)
            {
                const auto end = new_entry->key.find('\'', start);
                key += quanpin::canonical_umlaut_spelling(new_entry->key.substr(start, end - start));
                if (end == std::string::npos)
                    break;
                key += '\'';
                start = end + 1;
            }
            new_entry->key = std::move(key);
        }
    }
    try
    {
        paths.validate();
        const auto journal_path = path_to_utf8(paths.user(assets::user_journal));
        const auto english_path = path_to_utf8(paths.dictionary(assets::english_dictionary));
        if (!ensure_user_database(journal_path) || !EnglishDictionary::ensure_schema(english_path))
            return {false, "Cannot prepare personal dictionary storage"};
        auto db = open_database(path_to_utf8(paths.dictionary(assets::main_dictionary)), SQLITE_OPEN_READWRITE);
        if (!db)
            return {false, "Cannot open dictionary"};
        for (const auto &attachment :
             {std::make_pair("personal_journal", journal_path), std::make_pair("replay_english", english_path)})
        {
            auto attach = prepare(db.get(), std::string("ATTACH DATABASE ?1 AS ") + attachment.first);
            if (!attach || !bind_text(attach.get(), 1, attachment.second) || sqlite3_step(attach.get()) != SQLITE_DONE)
                return {false, "Cannot attach personal dictionary storage"};
        }
        if (!execute_sql(db.get(), "BEGIN IMMEDIATE"))
            return {false, "Cannot begin personal dictionary edit"};
        const auto fail = [&](const char *message) {
            execute_sql(db.get(), "ROLLBACK");
            return PersonalDictionaryEditResult{false, message};
        };
        std::string payload;
        const auto append_payload = [&](const std::optional<PersonalDictionaryEntry> &entry) {
            if (!entry)
            {
                payload += "none;";
                return;
            }
            payload += std::to_string(static_cast<int>(entry->kind)) + ";" + std::to_string(entry->weight) + ";";
            for (const auto &value : {entry->key, entry->value})
                payload += std::to_string(value.size()) + ":" + value;
        };
        if (!request_id.empty())
        {
            append_payload(old_entry);
            append_payload(new_entry);
            auto receipt = prepare(
                db.get(), "SELECT payload FROM personal_journal.personal_dictionary_receipts WHERE request_id=?1");
            if (!receipt || !bind_text(receipt.get(), 1, request_id))
                return fail("Cannot read edit receipt");
            const int step = sqlite3_step(receipt.get());
            if (step == SQLITE_ROW)
            {
                const auto *stored = sqlite3_column_text(receipt.get(), 0);
                const bool same = stored && payload == reinterpret_cast<const char *>(stored);
                receipt.reset();
                if (!same)
                    return fail("Request ID was already used for another edit");
                if (!execute_sql(db.get(), "COMMIT"))
                    return fail("Cannot finish edit retry");
                return {true, {}};
            }
            if (step != SQLITE_DONE)
                return fail("Cannot finish reading edit receipt");
        }
        if (old_entry)
        {
            auto match = prepare(db.get(), "SELECT 1 FROM personal_journal.user_dictionary_operations"
                                           " WHERE dictionary=?1 AND key=?2 AND value=?3 AND weight=?4 AND "
                                           "operation='upsert' AND user_inserted=1");
            if (!match || !bind_text(match.get(), 1, kind_name(journal_kind(old_entry->kind))) ||
                !bind_text(match.get(), 2, old_entry->key) || !bind_text(match.get(), 3, old_entry->value) ||
                sqlite3_bind_int64(match.get(), 4, old_entry->weight) != SQLITE_OK ||
                sqlite3_step(match.get()) != SQLITE_ROW)
                return fail("The entry changed; reload it before editing");
            match.reset();
            if (!apply_personal_edit(db.get(), *old_entry, true))
                return fail("Cannot remove previous personal entry");
        }
        if (new_entry && !apply_personal_edit(db.get(), *new_entry, false))
            return fail("Cannot save personal entry");
        if (!request_id.empty())
        {
            auto receipt =
                prepare(db.get(),
                        "INSERT INTO personal_journal.personal_dictionary_receipts(request_id,payload) VALUES(?1,?2)");
            if (!receipt || !bind_text(receipt.get(), 1, request_id) || !bind_text(receipt.get(), 2, payload) ||
                sqlite3_step(receipt.get()) != SQLITE_DONE)
                return fail("Cannot save edit receipt");
        }
        if (!execute_sql(db.get(), "COMMIT"))
            return fail("Cannot commit personal dictionary edit");
        return {true, {}};
    }
    catch (const std::exception &)
    {
        return {false, "Cannot access personal dictionary storage"};
    }
}
PersonalDictionaryPage personal_dictionary_entries(const RuntimePaths &paths, std::size_t offset, std::size_t limit)
{
    using namespace user_dictionary;
    PersonalDictionaryPage result;
    if (limit == 0 || limit > 1000 || offset > 1000000)
    {
        result.error = "Invalid personal dictionary page";
        return result;
    }
    try
    {
        paths.validate();
        const auto journal_path = paths.user(assets::user_journal);
        if (!std::filesystem::exists(journal_path))
            return result;
        auto db = open_database(path_to_utf8(journal_path), SQLITE_OPEN_READONLY);
        auto rows =
            db ? prepare(
                     db.get(),
                     "SELECT dictionary,key,value,weight FROM user_dictionary_operations"
                     " WHERE user_inserted=1 AND operation='upsert' ORDER BY dictionary,key,value LIMIT ?1 OFFSET ?2")
               : Stmt{};
        if (!rows || sqlite3_bind_int64(rows.get(), 1, static_cast<sqlite3_int64>(limit + 1)) != SQLITE_OK ||
            sqlite3_bind_int64(rows.get(), 2, static_cast<sqlite3_int64>(offset)) != SQLITE_OK)
        {
            result.error = "Cannot read personal dictionary";
            return result;
        }
        int step;
        while ((step = sqlite3_step(rows.get())) == SQLITE_ROW)
        {
            if (result.entries.size() == limit)
            {
                result.has_more = true;
                break;
            }
            auto text = [&](int index) {
                const auto *value = sqlite3_column_text(rows.get(), index);
                return value
                           ? std::string(reinterpret_cast<const char *>(value), sqlite3_column_bytes(rows.get(), index))
                           : std::string{};
            };
            const auto kind = text(0);
            PersonalDictionaryKind entry_kind;
            if (kind == "pinyin")
                entry_kind = PersonalDictionaryKind::Pinyin;
            else if (kind == "wubi")
                entry_kind = PersonalDictionaryKind::Wubi;
            else if (kind == "quick")
                entry_kind = PersonalDictionaryKind::QuickPhrase;
            else if (kind == "english")
                entry_kind = PersonalDictionaryKind::English;
            else if (kind == "wubi98")
                entry_kind = PersonalDictionaryKind::Wubi98;
            else if (kind == "wubixsj")
                entry_kind = PersonalDictionaryKind::WubiXsj;
            else
                continue;
            result.entries.push_back({entry_kind, text(1), text(2), sqlite3_column_int64(rows.get(), 3)});
        }
        if (step != SQLITE_DONE && !result.has_more)
        {
            result.entries.clear();
            result.error = "Cannot finish reading personal dictionary";
        }
    }
    catch (const std::exception &)
    {
        result.entries.clear();
        result.error = "Cannot access personal dictionary storage";
    }
    return result;
}
} // namespace metasequoia
