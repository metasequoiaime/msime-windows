#include "tests/includes/test_framework.h"
#include "tests/includes/test_utf8_path.h"

#include "engine/core/data_path.h"
#include "session/dictionary_recovery.h"

#include <sqlite3.h>
#include <windows.h>

#include <filesystem>
#include <fstream>
#include <iterator>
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

TEST_CASE(dictionary_recovery_rebuilds_from_shared_seed_without_deleting_it)
{
    const DataDir dir(L"shared-seed-rebuild");
    const fs::path install_root = dir.path() / L"install-root";
    const fs::path tools_dir = install_root / L"server";
    const fs::path shared_source = install_root / dictionary_recovery::kSharedSeedDirectory /
                                   dictionary_recovery::kSharedDictionarySourceDirectory;
    fs::create_directories(tools_dir);
    fs::create_directories(shared_source);

    // 把真实构建工具及同目录运行时 DLL 拷进假的 <install_root>\server，验证 RecoverMainDictionary 会找同级
    // seed\dictionary_source。
    const fs::path real_tools_dir = ToolsDir();
    fs::copy_file(real_tools_dir / L"MetasequoiaImeDictionaryBuild.exe",
                  tools_dir / L"MetasequoiaImeDictionaryBuild.exe");
    for (const auto &entry : fs::directory_iterator(real_tools_dir))
    {
        if (entry.is_regular_file() && entry.path().extension() == L".dll")
        {
            fs::copy_file(entry.path(), tools_dir / entry.path().filename(), fs::copy_options::overwrite_existing);
        }
    }
    Write(shared_source / L"msime.dump", "MSIME-DB-DUMP 1\n"
                                         "S\tCREATE TABLE tbl_1_h(key TEXT, jp TEXT, value TEXT, weight INTEGER)\n"
                                         "T\ttbl_1_h\tttti\t1\nhou\th\t后\t100\n");
    Write(shared_source / L"english.dump", "MSIME-DB-DUMP 1\nS\tCREATE TABLE words(word TEXT)\n");
    Write(shared_source / L"others.dump", "MSIME-DB-DUMP 1\nS\tCREATE TABLE emoji(value TEXT)\n");
    Write(shared_source / L"dict_japanese.tokens",
          "MSIME-JP-DUMP 1\n0 0 daee2fcff85945a2a6fa128e841e6119dddbc77388c4a8d5f065f11cad9ca62a\n");
    Write(shared_source / L"dict_japanese.connection", "");

    Write(install_root / dictionary_recovery::kSharedSeedDirectory / dictionary_recovery::kSeedVersionFile, "1.0.0");
    const fs::path user_data = dir.path() / L"second-account-data";
    const RecoveryResult result = dictionary_recovery::RecoverMainDictionary(user_data, tools_dir);
    REQUIRE(result == RecoveryResult::Rebuilt);
    REQUIRE(dictionary_recovery::InspectMainDictionary(user_data / L"msime.db") == DictionaryState::Usable);
    REQUIRE(fs::exists(user_data / L"dict_japanese.dat"));
    // 共享种子必须保留给后续账户使用。
    REQUIRE(fs::exists(shared_source / L"msime.dump"));
    // 同版本再次启动不再重建；升级 seed-version 后会用新版共享种子重新生成词库。
    REQUIRE(dictionary_recovery::RecoverMainDictionary(user_data, tools_dir) == RecoveryResult::NotNeeded);
    Write(install_root / dictionary_recovery::kSharedSeedDirectory / dictionary_recovery::kSeedVersionFile, "2.0.0");
    REQUIRE(dictionary_recovery::RecoverMainDictionary(user_data, tools_dir) == RecoveryResult::Rebuilt);
    REQUIRE(dictionary_recovery::RecoverMainDictionary(user_data, tools_dir) == RecoveryResult::NotNeeded);
}

