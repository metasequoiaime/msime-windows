#include "model_file_placement.h"

#include <RestartManager.h>

#include <cstring>
#include <memory>
#include <vector>

#pragma comment(lib, "rstrtmgr.lib")

namespace model_file
{
namespace
{
// FILE_RENAME_INFO 的扩展形式，SDK 只在较新的 _WIN32_WINNT 下声明这些常量。
constexpr auto kFileRenameInfoEx = static_cast<FILE_INFO_BY_HANDLE_CLASS>(22);
constexpr DWORD kReplaceIfExists = 0x1;
constexpr DWORD kPosixSemantics = 0x2;

// POSIX 语义的改名一步换掉仍被打开的目标。FAT32 之类不支持它，由调用方退回 MoveFileExW。
bool PosixRename(const std::filesystem::path &source, const std::filesystem::path &target)
{
    const HANDLE handle =
        CreateFileW(source.c_str(), DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    const std::wstring name = std::filesystem::absolute(target).wstring();
    const size_t name_bytes = name.size() * sizeof(wchar_t);
    std::vector<std::byte> buffer(sizeof(FILE_RENAME_INFO) + name_bytes);
    auto *info = reinterpret_cast<FILE_RENAME_INFO *>(buffer.data());
    info->ReplaceIfExists = 0;
    const DWORD flags = kReplaceIfExists | kPosixSemantics;
    std::memcpy(buffer.data(), &flags, sizeof(flags));
    info->FileNameLength = static_cast<DWORD>(name_bytes);
    std::memcpy(info->FileName, name.c_str(), name_bytes);
    const BOOL renamed = SetFileInformationByHandle(handle, kFileRenameInfoEx, info, static_cast<DWORD>(buffer.size()));
    CloseHandle(handle);
    return renamed != FALSE;
}
} // namespace

DWORD Replace(const std::filesystem::path &source, const std::filesystem::path &target)
{
    if (PosixRename(source, target) || MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
        return ERROR_SUCCESS;
    return GetLastError();
}

std::string HoldersOf(const std::filesystem::path &file)
{
    DWORD session = 0;
    WCHAR session_key[CCH_RM_SESSION_KEY + 1]{};
    if (RmStartSession(&session, 0, session_key) != ERROR_SUCCESS)
        return {};
    const std::unique_ptr<DWORD, void (*)(DWORD *)> end(&session, [](DWORD *id) { RmEndSession(*id); });
    const std::wstring path = file.wstring();
    LPCWSTR resources[] = {path.c_str()};
    if (RmRegisterResources(session, 1, resources, 0, nullptr, 0, nullptr) != ERROR_SUCCESS)
        return {};
    UINT needed = 0;
    UINT count = 8;
    std::vector<RM_PROCESS_INFO> processes(count);
    DWORD reasons = RmRebootReasonNone;
    if (RmGetList(session, &needed, &count, processes.data(), &reasons) != ERROR_SUCCESS)
        return {};
    std::string names;
    for (UINT i = 0; i < count; ++i)
    {
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processes[i].Process.dwProcessId);
        WCHAR image[MAX_PATH]{};
        DWORD length = MAX_PATH;
        std::filesystem::path name = processes[i].strAppName;
        if (process != nullptr)
        {
            if (QueryFullProcessImageNameW(process, 0, image, &length))
                name = std::filesystem::path(image).filename();
            CloseHandle(process);
        }
        if (!names.empty())
            names += "、";
        names += name.u8string();
    }
    return names;
}

} // namespace model_file
