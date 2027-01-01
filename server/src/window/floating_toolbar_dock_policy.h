#pragma once

namespace FanyImeUi
{
// 贴边停靠的右边缘判定允许 2 个物理像素的舍入误差。
constexpr int kFloatingToolbarDockEdgeTolerancePx = 2;

struct FloatingToolbarDockState
{
    bool docked = false;
    bool pinned = false;
};

enum class FloatingToolbarHandleGlyph
{
    Grip,
    ChevronRight,
    ChevronLeft,
};

inline bool IsFloatingToolbarDockCollapsed(const FloatingToolbarDockState &state)
{
    return state.docked && !state.pinned;
}

inline bool IsFloatingToolbarAtRightEdge(int visibleLeft, int visibleTop, int visibleRight, int visibleBottom,
                                         int workLeft, int workTop, int workRight, int workBottom)
{
    (void)visibleLeft;
    (void)workLeft;
    if (visibleRight <= visibleLeft || visibleBottom <= visibleTop)
    {
        return false;
    }
    if (visibleBottom <= workTop || visibleTop >= workBottom)
    {
        return false;
    }
    return visibleRight >= workRight - kFloatingToolbarDockEdgeTolerancePx &&
           visibleRight <= workRight + kFloatingToolbarDockEdgeTolerancePx;
}

// 设置变化、启动定位、显示变化后的重新判定：新停到右边缘时默认收起；
// 已经在右边缘且此前由用户点击固定展开时保留固定状态。
inline FloatingToolbarDockState ReconcileFloatingToolbarDock(FloatingToolbarDockState previous, bool enabled,
                                                             bool atRightEdge)
{
    if (!enabled || !atRightEdge)
    {
        return {};
    }
    return {true, previous.docked && previous.pinned};
}

// 拖动结束：拖到非右侧边缘（或关闭功能）时展开并解除停靠；
// 拖到右边缘时，原本固定展开的保持固定，其他情况收起。
inline FloatingToolbarDockState FloatingToolbarDockAfterDrag(FloatingToolbarDockState before, bool enabled,
                                                             bool atRightEdge)
{
    if (!enabled || !atRightEdge)
    {
        return {};
    }
    return {true, before.docked && before.pinned};
}

// 点击拖动条只在已停靠时切换固定展开/收起。
inline FloatingToolbarDockState FloatingToolbarDockAfterClick(FloatingToolbarDockState state)
{
    if (!state.docked)
    {
        return state;
    }
    state.pinned = !state.pinned;
    return state;
}

// 未停靠显示拖动手柄；收起时显示 >，鼠标悬停后显示 <；
// 已固定展开时显示 <，提示再次点击可收起。
inline FloatingToolbarHandleGlyph ResolveFloatingToolbarHandleGlyph(const FloatingToolbarDockState &state, bool hovered)
{
    if (!state.docked)
    {
        return FloatingToolbarHandleGlyph::Grip;
    }
    if (!state.pinned && !hovered)
    {
        return FloatingToolbarHandleGlyph::ChevronRight;
    }
    return FloatingToolbarHandleGlyph::ChevronLeft;
}
} // namespace FanyImeUi
