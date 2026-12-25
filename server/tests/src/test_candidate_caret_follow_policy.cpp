#include "tests/includes/test_framework.h"
#include "window/candidate_caret_follow_policy.h"

namespace
{
bool Follows(const FanyImeUi::FirstKeyPlacement &composition, POINT placed, POINT reported, float scale = 1.0f)
{
    return FanyImeUi::ShouldFollowCandidateCaret(placed, reported, scale, true, composition.AwaitsCaretCorrection());
}

FanyImeUi::FirstKeyPlacement AfterFirstKey()
{
    FanyImeUi::FirstKeyPlacement composition;
    composition.EndComposition();
    composition.NoteShow(L"n");
    return composition;
}
} // namespace

TEST_CASE(candidate_follows_same_line_jump_reported_after_the_first_key)
{
    const auto composition = AfterFirstKey();
    REQUIRE(Follows(composition, {900, 600}, {120, 600}));
    REQUIRE(Follows(composition, {120, 600}, {900, 602}));
    REQUIRE(Follows(composition, {900, 600}, {876, 600}));
    REQUIRE(!Follows(composition, {900, 600}, {877, 600}));
    REQUIRE(!Follows(composition, {900, 600}, {923, 600}));
    REQUIRE(Follows(composition, {900, 600}, {948, 600}, 2.0f));
    REQUIRE(!Follows(composition, {900, 600}, {947, 600}, 2.0f));
}

TEST_CASE(candidate_still_awaits_correction_when_the_first_key_page_is_rebuilt)
{
    auto composition = AfterFirstKey();
    composition.NoteShow(L"n");
    REQUIRE(Follows(composition, {900, 600}, {120, 600}));
}

TEST_CASE(candidate_stays_put_on_horizontal_change_after_the_second_key)
{
    auto composition = AfterFirstKey();
    composition.NoteShow(L"ni");
    REQUIRE(!Follows(composition, {120, 600}, {900, 600}));
    composition.NoteShow(L"n");
    REQUIRE(!Follows(composition, {900, 600}, {120, 600}));
}

TEST_CASE(candidate_awaits_correction_again_in_the_next_composition)
{
    auto composition = AfterFirstKey();
    composition.NoteShow(L"ni");
    composition.EndComposition();
    composition.NoteShow(L"h");
    REQUIRE(Follows(composition, {900, 600}, {120, 600}));
}

TEST_CASE(candidate_follows_line_change_whether_or_not_a_correction_is_awaited)
{
    auto composition = AfterFirstKey();
    REQUIRE(Follows(composition, {900, 600}, {900, 648}));
    composition.NoteShow(L"ni");
    REQUIRE(Follows(composition, {900, 600}, {900, 552}));
    REQUIRE(!Follows(composition, {900, 600}, {900, 647}));
    REQUIRE(FanyImeUi::ShouldFollowCandidateCaret({900, 600}, {900, 612}, 1.0f, false, false));
    REQUIRE(!FanyImeUi::ShouldFollowCandidateCaret({900, 600}, {900, 611}, 1.0f, false, false));
}
