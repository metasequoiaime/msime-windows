#pragma once

#include "../IPC/HostSettingsChannel.h"

#include <atomic>
#include <optional>

namespace HostSettings
{
namespace PunctuationLock
{
class Connection final : public HostSettingsChannel::Listener
{
  public:
    Connection(const std::atomic<void *> &workerPipe, const std::atomic<unsigned> &generation);
    ~Connection();
    Connection(const Connection &) = delete;
    Connection &operator=(const Connection &) = delete;

    void Received(const std::optional<FanyImeHostSettings::Settings> &settings, unsigned connection) override;

  private:
    friend bool HeldLocked();
    bool Holds() const;

    const std::atomic<void *> &workerPipe_;
    const std::atomic<unsigned> &generation_;
    std::optional<unsigned> carriedOn_;
    Connection *next_ = nullptr;
};

bool HeldBySnapshot();
void Pushed(int lock);
void ReadFromFile(int lock);
} // namespace PunctuationLock
} // namespace HostSettings
