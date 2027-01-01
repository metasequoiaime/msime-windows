// 悬浮工具栏宿主：按配置计算尺寸、拖动后收回可见屏幕并记住位置、随 DPI 重新布局与放置、
// 显隐决策与自动隐藏，以及 WndProcFtbWindow。
#include "window/ime_windows_internal.h"
#include "global/globals.h"
#include "config/ime_config.h"
#include "ipc/ipc.h"
#include "ime_windows.h"
#include "window/floating_toolbar_presenter.h"
#include "defines/defines.h"
#include "defines/globals.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <string>
#include <fmt/xchar.h>
#include "utils/window_utils.h"
#include "window/floating_toolbar_placement_policy.h"
#include "window/floating_toolbar_dock_policy.h"
#include "window/floating_toolbar_size_policy.h"
#include "window/floating_toolbar_visibility_policy.h"
#include "log/ftb_diag_log.h"
#include <windowsx.h>

using namespace ime_windows_detail;

namespace
{
// UI thread only.
struct FloatingToolbarController
{
    bool ime_active = false;
    bool hidden_for_fullscreen = false;
    // Last foreground window accounted for. The event hook and the poll fallback share it so
    // a window change is settled exactly once.
    HWND last_foreground_window = nullptr;
    FanyImeUi::FloatingToolbarPlacementPolicy placement;
    // auto_hidden survives focus changes, IME activation and config syncs on purpose: only a
    // toolbar-visible input state change or a settings change brings the toolbar back,
    // otherwise every focus switch would re-show it.
    bool auto_hidden = false;
    bool auto_hide_armed = false;
    bool auto_hide_fading = false;
    ULONGLONG auto_hide_deadline = 0;
    ULONGLONG auto_hide_fade_start = 0;
    // Set when a finished fade hid the host at alpha 0; the next show owes it 255.
    bool alpha_cleared = false;
    // Right-edge dock state (issue #205). pinned means the user clicked the
    // handle to keep the full toolbar open while still docked.
    FanyImeUi::FloatingToolbarDockState dock;
    bool drag_handle_hovered = false;
    // 拖动条或图片皮肤空白背景按下后先由宿主跟踪：移动超过系统拖动阈值再交给
    // 系统移动循环，未移动松开则作为点击切换固定展开。
    bool dock_click_pressed = false;
    POINT dock_click_press_screen{};
    bool dock_click_drag_handoff = false;
};
FloatingToolbarController g_toolbar;
} // namespace

namespace ime_windows_detail
{
bool IsImeActive()
{
    return g_toolbar.ime_active;
}

void SetImeActive(bool active)
{
    g_toolbar.ime_active = active;
}

int ConfiguredFloatingToolbarWidth()
{
    const FloatingToolbarItemsConfig &items = GetConfiguredFloatingToolbarItems();
    const int optional_item_count = static_cast<int>(items.fullwidth) + static_cast<int>(items.punctuation) +
                                    static_cast<int>(items.character_set) + static_cast<int>(items.emoji) +
                                    static_cast<int>(items.screen_keyboard) + static_cast<int>(items.handwriting) +
                                    static_cast<int>(items.settings);
    return FanyImeUi::FloatingToolbarDesignWidthDip(optional_item_count, GetConfiguredFloatingToolbarScale(),
                                                    GetConfiguredFloatingToolbarFontSize());
}

int ConfiguredFloatingToolbarHeight()
{
    return FanyImeUi::FloatingToolbarDesignHeightDip(GetConfiguredFloatingToolbarScale(),
                                                     GetConfiguredFloatingToolbarFontSize());
}

bool FloatingToolbarItemsEqual(const FloatingToolbarItemsConfig &left, const FloatingToolbarItemsConfig &right)
{
    return left.fullwidth == right.fullwidth && left.punctuation == right.punctuation &&
           left.character_set == right.character_set && left.emoji == right.emoji &&
           left.screen_keyboard == right.screen_keyboard && left.handwriting == right.handwriting &&
           left.settings == right.settings;
}
} // namespace ime_windows_detail

