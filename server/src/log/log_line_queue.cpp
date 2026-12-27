#include "log_line_queue.h"

#include <utility>

namespace DiagnosticLog
{
LineQueue::LineQueue(std::size_t max_pending_bytes, std::function<void(const Line &)> sink)
    : max_pending_bytes_(max_pending_bytes), sink_(std::move(sink)), thread_([this] { Run(); })
{
}

LineQueue::~LineQueue()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_one();
    thread_.join();
}

std::size_t LineQueue::Cost(const Line &line)
{
    return sizeof(Line) + line.text.size() * sizeof(wchar_t);
}

void LineQueue::Post(Line line)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::size_t cost = Cost(line);
        pending_.push_back(std::move(line));
        pending_bytes_ += cost;
        while (pending_bytes_ > max_pending_bytes_ && pending_.size() > 1)
        {
            const Line &oldest = pending_.front();
            Dropped &dropped = dropped_[static_cast<std::size_t>(oldest.channel)];
            ++dropped.count;
            dropped.stamp = oldest.stamp;
            pending_bytes_ -= Cost(oldest);
            pending_.pop_front();
        }
    }
    wake_.notify_one();
}

bool LineQueue::Drain(std::chrono::milliseconds timeout)
{
    std::unique_lock<std::mutex> lock(mutex_);
    return idle_.wait_for(lock, timeout, [this] { return pending_.empty() && !writing_; });
}

void LineQueue::Deliver(const Line &line) const
{
    try
    {
        sink_(line);
    }
    catch (...)
    {
    }
}

void LineQueue::DeliverDropped(Channel channel, const Dropped &dropped) const
{
    if (dropped.count == 0)
        return;
    try
    {
        sink_({channel, dropped.stamp, L"[log] dropped_lines=" + std::to_wstring(dropped.count)});
    }
    catch (...)
    {
    }
}

void LineQueue::Run()
{
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;)
    {
        wake_.wait(lock, [this] { return stopping_ || !pending_.empty(); });
        if (pending_.empty())
            return;
        const Line line = std::move(pending_.front());
        pending_.pop_front();
        pending_bytes_ -= Cost(line);
        const auto dropped = std::exchange(dropped_, {});
        writing_ = true;
        lock.unlock();
        for (std::size_t channel = 0; channel < dropped.size(); ++channel)
            DeliverDropped(static_cast<Channel>(channel), dropped[channel]);
        Deliver(line);
        lock.lock();
        writing_ = false;
        if (pending_.empty())
            idle_.notify_all();
    }
}
} // namespace DiagnosticLog
