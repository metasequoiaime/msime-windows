#include "IPC/Ipc.h"
#include "Utils/FanyUtils.h"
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
    const auto directory = std::filesystem::temp_directory_path() /
                           (L"msime-translation-chords-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    SetEnvironmentVariableW(L"METASEQUOIA_IME_DATA_DIR", directory.c_str());
    const auto switchedOn = [&](const char *keys) {
        std::ofstream(directory / L"config.toml", std::ios::trunc) << "[general]\n" << keys;
        Sleep(1100);
        return FanyUtils::ReadConfiguredCandidateTranslationsEnabled();
    };

    Require(switchedOn("english_candidate_translations = true\n"), "only English candidates are translated");
    Require(!switchedOn("candidate_translations = false\nenglish_candidate_translations = false\n"), "both off");
    Require(switchedOn("candidate_translations = true\nenglish_candidate_translations = false\n"),
            "only Chinese candidates are translated");

    namespace Temporary = FanyImeTemporaryJapanese;
    constexpr struct
    {
        bool japanese;
        Temporary::Policy policy;
        const wchar_t *raw;
        bool uiLess, taken;
        const char *scenario;
    } compositions[] = {
        {false, Temporary::Allowed, L"nihao", false, true, "Chinese candidates"},
        {true, Temporary::Allowed | Temporary::Reverse, L"nihon", false, false, "Japanese composition"},
        {true, Temporary::Allowed | Temporary::Reverse, L"Rnihao", false, true,
         "temporary Chinese inside Japanese mode"},
        {false, Temporary::Allowed, L"Rnihon", false, false, "temporary Japanese inside Chinese mode"},
        {false, Temporary::Allowed, L"nihao", true, false, "the Server ignores the keys in a UI-less host"},
    };
    for (const auto &row : compositions)
    {
        Global::HostUiLessMode = row.uiLess;
        const std::wstring raw = row.raw;
        Require(Global::ServerTakesTranslationKeys(row.japanese, row.policy, raw.data(), raw.size()) == row.taken,
                row.scenario);
    }

    std::filesystem::remove_all(directory);
    return failures == 0 ? 0 : 1;
}
