#include "tests/includes/test_framework.h"
#include "window/floating_toolbar_dock_policy.h"

using namespace FanyImeUi;

TEST_CASE(floating_toolbar_docks_only_when_flush_with_the_right_work_area_edge)
{
    REQUIRE(IsFloatingToolbarAtRightEdge(1000, 100, 1920, 135, 0, 0, 1920, 1040));
    REQUIRE(IsFloatingToolbarAtRightEdge(1000, 100, 1919, 135, 0, 0, 1920, 1040));
    REQUIRE(!IsFloatingToolbarAtRightEdge(1000, 100, 1917, 135, 0, 0, 1920, 1040));
    REQUIRE(!IsFloatingToolbarAtRightEdge(0, 100, 100, 135, 0, 0, 1920, 1040));
    REQUIRE(!IsFloatingToolbarAtRightEdge(1000, 900, 1920, 935, 0, 0, 1920, 900));
    REQUIRE(!IsFloatingToolbarAtRightEdge(1000, 940, 1920, 935, 0, 0, 1920, 1040));
}

TEST_CASE(floating_toolbar_other_edges_never_dock)
{
    // 顶边、左边、底边都不属于右侧边缘；只贴右边缘才停靠。
    const bool top = IsFloatingToolbarAtRightEdge(1000, 0, 1500, 35, 0, 0, 1920, 1040);
    const bool left = IsFloatingToolbarAtRightEdge(0, 100, 200, 135, 0, 0, 1920, 1040);
    const bool bottom = IsFloatingToolbarAtRightEdge(1000, 1005, 1500, 1040, 0, 0, 1920, 1040);
    REQUIRE(!top);
    REQUIRE(!left);
    REQUIRE(!bottom);
    const FloatingToolbarDockState state = ReconcileFloatingToolbarDock({}, true, false);
    REQUIRE(!state.docked);
    REQUIRE(!IsFloatingToolbarDockCollapsed(state));
}

TEST_CASE(floating_toolbar_dock_respects_the_setting_and_collapses_by_default)
{
    const FloatingToolbarDockState disabled = ReconcileFloatingToolbarDock({}, false, true);
    REQUIRE(!disabled.docked);
    REQUIRE(!IsFloatingToolbarDockCollapsed(disabled));

    const FloatingToolbarDockState docked = ReconcileFloatingToolbarDock({}, true, true);
    REQUIRE(docked.docked);
    REQUIRE(!docked.pinned);
    REQUIRE(IsFloatingToolbarDockCollapsed(docked));
}

TEST_CASE(floating_toolbar_click_toggles_pinned_expansion_only_when_docked)
{
    const FloatingToolbarDockState undocked = FloatingToolbarDockAfterClick({});
    REQUIRE(!undocked.docked);
    REQUIRE(!undocked.pinned);

    FloatingToolbarDockState state{true, false};
    state = FloatingToolbarDockAfterClick(state);
    REQUIRE(state.docked);
    REQUIRE(state.pinned);
    REQUIRE(!IsFloatingToolbarDockCollapsed(state));
    state = FloatingToolbarDockAfterClick(state);
    REQUIRE(state.docked);
    REQUIRE(!state.pinned);
    REQUIRE(IsFloatingToolbarDockCollapsed(state));
}

TEST_CASE(floating_toolbar_drag_away_expands_and_clears_dock)
{
    const FloatingToolbarDockState away = FloatingToolbarDockAfterDrag({true, true}, true, false);
    REQUIRE(!away.docked);
    REQUIRE(!away.pinned);
    REQUIRE(!IsFloatingToolbarDockCollapsed(away));

    const FloatingToolbarDockState disabled = FloatingToolbarDockAfterDrag({true, false}, false, true);
    REQUIRE(!disabled.docked);

    const FloatingToolbarDockState collapsed_to_edge = FloatingToolbarDockAfterDrag({}, true, true);
    REQUIRE(collapsed_to_edge.docked);
    REQUIRE(IsFloatingToolbarDockCollapsed(collapsed_to_edge));

    const FloatingToolbarDockState pinned_stays = FloatingToolbarDockAfterDrag({true, true}, true, true);
    REQUIRE(pinned_stays.docked);
    REQUIRE(pinned_stays.pinned);

    const FloatingToolbarDockState collapsed_stays = FloatingToolbarDockAfterDrag({true, false}, true, true);
    REQUIRE(collapsed_stays.docked);
    REQUIRE(IsFloatingToolbarDockCollapsed(collapsed_stays));
}

TEST_CASE(floating_toolbar_handle_glyph_follows_dock_and_hover)
{
    REQUIRE(ResolveFloatingToolbarHandleGlyph({false, false}, false) == FloatingToolbarHandleGlyph::Grip);
    REQUIRE(ResolveFloatingToolbarHandleGlyph({true, false}, false) == FloatingToolbarHandleGlyph::ChevronRight);
    REQUIRE(ResolveFloatingToolbarHandleGlyph({true, false}, true) == FloatingToolbarHandleGlyph::ChevronLeft);
    REQUIRE(ResolveFloatingToolbarHandleGlyph({true, true}, false) == FloatingToolbarHandleGlyph::ChevronLeft);
}
