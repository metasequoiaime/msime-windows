#pragma once

#include "Ipc.h"
#include "../../../engine/contracts/windows_ipc.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>

namespace HostSettingFrames
{
inline constexpr std::size_t kDataLength = std::size(FanyImeNamedpipeDataToTsfWorkerThread{}.data);
using Data = const FanyImeWireChar (&)[kDataLength];

// What a frame may change beyond Global::hostState: flags of the instance whose worker pipe carried it, and the
// messages to its owner window.
struct Target
{
    std::atomic_bool &serverStripsSensitiveFlag;
    std::atomic<FanyImeTemporaryJapanese::Policy> &temporaryJapanesePolicy;
    std::function<void(UINT message, WPARAM wparam)> post;
};

struct Rule
{
    std::uint32_t type;
    bool (*valid)(Data data);
    // Runs only after valid() accepted the frame; null when the value is ignored.
    void (*apply)(Data data, const Target &target);
    bool invalidDisconnects = false;
    bool currentConnectionOnly = false;
};

// Null when the message is not a setting.
const Rule *Find(std::uint32_t type);
} // namespace HostSettingFrames
