#include "tests/includes/test_framework.h"
#include "tests/includes/test_utf8_path.h"

#include "engine/core/data_path.h"
#include "session/dictionary_recovery.h"

#include <sqlite3.h>
#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace
{
namespace fs = std::filesystem;
using dictionary_recovery::DictionaryState;
using dictionary_recovery::RecoveryResult;

class DataDir
{
  public:
    // 路径带中文：用户目录常常如此，工具的命令行和 SQLite 的 UTF-8 路径都要经得住。
    explicit DataDir(const wchar_t *name)
        : path_(test::TempRoot() / (L"msime-recovery-" + std::to_wstring(GetCurrentProcessId())) / L"用户 目录" / name)
    {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
        fs::create_directories(path_);
    }

    ~DataDir()
    {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }

    const fs::path &path() const
    {
        return path_;
    }

  private:
    fs::path path_;
};

void Write(const fs::path &path, const std::string &content)
{
    std::ofstream output(path, std::ios::binary);
    output << content;
    REQUIRE(static_cast<bool>(output));
}

void Execute(const fs::path &path, const char *sql)
{
    sqlite3 *db = nullptr;
    REQUIRE_EQ(sqlite3_open(test::Utf8(path).c_str(), &db), SQLITE_OK);
    const int status = sqlite3_exec(db, sql, nullptr, nullptr, nullptr);
    sqlite3_close(db);
    REQUIRE_EQ(status, SQLITE_OK);
}

// 最小的一套文本源，格式见 scripts/pack-dictionary-source.py。
fs::path KeepSource(const fs::path &data_dir)
{
    const fs::path source = data_dir / dictionary_recovery::kKeptSourceDirectory;
    fs::create_directories(source);
    Write(source / L"msime.dump", "MSIME-DB-DUMP 1\n"
                                  "S\tCREATE TABLE tbl_1_h(key TEXT, jp TEXT, value TEXT, weight INTEGER)\n"
                                  "T\ttbl_1_h\tttti\t1\nhou\th\t后\t100\n");
    Write(source / L"english.dump", "MSIME-DB-DUMP 1\nS\tCREATE TABLE words(word TEXT)\n");
    Write(source / L"others.dump", "MSIME-DB-DUMP 1\nS\tCREATE TABLE emoji(value TEXT)\n");
    // 空模型：56 字节的文件头加上它的 SHA-256。
    Write(source / L"dict_japanese.tokens",
          "MSIME-JP-DUMP 1\n0 0 daee2fcff85945a2a6fa128e841e6119dddbc77388c4a8d5f065f11cad9ca62a\n");
    Write(source / L"dict_japanese.connection", "");
    return source;
}

fs::path ToolsDir()
{
    return metasequoia::path_from_utf8(MSIME_DICTIONARY_REPLAY_EXE).parent_path();
}
} // namespace

TEST_CASE(dictionary_recovery_tells_a_usable_dictionary_from_an_empty_or_damaged_one)
{
    const DataDir dir(L"inspect");
    const fs::path database = dir.path() / L"msime.db";
    REQUIRE(dictionary_recovery::InspectMainDictionary(database) == DictionaryState::Unusable);
    REQUIRE(!fs::exists(database));

    // 旧版引擎打开缺失的词库时建出来的空库。
    Write(database, "");
    REQUIRE(dictionary_recovery::InspectMainDictionary(database) == DictionaryState::Unusable);

    Write(database, std::string(8192, 'x'));
    REQUIRE(dictionary_recovery::InspectMainDictionary(database) == DictionaryState::Unusable);

    fs::remove(database);
    Execute(database, "CREATE TABLE tbl_1_h(key TEXT, jp TEXT, value TEXT, weight INTEGER)");
    REQUIRE(dictionary_recovery::InspectMainDictionary(database) == DictionaryState::Usable);
}

TEST_CASE(dictionary_recovery_never_rebuilds_over_a_dictionary_it_cannot_open)
{
    const DataDir dir(L"unreadable");
    const fs::path database = dir.path() / L"msime.db";
    Execute(database, "CREATE TABLE tbl_1_h(key TEXT, jp TEXT, value TEXT, weight INTEGER)");
    const fs::path source = KeepSource(dir.path());
    const HANDLE exclusive =
        CreateFileW(database.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(exclusive != INVALID_HANDLE_VALUE);
    const RecoveryResult result = dictionary_recovery::RecoverMainDictionary(dir.path(), ToolsDir());
    CloseHandle(exclusive);
    REQUIRE(result == RecoveryResult::Unreadable);
    REQUIRE(fs::exists(source));
    REQUIRE(!dictionary_recovery::DescribeForUser(result, dir.path()).empty());
}

TEST_CASE(dictionary_recovery_rebuilds_from_the_source_the_installer_kept)
{
    const DataDir dir(L"rebuild");
    const fs::path database = dir.path() / L"msime.db";
    Write(database, "");
    Write(dir.path() / L"msime.db-wal", "stale");
    const fs::path source = KeepSource(dir.path());

    const RecoveryResult result = dictionary_recovery::RecoverMainDictionary(dir.path(), ToolsDir());
    REQUIRE(result == RecoveryResult::Rebuilt);
    REQUIRE(dictionary_recovery::InspectMainDictionary(database) == DictionaryState::Usable);
    REQUIRE(fs::exists(dir.path() / L"dict_japanese.dat"));
    REQUIRE(!fs::exists(dir.path() / L"msime.db-wal"));
    REQUIRE(!fs::exists(source));
    REQUIRE(dictionary_recovery::DescribeForUser(result, dir.path()).empty());
    REQUIRE(dictionary_recovery::RecoverMainDictionary(dir.path(), ToolsDir()) == RecoveryResult::NotNeeded);
}

TEST_CASE(dictionary_recovery_reports_what_it_cannot_repair)
{
    const DataDir dir(L"failed");
    RecoveryResult result = dictionary_recovery::RecoverMainDictionary(dir.path(), ToolsDir());
    REQUIRE(result == RecoveryResult::NoSource);
    REQUIRE(!dictionary_recovery::DescribeForUser(result, dir.path()).empty());

    // 生成程序被隔离：不管有没有文本源，都要点名是哪个文件，不能只叫用户重装。
    const fs::path no_tools = dir.path() / L"no-tools";
    REQUIRE(dictionary_recovery::RecoverMainDictionary(dir.path(), no_tools) == RecoveryResult::ToolMissing);
    const fs::path source = KeepSource(dir.path());
    result = dictionary_recovery::RecoverMainDictionary(dir.path(), no_tools);
    REQUIRE(result == RecoveryResult::ToolMissing);
    REQUIRE(fs::exists(source));
    REQUIRE(dictionary_recovery::DescribeForUser(result, dir.path()).find(L"MetasequoiaImeDictionaryBuild.exe") !=
            std::wstring::npos);

    // 文本源残缺：重建失败，文本源留着下次再试。
    fs::remove(source / L"others.dump");
    result = dictionary_recovery::RecoverMainDictionary(dir.path(), ToolsDir());
    REQUIRE(result == RecoveryResult::Failed);
    REQUIRE(fs::exists(source));
    REQUIRE(!fs::exists(dir.path() / L"msime.db"));
    REQUIRE(!dictionary_recovery::DescribeForUser(result, dir.path()).empty());
}
