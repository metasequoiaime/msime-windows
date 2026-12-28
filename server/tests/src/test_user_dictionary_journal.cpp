#include "tests/includes/fake_traditional_spelling_index.h"
#include "tests/includes/scoped_default_journal_directory.h"
#include "tests/includes/test_framework.h"
#include "tests/includes/test_utf8_path.h"
#include "engine/contracts/windows_ipc.h"
#include "engine/local_modes/date_time_query.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include "ipc/retry_dictionary_write.h"
#include "ipc/traditional_variant_expansion_policy.h"

#include <metasequoia/dictionary_state.h>
#include <sqlite3.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>
#include <windows.h>

namespace
{
class TestDatabase
{
  public:
    explicit TestDatabase(const std::filesystem::path &path)
    {
        REQUIRE_EQ(sqlite3_open(test::Utf8(path).c_str(), &db_), SQLITE_OK);
    }
    ~TestDatabase()
    {
        if (db_ != nullptr)
            sqlite3_close(db_);
    }
    void exec(const char *sql)
    {
        REQUIRE_EQ(sqlite3_exec(db_, sql, nullptr, nullptr, nullptr), SQLITE_OK);
    }
    int scalar_int(const char *sql)
    {
        return static_cast<int>(scalar_int64(sql));
    }

    std::int64_t scalar_int64(const char *sql)
    {
        sqlite3_stmt *stmt = nullptr;
        REQUIRE_EQ(sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr), SQLITE_OK);
        REQUIRE_EQ(sqlite3_step(stmt), SQLITE_ROW);
        const std::int64_t value = sqlite3_column_int64(stmt, 0);
        sqlite3_finalize(stmt);
        return value;
    }

    std::string scalar_text(const char *sql)
    {
        sqlite3_stmt *stmt = nullptr;
        REQUIRE_EQ(sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr), SQLITE_OK);
        REQUIRE_EQ(sqlite3_step(stmt), SQLITE_ROW);
        const auto *text = sqlite3_column_text(stmt, 0);
        std::string value = text != nullptr ? reinterpret_cast<const char *>(text) : std::string();
        sqlite3_finalize(stmt);
        return value;
    }

  private:
    sqlite3 *db_ = nullptr;
};

// TempRoot 下的一个临时目录：构造时清空重建，析构时删掉，断言失败抛异常时也删。
class ScopedTempDirectory
{
  public:
    explicit ScopedTempDirectory(const std::string &name)
        : path_(test::TempRoot() / (name + std::to_string(GetCurrentProcessId())))
    {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    ~ScopedTempDirectory()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    ScopedTempDirectory(const ScopedTempDirectory &) = delete;
    ScopedTempDirectory &operator=(const ScopedTempDirectory &) = delete;
    const std::filesystem::path &path() const
    {
        return path_;
    }

  private:
    std::filesystem::path path_;
};

// 忙等按 kJournalBusyTimeoutMs 睡，但量出来的墙钟还要加上每次 Sleep 的时钟粒度和调度延迟：回滚日志模式下
// 见过名义值三倍多，共享的 CI 机器上名义 200 ms 也会越过 300 ms。所以量出的耗时只做两件事：下界证明锁是
// 真的、写确实等过了；上界挡住有人把超时改大。它不替客户端回复窗口把关，那是 kJournalBusyTimeoutMs 的
// static_assert 的事。
constexpr ULONGLONG kBusyWaitAtLeastMs = user_dictionary::kJournalBusyTimeoutMs * 3 / 4;
constexpr ULONGLONG kBusyWaitBelowMs = user_dictionary::kJournalBusyTimeoutMs * 10;

template <typename Work> ULONGLONG ShortestWaitMs(ULONGLONG good_enough, Work work)
{
    ULONGLONG shortest = ~0ULL;
    for (int attempt = 0; attempt < 5 && shortest >= good_enough; ++attempt)
    {
        const ULONGLONG started = GetTickCount64();
        work();
        shortest = (std::min)(shortest, GetTickCount64() - started);
    }
    return shortest;
}
} // namespace

