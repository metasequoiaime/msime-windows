#pragma once

#include <chrono>
#include <cstdint>

namespace FanyImeIpc
{
inline constexpr std::chrono::milliseconds kPipeMonitorSettlingInterval{20};
inline constexpr std::chrono::milliseconds kPipeMonitorSettlingWindow{1000};
inline constexpr std::chrono::milliseconds kPipeMonitorIdleInterval{5000};

class PipeMonitorPace
{
  public:
    std::chrono::milliseconds NextWait(uint64_t main_registration_id, std::chrono::steady_clock::time_point now)
    {
        if (main_registration_id != main_registration_id_)
        {
            main_registration_id_ = main_registration_id;
            settled_at_ = now + kPipeMonitorSettlingWindow;
        }
        return now < settled_at_ ? kPipeMonitorSettlingInterval : kPipeMonitorIdleInterval;
    }

  private:
    uint64_t main_registration_id_ = 0;
    std::chrono::steady_clock::time_point settled_at_{};
};
} // namespace FanyImeIpc
