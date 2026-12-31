#include "Config/HostSettings.h"
#include "IPC/Ipc.h"
#include "Key/PunctuationLockPolicy.h"
#include <filesystem>
#include <fstream>
#include <iostream>

namespace
{
int failures = 0;

void Require(bool condition, const char *scenario)
{
    if (!condition)
    {
        std::cerr << scenario << '\n';
        ++failures;
    }
}
} // namespace

int main()
{
    namespace Lock = Global::PunctuationLock;
    auto &mode = Global::hostState.PunctuationLockMode;
    const auto directory =
        std::filesystem::temp_directory_path() / (L"msime-punctuation-lock-" + std::to_wstring(GetCurrentProcessId()));
    const auto config = directory / L"config.toml";
    std::filesystem::create_directories(directory);
    SetEnvironmentVariableW(L"METASEQUOIA_IME_DATA_DIR", directory.c_str());
    const auto write = [&](const char *lock) {
        std::ofstream(config, std::ios::trunc) << "[input]\npunctuation_lock = \"" << lock << "\"\n";
    };
    const auto refreshedFrom = [&](int known) {
        mode.store(known);
        HostSettings::RefreshPunctuationLock();
        return mode.load();
    };

    Require(refreshedFrom(Lock::AlwaysEnglish) == Lock::AlwaysEnglish, "a pushed lock survives a missing config");
    write("follow");
    const HANDLE exclusive = CreateFileW(config.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    Require(refreshedFrom(Lock::AlwaysChinese) == Lock::AlwaysChinese,
            "a pushed lock survives a config that cannot be opened");
    CloseHandle(exclusive);
    Require(refreshedFrom(Lock::AlwaysChinese) == Lock::Follow, "a readable follow releases the lock");
    write("english");
    Require(refreshedFrom(Lock::Follow) == Lock::AlwaysEnglish, "a readable lock is applied");

    Require(Global::LockKeepsAsciiPunctuation(), "English lock covers punctuation that commits a candidate");
    mode.store(Lock::AlwaysChinese);
    Require(!Global::LockKeepsAsciiPunctuation(), "only the English lock keeps the typed key");

    Require(!ShouldResyncPunctuationForLock(false, false), "a follow delivery leaves a manual toggle alone");
    Require(ShouldResyncPunctuationForLock(false, true), "releasing a lock recomputes what it left behind");
    Require(ShouldResyncPunctuationForLock(true, false), "a new lock is applied");

    Require(!PunctuationLockChanged(Lock::AlwaysEnglish, Lock::AlwaysEnglish),
            "an unrelated setting leaves an unchanged lock alone");
    Require(PunctuationLockChanged(Lock::AlwaysEnglish, Lock::AlwaysChinese) &&
                PunctuationLockChanged(Lock::Follow, Lock::AlwaysChinese),
            "switching or releasing a lock is applied");

    Require(ShouldRestoreLockedPunctuation(true, true, false) && ShouldRestoreLockedPunctuation(true, false, true),
            "a locked compartment holding the other value is restored");
    Require(!ShouldRestoreLockedPunctuation(true, true, true), "the locked value is left alone");
    Require(!ShouldRestoreLockedPunctuation(false, true, false), "nothing is restored without a lock");

    std::filesystem::remove_all(directory);
    return failures == 0 ? 0 : 1;
}