TEST_CASE(DictionaryLockWaitEndsBeforeTheClientGivesUp)
{
    // The wait exists to absorb a lock held for one commit. Anything longer than the client's own reply window cannot
    // end in a reply the client is still listening for, so the reader is better off failing the page than holding a
    // key until the client resets the composition. engine/contracts/windows_ipc.h owns the numbers; keep this the
    // shorter of the two.
    static_assert(user_dictionary::kJournalBusyTimeoutMs < FANY_IME_COMMIT_REPLY_SESSION_WAIT_MS,
                  "must fit inside FANY_IME_COMMIT_REPLY_SESSION_WAIT_MS");

    const auto directory = test::TempRoot() / ("msime-lock-wait-" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    // A path other than default_user_db_path(): acquire_database only caches the default journal's connection, so this
    // one is opened per call and closed when the operation returns, which is what lets the directory be deleted below.
    REQUIRE(user_dictionary::ensure_user_database(test::Utf8(user_path)));

    {
        // Hold the journal's write lock from a separate connection, the way a learning commit would.
        TestDatabase holder(user_path);
        holder.exec("BEGIN IMMEDIATE");

        const ULONGLONG waited = ShortestWaitMs(kBusyWaitBelowMs, [&] {
            REQUIRE(!user_dictionary::set_fixed_position(test::Utf8(user_path), "ni", "ni", "乙", 1));
        });

        // The write must lose, and must actually have waited on the lock, rather than barge through. A write that
        // somehow succeeded would also mean the lock was not real, so neither bound may pass. Fitting inside the
        // client's reply window is the static_assert's job above, not the wall clock's: see kBusyWaitBelowMs.
        REQUIRE(waited >= kBusyWaitAtLeastMs);
        REQUIRE(waited < kBusyWaitBelowMs);
        holder.exec("ROLLBACK");
    }

    std::filesystem::remove_all(directory, ec);
}

// The dictionary writer thread commits learned weights while the key thread
// builds candidates from the same files. In rollback-journal mode a commit's
// exclusive lock made those reads wait out the whole commit -- up to a second
// per key on a busy disk, long enough to time out a following commit key and
// drop the composition. In WAL mode the reads see the last committed snapshot.
TEST_CASE(DictionaryReadsDoNotWaitForALearningWrite)
{
    const auto directory = test::TempRoot() / ("msime-wal-reads-" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    {
        TestDatabase db(main_path);
        db.exec("CREATE TABLE tbl_1_n(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_1_n VALUES('ni','n','甲',100);"
                "INSERT INTO tbl_1_n VALUES('ni','n','乙',90);");
    }
    REQUIRE(user_dictionary::enable_write_ahead_log(test::Utf8(main_path)));
    REQUIRE(user_dictionary::set_fixed_position(test::Utf8(user_path), "ni", "ni", "乙", 1));

    {
        TestDatabase journal_writer(user_path);
        TestDatabase main_writer(main_path);
        REQUIRE_EQ(journal_writer.scalar_int("SELECT COUNT(*) FROM pragma_journal_mode WHERE journal_mode='wal'"), 1);
        journal_writer.exec("BEGIN EXCLUSIVE");
        journal_writer.exec("DELETE FROM fixed_candidate_positions");
        main_writer.exec("BEGIN EXCLUSIVE");
        main_writer.exec("UPDATE tbl_1_n SET weight=1");

        const ULONGLONG waited = ShortestWaitMs(1000, [&] {
            std::vector<WordItem> candidates = {{"ni", "甲", 100}, {"ni", "乙", 90}};
            user_dictionary::apply_fixed_positions(test::Utf8(user_path), "ni", candidates, false);
            REQUIRE(std::any_of(candidates.begin(), candidates.end(),
                                [](const WordItem &item) { return item.word == "乙" && item.fixed_position == 1; }));
            TestDatabase reader(main_path);
            REQUIRE_EQ(reader.scalar_int("SELECT weight FROM tbl_1_n WHERE value='甲'"), 100);
        });
        REQUIRE(waited < 1000);

        journal_writer.exec("ROLLBACK");
        main_writer.exec("ROLLBACK");
    }
    std::filesystem::remove_all(directory, ec);
}

TEST_CASE(UserDictionaryReplayIsIdempotentAcrossAllSettingsDictionaries)
{
    const auto directory = test::TempRoot() / ("msime-user-dictionary-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    const auto english_path = directory / "english.db";

    {
        TestDatabase main_db(main_path);
        main_db.exec("CREATE TABLE tbl_2_n(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                     "CREATE TABLE tbl_others_s(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                     "CREATE TABLE wubi86(key TEXT,value TEXT,weight INTEGER);"
                     "CREATE TABLE quick_parases(key TEXT,value TEXT,weight INTEGER);"
                     "INSERT INTO tbl_2_n VALUES('ni''hao','nh','旧词',1);"
                     "INSERT INTO wubi86 VALUES('abcd','旧五笔',1);");
        TestDatabase english_db(english_path);
        english_db.exec("CREATE TABLE english_words(word TEXT PRIMARY KEY,display TEXT);"
                        "INSERT INTO english_words VALUES('obsolete','obsolete');");
    }

    REQUIRE(user_dictionary::record_upsert(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin, "ni'hao",
                                           "你好", 12000));
    REQUIRE(user_dictionary::record_delete(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin, "ni'hao",
                                           "旧词"));
    REQUIRE(user_dictionary::record_upsert(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin,
                                           "shui'shan'shu'ru'fa'hai'ke'yi", "水杉输入法还可以", 5000));
    REQUIRE(user_dictionary::record_upsert(test::Utf8(user_path), user_dictionary::DictionaryKind::Wubi, "wxyz",
                                           "新五笔", 88));
    REQUIRE(
        user_dictionary::record_delete(test::Utf8(user_path), user_dictionary::DictionaryKind::Wubi, "abcd", "旧五笔"));
    REQUIRE(user_dictionary::record_upsert(test::Utf8(user_path), user_dictionary::DictionaryKind::QuickPhrase, "mail",
                                           "example@example.com", 20));
    REQUIRE(user_dictionary::record_upsert(test::Utf8(user_path), user_dictionary::DictionaryKind::English, "codex",
                                           "codex", 0, "Codex"));
    REQUIRE(user_dictionary::record_delete(test::Utf8(user_path), user_dictionary::DictionaryKind::English, "obsolete",
                                           "obsolete"));

    for (int pass = 0; pass < 2; ++pass)
    {
        const auto replay =
            user_dictionary::replay(test::Utf8(user_path), test::Utf8(main_path), test::Utf8(english_path));
        REQUIRE(replay.error.empty());
        REQUIRE_EQ(replay.failed, 0);
        REQUIRE_EQ(replay.applied, 8);
    }

    {
        TestDatabase main_db(main_path);
        REQUIRE_EQ(main_db.scalar_int("SELECT COUNT(*) FROM tbl_2_n WHERE key='ni''hao' AND value='你好' AND "
                                      "jp='nh' AND weight=12000"),
                   1);
        REQUIRE_EQ(main_db.scalar_int("SELECT COUNT(*) FROM tbl_2_n WHERE value='旧词'"), 0);
        REQUIRE_EQ(
            main_db.scalar_int("SELECT COUNT(*) FROM tbl_others_s WHERE key='shui''shan''shu''ru''fa''hai''ke''yi' "
                               "AND value='水杉输入法还可以' AND jp='sssrfhky' AND weight=5000"),
            1);
        REQUIRE_EQ(main_db.scalar_int("SELECT COUNT(*) FROM wubi86 WHERE key='wxyz' AND value='新五笔' AND weight=88"),
                   1);
        REQUIRE_EQ(main_db.scalar_int("SELECT COUNT(*) FROM wubi86 WHERE value='旧五笔'"), 0);
        REQUIRE_EQ(main_db.scalar_int("SELECT COUNT(*) FROM quick_parases WHERE key='mail' AND weight=20"), 1);
        TestDatabase english_db(english_path);
        REQUIRE_EQ(english_db.scalar_int("SELECT COUNT(*) FROM english_words WHERE word='codex' AND display='Codex'"),
                   1);
        REQUIRE_EQ(english_db.scalar_int("SELECT COUNT(*) FROM english_words WHERE word='obsolete'"), 0);
    }

    std::filesystem::remove_all(directory);
}

// 98、新世纪五笔的日志行写进各自的表；词库还没有那一版的表（旧词库）时那一行计入 skipped、
// 留在日志里，不能算失败让整批回滚、中止安装。换上带这张表的词库后再回放就写进去。
TEST_CASE(UserDictionaryReplayWritesEachWubiProfileAndSkipsMissingTables)
{
    const auto directory = test::TempRoot() / ("msime-replay-wubi-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    const auto english_path = directory / "english.db";
    {
        TestDatabase main_db(main_path);
        main_db.exec("CREATE TABLE wubi86(key TEXT,value TEXT,weight INTEGER);");
        TestDatabase english_db(english_path);
        english_db.exec("CREATE TABLE english_words(word TEXT PRIMARY KEY,display TEXT);");
    }
    REQUIRE(user_dictionary::record_user_insert(test::Utf8(user_path), user_dictionary::DictionaryKind::Wubi, "wqaa",
                                                "八六", 10));
    REQUIRE(user_dictionary::record_user_insert(test::Utf8(user_path), user_dictionary::DictionaryKind::Wubi98, "wqbb",
                                                "九八", 20));
    REQUIRE(user_dictionary::record_user_insert(test::Utf8(user_path), user_dictionary::DictionaryKind::WubiXsj, "wqcc",
                                                "新世纪", 30));

    auto replay = user_dictionary::replay(test::Utf8(user_path), test::Utf8(main_path), test::Utf8(english_path));
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.failed, 0);
    REQUIRE_EQ(replay.applied, 1);
    REQUIRE_EQ(replay.skipped, 2);

    {
        TestDatabase main_db(main_path);
        main_db.exec("CREATE TABLE wubi98(key TEXT,value TEXT,weight INTEGER);"
                     "CREATE TABLE wubixsj(key TEXT,value TEXT,weight INTEGER);");
    }
    replay = user_dictionary::replay(test::Utf8(user_path), test::Utf8(main_path), test::Utf8(english_path));
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.failed, 0);
    REQUIRE_EQ(replay.applied, 3);
    REQUIRE_EQ(replay.skipped, 0);
    {
        TestDatabase main_db(main_path);
        REQUIRE_EQ(main_db.scalar_int("SELECT COUNT(*) FROM wubi86 WHERE key='wqaa' AND value='八六'"), 1);
        REQUIRE_EQ(main_db.scalar_int("SELECT COUNT(*) FROM wubi98 WHERE key='wqbb' AND value='九八' AND weight=20"),
                   1);
        REQUIRE_EQ(main_db.scalar_int("SELECT COUNT(*) FROM wubixsj WHERE key='wqcc' AND value='新世纪' AND weight=30"),
                   1);
        // 每一版只写自己的表。
        REQUIRE_EQ(main_db.scalar_int("SELECT COUNT(*) FROM wubi86 WHERE value IN ('九八','新世纪')"), 0);
        REQUIRE_EQ(main_db.scalar_int("SELECT COUNT(*) FROM wubi98 WHERE value IN ('八六','新世纪')"), 0);
    }
    std::filesystem::remove_all(directory);
}

// The journal stores the absolute weights a learning write produced against the shipped
// dictionary of that time. After an upgrade that rescaled the dictionary (msime-dictionary
// aligned its pinyin weights with rime-wanxiang: 了/le went from 3.5 million to 52 million),
// replaying 了 at its old learned 6.5 million put 来 and 里 ahead of it on "l". A changed
// dictionary now keeps the new shipped weight for learned rows that sit below it.
TEST_CASE(UserDictionaryReplayKeepsNewShippedWeightsWhenTheDictionaryChanged)
{
    const auto directory = test::TempRoot() / ("msime-replay-rebase-" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    const auto english_path = directory / "english.db";
    const auto manifest_path = directory / "dictionary-manifest.json";

    const auto install_dictionary = [&](const char *sha256) {
        std::filesystem::remove(main_path, ec);
        {
            TestDatabase main_db(main_path);
            main_db.exec("CREATE TABLE tbl_1_l(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                         "CREATE TABLE tbl_2_z(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                         "CREATE TABLE wubi86(key TEXT,value TEXT,weight INTEGER);"
                         "INSERT INTO tbl_1_l VALUES('le','l','了',52009647);"
                         "INSERT INTO tbl_1_l VALUES('le','l','乐',6501204);"
                         "INSERT INTO tbl_1_l VALUES('lai','l','来',9077734);"
                         "INSERT INTO tbl_2_z VALUES('zhi''dao','zd','知道',1807266);"
                         "INSERT INTO tbl_2_z VALUES('zhi''dao','zd','直到',364449);"
                         "INSERT INTO wubi86 VALUES('bnhn','了',900);");
        }
        if (sha256 == nullptr)
        {
            std::filesystem::remove(manifest_path, ec);
            return;
        }
        std::ofstream manifest(manifest_path, std::ios::binary | std::ios::trunc);
        manifest << "{\"files\":{\"msime.db\":{\"sha256\":\"" << sha256 << "\"}}}";
    };
    {
        TestDatabase english_db(english_path);
        english_db.exec("CREATE TABLE english_words(word TEXT PRIMARY KEY,display TEXT);");
    }

    // Learned on the previous dictionary: 了 and 乐 by the old staircase, 直到 promoted past 知道,
    // 了 in wubi. 来 was added by hand and 知道 lowered by hand in settings; both are replayed as
    // written whatever the dictionary says.
    REQUIRE(user_dictionary::record_upsert(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin, "le", "了",
                                           6501704));
    REQUIRE(user_dictionary::record_upsert(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin, "le", "乐",
                                           6501204));
    REQUIRE(user_dictionary::record_upsert(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin, "zhi'dao",
                                           "直到", 5052903));
    REQUIRE(user_dictionary::record_upsert(test::Utf8(user_path), user_dictionary::DictionaryKind::Wubi, "bnhn", "了",
                                           100));
    REQUIRE(user_dictionary::record_user_insert(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin, "lai",
                                                "来", 10000));
    REQUIRE(user_dictionary::record_weight_edit(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin,
                                                "zhi'dao", "知道", 1));

    // No manifest: the shipped dictionary cannot be identified, so every weight is replayed as written.
    install_dictionary(nullptr);
    auto replay = user_dictionary::replay(test::Utf8(user_path), test::Utf8(main_path), test::Utf8(english_path));
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.rebased, 0);
    {
        TestDatabase main_db(main_path);
        REQUIRE_EQ(main_db.scalar_int64("SELECT weight FROM tbl_1_l WHERE value='了'"), 6501704);
    }

    // A dictionary the journal has not been replayed onto yet.
    install_dictionary("a");
    replay = user_dictionary::replay(test::Utf8(user_path), test::Utf8(main_path), test::Utf8(english_path));
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.failed, 0);
    REQUIRE_EQ(replay.applied, 6);
    REQUIRE_EQ(replay.rebased, 2);
    {
        TestDatabase main_db(main_path);
        REQUIRE_EQ(main_db.scalar_int64("SELECT weight FROM tbl_1_l WHERE value='了'"), 52009647);
        REQUIRE_EQ(main_db.scalar_int64("SELECT weight FROM tbl_1_l WHERE value='乐'"), 6501204);
        REQUIRE_EQ(main_db.scalar_int64("SELECT weight FROM tbl_2_z WHERE value='直到'"), 5052903);
        REQUIRE_EQ(main_db.scalar_int64("SELECT weight FROM tbl_2_z WHERE value='知道'"), 1);
        REQUIRE_EQ(main_db.scalar_int64("SELECT weight FROM wubi86 WHERE value='了'"), 900);
        REQUIRE_EQ(main_db.scalar_int64("SELECT weight FROM tbl_1_l WHERE value='来'"), 10000);
        TestDatabase journal(user_path);
        REQUIRE_EQ(journal.scalar_int64("SELECT weight FROM user_dictionary_operations WHERE value='了' AND "
                                        "dictionary='pinyin'"),
                   52009647);
        REQUIRE_EQ(journal.scalar_int64("SELECT weight FROM user_dictionary_operations WHERE value='了' AND "
                                        "dictionary='wubi'"),
                   900);
        REQUIRE_EQ(journal.scalar_int64("SELECT weight FROM user_dictionary_operations WHERE value='直到'"), 5052903);
        REQUIRE_EQ(journal.scalar_int("SELECT COUNT(*) FROM dictionary_state WHERE "
                                      "name='replayed_dictionary_sha256' AND value='a'"),
                   1);
    }

    // Learning on that dictionary, then reinstalling the same dictionary: weights below the
    // shipped ones are the staircase room made for a promotion and must replay exactly.
    REQUIRE(user_dictionary::record_upsert(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin, "le", "乐",
                                           5000000));
    install_dictionary("a");
    replay = user_dictionary::replay(test::Utf8(user_path), test::Utf8(main_path), test::Utf8(english_path));
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.rebased, 0);
    {
        TestDatabase main_db(main_path);
        REQUIRE_EQ(main_db.scalar_int64("SELECT weight FROM tbl_1_l WHERE value='了'"), 52009647);
        REQUIRE_EQ(main_db.scalar_int64("SELECT weight FROM tbl_1_l WHERE value='乐'"), 5000000);
        REQUIRE_EQ(main_db.scalar_int64("SELECT weight FROM tbl_2_z WHERE value='直到'"), 5052903);
    }

    // A learning write over a hand-set weight makes the row learned again.
    REQUIRE(user_dictionary::record_upsert(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin, "zhi'dao",
                                           "知道", 2));
    {
        TestDatabase journal(user_path);
        REQUIRE_EQ(journal.scalar_int("SELECT weight_edited FROM user_dictionary_operations WHERE value='知道'"), 0);
    }

    std::filesystem::remove_all(directory, ec);
}

TEST_CASE(UserDictionaryTracksOnlyExplicitUserInsertionsForExport)
{
    const auto directory = test::TempRoot() / ("msime-user-insert-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";

    {
        TestDatabase legacy_db(user_path);
        legacy_db.exec("CREATE TABLE user_dictionary_operations("
                       "dictionary TEXT NOT NULL,key TEXT NOT NULL,value TEXT NOT NULL,"
                       "operation TEXT NOT NULL,weight INTEGER NOT NULL DEFAULT 0,"
                       "display TEXT NOT NULL DEFAULT '',updated_at INTEGER NOT NULL DEFAULT(unixepoch()),"
                       "PRIMARY KEY(dictionary,key,value));"
                       "INSERT INTO user_dictionary_operations VALUES("
                       "'pinyin','yi','一','upsert',999999,'',unixepoch());");
    }

    REQUIRE(user_dictionary::ensure_user_database(test::Utf8(user_path)));
    REQUIRE(
        !user_dictionary::is_user_inserted(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin, "yi", "一"));

    REQUIRE(user_dictionary::record_upsert(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin, "xi'tong",
                                           "系统", 100));
    REQUIRE(!user_dictionary::is_user_inserted(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin,
                                               "xi'tong", "系统"));

    REQUIRE(user_dictionary::record_user_insert(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin,
                                                "yong'hu", "用户", 10000));
    REQUIRE(user_dictionary::is_user_inserted(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin, "yong'hu",
                                              "用户"));

    REQUIRE(user_dictionary::record_upsert(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin, "yong'hu",
                                           "用户", 20000));
    REQUIRE(user_dictionary::is_user_inserted(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin, "yong'hu",
                                              "用户"));

    std::filesystem::remove_all(directory);
}

TEST_CASE(TemporaryPinyinWordsAreConfirmedOnSecondUseAndExpireAfterThirtyDays)
{
    ScopedTempDirectory directory("msime-temporary-pinyin-");
    const auto user_path = directory.path() / "msime_user.db";
    const auto main_path = directory.path() / "msime.db";
    const std::string user = test::Utf8(user_path);
    const std::string main = test::Utf8(main_path);
    constexpr std::int64_t now = 2000000000;
    {
        TestDatabase db(main_path);
        db.exec("CREATE TABLE tbl_3_b(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_3_b VALUES('bao''min''li','bml','宝民里',1000);"
                "INSERT INTO tbl_3_b VALUES('bao''min''lu','bml','宝民路',1000);");
    }
    REQUIRE(user_dictionary::record_automatic_pinyin_insert(user, "bao'min'li", "宝民里", now));
    {
        TestDatabase journal(user_path);
        REQUIRE_EQ(journal.scalar_int("SELECT learning_count FROM user_dictionary_operations WHERE value='宝民里'"), 1);
        REQUIRE_EQ(journal.scalar_int64("SELECT last_learned_at FROM user_dictionary_operations WHERE value='宝民里'"),
                   now);
    }
    REQUIRE(user_dictionary::confirm_temporary_pinyin_word(main, user, "bao'min'li", "宝民里"));
    REQUIRE(!user_dictionary::confirm_temporary_pinyin_word(main, user, "bao'min'li", "宝民里"));
    {
        TestDatabase db(main_path);
        TestDatabase journal(user_path);
        REQUIRE_EQ(db.scalar_int("SELECT weight FROM tbl_3_b WHERE value='宝民里'"), 10000);
        REQUIRE_EQ(journal.scalar_int("SELECT learning_count FROM user_dictionary_operations WHERE value='宝民里'"), 0);
        REQUIRE_EQ(journal.scalar_int("SELECT weight FROM user_dictionary_operations WHERE value='宝民里'"), 10000);
    }

    REQUIRE(user_dictionary::record_automatic_pinyin_insert(user, "bao'min'lu", "宝民路", now));
    REQUIRE_EQ(user_dictionary::expire_temporary_pinyin_words(main, user, now + 30 * 24 * 60 * 60 - 1), 0);
    REQUIRE_EQ(user_dictionary::expire_temporary_pinyin_words(main, user, now + 30 * 24 * 60 * 60), 1);
    {
        TestDatabase db(main_path);
        TestDatabase journal(user_path);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_3_b WHERE value='宝民路'"), 0);
        REQUIRE_EQ(journal.scalar_int("SELECT COUNT(*) FROM user_dictionary_operations WHERE value='宝民路'"), 0);
    }

    // 手动新增即使带有旧时间也永久保留；老日志新增的两列默认 0，同样不会进入清理。
    REQUIRE(user_dictionary::record_user_insert(user, user_dictionary::DictionaryKind::Pinyin, "bao'min'lu", "宝民路",
                                                10000));
    REQUIRE_EQ(user_dictionary::expire_temporary_pinyin_words(main, user, now + 365 * 24 * 60 * 60), 0);

    // 即使尚未走到启动清理，安装升级的回放也不能把已过期的 upsert 重新写入新主库。
    REQUIRE(user_dictionary::record_automatic_pinyin_insert(user, "bao'min'xin", "宝民心", 1));
    const auto replay_main_path = directory.path() / "replay.db";
    {
        TestDatabase replay_db(replay_main_path);
        replay_db.exec("CREATE TABLE tbl_3_b(key TEXT,jp TEXT,value TEXT,weight INTEGER);");
    }
    const auto replay =
        user_dictionary::replay(user, test::Utf8(replay_main_path), test::Utf8(directory.path() / "replay-english.db"));
    REQUIRE_EQ(replay.failed, 0);
    TestDatabase replay_db(replay_main_path);
    REQUIRE_EQ(replay_db.scalar_int("SELECT COUNT(*) FROM tbl_3_b WHERE value='宝民心'"), 0);
}

TEST_CASE(TemporaryPinyinWordsNeverDowngradeFormalRowsOrLowerRaisedWeights)
{
    ScopedTempDirectory directory("msime-temporary-pinyin-formal-");
    const auto user_path = directory.path() / "msime_user.db";
    const auto main_path = directory.path() / "msime.db";
    const std::string user = test::Utf8(user_path);
    const std::string main = test::Utf8(main_path);
    constexpr std::int64_t now = 2000000000;
    {
        TestDatabase db(main_path);
        db.exec("CREATE TABLE tbl_3_b(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_3_b VALUES('bao''min''li','bml','宝民里',1000);"
                "INSERT INTO tbl_3_b VALUES('bao''min''lu','bml','宝民路',1000);");
    }

    // 日志里已是正式词条（主库重建后少了这一行）：自动造词不降级，并告诉调用方主库该用的正式权重。
    REQUIRE(user_dictionary::record_user_insert(user, user_dictionary::DictionaryKind::Pinyin, "bao'min'jie", "宝民街",
                                                23456));
    std::int64_t main_weight = 0;
    REQUIRE(user_dictionary::record_automatic_pinyin_insert(user, "bao'min'jie", "宝民街", now, &main_weight));
    REQUIRE_EQ(main_weight, static_cast<std::int64_t>(23456));
    {
        TestDatabase journal(user_path);
        REQUIRE_EQ(journal.scalar_int("SELECT learning_count FROM user_dictionary_operations WHERE value='宝民街'"), 0);
        REQUIRE_EQ(journal.scalar_int("SELECT weight FROM user_dictionary_operations WHERE value='宝民街'"), 23456);
    }
    REQUIRE(user_dictionary::record_automatic_pinyin_insert(user, "bao'min'li", "宝民里", now, &main_weight));
    REQUIRE_EQ(main_weight, user_dictionary::kTemporaryPinyinWordWeight);

    // 临时期间被抬过正式权重的词，转正不往下压，日志与主库一致。
    {
        TestDatabase db(main_path);
        db.exec("UPDATE tbl_3_b SET weight=15000 WHERE value='宝民里'");
    }
    REQUIRE(user_dictionary::confirm_temporary_pinyin_word(main, user, "bao'min'li", "宝民里"));
    {
        TestDatabase db(main_path);
        TestDatabase journal(user_path);
        REQUIRE_EQ(db.scalar_int("SELECT weight FROM tbl_3_b WHERE value='宝民里'"), 15000);
        REQUIRE_EQ(journal.scalar_int("SELECT weight FROM user_dictionary_operations WHERE value='宝民里'"), 15000);
        REQUIRE_EQ(journal.scalar_int("SELECT learning_count FROM user_dictionary_operations WHERE value='宝民里'"), 0);
    }

    // 造词模式里亲手造出的词即使已过保留期也直接转正；不是临时词时什么也不做。
    REQUIRE(user_dictionary::record_automatic_pinyin_insert(user, "bao'min'lu", "宝民路", 1));
    REQUIRE(user_dictionary::promote_temporary_pinyin_word(main, user, "bao'min'lu", "宝民路"));
    REQUIRE(!user_dictionary::promote_temporary_pinyin_word(main, user, "bao'min'lu", "宝民路"));
    {
        TestDatabase db(main_path);
        TestDatabase journal(user_path);
        REQUIRE_EQ(db.scalar_int("SELECT weight FROM tbl_3_b WHERE value='宝民路'"), 10000);
        REQUIRE_EQ(journal.scalar_int("SELECT learning_count FROM user_dictionary_operations WHERE value='宝民路'"), 0);
    }

    // 日志被占住时亲手造词算失败：新词不进主库，临时词不当作已转正。原样重试后，主库重建再回放仍在。
    const auto make = [&](const char *key, const char *value, bool permanent = true) {
        return user_dictionary::store_pinyin_word(main, user, {key, "bmx", value}, permanent, now);
    };
    REQUIRE(make("bao'min'he", "宝民河", false) == user_dictionary::PinyinWordStore::Changed);
    auto holder = std::make_unique<TestDatabase>(user_path);
    holder->exec("BEGIN IMMEDIATE");
    REQUIRE(make("bao'min'he", "宝民河") == user_dictionary::PinyinWordStore::Failed);
    TestDatabase words(main_path);
    REQUIRE(FanyImeIpc::RetryDictionaryWrite(2, [&] {
        const bool stored = make("bao'min'xin", "宝民心") != user_dictionary::PinyinWordStore::Failed;
        REQUIRE_EQ(words.scalar_int("SELECT COUNT(*) FROM tbl_3_b WHERE value='宝民心'"), stored ? 1 : 0);
        holder.reset();
        return stored;
    }));
    words.exec("DELETE FROM tbl_3_b");
    REQUIRE_EQ(user_dictionary::replay(user, main, test::Utf8(directory.path() / "english.db")).failed, 0);
    REQUIRE_EQ(words.scalar_int("SELECT COUNT(*) FROM tbl_3_b WHERE value='宝民心'"), 1);
}

TEST_CASE(TemporaryPinyinExpirySkipsRowsWithoutATableInsteadOfAbortingTheBatch)
{
    ScopedTempDirectory directory("msime-temporary-pinyin-bad-row-");
    const auto user_path = directory.path() / "msime_user.db";
    const auto main_path = directory.path() / "msime.db";
    const std::string user = test::Utf8(user_path);
    const std::string main = test::Utf8(main_path);
    {
        TestDatabase db(main_path);
        db.exec("CREATE TABLE tbl_3_b(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_3_b VALUES('bao''min''xin','bmx','宝民心',1000);");
    }
    REQUIRE(user_dictionary::record_automatic_pinyin_insert(user, "bao'min'xin", "宝民心", 1));
    {
        // 同步或导入带来的坏行：读音解析不出分表。
        TestDatabase journal(user_path);
        journal.exec("INSERT INTO user_dictionary_operations(dictionary,key,value,operation,weight,display,"
                     "user_inserted,learning_count,last_learned_at) VALUES('pinyin','bao''''li','坏','upsert',1000,'',"
                     "1,1,1)");
    }
    REQUIRE_EQ(user_dictionary::expire_temporary_pinyin_words(main, user, 2000000000), 2);
    TestDatabase db(main_path);
    TestDatabase journal(user_path);
    REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_3_b"), 0);
    REQUIRE_EQ(journal.scalar_int("SELECT COUNT(*) FROM user_dictionary_operations"), 0);
}

TEST_CASE(TemporaryPinyinWordShippedByANewDictionaryIsAbsorbedNotExpired)
{
    ScopedTempDirectory directory("msime-temporary-pinyin-absorb-");
    const auto user_path = directory.path() / "msime_user.db";
    const auto main_path = directory.path() / "msime.db";
    const auto english_path = directory.path() / "english.db";
    const std::string user = test::Utf8(user_path);
    const std::string main = test::Utf8(main_path);
    {
        TestDatabase english_db(english_path);
        english_db.exec("CREATE TABLE english_words(word TEXT PRIMARY KEY,display TEXT);");
    }
    {
        // 新装的词库收录了宝民里，没有宝民路。
        TestDatabase db(main_path);
        db.exec("CREATE TABLE tbl_3_b(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_3_b VALUES('bao''min''li','bml','宝民里',50000);");
    }
    {
        std::ofstream manifest(directory.path() / "dictionary-manifest.json", std::ios::binary | std::ios::trunc);
        manifest << "{\"files\":{\"msime.db\":{\"sha256\":\"b\"}}}";
    }
    const auto learned_at = static_cast<std::int64_t>(std::time(nullptr));
    REQUIRE(user_dictionary::record_automatic_pinyin_insert(user, "bao'min'li", "宝民里", learned_at));
    REQUIRE(user_dictionary::record_automatic_pinyin_insert(user, "bao'min'lu", "宝民路", learned_at));

    const auto replay = user_dictionary::replay(user, main, test::Utf8(english_path));
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.failed, 0);
    {
        TestDatabase db(main_path);
        TestDatabase journal(user_path);
        REQUIRE_EQ(db.scalar_int("SELECT weight FROM tbl_3_b WHERE value='宝民里'"), 50000);
        REQUIRE_EQ(db.scalar_int("SELECT weight FROM tbl_3_b WHERE value='宝民路'"), 1000);
        REQUIRE_EQ(journal.scalar_int("SELECT COUNT(*) FROM user_dictionary_operations WHERE value='宝民里'"), 0);
        REQUIRE_EQ(journal.scalar_int("SELECT learning_count FROM user_dictionary_operations WHERE value='宝民路'"), 1);
    }

    // 到期清理只删用户自己的临时词，出厂词留着。
    REQUIRE_EQ(user_dictionary::expire_temporary_pinyin_words(main, user, learned_at + 31 * 24 * 60 * 60), 1);
    TestDatabase db(main_path);
    REQUIRE_EQ(db.scalar_int("SELECT weight FROM tbl_3_b WHERE value='宝民里'"), 50000);
    REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_3_b WHERE value='宝民路'"), 0);
}

TEST_CASE(DictionaryStateExportReadsAJournalWithoutLearningColumns)
{
    const ScopedTempDirectory directory("msime-state-export-v3-");
    const auto user_data = directory.path() / "user";
    std::filesystem::create_directories(user_data);
    const metasequoia::RuntimePaths paths{directory.path() / "resources", user_data, directory.path() / "cache",
                                          user_data / "dictionaries" / "fixture"};
    const auto user_path = user_data / "msime_user.db";
    REQUIRE(user_dictionary::record_upsert(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin, "tai'wan",
                                           "台湾", 500));
    {
        // 退回 user_version=3 的表结构：导出走 query_only 连接，不会替它迁移。
        TestDatabase journal(user_path);
        journal.exec("DROP INDEX temporary_pinyin_words_expiry;"
                     "ALTER TABLE user_dictionary_operations DROP COLUMN learning_count;"
                     "ALTER TABLE user_dictionary_operations DROP COLUMN last_learned_at;"
                     "PRAGMA user_version=3;");
    }

    std::vector<metasequoia::DictionaryStateRecord> exported;
    metasequoia::stream_dictionary_state(paths, [&](const metasequoia::DictionaryStateRecord &record) {
        exported.push_back(record);
        return true;
    });
    REQUIRE_EQ(exported.size(), static_cast<size_t>(1));
    const auto *entry = std::get_if<metasequoia::DictionaryStateEntry>(&exported.front());
    REQUIRE(entry != nullptr);
    REQUIRE_EQ(entry->value, std::string("台湾"));
    REQUIRE_EQ(entry->learning_count, 0);
    REQUIRE_EQ(entry->last_learned_at, static_cast<std::int64_t>(0));
}

// 种子词库只加自己的表，个人日志的结构不变。
TEST_CASE(UserDictionarySeedSchemaLeavesThePersonalJournalAlone)
{
    ScopedTempDirectory directory("msime-seed-schema-");
    const auto user_path = directory.path() / "msime_user.db";
    {
        TestDatabase legacy(user_path);
        legacy.exec("CREATE TABLE user_dictionary_operations("
                    "dictionary TEXT NOT NULL,key TEXT NOT NULL,value TEXT NOT NULL,operation TEXT NOT NULL,"
                    "weight INTEGER NOT NULL DEFAULT 0,display TEXT NOT NULL DEFAULT '',"
                    "updated_at INTEGER NOT NULL DEFAULT(unixepoch()),PRIMARY KEY(dictionary,key,value));"
                    "INSERT INTO user_dictionary_operations VALUES('pinyin','jiu','旧','upsert',1,'',1);");
    }
    REQUIRE(user_dictionary::ensure_user_database(test::Utf8(user_path)));
    TestDatabase db(user_path);
    REQUIRE_EQ(db.scalar_int("PRAGMA user_version"), 5);
    REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM dictionary_sources"), 0);
    REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM seed_entries"), 0);
    REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM pragma_table_info('user_dictionary_operations') "
                             "WHERE name='source_id'"),
               0);
    REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM user_dictionary_operations WHERE value='旧'"), 1);
}

