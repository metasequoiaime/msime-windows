#include "tests/includes/test_framework.h"
#include "tests/includes/test_utf8_path.h"

#include "engine/core/data_path.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include "utils/common_utils.h"

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace
{
constexpr const wchar_t *kChineseDirectory = L"陆傲天";
} // namespace

// Narrow strings in this repo are UTF-8, but std::filesystem converts narrow strings through the
// system ANSI code page. The two only agree on ASCII, so every path that crosses the narrow boundary
// has to go through these helpers. This pins that difference down so the reason the helpers exist
// stays visible: path::string() does not merely mangle a Chinese path, it throws.
TEST_CASE(filesystem_narrow_conversions_are_utf8_not_ansi)
{
    const std::filesystem::path path = std::filesystem::path(LR"(C:\tmp)") / kChineseDirectory / L"msime_user.db";

    // 陆 U+9646, 傲 U+50B2, 天 U+5929 in UTF-8.
    const std::string expected = "C:\\tmp\\\xE9\x99\x86\xE5\x82\xB2\xE5\xA4\xA9\\msime_user.db";
    REQUIRE_EQ(test::Utf8(path), expected);

    // The round trip has to be lossless, otherwise a path handed to an engine API cannot come back.
    REQUIRE_EQ(metasequoia::path_from_utf8(test::Utf8(path).c_str()), path);

    // path::string() is not an alternative spelling of the above: it either produces different bytes
    // or, on a code page that cannot represent the characters at all, throws. Both are failures, and
    // a throw here is what fastfailed the replay tool during upgrades.
    bool matched_utf8 = false;
    try
    {
        matched_utf8 = (path.string() == expected);
    }
    catch (const std::exception &)
    {
        matched_utf8 = false;
    }
    if (GetACP() != CP_UTF8)
    {
        REQUIRE(!matched_utf8);
    }
}

// The journal API is the one the replay tool drives, and it takes its paths as UTF-8. Exercised
// in-process here so a regression in the library is caught even if the tool around it is fine.
TEST_CASE(user_dictionary_journal_round_trips_under_non_ascii_path)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = test::TempRoot() / (L"msime-journal-test-" + std::to_wstring(GetCurrentProcessId()));

    std::error_code ec;
    fs::remove_all(unique_root, ec);

    const fs::path data_dir = unique_root / kChineseDirectory / L"metasequoiaime";
    fs::create_directories(data_dir, ec);
    REQUIRE(!ec);

    const std::string user_db = test::Utf8(data_dir / L"msime_user.db");
    REQUIRE(user_dictionary::ensure_user_database(user_db));
    REQUIRE(fs::exists(data_dir / L"msime_user.db"));

    // Opening the database it just created must work through the same UTF-8 spelling.
    REQUIRE(user_dictionary::ensure_user_database(user_db));

    fs::remove_all(unique_root, ec);
}

namespace
{
bool PathHasExplicitAceForSid(const std::filesystem::path &path, PSID sid)
{
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr,
                              &sd) != ERROR_SUCCESS)
    {
        return false;
    }
    bool found = false;
    ACL_SIZE_INFORMATION info{};
    if (dacl && GetAclInformation(dacl, &info, sizeof(info), AclSizeInformation))
    {
        for (DWORD i = 0; i < info.AceCount && !found; ++i)
        {
            void *raw = nullptr;
            if (!GetAce(dacl, i, &raw))
                continue;
            const auto *header = static_cast<const ACE_HEADER *>(raw);
            if (header->AceType != ACCESS_ALLOWED_ACE_TYPE || (header->AceFlags & INHERITED_ACE) != 0)
                continue;
            const auto *ace = static_cast<const ACCESS_ALLOWED_ACE *>(raw);
            found = EqualSid(const_cast<DWORD *>(&ace->SidStart), sid) != FALSE;
        }
    }
    LocalFree(sd);
    return found;
}