namespace
{
// Transparent shadow margin that may hang off a screen edge, so the visible bar
// can sit flush with it like the Windows language bar. ClipWindowToVisibleScreens
// then keeps that overhang from drawing or swallowing clicks over the taskbar.
RECT FloatingToolbarShadowInsetsPx(int hostWidthPx, int hostHeightPx, FLOAT scale)
{
    if (FloatingToolbarPresenter::Instance().IsBound())
    {
        return FloatingToolbarPresenter::Instance().ShadowInsetsPx(hostWidthPx, hostHeightPx, scale);
    }
    return {};
}

// 皮肤图片模式的工具栏是异形窗口：裁到屏幕内的同时要保住图片的形状，不能拿矩形把它盖掉。
void ClipFloatingToolbarToVisibleScreens(HWND hwnd)
{
    ClipWindowToVisibleScreens(hwnd, ScreenArea::WorkArea, FloatingToolbarPresenter::Instance().ShapeRegion());
}

void KeepFloatingToolbarInsideVisibleScreens(HWND hwnd)
{
    RECT rect{};
    if (!hwnd || !GetWindowRect(hwnd, &rect))
    {
        return;
    }

    // Pull the toolbar back on the monitor nearest to its center. Picking the
    // monitor with MonitorFromRect's largest intersection made a toolbar that
    // straddles a seam (mixed-DPI setups, or a secondary screen taller than the
    // primary) snap back to the screen it came from.
    const RECT before = rect;
    HMONITOR monitor = nullptr;
    if (!KeepRectOnVisibleScreens(
            rect, ScreenArea::WorkArea, &monitor,
            FloatingToolbarShadowInsetsPx(rect.right - rect.left, rect.bottom - rect.top, GetWindowScale(hwnd))))
    {
        ClipFloatingToolbarToVisibleScreens(hwnd);
        return;
    }

    SetWindowPos(hwnd, nullptr, rect.left, rect.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    ClipFloatingToolbarToVisibleScreens(hwnd);

    MONITORINFO info{sizeof(info)};
    GetMonitorInfo(monitor, &info);
    FTB_DIAG_LOGF(L"ftb drag clamped from ({},{}) to ({},{}) work=({},{})-({},{})", before.left, before.top, rect.left,
                  rect.top, info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom);
}

// Record where the drag ended so the next start puts the toolbar back there.
// The bar's own top-left is stored, not the host's, so toggling the shadow
// margin between runs does not shift it.
void RememberFloatingToolbarPosition(HWND hwnd)
{
    RECT rect{};
    if (!hwnd || !GetWindowRect(hwnd, &rect))
    {
        return;
    }
    const RECT insets =
        FloatingToolbarShadowInsetsPx(rect.right - rect.left, rect.bottom - rect.top, GetWindowScale(hwnd));
    const int x = rect.left + insets.left;
    const int y = rect.top + insets.top;
    if (!SetConfiguredFloatingToolbarPosition(x, y))
    {
        FTB_DIAG_LOGF(L"ftb position save failed ({},{})", x, y);
    }
}

void UpdateFloatingToolbarHandleHoverFromCursor()
{
    if (!::host_windows.toolbar)
    {
        return;
    }
    bool hovered = false;
    if (FanyImeUi::IsFloatingToolbarDockCollapsed(g_toolbar.dock) && FloatingToolbarPresenter::Instance().IsBound() &&
        IsWindowVisible(::host_windows.toolbar) && !IsWindowInMoveSizeLoop(::host_windows.toolbar))
    {
        POINT cursor{};
        RECT rect{};
        if (GetCursorPos(&cursor) && GetWindowRect(::host_windows.toolbar, &rect) && PtInRect(&rect, cursor))
        {
            POINT client = cursor;
            ScreenToClient(::host_windows.toolbar, &client);
            hovered = FloatingToolbarPresenter::Instance().HitDragHandle(client);
        }
    }
    if (g_toolbar.drag_handle_hovered == hovered)
    {
        return;
    }
    g_toolbar.drag_handle_hovered = hovered;
    if (FloatingToolbarPresenter::Instance().IsBound())
    {
        FloatingToolbarPresenter::Instance().SetDockPresentation(
            g_toolbar.dock.docked, FanyImeUi::IsFloatingToolbarDockCollapsed(g_toolbar.dock), hovered);
    }
}

void ApplyFloatingToolbarDockPresentation(const wchar_t *reason)
{
    if (!::host_windows.toolbar || !FloatingToolbarPresenter::Instance().IsBound())
    {
        return;
    }
    FTB_DIAG_LOGF(L"ftb dock reason={} docked={} collapsed={}", reason, g_toolbar.dock.docked ? 1 : 0,
                  FanyImeUi::IsFloatingToolbarDockCollapsed(g_toolbar.dock) ? 1 : 0);
    g_toolbar.drag_handle_hovered = false;
    FloatingToolbarPresenter::Instance().SetDockPresentation(
        g_toolbar.dock.docked, FanyImeUi::IsFloatingToolbarDockCollapsed(g_toolbar.dock), false);
    UpdateFloatingToolbarHandleHoverFromCursor();
    RememberFloatingToolbarPosition(::host_windows.toolbar);
}

void ReconcileFloatingToolbarDock(const wchar_t *reason, bool after_drag = false)
{
    if (!::host_windows.toolbar || !FloatingToolbarPresenter::Instance().IsBound())
    {
        return;
    }
    RECT rect{};
    if (!GetWindowRect(::host_windows.toolbar, &rect))
    {
        return;
    }
    const RECT insets = FloatingToolbarShadowInsetsPx(rect.right - rect.left, rect.bottom - rect.top,
                                                      GetWindowScale(::host_windows.toolbar));
    const int left = rect.left + insets.left;
    const int top = rect.top + insets.top;
    const int right = rect.right - insets.right;
    const int bottom = rect.bottom - insets.bottom;
    const POINT center{(left + right) / 2, (top + bottom) / 2};
    const MonitorCoordinates work = GetMonitorCoordinatesFromPoint(center);
    const bool at_right_edge =
        FanyImeUi::IsFloatingToolbarAtRightEdge(left, top, right, bottom, work.left, work.top, work.right, work.bottom);
    const bool enabled = GetConfiguredFloatingToolbarEdgeHide();
    const FanyImeUi::FloatingToolbarDockState next =
        after_drag ? FanyImeUi::FloatingToolbarDockAfterDrag(g_toolbar.dock, enabled, at_right_edge)
                   : FanyImeUi::ReconcileFloatingToolbarDock(g_toolbar.dock, enabled, at_right_edge);
    if (next.docked == g_toolbar.dock.docked && next.pinned == g_toolbar.dock.pinned)
    {
        return;
    }
    g_toolbar.dock = next;
    ApplyFloatingToolbarDockPresentation(reason);
}

// Recompute FTB outer HWND from design DIPs * current DPI. Placement used to be
// SWP_NOSIZE-only, so a live display-scale change left the host stuck at the
// create-time physical size while the content grew.
//
// reset_to_default_corner=true 用于启动和显示配置变化之后：有拖动记录就放回记录的位置，
// 否则放到主屏右下角。false 保持当前左上角，输入法激活、退出全屏和切换选项都不会撤销用户的拖动。
//
// scaleOverride>0: use that factor (WM_DPICHANGED's wParam) instead of
// GetWindowScale, which can briefly lag the message's new DPI.
//
// suggestedRect: WM_DPICHANGED's recommended placement (lParam). Windows
// computes it for the new DPI, keeping the toolbar under the cursor during a
// caption drag without flipping back and forth across the seam.
void LayoutFloatingToolbar(HWND hwnd, bool reset_to_default_corner, FLOAT scaleOverride = 0.0f,
                           const RECT *suggestedRect = nullptr)
{
    if (!hwnd)
    {
        return;
    }
    FloatingToolbarHostGeometry &geometry = FloatingToolbarPresenter::Instance().HostGeometry();
    int widthDip = 0;
    int heightDip = 0;
    if (geometry.content_width_dip > 1.0 && geometry.content_height_dip > 1.0)
    {
        widthDip = static_cast<int>(std::ceil(geometry.content_width_dip));
        heightDip = static_cast<int>(std::ceil(geometry.content_height_dip));
    }
    else
    {
        widthDip = ConfiguredFloatingToolbarWidth();
        heightDip = ConfiguredFloatingToolbarHeight();
    }
    FLOAT scale = scaleOverride > 0.0f ? scaleOverride : GetWindowScale(hwnd);
    if (scale <= 0.0f)
    {
        scale = 1.0f;
    }
    // Half-screen cap so content layout and HWND agree before show.
    HalfScreenDipLimits limits = QueryHalfScreenDipLimitsForHwnd(hwnd);
    if (scaleOverride > 0.0f)
    {
        if (suggestedRect)
        {
            // The host is about to land on the suggested rect's monitor.
            limits.monitor = QueryHalfScreenDipLimitsForPoint({suggestedRect->left, suggestedRect->top}).monitor;
        }
        const double monitorWidthPx = static_cast<double>((std::max)(1, limits.monitor.right - limits.monitor.left));
        const double monitorHeightPx = static_cast<double>((std::max)(1, limits.monitor.bottom - limits.monitor.top));
        limits.scale = scale;
        limits.maxWidthDip = (monitorWidthPx * 0.5) / static_cast<double>(scale);
        limits.maxHeightDip = (monitorHeightPx * 0.5) / static_cast<double>(scale);
    }
    widthDip = static_cast<int>(std::ceil(ClampWidthDipToHalfScreen(static_cast<double>(widthDip), limits)));
    heightDip = static_cast<int>(std::ceil(ClampHeightDipToHalfScreen(static_cast<double>(heightDip), limits)));
    // The presenter measures its shadow margin into the scene.
    const int width = static_cast<int>(std::ceil(widthDip * static_cast<double>(scale)));
    const int height = static_cast<int>(std::ceil(heightDip * static_cast<double>(scale)));
    const int cornerInset = static_cast<int>(std::lround(10.0 * static_cast<double>(scale)));
    const RECT shadowInsets = FloatingToolbarShadowInsetsPx(width, height, scale);
    int posX = 0;
    int posY = 0;
    bool restoredSavedPosition = false;
    int savedX = 0;
    int savedY = 0;
    if (reset_to_default_corner && GetConfiguredFloatingToolbarPosition(savedX, savedY))
    {
        // The saved point is the bar's top-left; the host starts one shadow
        // margin further up-left. The monitor it was on may be gone or smaller
        // now, so it is pulled back onto a visible screen after SetWindowPos.
        posX = savedX - shadowInsets.left;
        posY = savedY - shadowInsets.top;
        restoredSavedPosition = true;
    }
    else if (reset_to_default_corner)
    {
        // The inset is measured from the visible bar, not the shadow margin.
        MonitorCoordinates coordinates = GetMainMonitorCoordinates();
        const int taskbarHeight = GetTaskbarHeight();
        posX = coordinates.right - width + shadowInsets.right - cornerInset;
        posY = coordinates.bottom - height + shadowInsets.bottom - taskbarHeight - cornerInset;
    }
    else
    {
        // When optional buttons are added, the toolbar grows to the right from
        // the existing top-left; keep the resized host reachable without
        // pinning it to the monitor it currently sits on.
        // Toggling the shadow changes the margin, not the bar: the previous
        // insets keep the bar itself in place and inside the work area.
        const POINT pos = PlaceResizedHost(hwnd, width, height, suggestedRect, shadowInsets,
                                           geometry.insets_px ? &*geometry.insets_px : nullptr);
        posX = pos.x;
        posY = pos.y;
    }
    // Never touch Z-order here: HWND_TOP would cover an open tray menu. Topmost
    // for the toolbar is owned by EnsureSmallWindowsTopmost / lazy pin order.
    SetLastError(0);
    const BOOL ok = SetWindowPos(hwnd, nullptr, posX, posY, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    geometry.insets_px = shadowInsets;
    ClipFloatingToolbarToVisibleScreens(hwnd);
    if (restoredSavedPosition)
    {
        KeepFloatingToolbarInsideVisibleScreens(hwnd);
    }
    if (FloatingToolbarPresenter::Instance().IsBound())
    {
        FloatingToolbarPresenter::Instance().Present();
    }
    (void)ok;
}

void ScheduleFloatingToolbarDpiRemeasure(HWND hwnd)
{
    if (!hwnd)
    {
        return;
    }
    KillTimer(hwnd, TIMER_ID_FTB_DPI_REMEASURE);
    SetTimer(hwnd, TIMER_ID_FTB_DPI_REMEASURE, 1, nullptr);
}

void PlaceFloatingToolbarOnScreen(HWND hwnd)
{
    LayoutFloatingToolbar(hwnd, true);
    ReconcileFloatingToolbarDock(L"place");
}

void ScheduleFloatingToolbarRestore(HWND hwnd)
{
    SetTimer(hwnd, TIMER_ID_FTB_DISPLAY_SETTLE, kFloatingToolbarDisplaySettleMs, nullptr);
}

ULONGLONG FloatingToolbarAutoHideDelayMs()
{
    return static_cast<ULONGLONG>(GetConfiguredFloatingToolbarAutoHideDelay()) * 1000ULL;
}

void SetFloatingToolbarAlpha(BYTE alpha)
{
    // The host has no redirection surface, so the fade is drawn by the
    // presenter rather than applied as a layered-window alpha. A lost alpha
    // would leave an invisible toolbar, so every path that ends a fade puts
    // 255 back.
    FloatingToolbarPresenter::Instance().SetOpacity(static_cast<float>(alpha) / 255.0f);
}

void RestoreFloatingToolbarAlpha()
{
    if (g_toolbar.alpha_cleared)
    {
        g_toolbar.alpha_cleared = false;
        SetFloatingToolbarAlpha(255);
    }
}

// GetCursorPos and GetWindowRect are both physical pixels under per-monitor-v2,
// so this needs no DPI conversion. Sampling the rect instead of tracking mouse
// messages also covers the caption drag area. A window region (an image-mode
// skin's shape, or the part left on screen) narrows it: the cursor over a
// clipped-away pixel is over whatever lies behind.
bool IsCursorOverFloatingToolbar()
{
    POINT cursor{};
    RECT rect{};
    if (!GetCursorPos(&cursor) || !GetWindowRect(::host_windows.toolbar, &rect) || !PtInRect(&rect, cursor))
    {
        return false;
    }
    bool inside = true;
    if (HRGN region = CreateRectRgn(0, 0, 0, 0))
    {
        if (GetWindowRgn(::host_windows.toolbar, region) != ERROR)
        {
            inside = PtInRegion(region, cursor.x - rect.left, cursor.y - rect.top) != FALSE;
        }
        DeleteObject(region);
    }
    return inside;
}

void CancelFloatingToolbarAutoHideFade()
{
    if (!g_toolbar.auto_hide_fading)
    {
        return;
    }
    KillTimer(::host_windows.toolbar, TIMER_ID_FTB_AUTO_HIDE_FADE);
    g_toolbar.auto_hide_fading = false;
    SetFloatingToolbarAlpha(255);
}

void DisarmFloatingToolbarAutoHide()
{
    if (!::host_windows.toolbar)
    {
        return;
    }
    KillTimer(::host_windows.toolbar, TIMER_ID_FTB_AUTO_HIDE);
    g_toolbar.auto_hide_armed = false;
    CancelFloatingToolbarAutoHideFade();
}

// Starts a fresh countdown. Callers decide whether an already-running one
// should be restarted; a mere re-apply (focus change) keeps it running.
void ArmFloatingToolbarAutoHide()
{
    if (!::host_windows.toolbar || !GetConfiguredFloatingToolbarAutoHide())
    {
        return;
    }
    CancelFloatingToolbarAutoHideFade();
    g_toolbar.auto_hide_deadline = GetTickCount64() + FloatingToolbarAutoHideDelayMs();
    if (!g_toolbar.auto_hide_armed)
    {
        SetTimer(::host_windows.toolbar, TIMER_ID_FTB_AUTO_HIDE, kFloatingToolbarAutoHidePollMs, nullptr);
        g_toolbar.auto_hide_armed = true;
    }
}

void PollFloatingToolbarAutoHide()
{
    if (!GetConfiguredFloatingToolbarAutoHide() || !IsWindowVisible(::host_windows.toolbar))
    {
        DisarmFloatingToolbarAutoHide();
        return;
    }
    const ULONGLONG now = GetTickCount64();
    // Hover is interaction. A toolbar that is still cloaked would make the
    // hide a no-op, so the countdown only runs on a settled toolbar.
    if (IsCursorOverFloatingToolbar() || !FloatingToolbarPresenter::Instance().IsBound() ||
        IsHostWindowCloaked(::host_windows.toolbar))
    {
        CancelFloatingToolbarAutoHideFade();
        g_toolbar.auto_hide_deadline = now + FloatingToolbarAutoHideDelayMs();
        return;
    }
    if (!g_toolbar.auto_hide_fading && now >= g_toolbar.auto_hide_deadline)
    {
        FTB_DIAG_LOGF(L"ftb auto-hide fade started delay={}s", GetConfiguredFloatingToolbarAutoHideDelay());
        g_toolbar.auto_hide_fading = true;
        g_toolbar.auto_hide_fade_start = now;
        SetTimer(::host_windows.toolbar, TIMER_ID_FTB_AUTO_HIDE_FADE, kFloatingToolbarAutoHideFadeStepMs, nullptr);
    }
}

void StepFloatingToolbarAutoHideFade()
{
    if (!g_toolbar.auto_hide_fading)
    {
        KillTimer(::host_windows.toolbar, TIMER_ID_FTB_AUTO_HIDE_FADE);
        return;
    }
    if (!IsWindowVisible(::host_windows.toolbar))
    {
        // Hidden underneath the fade by someone else (fullscreen hook).
        CancelFloatingToolbarAutoHideFade();
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (IsCursorOverFloatingToolbar())
    {
        CancelFloatingToolbarAutoHideFade();
        g_toolbar.auto_hide_deadline = now + FloatingToolbarAutoHideDelayMs();
        return;
    }
    const ULONGLONG elapsed = now - g_toolbar.auto_hide_fade_start;
    if (elapsed < kFloatingToolbarAutoHideFadeMs)
    {
        const ULONGLONG remaining = kFloatingToolbarAutoHideFadeMs - elapsed;
        SetFloatingToolbarAlpha(static_cast<BYTE>(remaining * 255ULL / kFloatingToolbarAutoHideFadeMs));
        return;
    }
    FTB_DIAG_LOGF(L"ftb auto-hide fade finished");
    g_toolbar.auto_hidden = true;
    // Hide at alpha 0 and leave it there: restoring 255 here (directly, or via
    // the cancel path in Disarm) paints one opaque frame before or during the
    // DWM hide transition. The next show restores the alpha instead.
    KillTimer(::host_windows.toolbar, TIMER_ID_FTB_AUTO_HIDE_FADE);
    g_toolbar.auto_hide_fading = false;
    SetFloatingToolbarAlpha(0);
    g_toolbar.alpha_cleared = true;
    DisarmFloatingToolbarAutoHide();
    HideFloatingToolbarHost();
    if (IsWindowVisible(::host_windows.toolbar) && !IsHostWindowCloaked(::host_windows.toolbar))
    {
        // The hide did not take, so the host is still on screen.
        RestoreFloatingToolbarAlpha();
    }
}
} // namespace

void RestartFloatingToolbarAutoHide(const wchar_t *reason)
{
    if (!::host_windows.toolbar)
    {
        return;
    }
    g_toolbar.auto_hidden = false;
    DisarmFloatingToolbarAutoHide();
    ApplyConfiguredFloatingToolbarVisibility(reason);
}

void RefreshFloatingToolbarDock(const wchar_t *reason)
{
    if (!::host_windows.toolbar || IsWindowInMoveSizeLoop(::host_windows.toolbar))
    {
        return;
    }
    ReconcileFloatingToolbarDock(reason, false);
}

void RevealAutoHiddenFloatingToolbar(const wchar_t *reason)
{
    if (!::host_windows.toolbar || !GetConfiguredFloatingToolbarAutoHide())
    {
        return;
    }
    if (g_toolbar.auto_hidden)
    {
        g_toolbar.auto_hidden = false;
        ApplyConfiguredFloatingToolbarVisibility(reason);
    }
    if (IsWindowVisible(::host_windows.toolbar))
    {
        ArmFloatingToolbarAutoHide();
    }
}

namespace
{
// Windows' own auxiliary input surfaces (the emoji panel, the touch keyboard) are
// hosted by the Windows text input host, and this product's own panels (tray menu,
// emoji / keyboard / handwriting) either belong to this process or live beside the
// Server in the same installation. The TIP treats focus moving to them as a
// temporary suspension and deliberately keeps the toolbar up (see
// floating_toolbar_visibility_policy.h and windows/src/Thread/ThreadFocusSink.cpp),
// so the foreground rule below must not read them as "another input method took
// over".
//
// The settings window is the exception: it is a configuration surface, not a text
// target, so there is no input state to show. Keeping the toolbar up there leaves
// the previous window's CN/EN, punctuation and width on screen with nothing to
// apply them to, which reads as a toolbar that stopped refreshing.
bool IsAuxiliaryInputProcess(DWORD process_id)
{
    if (process_id == 0)
    {
        return false;
    }
    if (process_id == GetCurrentProcessId())
    {
        return true;
    }

    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_id);
    if (!process)
    {
        return false;
    }

    wchar_t image_path[MAX_PATH * 2] = {};
    DWORD image_path_size = static_cast<DWORD>(ARRAYSIZE(image_path));
    const bool queried = QueryFullProcessImageNameW(process, 0, image_path, &image_path_size) != FALSE;
    CloseHandle(process);
    if (!queried)
    {
        return false;
    }

    const wchar_t *image_name = wcsrchr(image_path, L'\\');
    image_name = image_name ? image_name + 1 : image_path;
    if (_wcsicmp(image_name, L"TextInputHost.exe") == 0)
    {
        return true;
    }
    if (_wcsicmp(image_name, L"MetasequoiaImeSettings.exe") == 0)
    {
        return false;
    }

    wchar_t server_path[MAX_PATH * 2] = {};
    if (GetModuleFileNameW(nullptr, server_path, static_cast<DWORD>(ARRAYSIZE(server_path))) == 0)
    {
        return false;
    }

    const std::filesystem::path image_directory = std::filesystem::path(image_path).parent_path();
    const std::filesystem::path server_directory = std::filesystem::path(server_path).parent_path();
    return CompareStringOrdinal(image_directory.c_str(), -1, server_directory.c_str(), -1, TRUE) == CSTR_EQUAL;
}

// Windows' "Let me use a different input method for each app window" leaves this
// text service loaded in the window the user just left: focus moves to a thread
// that never had it, so no terminal deactivation is reported and the toolbar
// would keep hanging over an application that uses another input method. Decide
// from the foreground window's input thread instead of waiting for an edge this
// mode never sends.
//
// The active client cannot answer this. A route-only suspension clears it on
// every focus change inside a host (see event_listener_pipes.cpp), so it reads
// as "nothing is active" while the TIP is still loaded, connected and shown in
// the window the user is looking at. Connected ownership survives that.
bool ForegroundWindowUsesThisIme()
{
    const HWND foreground = GetForegroundWindow();
    if (!foreground || !IsWindow(foreground))
    {
        // Nothing to attribute the toolbar to; the TIP lifecycle owns it.
        return true;
    }

    DWORD foreground_process = 0;
    GetWindowThreadProcessId(foreground, &foreground_process);
    if (IsAuxiliaryInputProcess(foreground_process))
    {
        return true;
    }

    return IsForegroundInputThreadConnectedPipeClient();
}
} // namespace

void ScheduleFloatingToolbarForegroundReconcile()
{
    if (!::host_windows.toolbar || !IsWindow(::host_windows.toolbar))
    {
        return;
    }
    g_toolbar.last_foreground_window = GetForegroundWindow();
    // Only the newest foreground window matters: restarting the timer keeps a
    // single pending decision, so a burst of activations costs one apply.
    KillTimer(::host_windows.toolbar, TIMER_ID_FTB_FOREGROUND_SETTLE);
    SetTimer(::host_windows.toolbar, TIMER_ID_FTB_FOREGROUND_SETTLE, kFloatingToolbarForegroundSettleMs, nullptr);
}

void PollFloatingToolbarForegroundChange()
{
    if (!::host_windows.toolbar || !IsWindow(::host_windows.toolbar))
    {
        return;
    }
    const HWND foreground = GetForegroundWindow();
    if (foreground == g_toolbar.last_foreground_window)
    {
        return;
    }
    ScheduleFloatingToolbarForegroundReconcile();
}

void ApplyConfiguredFloatingToolbarVisibility(const wchar_t *reason)
{
    if (!::host_windows.toolbar)
    {
        FTB_DIAG_LOGF(L"apply reason={} skipped: toolbar window not created yet", reason);
        return;
    }
    SyncFloatingToolbarListeners();
    // IPC ownership and this flag can only disagree in one direction. Terminal
    // deactivation clears the active client, so a live client alongside an
    // inactive flag is never legitimate: it means a WM_IMEACTIVATE edge was
    // lost, most often because the activation raced candidate-window creation.
    // Nothing else re-evaluates visibility afterwards, so the toolbar would stay
    // hidden until the user changed focus again.
    const uint64_t active_client = GetActivePipeClient().client_id;
    if (active_client != 0 && !g_toolbar.ime_active)
    {
        FTB_DIAG_LOGF(L"reconcile reason={} active_client={} repairs ime_active false -> true", reason, active_client);
        g_toolbar.ime_active = true;
    }

    const HWND foreground = GetForegroundWindow();
    const bool fullscreen = foreground && CheckFullscreen(foreground);
    const bool configured = GetConfiguredFloatingToolbarEnabled();
    // Switching the feature off must not leave the toolbar stuck hidden.
    if (!GetConfiguredFloatingToolbarAutoHide())
    {
        g_toolbar.auto_hidden = false;
    }
    const bool foreground_uses_ime = ForegroundWindowUsesThisIme();
    const bool should_show = FanyImeUi::ShouldShowFloatingToolbar(configured, fullscreen, g_toolbar.ime_active,
                                                                  g_toolbar.auto_hidden, foreground_uses_ime);
    const bool is_visible = IsWindowVisible(::host_windows.toolbar) != FALSE;
    const bool presenter_ready = FloatingToolbarPresenter::Instance().IsBound();

    // Each host-state snapshot crosses into DWM and walks the child windows, and
    // a burst of queued activations can drive hundreds of applies through here on
    // the UI thread. Collapsing identical consecutive records keeps the trace
    // complete without letting the diagnostics starve the UI thread.
    bool trace = false;
    if (::DiagnosticLog::IsEnabled())
    {
        // Every input of the decision, so a blank toolbar can be attributed to a
        // specific term rather than guessed at. Cloak and presenter readiness
        // matter more than IsWindowVisible once the host exists.
        std::wstring decision = fmt::format(
            L"apply reason={} active_client={} ime_active={} configured={} fullscreen={} "
            L"auto_hidden={} foreground_uses_ime={} "
            L"should_show={} was_visible={} was_cloaked={} presenter_ready={}",
            reason, active_client, g_toolbar.ime_active, configured, fullscreen, g_toolbar.auto_hidden,
            foreground_uses_ime, should_show, is_visible, IsHostWindowCloaked(::host_windows.toolbar), presenter_ready);
        // The foreground window is not necessarily the process that hosts the TSF
        // client (UWP apps are framed by ApplicationFrameHost, and elevated
        // windows do not even deliver the foreground event to this process), so
        // name both threads. Without them a wrong hide/show cannot be attributed.
        DWORD foreground_process = 0;
        const DWORD foreground_thread = foreground ? GetWindowThreadProcessId(foreground, &foreground_process) : 0;
        DWORD focus_thread = 0;
        GUITHREADINFO focus_info{sizeof(focus_info)};
        if (foreground_thread != 0 && GetGUIThreadInfo(foreground_thread, &focus_info) && focus_info.hwndFocus)
        {
            focus_thread = GetWindowThreadProcessId(focus_info.hwndFocus, nullptr);
        }
        decision += fmt::format(L" fg={}:{} focus_tid={}", foreground_process, foreground_thread, focus_thread);

        // Applies are confined to the UI thread, so plain statics suffice.
        static std::wstring last_decision;
        static unsigned long long repeats = 0;
        trace = decision != last_decision;
        if (!trace)
        {
            ++repeats;
        }
        else
        {
            if (repeats != 0)
            {
                FTB_DIAG_LOGF(L"  (preceding apply record repeated {} more times)", repeats);
                repeats = 0;
            }
            last_decision = decision;
            ::DiagnosticLog::Write(decision);
            // The decision above only explains a hidden toolbar. A blank one
            // needs the host state, which nothing else reports.
            FTB_DIAG_LOGF(L"  state before reason={} {}", reason, DescribeFloatingToolbarHostState());
        }
    }
    // Whatever the decision was, record what it actually produced. A show that
    // leaves the state unchanged is the failure being hunted here.
    struct StateAfter
    {
        const wchar_t *reason;
        bool trace;
        ~StateAfter()
        {
            if (trace)
            {
                FTB_DIAG_LOGF(L"  state after  reason={} {}", reason, DescribeFloatingToolbarHostState());
            }
        }
    } state_after{reason, trace};

    if (should_show)
    {
        // Keep the dragged position across IME activate / config / fullscreen
        // exit. Only resize for the current DPI.
        LayoutFloatingToolbar(::host_windows.toolbar, false);
        EnsureSmallWindowsTopmost(L"show-floating-toolbar");
        // Ensure may pin FTB last while the tray menu is open; put the menu
        // back on top without a visible flash. IsWindowVisible() cannot express
        // "open" here: the menu host spends all of startup visible-but-cloaked.
        if (IsTrayMenuOpenToUser())
        {
            RaiseTrayMenuAboveSmallWindows(L"after-show-floating-toolbar");
        }
        // Still hidden here, so putting the alpha back cannot flash.
        RestoreFloatingToolbarAlpha();
        if (!is_visible)
        {
            ShowWindow(::host_windows.toolbar, SW_SHOWNA);
        }
        // Reveal only once there is something to reveal: without a presenter
        // uncloaking would just park an empty transparent rectangle on screen.
        if (presenter_ready)
        {
            SetHostWindowCloaked(::host_windows.toolbar, false);
        }
        // A toolbar coming back from hidden counts down afresh; one that was
        // already up keeps its running countdown across repeated applies.
        if (!is_visible || !g_toolbar.auto_hide_armed)
        {
            ArmFloatingToolbarAutoHide();
        }
    }
    else
    {
        DisarmFloatingToolbarAutoHide();
        if (is_visible)
        {
            HideFloatingToolbarHost();
        }
    }
}

void HideOrRestoreFloatingToolbarForFullscreen(HWND foreground)
{
    if (CheckFullscreen(foreground))
    {
        if (IsWindowVisible(::host_windows.toolbar))
        {
            // This hides the toolbar for as long as the foreground window keeps
            // looking fullscreen, so a false positive here is indistinguishable
            // from the toolbar failing to appear. Name the window that caused
            // it: an overlay from a screenshot tool or a borderless app is very
            // hard to tell apart from a real fullscreen client afterwards.
            wchar_t foreground_class[64] = {};
            GetClassNameW(foreground, foreground_class, ARRAYSIZE(foreground_class));
            RECT foreground_rect{};
            GetWindowRect(foreground, &foreground_rect);
            FTB_DIAG_LOGF(L"fullscreen detected: class={} rect=({},{},{}x{}) -> hiding toolbar", foreground_class,
                          foreground_rect.left, foreground_rect.top, foreground_rect.right - foreground_rect.left,
                          foreground_rect.bottom - foreground_rect.top);
            HideFloatingToolbarHost();
            g_toolbar.hidden_for_fullscreen = true;
        }
    }
    else if (g_toolbar.hidden_for_fullscreen)
    {
        ApplyConfiguredFloatingToolbarVisibility(L"fullscreen-exit");
        g_toolbar.hidden_for_fullscreen = false;
    }
}

// A toolbar whose presenter never came up has nothing to hide; keep it cloaked
// so it stays out of the way.
void HideFloatingToolbarHost()
{
    if (!::host_windows.toolbar)
    {
        return;
    }
    // The fullscreen hook calls this directly, so without a line here the trace
    // shows a toolbar that became hidden with no apply to account for it.
    const bool presenter_ready = FloatingToolbarPresenter::Instance().IsBound();
    FTB_DIAG_LOGF(L"hide host presenter_ready={}", presenter_ready);
    if (!presenter_ready)
    {
        SetHostWindowCloaked(::host_windows.toolbar, true);
        return;
    }
    ShowWindow(::host_windows.toolbar, SW_HIDE);
}

void ApplyConfiguredFloatingToolbarSize()
{
    if (FloatingToolbarPresenter::Instance().IsBound())
    {
        FloatingToolbarPresenter::Instance().ApplyAppearance();
        return;
    }
    LayoutFloatingToolbar(::host_windows.toolbar, false);
}

namespace
{
void RemeasureFloatingToolbarAfterDpiChange(HWND /*hwnd*/)
{
    if (FloatingToolbarPresenter::Instance().IsBound())
    {
        FloatingToolbarPresenter::Instance().RelayoutHost();
    }
}

void RestoreFloatingToolbarToUserPosition(HWND hwnd)
{
    LayoutFloatingToolbar(hwnd, true);
    RemeasureFloatingToolbarAfterDpiChange(hwnd);
    LayoutFloatingToolbar(hwnd, true);
    ReconcileFloatingToolbarDock(L"restore-position");
}
} // namespace

LRESULT CALLBACK WndProcFtbWindow(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    // The floating toolbar is persistent, so it cannot rely on being re-themed
    // on the next show (unlike the tray menu, which re-themes on every open).
    if (IsSystemLightDarkToggle(message, lParam) && FloatingToolbarPresenter::Instance().IsBound())
    {
        FloatingToolbarPresenter::Instance().ApplyTheme();
    }

    if (message == WM_NCHITTEST && FloatingToolbarPresenter::Instance().IsBound())
    {
        POINT client{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd, &client);
        if (FloatingToolbarPresenter::Instance().HitCaptionDrag(client))
        {
            return HTCAPTION;
        }
        return HTCLIENT;
    }

    if ((message == WM_NCLBUTTONDOWN || message == WM_NCLBUTTONDBLCLK) && wParam == HTCAPTION)
    {
        if (g_toolbar.dock_click_drag_handoff)
        {
            g_toolbar.dock_click_drag_handoff = false;
        }
        else
        {
            POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd, &point);
            if (FloatingToolbarPresenter::Instance().HitDragHandle(point) ||
                (g_toolbar.dock.docked && FloatingToolbarPresenter::Instance().HitImageBackground(point)))
            {
                g_toolbar.dock_click_pressed = true;
                GetCursorPos(&g_toolbar.dock_click_press_screen);
                SetCapture(hwnd);
                return 0;
            }
        }
    }

    if (g_toolbar.dock_click_pressed)
    {
        if (message == WM_MOUSEMOVE || message == WM_NCMOUSEMOVE)
        {
            POINT cursor{};
            if (GetCursorPos(&cursor))
            {
                const int threshold_x = (std::max)(1, GetSystemMetrics(SM_CXDRAG));
                const int threshold_y = (std::max)(1, GetSystemMetrics(SM_CYDRAG));
                if (std::abs(cursor.x - g_toolbar.dock_click_press_screen.x) >= threshold_x ||
                    std::abs(cursor.y - g_toolbar.dock_click_press_screen.y) >= threshold_y)
                {
                    g_toolbar.dock_click_pressed = false;
                    g_toolbar.dock_click_drag_handoff = true;
                    ReleaseCapture();
                    SendMessage(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(cursor.x, cursor.y));
                    return 0;
                }
            }
            return 0;
        }
        if (message == WM_LBUTTONUP || message == WM_NCLBUTTONUP)
        {
            g_toolbar.dock_click_pressed = false;
            if (GetCapture() == hwnd)
            {
                ReleaseCapture();
            }
            POINT cursor{};
            bool on_handle = false;
            bool on_image_background = false;
            if (GetCursorPos(&cursor))
            {
                ScreenToClient(hwnd, &cursor);
                on_handle = FloatingToolbarPresenter::Instance().HitDragHandle(cursor);
                on_image_background = !on_handle && g_toolbar.dock.docked &&
                                      FloatingToolbarPresenter::Instance().HitImageBackground(cursor);
            }
            if ((on_handle || on_image_background) && g_toolbar.dock.docked)
            {
                g_toolbar.dock = FanyImeUi::FloatingToolbarDockAfterClick(g_toolbar.dock);
                ApplyFloatingToolbarDockPresentation(on_image_background ? L"image-background-click" : L"handle-click");
            }
            UpdateFloatingToolbarHandleHoverFromCursor();
            return 0;
        }
        if (message == WM_CAPTURECHANGED)
        {
            g_toolbar.dock_click_pressed = false;
            return 0;
        }
    }

    if (FloatingToolbarPresenter::Instance().HandleMessage(message, wParam, lParam))
    {
        return message == WM_ERASEBKGND ? 1 : 0;
    }

    switch (message)
    {
    case WM_NCMOUSEMOVE:
        if (FanyImeUi::IsFloatingToolbarDockCollapsed(g_toolbar.dock))
        {
            TRACKMOUSEEVENT tracking{};
            tracking.cbSize = sizeof(tracking);
            tracking.dwFlags = TME_LEAVE | TME_NONCLIENT;
            tracking.hwndTrack = hwnd;
            TrackMouseEvent(&tracking);
            UpdateFloatingToolbarHandleHoverFromCursor();
        }
        return DefWindowProc(hwnd, message, wParam, lParam);

    case WM_NCMOUSELEAVE:
        UpdateFloatingToolbarHandleHoverFromCursor();
        break;

    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case UPDATE_FTB_STATUS: {
        int capsLockState = (wParam >> 3) & 0x1;
        int cnEnState = (wParam >> 2) & 0x1;
        int doubleSingleByteState = (wParam >> 1) & 0x1;
        int puncState = wParam & 0x1;
        UpdateFtbCnEnAndDoubleSingleAndPuncState(cnEnState, doubleSingleByteState, puncState, capsLockState);
        break;
    }

    case UPDATE_FTB_ENGLISH_INPUT_MODE:
        UpdateFtbEnglishInputModeState(wParam != 0 ? 1 : 0);
        break;

    case UPDATE_FTB_INPUT_MODE:
        UpdateFtbInputModeState(wParam != 0 ? 1 : 0);
        // A runtime language switch changes no file. The config sync compares against what it
        // last saw, so it has to see the switched state before the next config change.
        RequestConfiguredStateSync();
        break;

    case UPDATE_FTB_CAPS_LOCK:
        UpdateFtbCapsLockState(wParam != 0 ? 1 : 0);
        BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::CapsLockChanged,
                                               wParam != 0 ? L"1" : L"0");
        break;

    case WM_EXITSIZEMOVE: {
        // Native caption dragging runs a modal move loop. Clamp only after that
        // loop ends so movement remains smooth and crossing to another monitor
        // is never blocked. A remeasure still pending from a mid-drag DPI change
        // runs first, so the clamp sees the final size and the toolbar does not
        // jump a second time when the timer fires.
        if (KillTimer(hwnd, TIMER_ID_FTB_DPI_REMEASURE))
        {
            RemeasureFloatingToolbarAfterDpiChange(hwnd);
        }
        KeepFloatingToolbarInsideVisibleScreens(hwnd);
        const bool moved = g_toolbar.placement.DragEnded();
        if (moved)
        {
            RememberFloatingToolbarPosition(hwnd);
            ReconcileFloatingToolbarDock(L"drag-end", true);
        }
        if (g_toolbar.placement.RestorePending())
        {
            ScheduleFloatingToolbarRestore(hwnd);
        }
        UpdateFloatingToolbarHandleHoverFromCursor();
        return 0;
    }

    case WM_ENTERSIZEMOVE:
        g_toolbar.placement.DragStarted();
        return DefWindowProc(hwnd, message, wParam, lParam);

    case WM_MOVING:
        g_toolbar.placement.DragMoved();
        return DefWindowProc(hwnd, message, wParam, lParam);

    case WM_WINDOWPOSCHANGED: {
        // Follow the caption drag live, so the shadow shows again as soon as the
        // bar leaves an edge and is trimmed as soon as it reaches one.
        const auto *pos = reinterpret_cast<const WINDOWPOS *>(lParam);
        if (pos && (pos->flags & (SWP_NOMOVE | SWP_NOSIZE)) != (SWP_NOMOVE | SWP_NOSIZE))
        {
            ClipFloatingToolbarToVisibleScreens(hwnd);
        }
        return DefWindowProc(hwnd, message, wParam, lParam);
    }

    case WM_DPICHANGED: {
        const FLOAT scale = HIWORD(wParam) / 96.0f;
        // Apply Windows' recommended placement, also mid-drag: it keeps the
        // toolbar under the cursor so the DPI does not flip back and forth.
        const RECT *suggested = reinterpret_cast<const RECT *>(lParam);
        if (FloatingToolbarPresenter::Instance().IsBound())
        {
            FloatingToolbarPresenter::Instance().RelayoutHost(scale, suggested);
            ScheduleFloatingToolbarDpiRemeasure(hwnd);
            return 0;
        }
        // Size from DIPs * the DPI in wParam (GetWindowScale can lag).
        FloatingToolbarPresenter::Instance().HostGeometry().content_width_dip = 0.0;
        FloatingToolbarPresenter::Instance().HostGeometry().content_height_dip = 0.0;
        LayoutFloatingToolbar(hwnd, false, scale > 0.0f ? scale : 0.0f, suggested);
        ScheduleFloatingToolbarDpiRemeasure(hwnd);
        return 0;
    }

    case WM_DISPLAYCHANGE: {
        // Resolution-only switches may not send WM_DPICHANGED. Reclamp + remasure.
        ScheduleFloatingToolbarDpiRemeasure(hwnd);
        g_toolbar.placement.DisplayChanged();
        ScheduleFloatingToolbarRestore(hwnd);
        return 0;
    }

    case WM_TIMER: {
        if (wParam == TIMER_ID_FTB_FOREGROUND_POLL)
        {
            PollFloatingToolbarForegroundChange();
            break;
        }
        if (wParam == TIMER_ID_PLACE_FTB)
        {
            KillTimer(hwnd, TIMER_ID_PLACE_FTB);
            PlaceFloatingToolbarOnScreen(hwnd);
            break;
        }
        if (wParam == TIMER_ID_FTB_AUTO_HIDE)
        {
            PollFloatingToolbarAutoHide();
            break;
        }
        if (wParam == TIMER_ID_FTB_AUTO_HIDE_FADE)
        {
            StepFloatingToolbarAutoHideFade();
            break;
        }
        if (wParam == TIMER_ID_FTB_FOREGROUND_SETTLE)
        {
            KillTimer(hwnd, TIMER_ID_FTB_FOREGROUND_SETTLE);
            // The new foreground window and the activation it belongs to have had
            // their chance to arrive; whatever the state is now stands.
            ApplyConfiguredFloatingToolbarVisibility(L"foreground-settle");
            break;
        }
        if (wParam == TIMER_ID_FTB_DPI_REMEASURE)
        {
            KillTimer(hwnd, TIMER_ID_FTB_DPI_REMEASURE);
            RemeasureFloatingToolbarAfterDpiChange(hwnd);
            ReconcileFloatingToolbarDock(L"dpi-remeasure");
            break;
        }
        if (wParam == TIMER_ID_FTB_DISPLAY_SETTLE)
        {
            KillTimer(hwnd, TIMER_ID_FTB_DISPLAY_SETTLE);
            if (g_toolbar.placement.TakeRestore(IsWindowInMoveSizeLoop(hwnd)))
            {
                RestoreFloatingToolbarToUserPosition(hwnd);
            }
            break;
        }
        break;
    }
    default: {
        return DefWindowProc(hwnd, message, wParam, lParam);
    }
    }
    return 0;
}
