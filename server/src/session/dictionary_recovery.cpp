#include "session/dictionary_recovery.h"

#include "engine/core/data_path.h"

#include <sqlite3.h>
#include <windows.h>

#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace dictionary_recovery
{
namespace
{
constexpr wchar_t kBuildTool[] = L"MetasequoiaImeDictionaryBuild.exe";
constexpr wchar_t kReplayTool[] = L"MetasequoiaImeDictionaryReplay.exe";
// 正常十几秒，慢的机械盘约一分钟。超过这个时间按卡死处理，不能让输入法一直起不来。
constexpr DWORD kToolTimeoutMs = 10 * 60 * 1000;

bool IsFile(const fs::path &path)
{
    std::error_code error;
    return fs::is_regular_file(path, error);
}

bool RunTool(const fs::path &executable, const std::wstring &arguments)
{
    std::wstring command = L"\"" + executable.wstring() + L"\" " + arguments;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
                        &startup, &process))
    {
        return false;
    }
    CloseHandle(process.hThread);
    if (WaitForSingleObject(process.hProcess, kToolTimeoutMs) != WAIT_OBJECT_0)
    {
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, 5000);
    }
    DWORD exit_code = 1;
    const bool ok = GetExitCodeProcess(process.hProcess, &exit_code) && exit_code == 0;
    CloseHandle(process.hProcess);
    return ok;
}

// 旧库的 WAL 不能留给新库：SQLite 会把里面的页写进新文件。
bool RemoveSidecars(const fs::path &data_dir)
{
    for (const wchar_t *database : {L"msime.db", L"english.db", L"others.db"})
    {
        for (const wchar_t *suffix : {L"-wal", L"-shm", L"-journal"})
        {
            std::error_code error;
            fs::remove(data_dir / (std::wstring(database) + suffix), error);
            if (error)
                return false;
        }
    }
    return true;
}
void CopyMissingTree(const fs::path &source_root, const fs::path &target_root)
{
    std::error_code error;
    if (!fs::is_directory(source_root, error))
        return;
    fs::create_directories(target_root, error);
    if (error)
        return;
    for (fs::recursive_directory_iterator it(source_root, fs::directory_options::skip_permission_denied, error), end;
         !error && it != end; it.increment(error))
    {
        const fs::path relative = fs::relative(it->path(), source_root, error);
        if (error || relative.empty())
        {
            error.clear();
            continue;
        }
        const fs::path destination = target_root / relative;
        if (it->is_directory(error))
        {
            error.clear();
            fs::create_directories(destination, error);
            error.clear();
            continue;
        }
        if (!it->is_regular_file(error))
        {
            error.clear();
            continue;
        }
        error.clear();
        if (fs::exists(destination, error) || error)
        {
            error.clear();
            continue;
        }
        fs::create_directories(destination.parent_path(), error);
        error.clear();
        fs::copy_file(it->path(), destination, fs::copy_options::skip_existing, error);
        error.clear();
    }
}

bool FilesHaveSameSizeAndTimestamp(const fs::path &left, const fs::path &right)
{
    std::error_code error;
    const auto left_size = fs::file_size(left, error);
    if (error)
        return false;
    const auto right_size = fs::file_size(right, error);
    if (error || left_size != right_size)
        return false;
    const auto left_time = fs::last_write_time(left, error);
    if (error)
        return false;
    const auto right_time = fs::last_write_time(right, error);
    return !error && left_time == right_time;
}

fs::path SharedSeedRoot(const fs::path &tools_dir)
{
    if (tools_dir.empty())
        return {};
    const fs::path install_root = tools_dir.parent_path();
    if (install_root.empty())
        return {};
    return install_root / kSharedSeedDirectory;
}
} // namespace

void EnsureUserDataSeeded(const fs::path &data_dir, const fs::path &tools_dir)
{
    if (data_dir.empty())
        return;
    const fs::path seed_root = SharedSeedRoot(tools_dir);
    std::error_code error;
    if (seed_root.empty() || !fs::is_directory(seed_root, error))
        return;

    fs::create_directories(data_dir, error);
    fs::create_directories(data_dir / L"helpcodes" / L"custom", error);
    fs::create_directories(data_dir / L"shuangpin" / L"custom", error);

    const fs::path app_data_seed = seed_root / L"app_data";
    CopyMissingTree(app_data_seed, data_dir);
    CopyMissingTree(seed_root / L"skins", data_dir / L"skins");

    const fs::path seeded_default = app_data_seed / L"config.default.toml";
    if (IsFile(seeded_default))
    {
        const fs::path target_default = data_dir / L"config.default.toml";
        if (!IsFile(target_default) || !FilesHaveSameSizeAndTimestamp(seeded_default, target_default))
        {
            error.clear();
            fs::copy_file(seeded_default, target_default, fs::copy_options::overwrite_existing, error);
        }
        const fs::path target_config = data_dir / L"config.toml";
        if (!IsFile(target_config))
        {
            error.clear();
            fs::copy_file(seeded_default, target_config, fs::copy_options::skip_existing, error);
        }
    }
}

