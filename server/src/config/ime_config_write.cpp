// 把设置写回 config.toml（批量、保留格式、先校验再原子替换），并通知 Server 重新加载配置或切换输入方案。
#include "config/ime_config_internal.h"
#include "utils/safe_file.h"
#include <Windows.h>
#include <cwchar>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>
#include "defines/defines.h"
#include "ipc/ipc.h"

using namespace ime_config_detail;

namespace ime_config_detail
{
bool WriteConfiguredValues(const std::vector<ConfigValueUpdate> &updates)
{
    ConfigFileLock lock;
    if (!lock)
        return false;
    const std::optional<std::string> original = SafeFile::ReadWholeFile(GetImeConfigPath());
    if (!original)
        return false;
    std::string text = *original;
    std::string salvaged_against;
    if (!TomlTextIsParseable(text))
    {
        const std::string template_text = ReadFileText(GetImeConfigPath().parent_path() / kConfigTemplateFileName);
        if (!TomlTextIsParseable(template_text))
        {
            return false;
        }
        text = template_text;
        if (NeedsSalvage(*original))
        {
            SalvagedCorruptConfig salvaged = BackUpAndSalvageConfig(*original, template_text);
            if (!salvaged.backed_up)
            {
                return false;
            }
            text = std::move(salvaged.text);
            salvaged_against = template_text;
        }
    }

    for (const auto &update : updates)
    {
        // 所有凭证写入都经过这里，在此统一加密，不必让每个 setter 各自记得。
        const auto value = ProtectCredentialLiteral(update.key, update.value);
        if (!value)
            return false;
        if (!ReplaceTomlValuePreservingFormatting(text, update.section, update.key, *value) &&
            !InsertTomlValuePreservingFormatting(text, update.section, update.key, *value))
        {
            return false;
        }
    }

    try
    {
        (void)toml::parse(text);
    }
    catch (const toml::parse_error &)
    {
        return false;
    }

    // Write a temp file and rename it so a crash can never leave the user with a truncated config. This only makes the
    // directory entry swap atomic: there is no FlushFileBuffers, so a power loss can still lose the contents.
    if (!SafeFile::ReplaceFileText(GetImeConfigPath(), text))
    {
        return false;
    }

    if (salvaged_against.empty())
    {
        RememberConfigWrite(*original, text);
    }
    else
    {
        SafeFile::ReplaceFileText(GetImeConfigPath().parent_path() / kConfigBaselineFileName, salvaged_against);
    }
    AnnounceConfigWrite();
    return true;
}

bool WriteConfiguredValue(const std::string &section, const std::string &key, const std::string &replacement)
{
    return WriteConfiguredValues({{section, key, replacement}});
}
} // namespace ime_config_detail

namespace
{
HWND FindImeServerCandidateWindow()
{
    // Candidate, tray menu, and floating toolbar share the same class. FindWindow
    // without a title often hits the toolbar, which does not apply config.
    if (const HWND hwnd = FindWindowW(L"metasequoiaime_windows", L"metaseuqoiaimecandwnd"))
    {
        return hwnd;
    }
    return FindWindowW(L"metasequoiaime_windows", nullptr);
}

bool SendAuxConfigNotification(const wchar_t *message)
{
    // 这条通知只是「尽快处理一下」的提示，不是配置本身的载体：配置已经落在 config.toml 里，
    // 服务端监视着文件变化，会独立地把它捡起来。所以这里拿不到管道就直接放弃，不做重试，
    // 让瞬时被占用的情况自然收敛到下一次文件变化检查，而不是在客户端堆阻塞逻辑。
    const std::wstring auxPipeName = FanyImeIpc::BuildSessionPipeName(FANY_IME_AUX_NAMED_PIPE);
    constexpr DWORD kPipeClientFlags = SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION;
    HANDLE pipe = CreateFileW(auxPipeName.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, kPipeClientFlags, nullptr);
    if (pipe == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY && WaitNamedPipeW(auxPipeName.c_str(), 200))
    {
        pipe = CreateFileW(auxPipeName.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, kPipeClientFlags, nullptr);
    }
    if (pipe == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    if (!FanyImeIpc::VerifyPipePeerProcess(pipe, true, L"MetasequoiaImeServer.exe"))
    {
        CloseHandle(pipe);
        return false;
    }

    DWORD bytesWritten = 0;
    const DWORD byteCount = static_cast<DWORD>(wcslen(message) * sizeof(wchar_t));
    const bool sent = WriteFile(pipe, message, byteCount, &bytesWritten, nullptr) != FALSE && bytesWritten == byteCount;
    CloseHandle(pipe);
    return sent;
}
} // namespace

namespace ime_config_detail
{
void NotifyImeServer(UINT windowMessage, const wchar_t *auxMessage, WPARAM wParam)
{
    const HWND hwnd = FindImeServerCandidateWindow();
    DWORD serverProcessId = 0;
    if (hwnd)
    {
        GetWindowThreadProcessId(hwnd, &serverProcessId);
    }

    if (serverProcessId == GetCurrentProcessId())
    {
        PostMessageW(hwnd, windowMessage, wParam, 0);
        return;
    }

    // MetasequoiaImeServer runs with uiAccess while the standalone Settings
    // process does not. Cross-process WM_USER delivery can therefore be
    // rejected by UIPI. The session-less Aux pipe is already the supported
    // cross-integrity control path; use it for config invalidation as well.
    if (!SendAuxConfigNotification(auxMessage) && hwnd)
    {
        // Retain the old route as a best-effort fallback. The Server's periodic
        // file watcher remains the final recovery path if both transports are
        // temporarily unavailable during startup.
        PostMessageW(hwnd, windowMessage, wParam, 0);
    }
}
} // namespace ime_config_detail

void NotifyImeServerConfigChanged()
{
    NotifyImeServer(WM_APPLY_IME_CONFIG, L"ConfigChanged");
}

void NotifyImeServerCandidateSkinRefresh()
{
    NotifyImeServer(WM_APPLY_IME_CONFIG, L"CandidateSkinRefresh", 1);
}

void NotifyImeServerInputSchemeChanged()
{
    NotifyImeServer(WM_APPLY_IME_INPUT_SCHEME, L"InputSchemeChanged");
}

bool NotifyImeServerRestart()
{
    // No window message carries a restart, so there is no PostMessage fallback
    // here: if the Aux pipe is unavailable the Server is not running anyway, and
    // the caller reports that instead of silently doing nothing.
    return SendAuxConfigNotification(L"RestartServer");
}

bool NotifyImeServerStopForBackup()
{
    // Same transport as RestartServer. Unlike a restart this is not recoverable by
    // polling: if the pipe is unavailable the caller decides whether the Server is
    // already gone or the import has to fail without writing anything.
    return SendAuxConfigNotification(L"StopServerForBackup");
}
