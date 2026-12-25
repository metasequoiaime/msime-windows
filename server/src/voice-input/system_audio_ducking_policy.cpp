#include "system_audio_ducking_policy.h"

#include <cmath>

namespace VoiceInput
{
namespace
{
bool SameVolume(float a, float b)
{
    return std::fabs(a - b) < 0.005f;
}
} // namespace

float DuckTargetVolume(float original, int keep_percent)
{
    return original * static_cast<float>(keep_percent) / 100.0f;
}

std::optional<float> DuckRecoverVolume(float current, const std::wstring &app, const std::vector<DuckedVolume> &records)
{
    std::optional<float> lowest;
    for (const DuckedVolume &entry : records)
    {
        if (entry.app == app && SameVolume(current, entry.target) && (!lowest || entry.original < *lowest))
            lowest = entry.original;
    }
    return lowest;
}

float DuckOriginalVolume(float current, const std::wstring &app, const std::vector<DuckedVolume> &ducked,
                         SessionSeen seen)
{
    if (seen == SessionSeen::AtStart)
        return current;
    for (const DuckedVolume &entry : ducked)
    {
        if (entry.app == app && SameVolume(current, entry.original))
            return current;
    }
    return DuckRecoverVolume(current, app, ducked).value_or(current);
}

std::optional<float> DuckRestoreVolume(float current, const DuckedVolume &ducked)
{
    if (!SameVolume(current, ducked.target))
        return std::nullopt;
    return ducked.original;
}
} // namespace VoiceInput
