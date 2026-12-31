#include "ipc/client_activation_gate.h"
#include "tests/includes/test_framework.h"

#include <atomic>
#include <chrono>
#include <future>
#include <string>
#include <thread>

namespace
{
struct FakeWindow
{
    std::atomic<bool> created{false};
    std::string posted;

    bool Post(char message)
    {
        if (!created.load())
            return false;
        posted += message;
        return true;
    }
};

template <typename Other> std::thread Overtake(Other other)
{
    std::promise<void> started;
    std::promise<void> done;
    auto running = started.get_future();
    auto finished = done.get_future();
    std::thread thread([other, started = std::move(started), done = std::move(done)]() mutable {
        started.set_value();
        other();
        done.set_value();
    });
    running.wait();
    finished.wait_for(std::chrono::milliseconds(500));
    return thread;
}
} // namespace

TEST_CASE(an_activation_overtaken_by_window_creation_is_still_delivered_once)
{
    FanyImeIpc::ClientActivationGate gate;
    FakeWindow window;
    const auto activate = [&] { return window.Post('A'); };
    std::thread ui;
    gate.Activate([&] {
        const bool delivered = activate();
        ui = Overtake([&] {
            window.created = true;
            gate.Replay(activate);
        });
        return delivered;
    });
    ui.join();
    REQUIRE_EQ(window.posted, std::string("A"));
}

TEST_CASE(a_replayed_activation_cannot_land_after_a_later_deactivation)
{
    FanyImeIpc::ClientActivationGate gate;
    FakeWindow window;
    gate.Activate([&] { return window.Post('A'); });
    window.created = true;
    std::thread task;
    gate.Replay([&] {
        task = Overtake([&] { gate.Deactivate([&] { return window.Post('D'); }); });
        return window.Post('A');
    });
    task.join();
    REQUIRE_EQ(window.posted, std::string("AD"));
}

TEST_CASE(an_activation_is_delivered_once_and_a_deactivation_drops_a_deferred_one)
{
    FanyImeIpc::ClientActivationGate gate;
    FakeWindow window;
    const auto activate = [&] { return window.Post('A'); };
    REQUIRE(!gate.Activate(activate));
    REQUIRE(!gate.Deactivate([&] { return window.Post('D'); }));
    window.created = true;
    gate.Replay(activate);
    REQUIRE_EQ(window.posted, std::string(""));

    window.created = false;
    REQUIRE(!gate.Activate(activate));
    window.created = true;
    gate.Replay(activate);
    gate.Replay(activate);
    REQUIRE(gate.Activate(activate));
    gate.Replay(activate);
    REQUIRE_EQ(window.posted, std::string("AA"));
}
