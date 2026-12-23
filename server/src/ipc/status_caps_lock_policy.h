#pragma once

#include <cstdint>
#include <optional>

namespace FanyImeIpc
{
inline constexpr int kStatusSnapshotCapsLockBit = 1 << 3;

inline std::optional<bool> CapsLockFromStatusSnapshot(bool versionedClient, std::uint32_t wch)
{
    if (!versionedClient || wch > 1)
        return std::nullopt;
    return wch == 1;
}

inline int WithCapsLockBit(int packedState, bool capsLockEnabled)
{
    return (packedState & ~kStatusSnapshotCapsLockBit) | (capsLockEnabled ? kStatusSnapshotCapsLockBit : 0);
}
} // namespace FanyImeIpc
