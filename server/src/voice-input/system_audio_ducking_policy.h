#pragma once

#include <optional>
#include <string>
#include <vector>

namespace VoiceInput
{
struct DuckedVolume
{
    std::wstring app;
    float original = 0.0f;
    float target = 0.0f;
};

enum class SessionSeen
{
    AtStart,
    Opened,
};

float DuckTargetVolume(float original, int keep_percent);
float DuckOriginalVolume(float current, const std::wstring &app, const std::vector<DuckedVolume> &ducked,
                         SessionSeen seen);
std::optional<float> DuckRecoverVolume(float current, const std::wstring &app,
                                       const std::vector<DuckedVolume> &records);
std::optional<float> DuckRestoreVolume(float current, const DuckedVolume &ducked);
} // namespace VoiceInput
