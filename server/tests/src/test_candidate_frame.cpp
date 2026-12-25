#include "tests/includes/test_framework.h"
#include "window/candidate_frame.h"

#include <string>
#include <vector>

namespace
{
using FanyImeUi::CandidateFrameOutcome;
using FanyImeUi::CandidateFrameResult;
using FanyImeUi::CollectFramePreedit;
using FanyImeUi::ReportCandidateFrame;

std::string Reported(const CandidateFrameResult &result)
{
    std::string reports;
    ReportCandidateFrame(
        result,
        [&](std::uint64_t generation, int shownCount) {
            reports += "painted " + std::to_string(generation) + ' ' + std::to_string(shownCount) + ';';
        },
        [&](std::uint64_t generation, int pageStart, int shownCount) {
            reports += "fitted " + std::to_string(generation) + ' ' + std::to_string(pageStart) + ' ' +
                       std::to_string(shownCount) + ';';
        });
    return reports;
}

TEST_CASE(frame_that_was_not_shown_reports_nothing)
{
    REQUIRE_EQ(Reported({CandidateFrameOutcome::AwaitingAnchor, 7, 9, 3}), std::string());
    REQUIRE_EQ(Reported({CandidateFrameOutcome::Failed, 7, 9, 3}), std::string());
    REQUIRE_EQ(Reported({}), std::string());
}

TEST_CASE(truncated_frame_reports_the_painted_generation_before_the_fitted_count)
{
    REQUIRE_EQ(Reported({CandidateFrameOutcome::Shown, 7, 9, 3}), std::string("painted 7 3;fitted 7 9 3;"));
}

TEST_CASE(collected_preedit_takes_the_caret_from_the_marker)
{
    const auto preedit = CollectFramePreedit(L"ni\uE000hao", {0, 2}, false);
    REQUIRE_EQ(preedit.text, std::wstring(L"nihao"));
    REQUIRE_EQ(preedit.caret, 2u);
    REQUIRE_EQ(preedit.confirmed.length, 2u);
    REQUIRE_EQ(preedit.marked, std::wstring(L"ni\uE000hao"));
    REQUIRE(!preedit.rowHidden);
}

TEST_CASE(collected_preedit_is_empty_when_the_preedit_style_is_empty)
{
    const auto preedit = CollectFramePreedit(L"ni\uE000hao", {0, 2}, true);
    REQUIRE(preedit.text.empty());
    REQUIRE_EQ(preedit.caret, 0u);
    REQUIRE_EQ(preedit.confirmed.start, 0u);
    REQUIRE_EQ(preedit.confirmed.length, 0u);
    REQUIRE(preedit.rowHidden);
    REQUIRE_EQ(preedit.marked, std::wstring(L"ni\uE000hao"));
}
} // namespace
