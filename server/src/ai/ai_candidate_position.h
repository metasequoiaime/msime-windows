#pragma once

#include <string_view>

namespace AiAssistant
{
enum class CandidatePosition
{
    PageEnd,
    Second,
};

inline constexpr std::string_view kCandidatePositionPageEnd = "page_end";
inline constexpr std::string_view kCandidatePositionSecond = "second";

inline bool IsValidCandidatePositionSetting(std::string_view setting) noexcept
{
    return setting == kCandidatePositionPageEnd || setting == kCandidatePositionSecond;
}

inline CandidatePosition ParseCandidatePosition(std::string_view setting) noexcept
{
    return setting == kCandidatePositionSecond ? CandidatePosition::Second : CandidatePosition::PageEnd;
}

inline std::string_view CandidatePositionSetting(CandidatePosition position) noexcept
{
    return position == CandidatePosition::Second ? kCandidatePositionSecond : kCandidatePositionPageEnd;
}
} // namespace AiAssistant
