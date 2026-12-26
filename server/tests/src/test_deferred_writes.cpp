#include "ipc/deferred_writes.h"
#include "ipc/retry_dictionary_write.h"
#include "tests/includes/test_framework.h"

#include <atomic>
#include <chrono>
#include <future>
#include <stdexcept>
#include <thread>
#include <utility>

using namespace std::chrono_literals;

namespace
{
constexpr std::size_t kLength = 3;

struct JoiningThread
{
    std::thread thread;
    ~JoiningThread()
    {
        if (thread.joinable())
            thread.join();
    }
};

// 一次停在半路、由测试放行的写入。析构时放行，断言失败时写线程不会一直等着。
class HeldWrite
{
  public:
    std::function<void()> Job()
    {
        return [released = released_] { released.wait(); };
    }
    void Release()
    {
        if (!std::exchange(done_, true))
            release_.set_value();
    }
    ~HeldWrite()
    {
        Release();
    }

  private:
    std::promise<void> release_;
    std::shared_future<void> released_ = release_.get_future().share();
    bool done_ = false;
};
} // namespace

TEST_CASE(deferred_writes_settle_waits_for_a_write_that_finishes_within_the_grace)
{
    FanyImeIpc::DeferredWrites writes(5s);
    std::atomic<bool> written{false};
    int applied = 0;
    JoiningThread writer{std::thread(writes.Track(
        [&] {
            std::this_thread::sleep_for(100ms);
            written = true;
        },
        [&] { ++applied; }, kLength))};

    writes.Settle(kLength);

    REQUIRE(written.load());
    REQUIRE_EQ(applied, 1);
    writes.Settle(kLength);
    REQUIRE_EQ(applied, 1);
}

TEST_CASE(deferred_writes_settle_gives_up_at_the_grace_and_applies_the_write_later)
{
    FanyImeIpc::DeferredWrites writes(200ms);
    int applied = 0;
    JoiningThread writer;
    HeldWrite held;
    writer.thread = std::thread(writes.Track(held.Job(), [&] { ++applied; }, kLength));

    const auto started = std::chrono::steady_clock::now();
    for (int key = 0; key < 8; ++key)
        writes.Settle(kLength);
    const auto waited = std::chrono::steady_clock::now() - started;

    REQUIRE(waited >= 150ms);
    REQUIRE(waited < 1s);
    REQUIRE_EQ(applied, 0);
    held.Release();
    writer.thread.join();
    writes.Settle(kLength);
    REQUIRE_EQ(applied, 1);
}

TEST_CASE(deferred_writes_do_not_wait_while_the_input_is_too_short_to_show_the_write)
{
    FanyImeIpc::DeferredWrites writes(5s);
    int applied = 0;
    JoiningThread writer;
    HeldWrite held;
    writer.thread = std::thread(writes.Track(held.Job(), [&] { ++applied; }, kLength));

    const auto started = std::chrono::steady_clock::now();
    writes.Settle(kLength - 1);
    writes.SettleFinished();
    const auto waited = std::chrono::steady_clock::now() - started;

    REQUIRE(waited < 1s);
    REQUIRE_EQ(applied, 0);
    held.Release();
    writer.thread.join();
    writes.Settle(0);
    REQUIRE_EQ(applied, 1);
}

TEST_CASE(deferred_writes_settle_all_waits_past_the_grace)
{
    FanyImeIpc::DeferredWrites writes(1ms);
    std::atomic<bool> written{false};
    int applied = 0;
    JoiningThread writer{std::thread(writes.Track(
        [&] {
            std::this_thread::sleep_for(300ms);
            written = true;
        },
        [&] { ++applied; }, kLength))};

    writes.SettleAll();

    REQUIRE(written.load());
    REQUIRE_EQ(applied, 1);
}

TEST_CASE(deferred_writes_apply_a_write_that_threw)
{
    FanyImeIpc::DeferredWrites writes(5s);
    int applied = 0;
    auto job = writes.Track([] { throw std::runtime_error("write failed"); }, [&] { ++applied; }, kLength);
    bool threw = false;
    try
    {
        job();
    }
    catch (const std::runtime_error &)
    {
        threw = true;
    }

    const auto started = std::chrono::steady_clock::now();
    writes.Settle(kLength);

    REQUIRE(threw);
    REQUIRE(std::chrono::steady_clock::now() - started < 1s);
    REQUIRE_EQ(applied, 1);
}

TEST_CASE(dictionary_write_is_retried_until_it_succeeds_or_runs_out_of_attempts)
{
    int calls = 0;
    REQUIRE(FanyImeIpc::RetryDictionaryWrite(3, [&] { return ++calls == 2; }));
    REQUIRE_EQ(calls, 2);
    calls = 0;
    REQUIRE(!FanyImeIpc::RetryDictionaryWrite(3, [&] { return ++calls == 4; }));
    REQUIRE_EQ(calls, 3);
}
