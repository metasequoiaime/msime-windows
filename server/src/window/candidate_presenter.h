#pragma once

#include "global/globals.h"
#include "utils/window_utils.h"
#include "window/candidate_layout_limits.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <windows.h>

namespace FanyImeUi
{
struct CandidateMenuMetrics;
}

class CandidatePresenter
{
  public:
    static CandidatePresenter &Instance();

    bool Bind(HWND hwnd);
    bool IsBound() const;
    // 返回这一次有没有画出来并露出候选窗。
    bool ShowFromGlobalState();
    bool ShowFromGlobalState(POINT caret);
    void Hide();
    void Present();
    // 收到隐藏时停掉绘制失败后排着的重试。
    void CancelPresentRetry();
    bool HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
    // Puts the opaque card's top-left exactly on this physical point instead of
    // deriving it from the caret, for when no caret position is known at all.
    // nullptr returns to caret placement; Hide() clears it too.
    void SetPinnedCardOrigin(const POINT *origin);
    // 横排固定宽度时上一帧只画出了前几个候选；没有裁掉时为 -1。去重路径回显绘制时要带上它。
    int LastShownCount() const;

  private:
    CandidatePresenter();
    ~CandidatePresenter();
    CandidatePresenter(const CandidatePresenter &) = delete;
    CandidatePresenter &operator=(const CandidatePresenter &) = delete;

    void RebuildScene();
    void ApplySkin();
    // Returns the generation of the snapshot that was actually rendered, so the caller can echo it
    // back to Global::rendered_candidate_page_generation once the paint is on screen.
    std::uint64_t FillItemsFromUi();
    // `scale` and `limits` are resolved once per show in ShowFromGlobalState so
    // measure, truncation, clamping, sizing and rendering all share one source;
    // an unset (scale == 0) scale makes PlaceAndShow resolve it itself. The size
    // is clamped with the same limits it was measured against, never re-derived:
    // a re-derived half-screen cap would re-lay the card smaller at paint time
    // than the rows it was truncated for.
    bool PlaceAndShow(POINT caret, float widthDip, float heightDip, float cardLeftDip, float cardTopDip,
                      const ResolvedCandidateScale &scale, const CandidateLayoutLimits &limits);
    // 画一帧并呈现；revealing 表示画成功后才会让候选窗露出来。失败时返回 false，并已撤下候选窗、排好重试。
    bool DrawFrame(bool revealing);
    // Hide leaves the host cloaked; clearing it keeps the next uncloak from
    // briefly showing the previous card.
    void PresentEmptyFrame();
    void ArmHoverIfPointerMoved();
    void NoteHoverOverItem(POINT clientPoint);
    void CommitItem(size_t pageIndex);
    // 卷轴展开面板：点选网格里的候选、切换展开、滚到底部时再要一批、滚轮。
    void CommitExpandedItem(size_t gridIndex);
    void SetExpanded(bool expanded);
    void ToggleExpanded();
    void RequestMoreExpandedIfNearEnd();
    void ScrollExpanded(short delta);
    void ShowItemContextMenu(size_t pageIndex, POINT clientPoint);
    void CloseContextMenu(bool restoreHost);
    void OpenFixSubmenu();
    void CloseFixSubmenu();
    void ExpandHostForMenu(POINT clickScreen, const FanyImeUi::CandidateMenuMetrics &metrics);
    // Returns whether the host was grown and has been moved back.
    bool RestoreHostAfterMenu();
    // 动图的帧时钟：Present 之后按场景给出的下一次换帧时刻排一个一次性定时器，到点再 Present。
    // 只在候选窗显示时排；隐藏、换皮肤、窗口销毁时停。
    void ScheduleAnimationFrame();
    void StopAnimationFrames();

    struct Impl;
    struct PresentHost;
    std::unique_ptr<Impl> impl_;
    HWND hwnd_ = nullptr;
    bool bound_ = false;
    bool hoverArmed_ = false;
    bool ignoreSelectionCallback_ = false;
    // Set while PlaceAndShow resizes the host; it presents right afterwards.
    bool placingHost_ = false;
    bool cardOriginPinned_ = false;
    POINT pinnedCardOrigin_{};
    POINT hoverBaseline_{};
    // 已为哪一页报过「指针停在候选上」，同一页只报一次。
    std::uint64_t hoverNotedGeneration_ = 0;
    // 卡片最小宽度：默认 160，外部皮肤的 min_width_dip 与装饰图宽度可以把它撑大，
    // 装饰图因此始终落在卡片宽度之内。
    float cardMinWidthDip_ = 160.0f;
    // 皮肤开了 fit_content：没有默认的 160，卡片宽度也不在同一输入里只增不减。
    bool fitContent_ = false;
    // 只有 v2（canvas）皮肤播放动图；v1 皮肤的图片保持原先的静态首帧。
    bool skinAnimates_ = false;
    // 皮肤要亚克力且系统开着透明效果时，卡片下面垫一层系统毛玻璃（DeviceResources 的 backdrop composition）。
    bool backdropActive_ = false;
    // 这台机器建不起 Windows.UI.Composition（低于 Win10 1903 等）时置位，本次运行不再尝试，退回交换链。
    bool backdropUnavailable_ = false;
    float backdropRadiusDip_ = 0.0f;
    // 动画从候选窗这一次显示起算；隐藏或换皮肤后，下一次显示重新从第一帧开始。
    bool animationClockRunning_ = false;
    std::string lastSkinFingerprint_;
    int lastHostWidthPx_ = 0;
    int lastHostHeightPx_ = 0;
    float lastLayoutWidthDip_ = 0.0f;
    float lastLayoutHeightDip_ = 0.0f;
    // Largest card size kept for the current input (preedit + caret + page,
    // stickyCardKey_); a new key or Hide() starts from the natural size.
    std::wstring stickyCardKey_;
    // 这一页要停靠在候选窗旁的 DR Dict 弹窗显示的词（页面快照的 dr_dict_dock_word）。PlaceAndShow
    // 放好卡片之后连同卡片的屏幕矩形交给 DrDictDock。
    std::wstring drDictDockWord_;
    float stickyCardWidthDip_ = 0.0f;
    float stickyCardHeightDip_ = 0.0f;
    int wheelDeltaAccumulator_ = 0;
    // 卷轴展开面板的界面状态。展开与收起只认展开按钮，继续输入时保持；候选窗关闭时收起。
    bool expanded_ = false;
    // 网格里显示的后续候选，取自最近一次画出来的候选页；expandedStart_ 是第一个的绝对下标。
    int expandedStart_ = 0;
    std::vector<std::wstring> expandedWords_;
    // 上一次请求再展开时网格里有多少个候选，同一批不重复请求。
    size_t expandRequestedCount_ = 0;
    int expandRows_ = 4;
    float expandRowStepDip_ = 30.0f;
    // 画在屏上的那一页的快照，右键菜单的词取自它。
    Global::CandidatePageSnapshotPtr paintedPage_;
    // 最近一次画的候选页第一个候选的绝对下标，横排固定宽度回报「这一页放得下几个」时带上。
    int renderedPageStart_ = 0;
    int lastShownCount_ = -1;
};
