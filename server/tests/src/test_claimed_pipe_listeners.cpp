#include "ipc/claimed_pipe_listeners.h"
#include "tests/includes/test_framework.h"

#include <atomic>
#include <string>
#include <thread>
#include <vector>

using namespace FanyImeIpc;
using namespace std::chrono_literals;

namespace
{
HANDLE CreateFirstInstance(const std::wstring &name)
{
    return CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                            PIPE_TYPE_MESSAGE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES, 64, 64, 0, nullptr);
}

void Wake(const wchar_t *name)
{
    const HANDLE client = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (client != INVALID_HANDLE_VALUE)
    {
        CloseHandle(client);
    }
}

bool Eventually(const std::function<bool()> &condition)
{
    for (int i = 0; i < 500; ++i)
    {
        if (condition())
        {
            return true;
        }
        std::this_thread::sleep_for(10ms);
    }
    return false;
}

struct Supervised
{
    std::vector<std::wstring> names;
    std::atomic_bool stopping = false;
    std::atomic_int claims = 0;
    std::atomic_int listening = 0;
    std::atomic_int reports = 0;
    HANDLE stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread supervisor;

    std::vector<ClaimedPipeListener> listeners;
    std::chrono::milliseconds retry;

    Supervised(const wchar_t *tag, std::chrono::milliseconds claim_retry) : retry(claim_retry)
    {
        for (const wchar_t *suffix : {L"-a", L"-b", L"-c"})
        {
            names.push_back(L"\\\\.\\pipe\\FanyImeTestClaim-" + std::to_wstring(GetCurrentProcessId()) + tag + suffix);
        }
        for (const std::wstring &name : names)
        {
            listeners.push_back({name,
                                 [this, name] {
                                     ++claims;
                                     return CreateFirstInstance(name);
                                 },
                                 [this](HANDLE pipe) {
                                     ++listening;
                                     while (!stopping)
                                     {
                                         ConnectNamedPipe(pipe, nullptr);
                                         DisconnectNamedPipe(pipe);
                                     }
                                     CloseHandle(pipe);
                                     --listening;
                                 }});
        }
    }

    void Run()
    {
        supervisor = std::thread(
            [this] { RunClaimedPipeListeners(listeners, stop_event, retry, Wake, [this](DWORD) { ++reports; }); });
    }

    ULONGLONG Stop()
    {
        const ULONGLONG started = GetTickCount64();
        stopping = true;
        SetEvent(stop_event);
        supervisor.join();
        return GetTickCount64() - started;
    }

    ~Supervised()
    {
        if (supervisor.joinable())
        {
            Stop();
        }
        CloseHandle(stop_event);
    }
};
} // namespace

TEST_CASE(claimed_pipe_listeners_serve_every_name_and_stop_promptly)
{
    Supervised supervised(L"free", 1h);
    supervised.Run();
    REQUIRE(Eventually([&] { return supervised.listening == 3; }));
    REQUIRE(supervised.Stop() < 2000);
    REQUIRE_EQ(supervised.listening.load(), 0);
    REQUIRE_EQ(supervised.reports.load(), 0);
}

TEST_CASE(claimed_pipe_listeners_take_no_name_while_one_is_held_and_do_not_spin)
{
    Supervised supervised(L"held", 1h);
    const HANDLE occupant = CreateFirstInstance(supervised.names[1]);
    REQUIRE(occupant != INVALID_HANDLE_VALUE);
    supervised.Run();
    REQUIRE(Eventually([&] { return supervised.reports == 1; }));
    std::this_thread::sleep_for(100ms);
    REQUIRE_EQ(supervised.claims.load(), 2);
    REQUIRE_EQ(supervised.listening.load(), 0);
    const HANDLE released = CreateFirstInstance(supervised.names[0]);
    REQUIRE(released != INVALID_HANDLE_VALUE);
    CloseHandle(released);
    REQUIRE(supervised.Stop() < 2000);
    CloseHandle(occupant);
}

TEST_CASE(claimed_pipe_listeners_take_over_after_the_occupant_leaves_and_report_once)
{
    Supervised supervised(L"later", 20ms);
    const HANDLE occupant = CreateFirstInstance(supervised.names[2]);
    REQUIRE(occupant != INVALID_HANDLE_VALUE);
    supervised.Run();
    REQUIRE(Eventually([&] { return supervised.claims >= 9; }));
    REQUIRE_EQ(supervised.listening.load(), 0);
    REQUIRE_EQ(supervised.reports.load(), 1);
    CloseHandle(occupant);
    REQUIRE(Eventually([&] { return supervised.listening == 3; }));
    REQUIRE(supervised.Stop() < 2000);
}
