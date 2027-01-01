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
    REQUIRE(ResolveFloatingToolbarHandleGlyph({false, false}, true) == FloatingToolbarHandleGlyph::Grip);
    REQUIRE(ResolveFloatingToolbarHandleGlyph({true, false}, false) == FloatingToolbarHandleGlyph::ChevronRight);
    REQUIRE(ResolveFloatingToolbarHandleGlyph({true, false}, true) == FloatingToolbarHandleGlyph::ChevronLeft);
    REQUIRE(ResolveFloatingToolbarHandleGlyph({true, true}, false) == FloatingToolbarHandleGlyph::ChevronLeft);
    REQUIRE(ResolveFloatingToolbarHandleGlyph({true, true}, true) == FloatingToolbarHandleGlyph::ChevronLeft);
}

TEST_CASE(floating_toolbar_dock_edge_tolerance_is_exact_on_both_sides)
{
    const int top = 0;
    const int bottom = 1080;
    const int left = 0;
    const int right = 1920;

    // 右边缘允许 2 像素舍入误差；再往外或往里都不算贴边。
    REQUIRE(IsFloatingToolbarAtRightEdge(1000, 100, 1920, 135, left, top, right, bottom));
    REQUIRE(IsFloatingToolbarAtRightEdge(1000, 100, 1918, 135, left, top, right, bottom));
    REQUIRE(IsFloatingToolbarAtRightEdge(1000, 100, 1922, 135, left, top, right, bottom));
    REQUIRE(!IsFloatingToolbarAtRightEdge(1000, 100, 1917, 135, left, top, right, bottom));
    REQUIRE(!IsFloatingToolbarAtRightEdge(1000, 100, 1923, 135, left, top, right, bottom));

    // 与工作区在纵向上哪怕只重叠 1 像素仍可停靠；完全不相交或高度为空都不行。
    REQUIRE(IsFloatingToolbarAtRightEdge(1000, 1079, 1920, 1200, left, top, right, bottom));
    REQUIRE(IsFloatingToolbarAtRightEdge(1000, -120, 1920, 1, left, top, right, bottom));
    REQUIRE(!IsFloatingToolbarAtRightEdge(1000, 1080, 1920, 1200, left, top, right, bottom));
    REQUIRE(!IsFloatingToolbarAtRightEdge(1000, -120, 1920, 0, left, top, right, bottom));
    REQUIRE(!IsFloatingToolbarAtRightEdge(1000, 100, 1000, 135, left, top, right, bottom));
    REQUIRE(!IsFloatingToolbarAtRightEdge(1000, 100, 1920, 100, left, top, right, bottom));
}

TEST_CASE(floating_toolbar_dock_uses_the_nearest_monitors_negative_work_area)
{
    // 主屏左边再放一块显示器时，工作区坐标整体为负；右侧判定以所在显示器为准。
    REQUIRE(IsFloatingToolbarAtRightEdge(-500, 100, 0, 135, -1920, 0, 0, 1080));
    REQUIRE(IsFloatingToolbarAtRightEdge(-500, 100, -2, 135, -1920, 0, 0, 1080));
    REQUIRE(!IsFloatingToolbarAtRightEdge(-500, 100, -3, 135, -1920, 0, 0, 1080));
    REQUIRE(IsFloatingToolbarAtRightEdge(2400, 100, 3840, 135, 1920, 0, 3840, 1080));
    REQUIRE(!IsFloatingToolbarAtRightEdge(2400, 100, 3837, 135, 1920, 0, 3840, 1080));
    // 落在第一块屏右缘的工具栏不能拿第二块屏的右缘来认领，反之亦然。
    REQUIRE(!IsFloatingToolbarAtRightEdge(3000, 100, 3840, 135, 0, 0, 1920, 1080));
}

TEST_CASE(floating_toolbar_reconcile_keeps_pinned_only_while_it_stays_on_the_right_edge)
{
    const FloatingToolbarDockState pinned{true, true};
    const FloatingToolbarDockState still_pinned = ReconcileFloatingToolbarDock(pinned, true, true);
    REQUIRE(still_pinned.docked);
    REQUIRE(still_pinned.pinned);
    REQUIRE(!IsFloatingToolbarDockCollapsed(still_pinned));

    const FloatingToolbarDockState away = ReconcileFloatingToolbarDock(pinned, true, false);
    REQUIRE(!away.docked);
    REQUIRE(!away.pinned);
    REQUIRE(!IsFloatingToolbarDockCollapsed(away));

    const FloatingToolbarDockState disabled = ReconcileFloatingToolbarDock(pinned, false, true);
    REQUIRE(!disabled.docked);
    REQUIRE(!disabled.pinned);

    // 离开边缘再回来（或重新打开开关）按新停靠处理，默认收起，不继承旧固定状态。
    const FloatingToolbarDockState returned = ReconcileFloatingToolbarDock(away, true, true);
    REQUIRE(returned.docked);
    REQUIRE(!returned.pinned);
    REQUIRE(IsFloatingToolbarDockCollapsed(returned));

    const FloatingToolbarDockState collapsed_stays = ReconcileFloatingToolbarDock({true, false}, true, true);
    REQUIRE(collapsed_stays.docked);
    REQUIRE(!collapsed_stays.pinned);
    REQUIRE(IsFloatingToolbarDockCollapsed(collapsed_stays));
}

TEST_CASE(floating_toolbar_drag_round_trip_forgets_pin_after_leaving_the_edge)
{
    FloatingToolbarDockState state{true, true};
    state = FloatingToolbarDockAfterDrag(state, true, true);
    REQUIRE(state.pinned);
    state = FloatingToolbarDockAfterDrag(state, true, false);
    REQUIRE(!state.docked);
    REQUIRE(!state.pinned);
    state = FloatingToolbarDockAfterDrag(state, true, true);
    REQUIRE(state.docked);
    REQUIRE(!state.pinned);
    REQUIRE(IsFloatingToolbarDockCollapsed(state));

    // 已收起时拖到另一处仍在右边缘的位置，保持收起。
    state = FloatingToolbarDockAfterDrag(state, true, true);
    REQUIRE(IsFloatingToolbarDockCollapsed(state));
}
