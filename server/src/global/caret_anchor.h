#pragma once

#include <Windows.h>
#include <atomic>
#include <cstdint>

class CaretAnchor
{
  public:
    void Store(LONG x, LONG y)
    {
        packed_.store(Pack(x, y), std::memory_order_release);
    }

    POINT Load() const
    {
        const std::uint64_t packed = packed_.load(std::memory_order_acquire);
        return {static_cast<LONG>(static_cast<std::uint32_t>(packed)),
                static_cast<LONG>(static_cast<std::uint32_t>(packed >> 32))};
    }

  private:
    static std::uint64_t Pack(LONG x, LONG y)
    {
        return static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) |
               (static_cast<std::uint64_t>(static_cast<std::uint32_t>(y)) << 32);
    }

    std::atomic<std::uint64_t> packed_{Pack(100, 100)};
};