// 回放把启用来源的词物化进主库：出厂词条不覆盖、不删除；多个来源共有的词取较大权重，
// 停掉一个来源后另一个还在就保留；自动调频只改种子词的权重，不能把停用来源的词带回来；
// 用户删掉的种子词不再出现。
TEST_CASE(UserDictionaryReplayMaterializesEnabledSeedSources)
{
    ScopedTempDirectory directory("msime-seed-replay-");
    const auto user_path = directory.path() / "msime_user.db";
    const auto main_path = directory.path() / "msime.db";
    const auto english_path = directory.path() / "english.db";
    const std::string user = test::Utf8(user_path);
    {
        TestDatabase db(main_path);
        db.exec("CREATE TABLE tbl_1_x(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_1_x VALUES('xin','x','出厂',500);"
                "CREATE TABLE latin_words(key TEXT,value TEXT,weight INTEGER,exact_only INTEGER);");
        TestDatabase english(english_path);
        english.exec("CREATE TABLE english_words(word TEXT PRIMARY KEY,display TEXT);");
    }
    REQUIRE(user_dictionary::ensure_user_database(user));
    {
        TestDatabase db(user_path);
        db.exec("INSERT INTO dictionary_sources VALUES('a','甲','rime',1,0,1,1),('b','乙','rime',1,0,1,1);"
                "INSERT INTO seed_entries VALUES('a','pinyin','xin','来源词',10,0),('a','pinyin','xin','出厂',10,0),"
                "('a','pinyin','xin','共有',10,0),('b','pinyin','xin','共有',20,0),('a','latin','a','来源字母',5,0);");
    }
    const auto replay = [&]() {
        const auto result = user_dictionary::replay(user, test::Utf8(main_path), test::Utf8(english_path));
        REQUIRE(result.error.empty());
        REQUIRE_EQ(result.failed, 0);
    };
    const auto pinyin_weight = [&](const char *value) {
        TestDatabase db(main_path);
        const std::string sql = std::string("SELECT COALESCE(MAX(weight),-1) FROM tbl_1_x WHERE value='") + value + "'";
        return db.scalar_int(sql.c_str());
    };
    const auto latin_count = [&]() {
        TestDatabase db(main_path);
        return db.scalar_int("SELECT COUNT(*) FROM latin_words WHERE value='来源字母'");
    };

    replay();
    REQUIRE_EQ(pinyin_weight("来源词"), 10);
    REQUIRE_EQ(pinyin_weight("共有"), 20);
    REQUIRE_EQ(pinyin_weight("出厂"), 500);
    REQUIRE_EQ(latin_count(), 1);
    {
        TestDatabase db(main_path);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM seed_materialized"), 3);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM seed_materialized WHERE value='出厂'"), 0);
    }

    // 自动调频改种子词的权重，回放照样写回。
    REQUIRE(user_dictionary::record_upsert(user, user_dictionary::DictionaryKind::Pinyin, "xin", "来源词", 99));
    replay();
    REQUIRE_EQ(pinyin_weight("来源词"), 99);

    // 停用 a：只撤 a 独有的词，出厂词和 b 也有的词都在；调频记录不把它带回来。
    {
        TestDatabase db(user_path);
        db.exec("UPDATE dictionary_sources SET enabled=0,updated_at=2 WHERE id='a'");
    }
    replay();
    REQUIRE_EQ(pinyin_weight("来源词"), -1);
    REQUIRE_EQ(pinyin_weight("共有"), 20);
    REQUIRE_EQ(pinyin_weight("出厂"), 500);
    REQUIRE_EQ(latin_count(), 0);

    // 换上一份新主库（升级）再回放：停用的来源仍然不出现。
    {
        TestDatabase db(main_path);
        db.exec("DELETE FROM tbl_1_x WHERE value<>'出厂';DELETE FROM latin_words;DROP TABLE seed_materialized;");
    }
    replay();
    REQUIRE_EQ(pinyin_weight("来源词"), -1);
    REQUIRE_EQ(pinyin_weight("共有"), 20);

    // 重新启用：词回来，调频过的权重也回来。
    {
        TestDatabase db(user_path);
        db.exec("UPDATE dictionary_sources SET enabled=1,updated_at=3 WHERE id='a'");
    }
    replay();
    REQUIRE_EQ(pinyin_weight("来源词"), 99);
    REQUIRE_EQ(latin_count(), 1);

    // 用户删掉种子词：撤下，标记一并清掉，之后的回放也不复活。
    REQUIRE(user_dictionary::record_delete(user, user_dictionary::DictionaryKind::Pinyin, "xin", "来源词"));
    replay();
    replay();
    REQUIRE_EQ(pinyin_weight("来源词"), -1);
    {
        TestDatabase db(main_path);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM seed_materialized WHERE value='来源词'"), 0);
    }
}

