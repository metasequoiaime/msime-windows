#include "tests/includes/test_config_fixture.h"
#include "tests/includes/test_framework.h"

#include "clipboard/clipboard_history.h"
#include "utils/common_utils.h"

#include <windows.h>

#include <chrono>
#include <future>
#include <string>
#include <thread>

namespace
{
constexpr wchar_t kSharedName[] = L"Local\\MetasequoiaIme.ConfigFile";

std::wstring NameFor(const std::wstring &config_dir)
{
    const test::ScopedEnv env(L"METASEQUOIA_IME_CONFIG_DIR", config_dir);
    return CommonUtils::get_config_file_mutex_name();
}

template <typename Operation> bool WaitsForLock(const std::wstring &name, Operation operation)
{
    const HANDLE mutex = CreateMutexW(nullptr, TRUE, name.c_str());
    test::Check(mutex != nullptr && GetLastError() != ERROR_ALREADY_EXISTS, "cannot take the config lock");
    auto done = std::async(std::launch::async, operation);
    const bool waited = done.wait_for(std::chrono::milliseconds(300)) == std::future_status::timeout;
    ReleaseMutex(mutex);
    const bool succeeded = done.get();
    CloseHandle(mutex);
    test::Check(succeeded, "the operation failed after the lock was released");
    return waited;
}
} // namespace

TEST_CASE(config_lock_name_is_unchanged_without_a_config_dir_override)
{
    REQUIRE(NameFor(L"") == kSharedName);
    REQUIRE(NameFor(L"relative\\config") == kSharedName);
}

TEST_CASE(config_lock_name_is_the_same_for_one_directory_however_it_is_written)
{
    const std::wstring name = NameFor(L"C:\\Msime\\Profile\\config");

    REQUIRE(name != kSharedName);
    REQUIRE(NameFor(L"c:\\msime\\PROFILE\\config") == name);
    REQUIRE(NameFor(L"C:/Msime/Profile/config") == name);
    REQUIRE(NameFor(L"C:\\Msime\\Profile\\config\\") == name);
    REQUIRE(NameFor(L"C:\\Msime\\Profile\\other\\..\\config") == name);
}

TEST_CASE(config_lock_name_differs_between_directories)
{
    REQUIRE(NameFor(L"C:\\Msime\\first") != NameFor(L"C:\\Msime\\second"));
}

TEST_CASE(config_file_and_clipboard_switch_writes_wait_for_the_same_lock)
{
    const test::IsolatedConfig config(L"lock-name");
    config.Load("[general]\n");
    const std::wstring name = CommonUtils::get_config_file_mutex_name();
    REQUIRE(name != kSharedName);

    REQUIRE(WaitsForLock(name, [] { return SetConfiguredDiagnosticLogEnabled(true); }));
    REQUIRE(WaitsForLock(name, [] { return ClipboardHistory::SetEnabled(true); }));
}