DictionaryState InspectMainDictionary(const fs::path &database)
{
    std::error_code error;
    const bool exists = fs::exists(database, error);
    if (error)
        return DictionaryState::Unreadable;
    if (!exists)
        return DictionaryState::Unusable;

    sqlite3 *db = nullptr;
    sqlite3_stmt *statement = nullptr;
    int status = sqlite3_open_v2(metasequoia::path_to_utf8(database).c_str(), &db, SQLITE_OPEN_READONLY, nullptr);
    if (status == SQLITE_OK)
    {
        sqlite3_busy_timeout(db, 1000);
        status =
            sqlite3_prepare_v2(db, "SELECT 1 FROM sqlite_master WHERE type='table' AND name GLOB 'tbl_1_*' LIMIT 1", -1,
                               &statement, nullptr);
    }
    if (status == SQLITE_OK)
        status = sqlite3_step(statement);
    sqlite3_finalize(statement);
    sqlite3_close(db);

    // 扩展错误码的低 8 位是主错误码。
    switch (status & 0xFF)
    {
    case SQLITE_ROW:
    // 正被别的进程写着：说明它是个活的库。
    case SQLITE_BUSY:
    case SQLITE_LOCKED:
        return DictionaryState::Usable;
    case SQLITE_DONE:
    case SQLITE_CORRUPT:
    case SQLITE_NOTADB:
        return DictionaryState::Unusable;
    default:
        return DictionaryState::Unreadable;
    }
}

RecoveryResult RecoverMainDictionary(const fs::path &data_dir, const fs::path &tools_dir)
{
    const fs::path database = data_dir / L"msime.db";
    switch (InspectMainDictionary(database))
    {
    case DictionaryState::Usable:
        return RecoveryResult::NotNeeded;
    case DictionaryState::Unreadable:
        return RecoveryResult::Unreadable;
    case DictionaryState::Unusable:
        break;
    }

    const fs::path kept_source = data_dir / kKeptSourceDirectory;
    const fs::path shared_source = SharedSeedRoot(tools_dir) / kSharedDictionarySourceDirectory;
    const fs::path build_tool = tools_dir / kBuildTool;
    if (!IsFile(build_tool))
        return RecoveryResult::ToolMissing;

    bool remove_source_after_build = false;
    fs::path source;
    if (IsFile(kept_source / L"msime.dump"))
    {
        source = kept_source;
        remove_source_after_build = true;
    }
    else if (!shared_source.empty() && IsFile(shared_source / L"msime.dump"))
    {
        source = shared_source;
    }
    else
    {
        return RecoveryResult::NoSource;
    }

    std::error_code dir_error;
    fs::create_directories(data_dir / L"logs", dir_error);

    // 生成程序先建 .building、整套成功才替换，失败不会动现有文件；原因由它自己写进日志。
    if (!RemoveSidecars(data_dir) ||
        !RunTool(build_tool, L"--source \"" + source.wstring() + L"\" --data-dir \"" + data_dir.wstring() +
                                 L"\" --log \"" + (data_dir / L"logs" / L"dictionary-build.log").wstring() + L"\"") ||
        InspectMainDictionary(database) != DictionaryState::Usable)
    {
        return RecoveryResult::Failed;
    }

    // 新词库里没有用户的自造词和词频，从用户日志写回来。回放失败不影响出厂词库可用，日志本身也还在。
    if (IsFile(data_dir / L"msime_user.db"))
        (void)RunTool(tools_dir / kReplayTool, L"--data-dir \"" + data_dir.wstring() + L"\"");

    if (remove_source_after_build)
    {
        std::error_code ignored;
        fs::remove_all(source, ignored);
    }
    return RecoveryResult::Rebuilt;
}

std::wstring DescribeForUser(RecoveryResult result, const fs::path &data_dir)
{
    const std::wstring symptom = L"水杉输入法的词库不可用，现在打字只会出很少的候选。\n\n";
    switch (result)
    {
    case RecoveryResult::NotNeeded:
    case RecoveryResult::Rebuilt:
        return {};
    case RecoveryResult::ToolMissing:
        return symptom +
               L"词库生成程序不见了，多半是被安全软件隔离或删除。请先在安全软件里恢复并放行下面这个文件，"
               L"再重启电脑，输入法会自动重新生成词库；仍然如此就重新运行完整安装包。"
               L"不先放行，重新安装也可能再次失败。\n\n" +
               (ExecutableDirectory() / kBuildTool).wstring();
    case RecoveryResult::NoSource:
        return symptom + L"词库文件缺失或已损坏。请重新运行完整安装包，安装时会重新生成词库；"
                         L"自造词、词频和设置都会保留。";
    case RecoveryResult::Failed:
        return symptom +
               L"刚才尝试重新生成词库，没有成功。常见原因是磁盘空间不足（约需 350 MB），"
               L"或词库生成程序被安全软件拦截。\n\n处理后重启电脑会自动再试，也可以重新运行完整安装包。"
               L"失败原因记录在：\n" +
               (data_dir / L"logs" / L"dictionary-build.log").wstring();
    case RecoveryResult::Unreadable:
        return symptom +
               L"词库文件还在，但打不开，可能是没有访问权限或磁盘出错。请重启电脑再试，"
               L"仍然如此就重新运行完整安装包。\n\n词库文件：\n" +
               (data_dir / L"msime.db").wstring();
    }
    return {};
}

fs::path ExecutableDirectory()
{
    std::vector<wchar_t> buffer(32768);
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    return length == 0 || length >= buffer.size() ? fs::path() : fs::path(buffer.data()).parent_path();
}
} // namespace dictionary_recovery
