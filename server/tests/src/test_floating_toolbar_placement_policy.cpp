#include "tests/includes/test_framework.h"
#include "window/floating_toolbar_placement_policy.h"

using FanyImeUi::FloatingToolbarPlacementPolicy;

TEST_CASE(floating_toolbar_returns_to_the_user_position_after_display_changes)
{
    FloatingToolbarPlacementPolicy policy;
    policy.DisplayChanged();
    policy.DisplayChanged();
    policy.DisplayChanged();
    REQUIRE(policy.RestorePending());
    REQUIRE(policy.TakeRestore(false));
    REQUIRE(!policy.RestorePending());
    REQUIRE(!policy.TakeRestore(false));

    policy.DisplayChanged();
    REQUIRE(policy.TakeRestore(false));
}

TEST_CASE(floating_toolbar_drag_wins_over_a_display_change_during_it)
{
    FloatingToolbarPlacementPolicy policy;
    policy.DragStarted();
    policy.DragMoved();
    policy.DisplayChanged();
    REQUIRE(!policy.TakeRestore(true));
    REQUIRE(policy.DragEnded());
    REQUIRE(!policy.RestorePending());
    REQUIRE(!policy.TakeRestore(false));
}

TEST_CASE(floating_toolbar_click_without_moving_records_nothing)
{
    FloatingToolbarPlacementPolicy policy;
    policy.DragStarted();
    policy.DragMoved();
    REQUIRE(policy.DragEnded());

    policy.DragStarted();
    REQUIRE(!policy.DragEnded());
}

TEST_CASE(floating_toolbar_click_without_moving_leaves_the_restore_pending)
{
    FloatingToolbarPlacementPolicy policy;
    policy.DisplayChanged();
    policy.DragStarted();
    REQUIRE(!policy.TakeRestore(true));
    REQUIRE(!policy.DragEnded());
    REQUIRE(policy.RestorePending());
    REQUIRE(policy.TakeRestore(false));
}