TEST_CASE(EnterLearnedEnglishWordsAreValidatedPersistedAndIdempotent)
{
    const auto directory = test::TempRoot() / ("msime-enter-english-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto english_path = directory / "english.db";

    {
        TestDatabase english_db(english_path);
    }

    REQUIRE(user_dictionary::learn_entered_english_word(test::Utf8(english_path), test::Utf8(user_path), "Codex"));
    REQUIRE(user_dictionary::learn_entered_english_word(test::Utf8(english_path), test::Utf8(user_path), "Codex"));
    for (const char *word : {"Kotlin", "Ubuntu", "TypeScript", "Emoji", "Metasequoia", "Java", "YouTube", "Rust"})
        REQUIRE(user_dictionary::learn_entered_english_word(test::Utf8(english_path), test::Utf8(user_path), word));
    REQUIRE(!user_dictionary::learn_entered_english_word(test::Utf8(english_path), test::Utf8(user_path), "ni'hao"));
    REQUIRE(!user_dictionary::learn_entered_english_word(test::Utf8(english_path), test::Utf8(user_path), "hello2"));
    REQUIRE(!user_dictionary::learn_entered_english_word(test::Utf8(english_path), test::Utf8(user_path),
                                                         std::string(65, 'a')));

    {
        TestDatabase english_db(english_path);
        REQUIRE_EQ(english_db.scalar_int(
                       "SELECT COUNT(*) FROM english_words WHERE word='codex' AND display='Codex' AND weight=10"),
                   1);
        REQUIRE_EQ(english_db.scalar_int("SELECT COUNT(*) FROM english_words"), 9);
    }
    REQUIRE(user_dictionary::is_user_inserted(test::Utf8(user_path), user_dictionary::DictionaryKind::English, "codex",
                                              "Codex"));

    const auto main_path = directory / "msime.db";
    {
        TestDatabase main_db(main_path);
        main_db.exec("CREATE TABLE tbl_1_a(key TEXT,jp TEXT,value TEXT,weight INTEGER);");
        std::filesystem::remove(english_path);
        TestDatabase factory_english(english_path);
        factory_english.exec("CREATE TABLE english_words ("
                             "word TEXT PRIMARY KEY COLLATE BINARY, display TEXT NOT NULL"
                             ") WITHOUT ROWID;"
                             "INSERT INTO english_words VALUES('hello','hello');");
    }
    const auto replay = user_dictionary::replay(test::Utf8(user_path), test::Utf8(main_path), test::Utf8(english_path));
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.failed, 0);
    {
        TestDatabase english_db(english_path);
        REQUIRE_EQ(english_db.scalar_int(
                       "SELECT COUNT(*) FROM english_words WHERE word='codex' AND display='Codex' AND weight=10"),
                   1);
        REQUIRE_EQ(english_db.scalar_int("SELECT COUNT(*) FROM english_words WHERE word='metasequoia' AND "
                                         "display='Metasequoia' AND weight=10"),
                   1);
        REQUIRE_EQ(english_db.scalar_int("SELECT COUNT(*) FROM english_words WHERE word='hello' AND display='hello'"),
                   1);
    }

    std::filesystem::remove_all(directory);
}

TEST_CASE(UserDictionarySupportsFixedPositionsAndDeferredSafeRanking)
{
    const auto directory = test::TempRoot() / ("msime-ranking-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    {
        TestDatabase db(main_path);
        db.exec("CREATE TABLE tbl_1_n(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_1_n VALUES('ni','n','甲',100);"
                "INSERT INTO tbl_1_n VALUES('ni','n','乙',90);"
                "INSERT INTO tbl_1_n VALUES('ni','n','丙',80);"
                "INSERT INTO tbl_1_n VALUES('ni','n','丁',70);"
                "INSERT INTO tbl_1_n VALUES('ni','n','戊',60);"
                "INSERT INTO tbl_1_n VALUES('ni','n','己',50);");
    }
    std::vector<WordItem> candidates = {{"ni", "甲", 100}, {"ni", "乙", 90}, {"ni", "丙", 80},
                                        {"ni", "丁", 70},  {"ni", "戊", 60}, {"ni", "己", 50}};

    REQUIRE(user_dictionary::set_fixed_position(test::Utf8(user_path), "ni", "ni", "己", 2));
    REQUIRE(!user_dictionary::set_fixed_position(test::Utf8(user_path), "ni", "ni", "己", 6));
    candidates.insert(candidates.begin() + 1, {"ni", "云", 1, CandidateSource::CloudSuggestion});
    candidates.insert(candidates.begin() + 2, {"ni", "AI", 1, CandidateSource::AiSuggestion});
    user_dictionary::apply_fixed_positions(test::Utf8(user_path), "ni", candidates, false);
    REQUIRE_EQ(candidates[1].word, std::string("云"));
    REQUIRE_EQ(candidates[2].word, std::string("AI"));
    REQUIRE_EQ(candidates[3].word, std::string("己"));
    REQUIRE_EQ(candidates[3].fixed_position, 2);

    REQUIRE(user_dictionary::clear_fixed_position(test::Utf8(user_path), "ni", "ni", "己"));

    // With a helpcode active the caller already ordered the suggestions, so they
    // must not be hoisted back to slots 1 and 2.
    candidates = {{"ni", "甲", 100}, {"ni", "乙", 90}, {"ni", "丙", 80}};
    candidates.insert(candidates.begin(), {"ni", "AI", 1, CandidateSource::AiSuggestion});
    candidates.insert(candidates.begin() + 3, {"ni", "云", 1, CandidateSource::CloudSuggestion});
    user_dictionary::apply_fixed_positions(test::Utf8(user_path), "ni", candidates, false, {}, true);
    REQUIRE_EQ(candidates[0].word, std::string("AI"));
    REQUIRE_EQ(candidates[3].word, std::string("云"));

    candidates = {{"ni", "甲", 100}, {"ni", "乙", 90}, {"ni", "丙", 80},
                  {"ni", "丁", 70},  {"ni", "戊", 60}, {"ni", "己", 50}};
    REQUIRE(user_dictionary::adjust_candidate_ranking(test::Utf8(main_path), test::Utf8(user_path), "ni", candidates,
                                                      "ni", "己", "linear", 2, 2, false));
    {
        TestDatabase db(main_path);
        REQUIRE_EQ(db.scalar_int("SELECT weight FROM tbl_1_n WHERE value='己'"), 50);
    }
    REQUIRE(user_dictionary::adjust_candidate_ranking(test::Utf8(main_path), test::Utf8(user_path), "ni", candidates,
                                                      "ni", "己", "linear", 2, 2, false));
    {
        TestDatabase db(main_path);
        REQUIRE(db.scalar_int("SELECT weight FROM tbl_1_n WHERE value='己'") > 70);
    }

    {
        TestDatabase db(main_path);
        db.exec("UPDATE tbl_1_n SET weight=100 WHERE value='甲';"
                "UPDATE tbl_1_n SET weight=99 WHERE value='乙';"
                "UPDATE tbl_1_n SET weight=98 WHERE value='丙';");
    }
    candidates = {{"ni", "甲", 100}, {"ni", "乙", 99}, {"ni", "丙", 98}};
    REQUIRE(user_dictionary::adjust_candidate_ranking(test::Utf8(main_path), test::Utf8(user_path), "ni", candidates,
                                                      "ni", "丙", "linear", 1, 1, false));
    {
        TestDatabase db(main_path);
        REQUIRE_EQ(db.scalar_int("SELECT weight FROM tbl_1_n WHERE value='丙'"), 101);
        REQUIRE_EQ(db.scalar_int("SELECT weight FROM tbl_1_n WHERE value='乙'"), 99);
    }
    std::filesystem::remove_all(directory);
}

TEST_CASE(UserDictionaryRebalanceKeepsWeightsBounded)
{
    const auto directory = test::TempRoot() / ("msime-bounded-ranking-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    {
        TestDatabase db(main_path);
        db.exec("CREATE TABLE tbl_1_y(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_1_y VALUES('yi','y','甲',1000000000000);"
                "INSERT INTO tbl_1_y VALUES('yi','y','乙',999999000000);"
                "INSERT INTO tbl_1_y VALUES('yi','y','丙',999998000000);");
    }
    std::vector<WordItem> candidates = {
        {"yi", "甲", 1000000000000LL},
        {"yi", "乙", 999999000000LL},
        {"yi", "丙", 999998000000LL},
    };

    REQUIRE(user_dictionary::adjust_candidate_ranking(test::Utf8(main_path), test::Utf8(user_path), "yi", candidates,
                                                      "yi", "丙", "pin", 1, 1, true));
    {
        TestDatabase db(main_path);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_y WHERE weight > 100000000"), 0);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_y WHERE value='丙' AND weight=100000000"), 1);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_y WHERE weight < 1"), 0);
    }
    std::filesystem::remove_all(directory);
}

TEST_CASE(UserDictionaryPromoteDoesNotCrushPrefixSinglesFromSeriesQuery)
{
    const auto directory = test::TempRoot() / ("msime-xianwang-ranking-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    {
        TestDatabase db(main_path);
        db.exec("CREATE TABLE tbl_2_x(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "CREATE TABLE tbl_1_x(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_2_x VALUES("
                "'xian''wang','xw','先王',15850),"
                "('xian''wang','xw','先往',4590),"
                "('xian''wang','xw','先汪',1),"
                "('xian''wang','xw','贤王',1),"
                "('xian''wang','xw','先亡',1),"
                "('xian''wang','xw','鲜网',1),"
                "('xian''wang','xw','献王',1),"
                "('xian''wang','xw','宪王',1),"
                "('xian''wang','xw','限网',1),"
                "('xian''wang','xw','现网',1),"
                "('xian''wang','xw','闲望',1),"
                "('xian''wang','xw','线网',1),"
                "('xian''wang','xw','纤网',1),"
                "('xian''wang','xw','宪网',1),"
                "('xian''wang','xw','弦望',1),"
                "('xian''wang','xw','仙王',1);"
                "INSERT INTO tbl_1_x VALUES("
                "'xian','x','先',1662684),"
                "('xian','x','现',1200000),"
                "('xian','x','显',1100000),"
                "('xian','x','线',1000000),"
                "('xian','x','县',1);");
    }

    const std::vector<std::pair<std::string, std::int64_t>> xianwang_words = {
        {"先王", 15850}, {"先往", 4590}, {"先汪", 1}, {"贤王", 1}, {"先亡", 1}, {"鲜网", 1}, {"献王", 1}, {"宪王", 1},
        {"限网", 1},     {"现网", 1},    {"闲望", 1}, {"线网", 1}, {"纤网", 1}, {"宪网", 1}, {"弦望", 1}, {"仙王", 1},
    };
    std::vector<WordItem> candidates;
    for (const auto &[word, weight] : xianwang_words)
        candidates.push_back({"xian'wang", word, weight, CandidateSource::Database, "xian'wang"});
    candidates.push_back({"xian", "先", 1662684, CandidateSource::Database, "xian"});
    candidates.push_back({"xian", "现", 1200000, CandidateSource::Database, "xian"});
    candidates.push_back({"xian", "显", 1100000, CandidateSource::Database, "xian"});
    candidates.push_back({"xian", "线", 1000000, CandidateSource::Database, "xian"});
    candidates.push_back({"xian", "县", 1, CandidateSource::Database, "xian"});

    bool ranking_changed = false;
    REQUIRE(user_dictionary::adjust_candidate_ranking(test::Utf8(main_path), test::Utf8(user_path), "xian'wang",
                                                      candidates, "xian'wang", "现网", "promote", 1, 1, false,
                                                      &ranking_changed));
    REQUIRE(ranking_changed);

    {
        TestDatabase db(main_path);
        REQUIRE(db.scalar_int64("SELECT weight FROM tbl_2_x WHERE value='现网'") > 1);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_x WHERE value='先'"), 1662684);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_x WHERE value='现'"), 1200000);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_x WHERE value='显'"), 1100000);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_x WHERE value='线'"), 1000000);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_x WHERE weight < 1"), 0);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_2_x WHERE weight < 1"), 0);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_2_x WHERE value='先王'"), 15850);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_2_x WHERE value='先往'"), 4590);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_2_x WHERE value='先亡'"), 1);
    }
    {
        TestDatabase user_db(user_path);
        REQUIRE_EQ(user_db.scalar_int("SELECT COUNT(*) FROM user_dictionary_operations WHERE key='xian'"), 0);
        REQUIRE_EQ(user_db.scalar_int("SELECT COUNT(*) FROM user_dictionary_operations WHERE value='先'"), 0);
        REQUIRE_EQ(user_db.scalar_int(
                       "SELECT COUNT(*) FROM user_dictionary_operations WHERE key='xian''wang' AND value='现网' AND "
                       "operation='upsert'"),
                   1);
        REQUIRE(user_db.scalar_int64("SELECT weight FROM user_dictionary_operations WHERE value='现网'") > 1);
    }
    std::filesystem::remove_all(directory);
}

