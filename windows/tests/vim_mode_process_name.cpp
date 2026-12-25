#include <Windows.h>

#include "Config/HostSettings.h"
#include "Config/PunctuationLock.h"
#include "IPC/Ipc.h"

#include <atomic>
#include <filesystem>
#include <iostream>
#include <string>

namespace
{
using FanyImeHostSettings::Settings;
namespace Field = FanyImeHostSettings::Field;

bool Receive(HostSettingsChannel::Link &link, const Settings &settings, std::uint32_t revision, unsigned connection)
{
    bool posted = false;
    for (const std::wstring &frame : FanyImeHostSettings::Encode(settings, revision))
    {
        wchar_t data[FanyImeHostSettings::PacketChars]{};
        frame.copy(data, frame.size());
        posted = link.Receive(data, connection);
    }
    return posted && HostSettings::Apply(link);
}

int AskInsideTheOddlyNamedProcess()
{
    std::atomic<void *> pipe{&pipe};
    std::atomic<unsigned> connection{1};
    HostSettings::PunctuationLock::Connection lock{pipe, connection};
    HostSettingsChannel::Link link{pipe, connection, lock};
    HostSettings::Bind(&link);

    Settings settings;
    settings.vim_mode_apps = {"gvim.exe"};
    if (!Receive(link, settings, 1, 1))
        return 10;
    if (HostSettings::VimModeEnabled())
        return 11;

    // Disconnected with no readable file: the answer now comes from the settings remembered for the process.
    pipe.store(nullptr);
    if (HostSettings::VimModeEnabled())
        return 12;
    pipe.store(&pipe);
    connection.store(2);
    if (!Receive(link, settings, 2, 2))
        return 13;
    HostSettings::Bind(nullptr);
    return 0;
}

DWORD RunUnderName(const std::filesystem::path &directory, const std::wstring &name)
{
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const std::wstring copy = (directory / name).native();
    if (!CopyFileW(self, copy.c_str(), FALSE))
        return GetLastError() | 0x80000000u;

    std::wstring command = L"\"" + copy + L"\" child";
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(copy.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
                        &startup, &process))
        return GetLastError() | 0x80000000u;
    DWORD code = WAIT_TIMEOUT;
    if (WaitForSingleObject(process.hProcess, 60000) == WAIT_OBJECT_0)
        GetExitCodeProcess(process.hProcess, &code);
    else
        TerminateProcess(process.hProcess, WAIT_TIMEOUT);
    WaitForSingleObject(process.hProcess, 5000);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return code;
}
} // namespace

int wmain(int argc, wchar_t **)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc > 1)
        return AskInsideTheOddlyNamedProcess();

    const auto directory =
        std::filesystem::temp_directory_path() / (L"msime-vim-process-name-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    SetEnvironmentVariableW(L"METASEQUOIA_IME_DATA_DIR", directory.c_str());

    int failures = 0;
    for (const std::wstring &name :
         {std::wstring(L"plain.exe"), std::wstring(L"high-\xD800.exe"), std::wstring(L"low-\xDC00.exe")})
    {
        const DWORD code = RunUnderName(directory, name);
        if (code != 0)
        {
            std::wcerr << L"the host named with code units starting " << name.substr(0, 4) << L" ended with 0x"
                       << std::hex << code << std::dec << L"\n";
            ++failures;
        }
    }
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    return failures == 0 ? 0 : 1;
}
