#include "IPC/Ipc.h"
#include "Key/CapsLockPunctuationPolicy.h"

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
    namespace Manual = FanyImeManualPunctuation;
    namespace Lock = Global::PunctuationLock;

    constexpr struct
    {
        bool imeOpen, capsLock, englishCandidates, japanese, prefersChinese, chinese;
        const char *scenario;
    } followed[] = {
        {true, false, false, false, true, true, "Chinese mode follows with Chinese punctuation"},
        {true, false, false, false, false, false, "a picked ASCII punctuation is kept"},
        {false, false, false, false, true, false, "English mode stays ASCII"},
        {true, true, false, false, true, false, "Caps Lock stays ASCII"},
        {true, false, true, false, true, false, "English candidates stay ASCII"},
        {true, false, false, true, false, true, "Japanese ignores the Chinese-mode choice"},
    };
    for (const auto &row : followed)
    {
        const BOOL open = Global::PreferredPunctuationOpen(row.imeOpen, row.capsLock, row.englishCandidates,
                                                           row.japanese, row.prefersChinese);
        Require((open != FALSE) == row.chinese, row.scenario);
    }

    Global::hostState.ManualPunctuation.Pick(false);
    Require(Global::ResolveFollowedPunctuationOpen(TRUE, false) == FALSE,
            "switching modes brings the picked ASCII back");
    Global::hostState.PunctuationLockMode.store(Lock::AlwaysChinese);
    Require(Global::ResolveFollowedPunctuationOpen(TRUE, false) == TRUE, "a configured lock wins over the choice");

    constexpr struct
    {
        bool imeOpen, capsLock, englishCandidates, japanese, remembered;
        const char *scenario;
    } toggles[] = {
        {true, false, false, false, true, "a toggle in the Chinese state is remembered"},
        {false, false, false, false, false, "a toggle in English mode is not"},
        {true, true, false, false, false, "a toggle under Caps Lock is not"},
        {true, false, true, false, false, "a toggle with English candidates is not"},
        {true, false, false, true, false, "a toggle in Japanese is not"},
    };
    for (const auto &row : toggles)
    {
        Require(IsChinesePunctuationState(row.imeOpen, row.capsLock, row.englishCandidates, row.japanese) ==
                    row.remembered,
                row.scenario);
    }

    Manual::Memory memory;
    memory.Adopt(false);
    Require(!memory.PrefersChinese() && memory.Unreported() == Manual::None, "an adopted choice is not sent back");
    memory.Pick(false);
    memory.Pick(true);
    memory.Reported(Manual::Ascii);
    Require(memory.Unreported() == Manual::Chinese, "a pick made while the older one was in flight is still sent");
    memory.Reported(Manual::Chinese);
    Require(memory.Unreported() == Manual::None, "a sent pick is not sent again");

    Manual::Authority server;
    server.Observe(Manual::Ascii, true, false);
    Require(server.Observe(100, true, true) == Manual::Ascii, "an old DLL's filler value does not replace the choice");
    Require(server.Observe(Manual::None, false, true) == Manual::None, "per-app scope keeps the choice in its app");
    Require(server.Observe(Manual::None, true, false) == Manual::None, "only a switched-to client is told");

    Require(Manual::DecodePayload(L"1") == Manual::Chinese && Manual::DecodePayload(L"2") == Manual::Ascii,
            "both choices decode");
    for (const wchar_t *payload : {L"", L"0", L"12"})
    {
        Require(Manual::DecodePayload(payload) == Manual::None, "a malformed payload changes nothing");
    }

    return failures == 0 ? 0 : 1;
}
