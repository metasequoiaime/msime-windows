#pragma once

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "capped_log_file.h"

namespace DiagnosticLog
{
enum class Channel
{
    Server,
    Tsf,
};

struct Line
{
    Channel channel = Channel::Server;
    Stamp stamp;
    std::wstring text;
};

class LineQueue
{
  public:
    LineQueue(std::size_t max_pending_bytes, std::function<void(const Line &)> sink);
    ~LineQueue();

    LineQueue(const LineQueue &) = delete;
    LineQueue &operator=(const LineQueue &) = delete;

    void Post(Line line);
    bool Drain(std::chrono::milliseconds timeout);

  private:
    struct Dropped
    {
        std::size_t count = 0;
        Stamp stamp;
    };
    static constexpr std::size_t kChannelCount = 2;

    static std::size_t Cost(const Line &line);
    void Run();
    void Deliver(const Line &line) const;
    void DeliverDropped(Channel channel, const Dropped &dropped) const;

    const std::size_t max_pending_bytes_;
    const std::function<void(const Line &)> sink_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable idle_;
    std::deque<Line> pending_;
    std::size_t pending_bytes_ = 0;
    std::array<Dropped, kChannelCount> dropped_{};
    bool writing_ = false;
    bool stopping_ = false;
    std::thread thread_;
};
} // namespace DiagnosticLog
