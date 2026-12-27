#include "log/log_line_queue.h"
#include "tests/includes/test_framework.h"

#include <chrono>
#include <future>
#include <string>
#include <vector>

using namespace std::chrono_literals;
using DiagnosticLog::Channel;
using DiagnosticLog::LineQueue;

namespace
{
struct BlockedDisk
{
    std::promise<void> release;
    std::shared_future<void> released = release.get_future().share();
    std::vector<std::wstring> written;

    auto sink()
    {
        return [this](const DiagnosticLog::Line &line) {
            released.wait();
            written.push_back(line.text);
        };
    }
};
} // namespace

TEST_CASE(posting_while_the_disk_is_blocked_returns_at_once_and_keeps_every_line_in_order)
{
    BlockedDisk disk;
    LineQueue queue(1024 * 1024, disk.sink());
    for (int i = 0; i < 100; ++i)
        queue.Post({Channel::Server, {}, std::to_wstring(i)});
    REQUIRE(!queue.Drain(50ms));
    disk.release.set_value();
    REQUIRE(queue.Drain(5s));
    REQUIRE_EQ(disk.written.size(), size_t{100});
    for (int i = 0; i < 100; ++i)
        REQUIRE(disk.written[i] == std::to_wstring(i));
}

TEST_CASE(a_full_log_queue_drops_the_oldest_lines_and_records_how_many)
{
    BlockedDisk disk;
    LineQueue queue(4096, disk.sink());
    for (int i = 0; i < 1000; ++i)
        queue.Post({Channel::Server, {}, std::to_wstring(i)});
    disk.release.set_value();
    REQUIRE(queue.Drain(5s));
    REQUIRE(disk.written.size() < size_t{100});
    REQUIRE(disk.written.back() == L"999");
    size_t dropped = 0;
    size_t kept = 0;
    const std::wstring marker = L"[log] dropped_lines=";
    for (const std::wstring &text : disk.written)
    {
        if (text.rfind(marker, 0) == 0)
            dropped += std::stoul(text.substr(marker.size()));
        else
            ++kept;
    }
    REQUIRE_EQ(dropped + kept, size_t{1000});
}