// 回归：调频的权重基准必须取自按权重排好序的比较集，不能按显示顺序取。备选切分词
// （xi'e 的西鄂 w=6）会坐在 xie 显示列表最前面，拿它当基准会把写（原 605147）写成
// 6+500=506，权重反而低于些/血/谢——这就是用户机器上「置顶写之后写还是不在前排」的根因。
// 同音节的多个表仍互相比权，不受影响。
TEST_CASE(UserDictionaryPromoteBasesWeightOnTheHeaviestCandidateNotTheTopmost)
{
    const auto directory = test::TempRoot() / ("msime-cross-table-ranking-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    {
        TestDatabase db(main_path);
        db.exec("CREATE TABLE tbl_1_x(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "CREATE TABLE tbl_2_x(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_1_x VALUES("
                "'xie','x','些',3752167),"
                "('xie','x','血',933230),"
                "('xie','x','谢',623220),"
                "('xie','x','写',605147);"
                "INSERT INTO tbl_2_x VALUES('xi''e','xa','西鄂',6),('xi''e','xa','喜恶',1);");
    }
    // 显示列表照旧把备选切分词放在最前（旧排序的产物）。
    std::vector<WordItem> candidates = {
        {"xi'e", "西鄂", 6, CandidateSource::Database, "xi'e"},
        {"xie", "些", 3752167, CandidateSource::Database, "xie"},
        {"xie", "血", 933230, CandidateSource::Database, "xie"},
        {"xie", "谢", 623220, CandidateSource::Database, "xie"},
        {"xie", "写", 605147, CandidateSource::Database, "xie"},
    };

    bool ranking_changed = false;
    REQUIRE(user_dictionary::adjust_candidate_ranking(test::Utf8(main_path), test::Utf8(user_path), "xie", candidates,
                                                      "xie", "写", "pin", 1, 1, true, &ranking_changed));
    REQUIRE(ranking_changed);
    {
        TestDatabase db(main_path);
        // 置顶写：基准必须是同表的些（3752167），不再是跨表的西鄂 6。
        REQUIRE(db.scalar_int64("SELECT weight FROM tbl_1_x WHERE value='写'") > 3752167);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_2_x WHERE value='西鄂'"), 6);
    }

    // 已经是同表首位的词不再被跨表基准反降（旧逻辑会把些写成 6+500=506）。
    ranking_changed = false;
    REQUIRE(user_dictionary::adjust_candidate_ranking(test::Utf8(main_path), test::Utf8(user_path), "xie", candidates,
                                                      "xie", "些", "pin", 1, 1, true, &ranking_changed));
    REQUIRE(!ranking_changed);
    {
        TestDatabase db(main_path);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_x WHERE value='些'"), 3752167);
    }
    std::filesystem::remove_all(directory);
}

// 回归：调频必须能把另一种切分的词调到整个列表的首位。打 jian 时列表里混着 ji'an 的
// 吉安（出货词库权重是 1，压在同组的积案 9420 底下），旧实现按音节数圈比较集，吉安
// 只跟积案/几案比，可学权重封顶一万出头，怎么调都追不上 见 的 3460998——用户看到的就是
// 「调多少次都没用」。比较集不再按音节数切开之后，基准取到 见，一次置顶就越过它。
TEST_CASE(UserDictionaryPromoteLiftsAnAlternativeSegmentationAcrossKeys)
{
    const auto directory = test::TempRoot() / ("msime-cross-key-ranking-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    {
        TestDatabase db(main_path);
        db.exec("CREATE TABLE tbl_1_j(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "CREATE TABLE tbl_2_j(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_1_j VALUES("
                "'jian','j','见',3460998),"
                "('jian','j','间',3067939),"
                "('jian','j','剑',1151704);"
                "INSERT INTO tbl_2_j VALUES("
                "'ji''an','ja','积案',9420),"
                "('ji''an','ja','几案',5999),"
                "('ji''an','ja','吉安',1);");
    }
    std::vector<WordItem> candidates = {
        {"jian", "见", 3460998, CandidateSource::Database, "jian"},
        {"jian", "间", 3067939, CandidateSource::Database, "jian"},
        {"jian", "剑", 1151704, CandidateSource::Database, "jian"},
        {"jian", "积案", 9420, CandidateSource::Database, "ji'an"},
        {"jian", "几案", 5999, CandidateSource::Database, "ji'an"},
        {"jian", "吉安", 1, CandidateSource::Database, "ji'an"},
    };

    bool ranking_changed = false;
    REQUIRE(user_dictionary::adjust_candidate_ranking(test::Utf8(main_path), test::Utf8(user_path), "jian", candidates,
                                                      "ji'an", "吉安", "pin", 1, 1, true, &ranking_changed));
    REQUIRE(ranking_changed);
    {
        TestDatabase db(main_path);
        // 基准是整个列表最重的 见，不再是 ji'an 这一组的头部 积案。
        REQUIRE(db.scalar_int64("SELECT weight FROM tbl_2_j WHERE value='吉安'") > 3460998);
        // 写入仍只落在 entry_key 的行上：jian 那张表一行都没动（#36 的护栏）。
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_j WHERE value='见'"), 3460998);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_j WHERE value='间'"), 3067939);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_2_j WHERE value='积案'"), 9420);
    }
    std::filesystem::remove_all(directory);
}

// 回归：不置顶、按 promote 模式连着选几次，也要能把吉安一路顶到首位。每一轮都照着
// 库里的新权重重排候选列表，模拟用户重新打一遍 jian 看到的顺序。
TEST_CASE(UserDictionaryRepeatedPromotionWalksAnAlternativeSegmentationToTheTop)
{
    const auto directory = test::TempRoot() / ("msime-cross-key-walk-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    {
        TestDatabase db(main_path);
        db.exec("CREATE TABLE tbl_1_j(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "CREATE TABLE tbl_2_j(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_1_j VALUES("
                "'jian','j','见',3460998),"
                "('jian','j','间',3067939),"
                "('jian','j','剑',1151704),"
                "('jian','j','件',935235),"
                "('jian','j','建',598616);"
                "INSERT INTO tbl_2_j VALUES("
                "'ji''an','ja','积案',9420),"
                "('ji''an','ja','几案',5999),"
                "('ji''an','ja','吉安',1);");
    }
    const std::vector<std::pair<std::string, std::string>> rows = {
        {"jian", "见"}, {"jian", "间"},    {"jian", "剑"},    {"jian", "件"},
        {"jian", "建"}, {"ji'an", "积案"}, {"ji'an", "几案"}, {"ji'an", "吉安"},
    };
    const auto current_list = [&]() {
        TestDatabase db(main_path);
        std::vector<WordItem> list;
        for (const auto &row : rows)
        {
            const std::string table = row.first == "jian" ? "tbl_1_j" : "tbl_2_j";
            const auto sql = "SELECT weight FROM " + table + " WHERE value='" + row.second + "'";
            list.push_back({"jian", row.second, db.scalar_int64(sql.c_str()), CandidateSource::Database, row.first});
        }
        std::stable_sort(list.begin(), list.end(),
                         [](const WordItem &lhs, const WordItem &rhs) { return lhs.weight > rhs.weight; });
        return list;
    };
    const auto rank_of = [](const std::vector<WordItem> &list, const std::string &word) {
        for (std::size_t i = 0; i < list.size(); ++i)
            if (list[i].word == word)
                return i;
        return list.size();
    };

    // promote 模式一次最多前进到第 5 位，所以从第 8 位走到首位需要几轮。上限给 8 轮，
    // 断言的是「会收敛」，不是精确的轮数。
    std::size_t rounds = 0;
    while (rank_of(current_list(), "吉安") != 0 && rounds < 8)
    {
        const auto list = current_list();
        REQUIRE(user_dictionary::adjust_candidate_ranking(test::Utf8(main_path), test::Utf8(user_path), "jian", list,
                                                          "ji'an", "吉安", "promote", 1, 1, false));
        ++rounds;
    }
    REQUIRE_EQ(rank_of(current_list(), "吉安"), static_cast<std::size_t>(0));
    {
        TestDatabase db(main_path);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_j WHERE value='见'"), 3460998);
    }
    std::filesystem::remove_all(directory);
}

TEST_CASE(UserDictionaryEqualWeightPromoteDoesNotWriteNegatives)
{
    const auto directory = test::TempRoot() / ("msime-equal-weight-ranking-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    {
        TestDatabase db(main_path);
        db.exec("CREATE TABLE tbl_1_n(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_1_n VALUES('ni','n','甲',1),"
                "('ni','n','乙',1),"
                "('ni','n','丙',1),"
                "('ni','n','丁',1),"
                "('ni','n','戊',1),"
                "('ni','n','己',1);");
    }
    std::vector<WordItem> candidates = {
        {"ni", "甲", 1}, {"ni", "乙", 1}, {"ni", "丙", 1}, {"ni", "丁", 1}, {"ni", "戊", 1}, {"ni", "己", 1},
    };

    REQUIRE(user_dictionary::adjust_candidate_ranking(test::Utf8(main_path), test::Utf8(user_path), "ni", candidates,
                                                      "ni", "己", "promote", 1, 1, false));
    {
        TestDatabase db(main_path);
        REQUIRE(db.scalar_int64("SELECT weight FROM tbl_1_n WHERE value='己'") > 1);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_n WHERE weight < 1"), 0);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_n WHERE value='甲'"), 1);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_n WHERE value='乙'"), 1);
    }
    {
        TestDatabase user_db(user_path);
        REQUIRE_EQ(user_db.scalar_int("SELECT COUNT(*) FROM user_dictionary_operations"), 1);
        REQUIRE_EQ(user_db.scalar_int("SELECT COUNT(*) FROM user_dictionary_operations WHERE value='己'"), 1);
    }
    std::filesystem::remove_all(directory);
}

TEST_CASE(UserDictionaryReplaySkipsNonpositivePinyinUpserts)
{
    const auto directory = test::TempRoot() / ("msime-skip-negative-replay-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    const auto english_path = directory / "english.db";
    {
        TestDatabase main_db(main_path);
        main_db.exec("CREATE TABLE tbl_1_x(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                     "INSERT INTO tbl_1_x VALUES('xian','x','先',1662684);");
        TestDatabase english_db(english_path);
        english_db.exec("CREATE TABLE english_words(word TEXT PRIMARY KEY,display TEXT);");
    }

    REQUIRE(user_dictionary::record_upsert(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin, "xian", "先",
                                           -12999));
    REQUIRE(user_dictionary::record_upsert(test::Utf8(user_path), user_dictionary::DictionaryKind::Pinyin, "xian", "现",
                                           5000));

    const auto replay = user_dictionary::replay(test::Utf8(user_path), test::Utf8(main_path), test::Utf8(english_path));
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.failed, 0);
    REQUIRE_EQ(replay.skipped, 1);
    REQUIRE_EQ(replay.applied, 1);
    {
        TestDatabase db(main_path);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_x WHERE value='先'"), 1662684);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_x WHERE value='现' AND weight=5000"), 1);
    }

    REQUIRE(user_dictionary::ensure_user_database(test::Utf8(user_path)));
    {
        TestDatabase user_db(user_path);
        REQUIRE_EQ(user_db.scalar_int("SELECT COUNT(*) FROM user_dictionary_operations WHERE value='先'"), 0);
        REQUIRE_EQ(user_db.scalar_int("SELECT COUNT(*) FROM user_dictionary_operations WHERE value='现'"), 1);
    }
    std::filesystem::remove_all(directory);
}

// #869：旧版日文模式调频时，日文候选以罗马音为键进了拼音日志；msime.db 里没有那些行，
// UPDATE 改不到任何东西，但日志照记，升级回放时 apply_pinyin 就把日文词插进了拼音表。
TEST_CASE(UserDictionaryRankingDoesNotJournalRowsMissingFromTheDictionary)
{
    const auto directory = test::TempRoot() / ("msime-ranking-missing-rows-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    {
        TestDatabase db(main_path);
        db.exec("CREATE TABLE tbl_1_p(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_1_p VALUES('pan','p','盘',5000);");
    }
    std::vector<WordItem> candidates = {
        {"pan", "パン", 980000, CandidateSource::Database, "pan"},
        {"pan", "パン粉", 970000, CandidateSource::Database, "pan"},
    };
    REQUIRE(user_dictionary::adjust_candidate_ranking(test::Utf8(main_path), test::Utf8(user_path), "pan", candidates,
                                                      "pan", "パン粉", "promote", 1, 1, false));
    {
        TestDatabase db(main_path);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_p"), 1);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_p WHERE value='盘'"), 5000);
    }
    {
        TestDatabase user_db(user_path);
        REQUIRE_EQ(user_db.scalar_int("SELECT COUNT(*) FROM user_dictionary_operations"), 0);
    }
    std::filesystem::remove_all(directory);
}

// 固定位置作用在已展开的列表上（混输英文回来后重新应用固定位置）：真实的 apply_fixed_positions 经
// ReorderAsOneItemPerWord 只看到每组一项，固定词的每种写法都留着，插回的位置按组算，不切开别的组。
TEST_CASE(UserDictionaryFixedPositionsOnAnExpandedListKeepEverySpellingGroupWhole)
{
    const ScopedTempDirectory directory("msime-fixed-positions-spellings-");
    const std::string user_path = test::Utf8(directory.path() / "msime_user.db");
    const test::FakeTraditionalSpellingIndex index({{"台", {"臺", "台", "檯", "颱"}}, {"为", {"為", "爲"}}});
    const auto expand = [&](std::vector<WordItem> items) {
        return FanyImeIpc::ExpandTraditionalVariants(std::move(items), index, FanyImeIpc::TraditionalRegion::Taiwan,
                                                     FanyImeIpc::NoRememberedSpellings());
    };
    const auto apply_fixed = [&](std::vector<WordItem> &items) {
        user_dictionary::apply_fixed_positions(user_path, "ni", items, false);
    };
    const auto display = [](const std::vector<WordItem> &items) {
        std::vector<std::string> texts;
        for (const auto &item : items)
            texts.push_back(item.output_text);
        return texts;
    };

    REQUIRE(user_dictionary::set_fixed_position(user_path, "ni", "ni", "为", 1));
    const auto to_front = FanyImeIpc::ReorderAsOneItemPerWord(
        expand({{"ni", "你", 9}, {"tai", "台", 8}, {"wei", "为", 7}}), apply_fixed, expand);
    REQUIRE_EQ(display(to_front), (std::vector<std::string>{"為", "爲", "你", "臺", "台", "檯", "颱"}));
    REQUIRE_EQ(to_front[0].fixed_position, 1);
    REQUIRE_EQ(to_front[1].fixed_position, 1);

    REQUIRE(user_dictionary::set_fixed_position(user_path, "ni", "ni", "为", 3));
    const auto third = FanyImeIpc::ReorderAsOneItemPerWord(
        expand({{"ni", "你", 9}, {"wei", "为", 8}, {"tai", "台", 7}}), apply_fixed, expand);
    REQUIRE_EQ(display(third), (std::vector<std::string>{"你", "臺", "台", "檯", "颱", "為", "爲"}));
}