TEST_CASE(ensure_user_data_seeded_populates_missing_files_without_clobbering_user_config)
{
    const DataDir dir(L"user-seed");
    const fs::path install_root = dir.path() / L"install-root";
    const fs::path tools_dir = install_root / L"server";
    const fs::path seed_root = install_root / dictionary_recovery::kSharedSeedDirectory;
    fs::create_directories(tools_dir);
    fs::create_directories(seed_root / L"app_data" / L"assets" / L"settings");
    fs::create_directories(seed_root / L"skins" / L"default" / L"fluent");

    Write(seed_root / dictionary_recovery::kSeedVersionFile, "1.0.0");
    Write(seed_root / L"app_data" / L"config.default.toml",
          "[general]\ncloud_candidates = true\n[input]\nschema = \"quanpin\"\n");
    Write(seed_root / L"app_data" / L"pinyin.txt", "xing\n");
    Write(seed_root / L"app_data" / L"assets" / L"settings" / L"icon.svg", "<svg/>");
    Write(seed_root / L"skins" / L"default" / L"fluent" / L"skin.toml", "schema_version = 1\n");

    const fs::path user_data = dir.path() / L"account-b";
    dictionary_recovery::EnsureUserDataSeeded(user_data, tools_dir);

    REQUIRE(fs::exists(user_data / L"config.default.toml"));
    REQUIRE(fs::exists(user_data / L"config.toml"));
    REQUIRE(fs::exists(user_data / L"pinyin.txt"));
    REQUIRE(fs::exists(user_data / L"assets" / L"settings" / L"icon.svg"));
    REQUIRE(fs::exists(user_data / L"skins" / L"default" / L"fluent" / L"skin.toml"));
    REQUIRE(fs::is_directory(user_data / L"helpcodes" / L"custom"));
    REQUIRE(fs::is_directory(user_data / L"shuangpin" / L"custom"));

    // 二级账户未经过安装器的联网说明页，首次生成的 config.toml 默认关闭 cloud_candidates。
    {
        std::ifstream initial_config(user_data / L"config.toml", std::ios::binary);
        const std::string initial_text((std::istreambuf_iterator<char>(initial_config)),
                                       std::istreambuf_iterator<char>());
        REQUIRE(initial_text.find("cloud_candidates = false") != std::string::npos);
    }

    // 用户改过 config.toml 后，升级到新版 seed-version 时要刷新出厂资源、内置皮肤和 config.default.toml，
    // 但不得覆盖用户自己的 config.toml。
    Write(user_data / L"config.toml", "[input]\nschema = \"shuangpin\"\n");
    Write(seed_root / dictionary_recovery::kSeedVersionFile, "2.0.0");
    Write(seed_root / L"app_data" / L"pinyin.txt", "xing\nyin\n");
    Write(seed_root / L"skins" / L"default" / L"fluent" / L"skin.toml", "schema_version = 2\n");
    Write(seed_root / L"app_data" / L"config.default.toml",
          "[general]\ncloud_candidates = true\n[input]\nschema = \"quanpin\"\npage_size = 7\n");
    dictionary_recovery::EnsureUserDataSeeded(user_data, tools_dir);

    std::ifstream user_config(user_data / L"config.toml", std::ios::binary);
    const std::string user_text((std::istreambuf_iterator<char>(user_config)), std::istreambuf_iterator<char>());
    REQUIRE(user_text.find("shuangpin") != std::string::npos);

    std::ifstream default_config(user_data / L"config.default.toml", std::ios::binary);
    const std::string default_text((std::istreambuf_iterator<char>(default_config)), std::istreambuf_iterator<char>());
    REQUIRE(default_text.find("page_size = 7") != std::string::npos);

    std::ifstream pinyin(user_data / L"pinyin.txt", std::ios::binary);
    const std::string pinyin_text((std::istreambuf_iterator<char>(pinyin)), std::istreambuf_iterator<char>());
    REQUIRE(pinyin_text.find("yin") != std::string::npos);

    std::ifstream skin(user_data / L"skins" / L"default" / L"fluent" / L"skin.toml", std::ios::binary);
    const std::string skin_text((std::istreambuf_iterator<char>(skin)), std::istreambuf_iterator<char>());
    REQUIRE(skin_text.find("schema_version = 2") != std::string::npos);
}