bool GrantExplicitUsersAce(const std::filesystem::path &path, PSID users_sid)
{
    PACL old_dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &old_dacl,
                              nullptr, &sd) != ERROR_SUCCESS)
    {
        return false;
    }
    EXPLICIT_ACCESSW grant{};
    grant.grfAccessPermissions = FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE;
    grant.grfAccessMode = GRANT_ACCESS;
    grant.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    grant.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    grant.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    grant.Trustee.ptstrName = static_cast<LPWSTR>(users_sid);
    PACL new_dacl = nullptr;
    bool ok = false;
    if (SetEntriesInAclW(1, &grant, old_dacl, &new_dacl) == ERROR_SUCCESS)
    {
        ok = SetNamedSecurityInfoW(const_cast<wchar_t *>(path.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                   nullptr, nullptr, new_dacl, nullptr) == ERROR_SUCCESS;
        LocalFree(new_dacl);
    }
    LocalFree(sd);
    return ok;
}

bool CreateTestJunction(const std::filesystem::path &link, const std::filesystem::path &target)
{
    std::wstring command = L"cmd.exe /c mklink /J \"" + link.wstring() + L"\" \"" + target.wstring() + L"\"";
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                        &process))
    {
        return false;
    }
    WaitForSingleObject(process.hProcess, 10000);
    DWORD exit_code = 1;
    GetExitCodeProcess(process.hProcess, &exit_code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return exit_code == 0;
}
} // namespace

TEST_CASE(ensure_ime_data_writable_revokes_explicit_users_ace_and_skips_junctions)
{
    namespace fs = std::filesystem;
    const fs::path root = test::TempRoot() / (L"msime-acl-test-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(root, ec);

    const fs::path data_dir = root / L"data";
    const fs::path external_dir = root / L"external";
    const fs::path junction_dir = root / L"junction";
    fs::create_directories(data_dir, ec);
    fs::create_directories(external_dir, ec);
    REQUIRE(!ec);

    PSID users_sid = nullptr;
    REQUIRE(ConvertStringSidToSidW(L"S-1-5-32-545", &users_sid) != FALSE);
    REQUIRE(GrantExplicitUsersAce(data_dir, users_sid));
    REQUIRE(PathHasExplicitAceForSid(data_dir, users_sid));
    REQUIRE(GrantExplicitUsersAce(external_dir, users_sid));
    REQUIRE(PathHasExplicitAceForSid(external_dir, users_sid));
    REQUIRE(CreateTestJunction(junction_dir, external_dir));

    std::wstring prev_buf(32768, L'\0');
    const DWORD prev_len = GetEnvironmentVariableW(L"METASEQUOIA_IME_CONFIG_DIR", prev_buf.data(), 32768);
    const bool had_prev = prev_len > 0 && prev_len < 32768;
    if (had_prev)
        prev_buf.resize(prev_len);

    // 真实目录：撤销旧版显式 BUILTIN\Users 授权，改为仅向当前账户授权。
    REQUIRE(SetEnvironmentVariableW(L"METASEQUOIA_IME_CONFIG_DIR", data_dir.c_str()) != FALSE);
    CommonUtils::ensure_ime_data_writable();
    REQUIRE(!PathHasExplicitAceForSid(data_dir, users_sid));

    // 目录联接：拒绝跟踪重解析点，不能修改联接目标目录的 ACL。
    REQUIRE(SetEnvironmentVariableW(L"METASEQUOIA_IME_CONFIG_DIR", junction_dir.c_str()) != FALSE);
    CommonUtils::ensure_ime_data_writable();
    REQUIRE(PathHasExplicitAceForSid(external_dir, users_sid));

    SetEnvironmentVariableW(L"METASEQUOIA_IME_CONFIG_DIR", had_prev ? prev_buf.c_str() : nullptr);
    RemoveDirectoryW(junction_dir.c_str());
    LocalFree(users_sid);
    fs::remove_all(root, ec);
}