// 已经写进日志的那些残留：升级回放要跳过，打开日志时清掉；用户在设置页手动加的带假名词不能动。
TEST_CASE(UserDictionaryReplaySkipsLearnedKanaPinyinUpserts)
{
    const auto directory = test::TempRoot() / ("msime-skip-kana-replay-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    const auto english_path = directory / "english.db";
    {
        TestDatabase main_db(main_path);
        main_db.exec("CREATE TABLE tbl_1_p(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                     "CREATE TABLE tbl_1_a(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                     "CREATE TABLE tbl_1_o(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                     "CREATE TABLE tbl_1_x(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                     "INSERT INTO tbl_1_x VALUES('xian','x','现',1);");
        TestDatabase english_db(english_path);
        english_db.exec("CREATE TABLE english_words(word TEXT PRIMARY KEY,display TEXT);");
    }

    const auto user = test::Utf8(user_path);
    REQUIRE(user_dictionary::record_upsert(user, user_dictionary::DictionaryKind::Pinyin, "pan", "パン", 980000));
    REQUIRE(user_dictionary::record_upsert(user, user_dictionary::DictionaryKind::Pinyin, "amarini", "余りに", 900000));
    REQUIRE(
        user_dictionary::record_upsert(user, user_dictionary::DictionaryKind::Pinyin, "omoimasu", "思います", 900000));
    REQUIRE(user_dictionary::record_upsert(user, user_dictionary::DictionaryKind::Pinyin, "xian", "现", 5000));
    REQUIRE(user_dictionary::record_user_insert(user, user_dictionary::DictionaryKind::Pinyin, "pen", "ペン", 100));

    const auto replay = user_dictionary::replay(user, test::Utf8(main_path), test::Utf8(english_path));
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.failed, 0);
    REQUIRE_EQ(replay.skipped, 3);
    REQUIRE_EQ(replay.applied, 2);
    {
        TestDatabase db(main_path);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_p WHERE value='パン'"), 0);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_a"), 0);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_o"), 0);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_x WHERE value='现'"), 5000);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_p WHERE value='ペン'"), 1);
    }

    REQUIRE(user_dictionary::ensure_user_database(user));
    {
        TestDatabase user_db(user_path);
        REQUIRE_EQ(user_db.scalar_int("SELECT COUNT(*) FROM user_dictionary_operations WHERE user_inserted=0 AND "
                                      "value IN ('パン','余りに','思います')"),
                   0);
        REQUIRE_EQ(user_db.scalar_int("SELECT COUNT(*) FROM user_dictionary_operations WHERE value IN ('现','ペン')"),
                   2);
    }
    std::filesystem::remove_all(directory);
}

TEST_CASE(UserDictionaryLocalRebalanceKeepsPositiveSameKeyWeights)
{
    const auto directory = test::TempRoot() / ("msime-local-rebalance-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    {
        TestDatabase db(main_path);
        db.exec("CREATE TABLE tbl_1_n(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_1_n VALUES('ni','n','甲',20000),"
                "('ni','n','乙',19000),"
                "('ni','n','丙',18000),"
                "('ni','n','丁',17000),"
                "('ni','n','戊',16000),"
                "('ni','n','己',15000);");
    }
    std::vector<WordItem> candidates = {
        {"ni", "甲", 20000}, {"ni", "乙", 20000}, {"ni", "丙", 20000},
        {"ni", "丁", 20000}, {"ni", "戊", 20000}, {"ni", "己", 20000},
    };
    REQUIRE(user_dictionary::adjust_candidate_ranking(test::Utf8(main_path), test::Utf8(user_path), "ni", candidates,
                                                      "ni", "己", "promote", 1, 1, false));
    {
        TestDatabase db(main_path);
        REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_n WHERE weight < 1"), 0);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_n WHERE value='甲'"), 20000);
        REQUIRE(db.scalar_int64("SELECT weight FROM tbl_1_n WHERE value='己'") >
                db.scalar_int64("SELECT weight FROM tbl_1_n WHERE value='戊'"));
        REQUIRE(db.scalar_int64("SELECT weight FROM tbl_1_n WHERE value='己'") < 20000);
    }
    std::filesystem::remove_all(directory);
}

// 候选没带 canonical_pinyin 时，键要从 context_key 按字数截出来（先 -> xian，
// 现网 -> xian'wang）。较短的那个键现在也参与比权，但写入必须只落在 entry_key 的行上。
TEST_CASE(UserDictionaryRankingKeepsWritesOnTheEntryKeyWhenKeysAreReconstructed)
{
    const auto directory =
        test::TempRoot() / ("msime-reconstructed-key-ranking-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    {
        TestDatabase db(main_path);
        db.exec("CREATE TABLE tbl_2_x(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "CREATE TABLE tbl_1_x(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_2_x VALUES('xian''wang','xw','现网',1),('xian''wang','xw','先亡',1);"
                "INSERT INTO tbl_1_x VALUES('xian','x','先',1662684);");
    }
    std::vector<WordItem> candidates = {
        {"xianwang", "先亡", 1},
        {"xianwang", "现网", 1},
        {"xianwang", "先", 1662684},
    };
    REQUIRE(user_dictionary::adjust_candidate_ranking(test::Utf8(main_path), test::Utf8(user_path), "xian'wang",
                                                      candidates, "xian'wang", "现网", "promote", 1, 1, false));
    {
        TestDatabase db(main_path);
        REQUIRE(db.scalar_int64("SELECT weight FROM tbl_2_x WHERE value='现网'") > 1);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_x WHERE value='先'"), 1662684);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_2_x WHERE value='先亡'"), 1);
    }
    std::filesystem::remove_all(directory);
}

TEST_CASE(UserDictionaryWubiPromoteUpdatesWubiTable)
{
    const auto directory = test::TempRoot() / ("msime-wubi-ranking-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto user_path = directory / "msime_user.db";
    const auto main_path = directory / "msime.db";
    {
        TestDatabase db(main_path);
        db.exec("CREATE TABLE wubi86(key TEXT,value TEXT,weight INTEGER);"
                "CREATE TABLE tbl_1_a(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO wubi86 VALUES('aaaa','工',100),('aaaa','或',50);"
                "INSERT INTO tbl_1_a VALUES('aaaa','a','啊',1);");
    }
    std::vector<WordItem> candidates = {
        {"aaaa", "工", 100},
        {"aaaa", "或", 50},
    };
    bool ranking_changed = false;
    REQUIRE(user_dictionary::adjust_candidate_ranking(test::Utf8(main_path), test::Utf8(user_path), "aaaa", candidates,
                                                      "aaaa", "或", "promote", 1, 1, false, &ranking_changed,
                                                      user_dictionary::DictionaryKind::Wubi));
    REQUIRE(ranking_changed);
    {
        TestDatabase db(main_path);
        REQUIRE(db.scalar_int64("SELECT weight FROM wubi86 WHERE value='或'") >
                db.scalar_int64("SELECT weight FROM wubi86 WHERE value='工'"));
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_a WHERE value='啊'"), 1);
    }
    {
        TestDatabase user_db(user_path);
        REQUIRE_EQ(user_db.scalar_int(
                       "SELECT COUNT(*) FROM user_dictionary_operations WHERE dictionary='wubi' AND value='或'"),
                   1);
        REQUIRE_EQ(user_db.scalar_int("SELECT COUNT(*) FROM user_dictionary_operations WHERE dictionary='pinyin'"), 0);
    }
    std::filesystem::remove_all(directory);
}

namespace
{
void AdjustPinyinRankingBesideWubiRows(const std::filesystem::path &directory, bool wubi_scheme)
{
    const std::string user_path = test::Utf8(directory / "msime_user.db");
    const std::string main_path = test::Utf8(directory / "msime.db");
    {
        TestDatabase db(directory / "msime.db");
        db.exec("CREATE TABLE tbl_1_a(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                "INSERT INTO tbl_1_a "
                "VALUES('a','a','啊',150000000),('a','a','阿',800000),('a','a','工',20),('a','a','戈',10);");
    }
    WordItem gong{"a", "工", 20, CandidateSource::Database, "a"};
    WordItem ge{"a", "戈", 10, CandidateSource::Database, "a"};
    if (wubi_scheme)
    {
        gong.scheme = SchemeType::Wubi;
        ge.scheme = SchemeType::Wubi;
    }
    std::vector<WordItem> candidates = {
        {"a", "啊", 150000000, CandidateSource::Database, "a"},
        {"a", "阿", 800000, CandidateSource::Database, "a"},
        gong,
        ge,
    };
    bool ranking_changed = false;
    REQUIRE(user_dictionary::adjust_candidate_ranking(main_path, user_path, "a", candidates, "a", "阿", "promote", 1, 1,
                                                      false, &ranking_changed,
                                                      user_dictionary::DictionaryKind::Pinyin));
    REQUIRE(ranking_changed);
}

template <typename Record>
user_dictionary::ReplayResult ReplayPinyinRowOverTables(const std::filesystem::path &directory, const char *pinyin_rows,
                                                        const char *wubi_rows, Record record)
{
    const auto main_path = directory / "msime.db";
    const auto english_path = directory / "english.db";
    const auto user_path = directory / "msime_user.db";
    {
        TestDatabase main_db(main_path);
        main_db.exec("CREATE TABLE tbl_1_a(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                     "CREATE TABLE wubi86(key TEXT,value TEXT,weight INTEGER);");
        main_db.exec(pinyin_rows);
        main_db.exec(wubi_rows);
    }
    {
        TestDatabase english_db(english_path);
        english_db.exec("CREATE TABLE english_words(word TEXT PRIMARY KEY,display TEXT);");
    }
    REQUIRE(record(test::Utf8(user_path)));
    return user_dictionary::replay(test::Utf8(user_path), test::Utf8(main_path), test::Utf8(english_path));
}

bool RecordPinyinUpsert(const std::string &user_path, const char *value, std::int64_t weight)
{
    return user_dictionary::record_upsert(user_path, user_dictionary::DictionaryKind::Pinyin, "a", value, weight);
}

bool RecordPinyinUpsertInPreSeedJournal(const std::string &user_path, const char *flag_column)
{
    TestDatabase journal(user_path);
    const std::string sql =
        std::string(
            "CREATE TABLE user_dictionary_operations(dictionary TEXT NOT NULL,key TEXT NOT NULL,value TEXT NOT "
            "NULL,operation TEXT NOT NULL,weight INTEGER NOT NULL DEFAULT 0,display TEXT NOT NULL DEFAULT '',") +
        flag_column +
        " INTEGER NOT NULL DEFAULT 0,updated_at INTEGER NOT NULL DEFAULT(unixepoch()),PRIMARY "
        "KEY(dictionary,key,value));"
        "INSERT INTO user_dictionary_operations(dictionary,key,value,operation,weight) "
        "VALUES('pinyin','a','工','upsert',900000);";
    journal.exec(sql.c_str());
    return true;
}
} // namespace

TEST_CASE(UserDictionaryPinyinRankingLeavesWubiRowsSharingAKeyUntouched)
{
    const ScopedTempDirectory directory("msime-pinyin-ranking-wubi-rows-");
    AdjustPinyinRankingBesideWubiRows(directory.path(), true);
    {
        TestDatabase db(directory.path() / "msime.db");
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_a WHERE value='工'"), 20);
        REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_a WHERE value='戈'"), 10);
    }
    {
        TestDatabase user_db(directory.path() / "msime_user.db");
        REQUIRE_EQ(
            user_db.scalar_int(
                "SELECT COUNT(*) FROM user_dictionary_operations WHERE dictionary='pinyin' AND value IN ('工','戈')"),
            0);
    }
}

TEST_CASE(UserDictionaryReplaySkipsWubiResidueInPinyinJournal)
{
    const ScopedTempDirectory directory("msime-wubi-residue-replay-");
    const auto replay = ReplayPinyinRowOverTables(
        directory.path(), "", "INSERT INTO wubi86 VALUES('a','工',100);",
        [](const std::string &user_path) { return RecordPinyinUpsert(user_path, "工", 900000); });
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.failed, 0);
    REQUIRE_EQ(replay.skipped, 1);
    REQUIRE_EQ(replay.applied, 0);
    TestDatabase db(directory.path() / "msime.db");
    REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_a WHERE value='工'"), 0);
}

TEST_CASE(UserDictionaryReplaySkipsWubiResidueWhenJournalLacksWeightEditedColumn)
{
    const ScopedTempDirectory directory("msime-wubi-residue-no-weight-edited-");
    const auto replay = ReplayPinyinRowOverTables(
        directory.path(), "", "INSERT INTO wubi86 VALUES('a','工',100);",
        [](const std::string &user_path) { return RecordPinyinUpsertInPreSeedJournal(user_path, "user_inserted"); });
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.failed, 0);
    REQUIRE_EQ(replay.skipped, 1);
    TestDatabase db(directory.path() / "msime.db");
    REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_a WHERE value='工'"), 0);
}

TEST_CASE(UserDictionaryReplayKeepsUserInsertedPinyinRowOnWubiTable)
{
    const ScopedTempDirectory directory("msime-wubi-residue-user-inserted-");
    const auto replay = ReplayPinyinRowOverTables(
        directory.path(), "", "INSERT INTO wubi86 VALUES('a','工',100);", [](const std::string &user_path) {
            return user_dictionary::record_user_insert(user_path, user_dictionary::DictionaryKind::Pinyin, "a", "工",
                                                       900000);
        });
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.skipped, 0);
    REQUIRE_EQ(replay.applied, 1);
    TestDatabase db(directory.path() / "msime.db");
    REQUIRE_EQ(db.scalar_int64("SELECT weight FROM tbl_1_a WHERE value='工'"), 900000);
}

