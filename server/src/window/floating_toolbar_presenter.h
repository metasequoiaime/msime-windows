#pragma once

#include <memory>
#include <optional>
#include <windows.h>

namespace msimeui
{
class DeviceResources;
}

// What the last layout left behind for the next one: the measured bar size (0 until the first
// successful measure) and the off-screen margin the host was placed with, so a resize that
// changes it (shadow toggled) can keep the visible bar where it was.
struct FloatingToolbarHostGeometry
{
    double content_width_dip = 0.0;
    double content_height_dip = 0.0;
    std::optional<RECT> insets_px;
};

class FloatingToolbarPresenter
{
  public:
    static FloatingToolbarPresenter &Instance();

    bool Bind(HWND hwnd);
    bool IsBound() const;
    FloatingToolbarHostGeometry &HostGeometry();
    void Present();
    // Whole-toolbar opacity (0..1) for the auto-hide fade; redraws on change.
    void SetOpacity(float opacity);
    void ApplyTheme();
    void ApplyAppearance();
    // suggestedRect: WM_DPICHANGED's recommended placement (lParam).
    void RelayoutHost(FLOAT scaleOverride = 0.0f, const RECT *suggestedRect = nullptr);
    void SyncUi(int cnEn, int doubleSingleByte, int punctuation, int englishInputMode, int capsLock,
                int japaneseInputMode);
    // 停靠右侧边缘时的展示状态：docked && !pinned 时只保留拖动条。
    // hovered 只影响收起状态下拖动条的箭头方向。
    void SetDockPresentation(bool docked, bool collapsed, bool hovered);
    bool HitCaptionDrag(POINT clientPoint) const;
    bool HitDragHandle(POINT clientPoint) const;
    // 图片皮肤展开态里不含按钮的背景区域：按下后拖动仍移动窗口，未移动松开则折叠。
    bool HitImageBackground(POINT clientPoint) const;
    // Physical px per side of transparent margin (shadow, or the stroke slack
    // when the shadow is off) that may hang off a
    // screen edge (KeepRectOnVisibleScreens' offscreenInsets), for a host of
    // the given physical size. Everything inside it is the bar and its border.
    RECT ShadowInsetsPx(int hostWidthPx, int hostHeightPx, FLOAT scale) const;
    // 工具栏窗口该裁成的形状（窗口坐标），归 presenter 所有：条形模式是卡片；皮肤图片模式是图里不透明的
    // 像素加按钮框，读不出图时为空。
    HRGN ShapeRegion() const;
    bool HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
    // 叠加窗口跟上工具栏窗口的位置、显隐、cloak 与层序。
    void FollowShadowOverlay();

  private:
    FloatingToolbarPresenter();
    ~FloatingToolbarPresenter();
    FloatingToolbarPresenter(const FloatingToolbarPresenter &) = delete;
    FloatingToolbarPresenter &operator=(const FloatingToolbarPresenter &) = delete;

    void RebuildScene();
    // Rebuilds ShapeRegion for a background image drawn at this many physical px,
    // plus the button boxes at `scale` physical px per DIP.
    void UpdateShape(int imageWidthPx, int imageHeightPx, float scale);
    // Animated skin images: one timer per frame while the toolbar is on screen.
    void ScheduleAnimationFrame();
    void StopAnimationFrames();
    void SyncShadowOverlay();
    void InvalidateShadowOverlay();
    void PaintShadow(msimeui::DeviceResources &resources);

    struct Impl;
    std::unique_ptr<Impl> impl_;
    HWND hwnd_ = nullptr;
    bool bound_ = false;
    FloatingToolbarHostGeometry geometry_;
};
