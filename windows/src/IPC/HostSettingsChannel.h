#pragma once

#include "../../../engine/contracts/host_settings.h"

#include <atomic>
#include <mutex>
#include <optional>
#include <utility>

namespace HostSettingsChannel
{
class Listener
{
  public:
    virtual void Received(const std::optional<FanyImeHostSettings::Settings> &settings, unsigned connection) = 0;

  protected:
    ~Listener() = default;
};

inline bool StillConnected(const std::atomic<void *> &workerPipe, const std::atomic<unsigned> &generation,
                           unsigned connection)
{
    return workerPipe.load(std::memory_order_acquire) != nullptr &&
           connection == generation.load(std::memory_order_acquire);
}

class Link
{
  public:
    Link(const std::atomic<void *> &workerPipe, const std::atomic<unsigned> &generation, Listener &listener)
        : workerPipe_(workerPipe), generation_(generation), listener_(listener)
    {
    }

    bool Receive(const wchar_t (&data)[FanyImeHostSettings::PacketChars], unsigned connection)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (connection != assembling_)
        {
            assembling_ = connection;
            assembler_ = {};
        }
        if (std::optional<FanyImeHostSettings::Update> update = assembler_.Accept(data))
        {
            listener_.Received(update->settings, connection);
            pending_ = Delivery{connection, std::move(update->settings)};
        }
        return pending_.has_value();
    }

    const FanyImeHostSettings::Settings *Apply()
    {
        std::optional<Delivery> delivery;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            delivery = std::exchange(pending_, std::nullopt);
        }
        if (!delivery || delivery->connection != generation_.load(std::memory_order_acquire))
            return nullptr;
        connection_ = delivery->connection;
        current_ = std::move(delivery->settings);
        return Current();
    }

    const FanyImeHostSettings::Settings *Current() const
    {
        const bool live = current_ && StillConnected(workerPipe_, generation_, connection_);
        return live ? &*current_ : nullptr;
    }

  private:
    struct Delivery
    {
        unsigned connection = 0;
        std::optional<FanyImeHostSettings::Settings> settings;
    };

    const std::atomic<void *> &workerPipe_;
    const std::atomic<unsigned> &generation_;
    Listener &listener_;
    std::mutex mutex_;
    FanyImeHostSettings::Assembler assembler_;
    std::optional<Delivery> pending_;
    unsigned assembling_ = 0;
    std::optional<FanyImeHostSettings::Settings> current_;
    unsigned connection_ = 0;
};
} // namespace HostSettingsChannel