namespace
{
constexpr const char *kWubiResidueWhere = "dictionary='pinyin' AND key='a' AND value='工'";
// 出厂拼音表里「工」的正读：删除五笔残留要以它为证。
constexpr const char *kGongReadingRows = "CREATE TABLE tbl_1_g(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                                         "INSERT INTO tbl_1_g VALUES('gong','g','工',100);";

std::int64_t JournalScalar(const std::filesystem::path &user_path, const std::string &column, const std::string &where)
{
    TestDatabase journal(user_path);
    return journal.scalar_int64(("SELECT " + column + " FROM user_dictionary_operations WHERE " + where).c_str());
}

std::string JournalText(const std::filesystem::path &user_path, const std::string &where)
{
    TestDatabase journal(user_path);
    return journal.scalar_text(("SELECT dictionary||'|'||key||'|'||value||'|'||operation||'|'||weight||'|'||display"
                                "||'|'||user_inserted||'|'||weight_edited||'|'||learning_count||'|'||last_learned_at"
                                "||'|'||updated_at FROM user_dictionary_operations WHERE " +
                                where)
                                   .c_str());
}

bool RecordWubiResidueRow(const std::string &user_path)
{
    return RecordPinyinUpsert(user_path, "工", 900000);
}
} // namespace

TEST_CASE(UserDictionaryReplayRemovesWubiResidueWhenTheDictionaryChanged)
{
    const ScopedTempDirectory directory("msime-wubi-residue-rebase-");
    const auto main_path = directory.path() / "msime.db";
    const auto user_path = directory.path() / "msime_user.db";
    const auto english_path = directory.path() / "english.db";
    {
        TestDatabase main_db(main_path);
        main_db.exec("CREATE TABLE tbl_1_a(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                     "CREATE TABLE wubi86(key TEXT,value TEXT,weight INTEGER);"
                     "INSERT INTO tbl_1_a VALUES('a','a','啊',52000000);"
                     "CREATE TABLE tbl_1_g(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                     "INSERT INTO tbl_1_g VALUES('gong','g','工',100);"
                     "INSERT INTO wubi86 VALUES('a','工',100);");
    }
    {
        TestDatabase english_db(english_path);
        english_db.exec("CREATE TABLE english_words(word TEXT PRIMARY KEY,display TEXT);");
    }
    REQUIRE(RecordWubiResidueRow(test::Utf8(user_path)));
    REQUIRE(RecordPinyinUpsert(test::Utf8(user_path), "啊", 6000000));
    {
        TestDatabase journal(user_path);
        journal.exec("INSERT INTO dictionary_state(name,value) VALUES('replayed_dictionary_sha256','old')");
    }
    {
        std::ofstream manifest(directory.path() / "dictionary-manifest.json", std::ios::binary | std::ios::trunc);
        manifest << "{\"files\":{\"msime.db\":{\"sha256\":\"new\"}}}";
    }
    const auto replay = user_dictionary::replay(test::Utf8(user_path), test::Utf8(main_path), test::Utf8(english_path));
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.failed, 0);
    REQUIRE_EQ(replay.skipped, 1);
    REQUIRE_EQ(replay.applied, 1);
    REQUIRE_EQ(replay.rebased, 1);
    REQUIRE_EQ(replay.wubi_residue_removed, 1);
    REQUIRE_EQ(JournalScalar(user_path, "COUNT(*)", kWubiResidueWhere), 0);
    REQUIRE_EQ(JournalScalar(user_path, "weight", "dictionary='pinyin' AND key='a' AND value='啊'"), 52000000);
    {
        TestDatabase journal(user_path);
        REQUIRE_EQ(journal.scalar_int("SELECT COUNT(*) FROM dictionary_state WHERE "
                                      "name='replayed_dictionary_sha256' AND value='new'"),
                   1);
    }
    TestDatabase db(main_path);
    REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_a WHERE value='工'"), 0);
}

TEST_CASE(UserDictionaryReplayKeepsWubiResidueWhenJournalRefusesDelete)
{
    const ScopedTempDirectory directory("msime-wubi-residue-delete-refused-");
    const auto replay = ReplayPinyinRowOverTables(
        directory.path(), kGongReadingRows, "INSERT INTO wubi86 VALUES('a','工',100);",
        [](const std::string &user_path) {
            if (!RecordWubiResidueRow(user_path))
                return false;
            TestDatabase journal(user_path);
            journal.exec("CREATE TRIGGER refuse_journal_delete BEFORE DELETE ON user_dictionary_operations "
                         "BEGIN SELECT RAISE(ABORT, 'refused'); END;");
            return true;
        });
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.failed, 0);
    REQUIRE_EQ(replay.skipped, 1);
    REQUIRE_EQ(replay.applied, 0);
    REQUIRE_EQ(replay.wubi_residue_removed, 0);
    REQUIRE_EQ(replay.wubi_residue_remove_failed, 1);
    const auto user_path = directory.path() / "msime_user.db";
    REQUIRE_EQ(JournalScalar(user_path, "COUNT(*)", kWubiResidueWhere), 1);
    REQUIRE_EQ(JournalScalar(user_path, "weight", kWubiResidueWhere), 900000);
    TestDatabase db(directory.path() / "msime.db");
    REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_a WHERE value='工'"), 0);
}

TEST_CASE(UserDictionaryReplayRemovesOnlyTheResidueRowSharingItsCharacter)
{
    const ScopedTempDirectory directory("msime-wubi-residue-only-judged-row-");
    constexpr const char *gong_where = "dictionary='pinyin' AND key='gong' AND value='工'";
    constexpr const char *wubi_where = "dictionary='wubi' AND key='a' AND value='工'";
    std::string gong_before;
    std::string wubi_before;
    const auto replay = ReplayPinyinRowOverTables(
        directory.path(), kGongReadingRows, "INSERT INTO wubi86 VALUES('a','工',100);",
        [&](const std::string &user_path) {
            if (!RecordWubiResidueRow(user_path) ||
                !user_dictionary::record_upsert(user_path, user_dictionary::DictionaryKind::Pinyin, "gong", "工",
                                                900000) ||
                !user_dictionary::record_upsert(user_path, user_dictionary::DictionaryKind::Wubi, "a", "工", 900000))
                return false;
            gong_before = JournalText(user_path, gong_where);
            wubi_before = JournalText(user_path, wubi_where);
            return true;
        });
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.failed, 0);
    REQUIRE_EQ(replay.skipped, 1);
    REQUIRE_EQ(replay.applied, 2);
    REQUIRE_EQ(replay.wubi_residue_removed, 1);
    const auto user_path = directory.path() / "msime_user.db";
    REQUIRE_EQ(JournalScalar(user_path, "COUNT(*)", kWubiResidueWhere), 0);
    REQUIRE_EQ(JournalText(user_path, gong_where), gong_before);
    REQUIRE_EQ(JournalText(user_path, wubi_where), wubi_before);
    {
        TestDatabase journal(user_path);
        REQUIRE_EQ(journal.scalar_int("SELECT COUNT(*) FROM user_dictionary_operations"), 2);
    }
    TestDatabase db(directory.path() / "msime.db");
    REQUIRE_EQ(db.scalar_int("SELECT COUNT(*) FROM tbl_1_g WHERE value='工'"), 1);
}

// 判为五笔残留、但出厂拼音表里没有这个词的别的读音时只跳过不删：可能是碰巧与五笔同码同字的
// 自动学到的拼音行，删掉就永久丢失。
TEST_CASE(UserDictionaryReplayKeepsResidueWithoutAnotherShippedPinyinReading)
{
    const ScopedTempDirectory directory("msime-wubi-residue-no-reading-");
    const auto replay =
        ReplayPinyinRowOverTables(directory.path(), "", "INSERT INTO wubi86 VALUES('a','工',100);",
                                  [](const std::string &user_path) { return RecordWubiResidueRow(user_path); });
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.failed, 0);
    REQUIRE_EQ(replay.skipped, 1);
    REQUIRE_EQ(replay.wubi_residue_removed, 0);
    REQUIRE_EQ(replay.wubi_residue_remove_failed, 0);
    const auto user_path = directory.path() / "msime_user.db";
    REQUIRE_EQ(JournalScalar(user_path, "COUNT(*)", kWubiResidueWhere), 1);
    REQUIRE_EQ(JournalScalar(user_path, "weight", kWubiResidueWhere), 900000);
}

