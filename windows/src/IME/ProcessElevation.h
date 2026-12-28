#pragma once

#include <cstdint>

#ifdef _WIN32
#include <Windows.h>
#include <vector>
#endif

namespace MsimeProcessElevation
{
inline constexpr std::uint32_t kHighIntegrityRid = 0x00003000u; // SECURITY_MANDATORY_HIGH_RID

// Fails closed when the process token cannot be queried, and blocks both
// UAC-elevated tokens and High+ mandatory integrity levels.
inline bool ShouldTreatProcessAsElevated(bool openTokenSucceeded, bool tokenIsElevated, bool hasIntegrityRid,
                                         std::uint32_t integrityRid)
{
    if (!openTokenSucceeded)
    {
        return true;
    }
    if (tokenIsElevated)
    {
        return true;
    }
    return hasIntegrityRid && integrityRid >= kHighIntegrityRid;
}

#ifdef _WIN32
inline bool IsCurrentProcessElevated()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    {
        return ShouldTreatProcessAsElevated(false, false, false, 0);
    }
    bool tokenElevated = false;
    TOKEN_ELEVATION elevation = {};
    DWORD size = sizeof(elevation);
    if (GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) &&
        elevation.TokenIsElevated != 0)
    {
        tokenElevated = true;
    }
    bool hasIntegrity = false;
    std::uint32_t integrityRid = 0;
    if (!tokenElevated)
    {
        DWORD labelSize = 0;
        GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &labelSize);
        if (labelSize != 0)
        {
            std::vector<BYTE> buffer(labelSize);
            if (GetTokenInformation(token, TokenIntegrityLevel, buffer.data(), labelSize, &labelSize))
            {
                PSID labelSid = reinterpret_cast<TOKEN_MANDATORY_LABEL *>(buffer.data())->Label.Sid;
                const PUCHAR count = labelSid ? GetSidSubAuthorityCount(labelSid) : nullptr;
                if (count && *count > 0)
                {
                    hasIntegrity = true;
                    integrityRid = *GetSidSubAuthority(labelSid, static_cast<DWORD>(*count - 1));
                }
            }
        }
    }
    CloseHandle(token);
    return ShouldTreatProcessAsElevated(true, tokenElevated, hasIntegrity, integrityRid);
}
#endif
} // namespace MsimeProcessElevation