// 日期时间格式按格式 ID 调频：日期文本每天都变，学到的顺序和固定位置都不能按文字记。
TEST_CASE(DateTimeFormatOrderIsLearnedPinnedAndFixedByFormatId)
{
    const auto directory = test::TempRoot() / ("msime-date-time-order-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);
    const std::string user_path = test::Utf8(directory / "msime_user.db");
    const metasequoia::local_modes::LocalDateTime now{2026, 8, 9, 0, 14, 30, 0};
    const auto default_ids = metasequoia::local_modes::date_time_format_ids("rq");
    const auto ordered = [&](const char *keyword, bool learned_order = true) {
        auto items = metasequoia::local_modes::query_date_time(keyword, &now);
        user_dictionary::apply_date_time_order(user_path, metasequoia::local_modes::date_time_category(keyword), items,
                                               learned_order);
        return items;
    };
    // REQUIRE_EQ 按引用接住参数，取首位 ID 要按值返回，不能引用临时列表里的元素。
    const auto first = [&](const char *keyword, bool learned_order = true) {
        return ordered(keyword, learned_order)[0].pinyin;
    };
    const auto index_of = [](const std::vector<WordItem> &items, const std::string &format_id) {
        return static_cast<size_t>(
            std::find_if(items.begin(), items.end(), [&](const WordItem &item) { return item.pinyin == format_id; }) -
            items.begin());
    };

    REQUIRE_EQ(first("rq"), std::string("date:ymd_cn"));

    // 已在首位的格式没有可学的；第二位的按 pin 模式一次到顶。
    REQUIRE(user_dictionary::learn_date_time_selection(user_path, "date", default_ids, "date:ymd_cn", "pin", 1, 1));
    REQUIRE_EQ(first("rq"), std::string("date:ymd_cn"));
    REQUIRE(user_dictionary::learn_date_time_selection(user_path, "date", default_ids, "date:ymd_dash", "pin", 1, 1));
    auto items = ordered("rq");
    REQUIRE_EQ(items[0].pinyin, std::string("date:ymd_dash"));
    REQUIRE_EQ(items[0].word, std::string("2026-08-09"));
    REQUIRE_EQ(items[1].pinyin, std::string("date:ymd_cn"));
    // rq / riqi / date 共用一份顺序，时间那组不受影响。
    REQUIRE_EQ(first("riqi"), std::string("date:ymd_dash"));
    REQUIRE_EQ(first("sj"), std::string("time:hm"));

    // 计数到 trigger_count 才挪，linear 每次前移 linear_step 位。
    const size_t lunar = index_of(ordered("rq"), "date:lunar");
    REQUIRE(user_dictionary::learn_date_time_selection(user_path, "date", default_ids, "date:lunar", "linear", 3, 2));
    REQUIRE_EQ(index_of(ordered("rq"), "date:lunar"), lunar);
    REQUIRE(user_dictionary::learn_date_time_selection(user_path, "date", default_ids, "date:lunar", "linear", 3, 2));
    REQUIRE_EQ(index_of(ordered("rq"), "date:lunar"), lunar - 3);

    // 调频关闭时不学，也不用学到的顺序。
    REQUIRE(user_dictionary::learn_date_time_selection(user_path, "date", default_ids, "date:md_cn", "disabled", 1, 1));
    REQUIRE_EQ(first("rq"), std::string("date:ymd_dash"));
    REQUIRE_EQ(first("rq", false), std::string("date:ymd_cn"));

    // 置顶不计数。
    REQUIRE(user_dictionary::pin_date_time_format(user_path, "date", default_ids, "date:md_cn"));
    REQUIRE_EQ(first("rq"), std::string("date:md_cn"));
    // Shift+T 后面写的指定日期沿用同一组格式 ID，学到的顺序跟着走；只写年月时只有年月几种，不受影响。
    const auto christmas = ordered("20241225");
    REQUIRE_EQ(christmas[0].pinyin, std::string("date:md_cn"));
    REQUIRE_EQ(christmas[0].word, std::string("12月25日"));
    REQUIRE_EQ(first("2024/12"), std::string("date:ym_cn"));

    // 固定位置按格式 ID 摆，压过学到的顺序；取消后回到学到的顺序。
    const std::string context = user_dictionary::date_time_fixed_position_context("date");
    REQUIRE(user_dictionary::set_fixed_position(user_path, context, "date:ymd_slash", "date:ymd_slash", 1));
    items = ordered("rq");
    REQUIRE_EQ(items[0].pinyin, std::string("date:ymd_slash"));
    REQUIRE_EQ(items[0].fixed_position, 1);
    REQUIRE_EQ(items[1].pinyin, std::string("date:md_cn"));
    // 固定位置只挪位置，不多不少。格式表里还有唤醒词给不出的年月几种，所以拿未排序的结果比。
    REQUIRE_EQ(items.size(), metasequoia::local_modes::query_date_time("rq", &now).size());
    REQUIRE(user_dictionary::clear_fixed_position(user_path, context, "date:ymd_slash", "date:ymd_slash"));
    REQUIRE_EQ(first("rq"), std::string("date:md_cn"));
    items = ordered("rq");
    REQUIRE_EQ(items[0].fixed_position, 0);
    std::filesystem::remove_all(directory);
}
namespace
{
// 一条写法记录：（全拼键, 简体底词, 写法）。
using VariantChoiceRow = std::tuple<std::string, std::string, std::string>;
using VariantChoiceRows = std::vector<VariantChoiceRow>;

// 日志库 traditional_variant_choices 表里的全部记录，按（键, 底词）排好，便于整份比较。
VariantChoiceRows VariantChoiceRowsIn(const std::filesystem::path &user_path)
{
    sqlite3 *opened = nullptr;
    const int open_status = sqlite3_open_v2(test::Utf8(user_path).c_str(), &opened, SQLITE_OPEN_READWRITE, nullptr);
    const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(opened, sqlite3_close);
    REQUIRE_EQ(open_status, SQLITE_OK);
    sqlite3_stmt *prepared = nullptr;
    REQUIRE_EQ(sqlite3_prepare_v2(
                   db.get(), "SELECT key,base_word,spelling FROM traditional_variant_choices ORDER BY key,base_word",
                   -1, &prepared, nullptr),
               SQLITE_OK);
    const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(prepared, sqlite3_finalize);
    const auto text = [&](int column) {
        return std::string(reinterpret_cast<const char *>(sqlite3_column_text(stmt.get(), column)));
    };
    VariantChoiceRows rows;
    int status = SQLITE_ROW;
    while ((status = sqlite3_step(stmt.get())) == SQLITE_ROW)
        rows.emplace_back(text(0), text(1), text(2));
    REQUIRE_EQ(status, SQLITE_DONE);
    return rows;
}
} // namespace

// 繁体写法记录的表随日志库的 schema 建立：已有的旧日志库（没有这张表）打开时补建，
// 反复打开不重建、不丢记录。
TEST_CASE(TraditionalVariantChoiceTableIsCreatedOnceAndKeepsItsRows)
{
    const ScopedTempDirectory directory("msime-variant-choice-schema-");
    const auto user_path = directory.path() / "msime_user.db";
    {
        TestDatabase old_journal(user_path);
        old_journal.exec("CREATE TABLE user_dictionary_operations(dictionary TEXT NOT NULL,key TEXT NOT NULL,"
                         "value TEXT NOT NULL,operation TEXT NOT NULL,weight INTEGER NOT NULL DEFAULT 0,"
                         "display TEXT NOT NULL DEFAULT '',PRIMARY KEY(dictionary,key,value));");
    }
    const std::string user = test::Utf8(user_path);
    REQUIRE(!user_dictionary::traditional_variant_choice(user, "tai'wan", "台湾").has_value());
    REQUIRE(user_dictionary::remember_traditional_variant(user, "tai'wan", "台湾", "台灣"));
    REQUIRE(user_dictionary::ensure_user_database(user));
    REQUIRE(user_dictionary::ensure_user_database(user));
    REQUIRE_EQ(VariantChoiceRowsIn(user_path), (VariantChoiceRows{{"tai'wan", "台湾", "台灣"}}));
    TestDatabase journal(user_path);
    REQUIRE_EQ(journal.scalar_int("SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND "
                                  "name='traditional_variant_choices'"),
               1);
}

// 同一个（键, 底词）只留最后一次选择；键或底词不同就是另一条。
TEST_CASE(TraditionalVariantChoiceKeepsOnlyTheLatestSpellingPerKeyAndWord)
{
    const ScopedTempDirectory directory("msime-variant-choice-upsert-");
    const auto user_path = directory.path() / "msime_user.db";
    const std::string user = test::Utf8(user_path);
    REQUIRE(user_dictionary::remember_traditional_variant(user, "tai'wan", "台湾", "台灣"));
    REQUIRE(user_dictionary::remember_traditional_variant(user, "tai", "台", "檯"));
    REQUIRE(user_dictionary::remember_traditional_variant(user, "tai", "台", "颱"));
    REQUIRE(user_dictionary::remember_traditional_variant(user, "tai", "太", "太"));
    REQUIRE_EQ(VariantChoiceRowsIn(user_path),
               (VariantChoiceRows{{"tai", "台", "颱"}, {"tai", "太", "太"}, {"tai'wan", "台湾", "台灣"}}));
}

// 删一条只删那个（键, 底词）：同一底词在别的键下、同一键下的别的底词都留着；删不存在的记录不算失败。
TEST_CASE(TraditionalVariantChoiceForgetsOneKeyAndWord)
{
    const ScopedTempDirectory directory("msime-variant-choice-forget-");
    const auto user_path = directory.path() / "msime_user.db";
    const std::string user = test::Utf8(user_path);
    REQUIRE(user_dictionary::remember_traditional_variant(user, "tai'wan", "台湾", "台灣"));
    REQUIRE(user_dictionary::remember_traditional_variant(user, "tai'wan", "台弯", "臺彎"));
    REQUIRE(user_dictionary::remember_traditional_variant(user, "tai'wan'", "台湾", "台灣"));
    REQUIRE(user_dictionary::remember_traditional_variant(user, "tai", "台", "颱"));
    REQUIRE(user_dictionary::forget_traditional_variant(user, "tai'wan", "台湾"));
    REQUIRE(user_dictionary::forget_traditional_variant(user, "hou'tai", "后台"));
    REQUIRE_EQ(VariantChoiceRowsIn(user_path),
               (VariantChoiceRows{{"tai", "台", "颱"}, {"tai'wan", "台弯", "臺彎"}, {"tai'wan'", "台湾", "台灣"}}));
}

// 删词时按底词删：这个底词在所有键下的记录都删，别的底词留着；底词为空时不删。
TEST_CASE(TraditionalVariantChoiceForgetsAWordUnderEveryKey)
{
    const ScopedTempDirectory directory("msime-variant-choice-forget-word-");
    const auto user_path = directory.path() / "msime_user.db";
    const std::string user = test::Utf8(user_path);
    REQUIRE(user_dictionary::remember_traditional_variant(user, "hou'tai", "后台", "後台"));
    REQUIRE(user_dictionary::remember_traditional_variant(user, "hou'tai'", "后台", "後臺"));
    REQUIRE(user_dictionary::remember_traditional_variant(user, "tai", "台", "颱"));
    REQUIRE(user_dictionary::forget_traditional_variants_of_word(user, "后台"));
    REQUIRE_EQ(VariantChoiceRowsIn(user_path), (VariantChoiceRows{{"tai", "台", "颱"}}));
    REQUIRE(!user_dictionary::forget_traditional_variants_of_word(user, ""));
    REQUIRE_EQ(VariantChoiceRowsIn(user_path), (VariantChoiceRows{{"tai", "台", "颱"}}));
}

// 键或底词为空的记录不写也不删，原有的记录留着。
TEST_CASE(TraditionalVariantChoiceIgnoresAnEmptyKeyOrWord)
{
    const ScopedTempDirectory directory("msime-variant-choice-empty-key-");
    const auto user_path = directory.path() / "msime_user.db";
    const std::string user = test::Utf8(user_path);
    REQUIRE(user_dictionary::remember_traditional_variant(user, "tai'wan", "台湾", "台灣"));
    const VariantChoiceRows before = VariantChoiceRowsIn(user_path);

    REQUIRE(!user_dictionary::remember_traditional_variant(user, "", "台湾", "臺灣"));
    REQUIRE(!user_dictionary::remember_traditional_variant(user, "tai'wan", "", "臺灣"));
    REQUIRE(!user_dictionary::forget_traditional_variant(user, "", "台湾"));
    REQUIRE(!user_dictionary::forget_traditional_variant(user, "tai'wan", ""));
    REQUIRE_EQ(VariantChoiceRowsIn(user_path), before);
}

// 完整状态导出只带用户词、固定位置和选择计数，不带写法记录。
TEST_CASE(TraditionalVariantChoicesStayOutOfTheDictionaryStateExport)
{
    const ScopedTempDirectory directory("msime-variant-choice-state-export-");
    const auto user_data = directory.path() / "user";
    std::filesystem::create_directories(user_data);
    const metasequoia::RuntimePaths paths{directory.path() / "resources", user_data, directory.path() / "cache",
                                          user_data / "dictionaries" / "fixture"};
    const auto user_path = user_data / "msime_user.db";
    const std::string user = test::Utf8(user_path);
    REQUIRE(user_dictionary::record_upsert(user, user_dictionary::DictionaryKind::Pinyin, "tai'wan", "台湾", 500));
    REQUIRE(user_dictionary::remember_traditional_variant(user, "tai'wan", "台湾", "台灣"));

    std::vector<metasequoia::DictionaryStateRecord> exported;
    metasequoia::stream_dictionary_state(paths, [&](const metasequoia::DictionaryStateRecord &record) {
        exported.push_back(record);
        return true;
    });

    REQUIRE_EQ(exported.size(), static_cast<size_t>(1));
    const auto *entry = std::get_if<metasequoia::DictionaryStateEntry>(&exported.front());
    REQUIRE(entry != nullptr);
    REQUIRE_EQ(entry->value, std::string("台湾"));
    REQUIRE_EQ(entry->display, std::string());
    REQUIRE_EQ(VariantChoiceRowsIn(user_path), (VariantChoiceRows{{"tai'wan", "台湾", "台灣"}}));
}

// 安装升级时的回放只读操作日志：写法记录原样留在日志库里，词库里也不会多出繁体词。
TEST_CASE(TraditionalVariantChoicesSurviveReplayAndNeverReachTheDictionary)
{
    const ScopedTempDirectory directory("msime-variant-choice-replay-");
    const auto user_path = directory.path() / "msime_user.db";
    const auto main_path = directory.path() / "msime.db";
    const auto english_path = directory.path() / "english.db";
    {
        TestDatabase main_db(main_path);
        main_db.exec("CREATE TABLE tbl_1_t(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                     "CREATE TABLE tbl_2_t(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                     "INSERT INTO tbl_1_t VALUES('tai','t','台',100);"
                     "INSERT INTO tbl_2_t VALUES('tai''wan','tw','台湾',100);");
        TestDatabase english_db(english_path);
        english_db.exec("CREATE TABLE english_words(word TEXT PRIMARY KEY,display TEXT);");
    }
    const std::string user = test::Utf8(user_path);
    REQUIRE(user_dictionary::record_upsert(user, user_dictionary::DictionaryKind::Pinyin, "tai'wan", "台湾", 500));
    REQUIRE(user_dictionary::remember_traditional_variant(user, "tai'wan", "台湾", "台灣"));
    REQUIRE(user_dictionary::remember_traditional_variant(user, "tai", "台", "颱"));
    const VariantChoiceRows before = VariantChoiceRowsIn(user_path);

    const auto replay = user_dictionary::replay(user, test::Utf8(main_path), test::Utf8(english_path));
    REQUIRE(replay.error.empty());
    REQUIRE_EQ(replay.failed, 0);
    REQUIRE_EQ(replay.applied, 1);

    REQUIRE_EQ(VariantChoiceRowsIn(user_path), before);
    REQUIRE_EQ(before.size(), static_cast<size_t>(2));
    TestDatabase main_db(main_path);
    REQUIRE_EQ(main_db.scalar_int("SELECT COUNT(*) FROM tbl_2_t WHERE value='台灣'"), 0);
    REQUIRE_EQ(main_db.scalar_int("SELECT COUNT(*) FROM tbl_1_t WHERE value='颱'"), 0);
    REQUIRE_EQ(main_db.scalar_int("SELECT weight FROM tbl_2_t WHERE value='台湾'"), 500);
    REQUIRE_EQ(main_db.scalar_int("SELECT COUNT(*) FROM tbl_2_t"), 1);
    REQUIRE_EQ(main_db.scalar_int("SELECT COUNT(*) FROM tbl_1_t"), 1);
}

// 日志库不在 WAL 模式、另一条连接占着锁时，查写法记录不等锁，直接查不到；同一条缓存连接上的写入照旧等锁。
TEST_CASE(TraditionalVariantChoiceLookupDoesNotWaitForALockedJournal)
{
    // 读没有自己的时限可对照，只和同一条连接上的写比。
    const ScopedTempDirectory directory("msime-variant-choice-no-wait-");
    const ScopedDefaultJournalDirectory default_journal(directory.path());
    const std::string user = user_dictionary::default_user_db_path();
    REQUIRE(user_dictionary::remember_traditional_variant(user, "tai'wan", "台湾", "台灣"));
    user_dictionary::close_default_user_database();

    TestDatabase holder(directory.path() / "msime_user.db");
    holder.exec("PRAGMA journal_mode=DELETE");
    // 这个线程在 holder 持读锁时打开连接：切 WAL 拿不到独占锁，日志库留在回滚日志模式，读才会被写锁挡住。
    holder.exec("BEGIN");
    REQUIRE(holder.scalar_int("SELECT COUNT(*) FROM sqlite_master") > 0);
    REQUIRE_EQ(user_dictionary::traditional_variant_choice(user, "tai'wan", "台湾"),
               std::optional<std::string>("台灣"));
    holder.exec("COMMIT");
    REQUIRE_EQ(holder.scalar_int("SELECT COUNT(*) FROM pragma_journal_mode WHERE journal_mode='delete'"), 1);

    holder.exec("BEGIN EXCLUSIVE");
    ULONGLONG read_waited = kBusyWaitBelowMs;
    for (int attempt = 0; attempt < 5; ++attempt)
    {
        const ULONGLONG read_started = GetTickCount64();
        const auto while_locked = user_dictionary::traditional_variant_choice(user, "tai'wan", "台湾");
        read_waited = (std::min)(read_waited, GetTickCount64() - read_started);
        REQUIRE(!while_locked.has_value());
    }

    const ULONGLONG write_waited = ShortestWaitMs(kBusyWaitBelowMs, [&] {
        REQUIRE(!user_dictionary::remember_traditional_variant(user, "tai'wan", "台湾", "臺灣"));
    });
    REQUIRE(write_waited >= kBusyWaitAtLeastMs);
    REQUIRE(write_waited < kBusyWaitBelowMs);
    REQUIRE(read_waited * 2 < write_waited);
    holder.exec("ROLLBACK");

    REQUIRE_EQ(user_dictionary::traditional_variant_choice(user, "tai'wan", "台湾"),
               std::optional<std::string>("台灣"));
}

// 日志库打不开时查不到：所在目录不存在，或路径上是一个不是数据库的文件。
TEST_CASE(TraditionalVariantChoiceLookupReturnsNothingWhenTheJournalCannotBeOpened)
{
    const ScopedTempDirectory directory("msime-variant-choice-lookup-unopenable-");
    const auto missing_directory = directory.path() / "missing";
    REQUIRE(
        !user_dictionary::traditional_variant_choice(test::Utf8(missing_directory / "msime_user.db"), "tai'wan", "台湾")
             .has_value());
    REQUIRE(!std::filesystem::exists(missing_directory));

    const auto garbage_path = directory.path() / "msime_user.db";
    {
        std::ofstream garbage(garbage_path, std::ios::binary);
        garbage << std::string(4096, 'x');
    }
    REQUIRE(!user_dictionary::traditional_variant_choice(test::Utf8(garbage_path), "tai'wan", "台湾").has_value());
}
