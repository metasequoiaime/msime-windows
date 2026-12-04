#include "tests/includes/test_framework.h"

#include "window/floating_toolbar_icon_button.h"
#include "window/host_pointer_dispatch.h"

#include "msimeui/Controls.h"
#include "msimeui/Layout.h"
#include "msimeui/Scene.h"
#include "msimeui/Window.h"

#include <windows.h>

#include <cmath>
#include <memory>
#include <vector>

namespace
{
using FanyImeUi::DispatchHostPointerMessage;
using FanyImeUi::HostRepaint;
using FanyImeUi::ToolbarIconButton;
using msimeui::CandidateList;
using msimeui::MenuFlyoutItem;
using msimeui::Scene;
using msimeui::StackPanel;
using msimeui::Window;

constexpr wchar_t kProbeClassName[] = L"MetasequoiaHostPointerDispatchProbe";
constexpr float kMenuWidthDip = 240.0f;
constexpr float kMenuHeightDip = 120.0f;
constexpr float kCandidateItemHeightDip = 28.0f;
constexpr float kToolbarButtonDip = 32.0f;
constexpr int kOffscreenPosition = -20000;
constexpr int kRowA = 0;
constexpr int kRowB = 1;
constexpr float kDpis[] = {96.0f, 144.0f};

int g_paintCount = 0;

struct HoverEvent
{
    int row;
    bool hovered;
};

LRESULT CALLBACK ProbeWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_PAINT)
    {
        PAINTSTRUCT paint = {};
        BeginPaint(hwnd, &paint);
        EndPaint(hwnd, &paint);
        ++g_paintCount;
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void EnsureProbeClassRegistered()
{
    static const bool registered = [] {
        WNDCLASSEXW windowClass = {};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = ProbeWindowProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = kProbeClassName;
        return RegisterClassExW(&windowClass) != 0;
    }();
    REQUIRE(registered);
}

int PixelsFromDips(float dips, float dpi)
{
    return static_cast<int>(std::lround(dips * dpi / 96.0f));
}

bool UpdateRegionPending(HWND hwnd)
{
    return GetUpdateRect(hwnd, nullptr, FALSE) != FALSE;
}

void ClearUpdateRegion(HWND hwnd)
{
    ValidateRect(hwnd, nullptr);
}

void DrainWindowQueue(HWND hwnd)
{
    MSG message = {};
    while (PeekMessageW(&message, hwnd, 0, 0, PM_REMOVE))
    {
        DispatchMessageW(&message);
    }
}

class ProbeWindow : public Window
{
  public:
    ProbeWindow(float dpi, int widthPx, int heightPx) : Window(L"host-pointer-probe", L"", 1, 1)
    {
        EnsureProbeClassRegistered();
        const HWND hwnd = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, kProbeClassName, L"", WS_POPUP,
                                          kOffscreenPosition, kOffscreenPosition, widthPx, heightPx, nullptr, nullptr,
                                          GetModuleHandleW(nullptr), nullptr);
        REQUIRE(hwnd != nullptr);
        const bool adopted = AdoptExistingHwnd(hwnd);
        if (!adopted)
        {
            // 构造失败时析构不会执行，先销毁窗口再报错，免得残留到同进程的后续用例。
            DestroyWindow(hwnd);
        }
        REQUIRE(adopted);
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        SetStealFocusOnClick(false);
        SetDpiOverride(dpi);
    }

    ~ProbeWindow()
    {
        if (GetCapture() == GetHandle())
        {
            ReleaseCapture();
        }
        DestroyWindow(GetHandle());
    }
};

class MenuProbe
{
  public:
    explicit MenuProbe(float dpi)
        : window_(dpi, PixelsFromDips(kMenuWidthDip, dpi), PixelsFromDips(kMenuHeightDip, dpi)),
          first_(std::make_shared<MenuFlyoutItem>(L"A", false)), second_(std::make_shared<MenuFlyoutItem>(L"B", false))
    {
        first_->SetOnHover([this](bool hovered) { hovers_.push_back({kRowA, hovered}); });
        second_->SetOnHover([this](bool hovered) { hovers_.push_back({kRowB, hovered}); });
        auto column = std::make_shared<StackPanel>(2.0f);
        column->AddChild(first_);
        column->AddChild(second_);
        auto scene = std::make_unique<Scene>();
        scene->SetRoot(column);
        window_.SetScene(std::move(scene));
        Settle();
    }

    Window &Host()
    {
        return window_;
    }

    HWND Hwnd() const
    {
        return window_.GetHandle();
    }

    const std::vector<HoverEvent> &Hovers() const
    {
        return hovers_;
    }

    POINT CenterOf(int row) const
    {
        const RECT pixels = window_.DipsToClientPixels(Item(row).GetBounds());
        return {(pixels.left + pixels.right) / 2, (pixels.top + pixels.bottom) / 2};
    }

    POINT PointIn(int row, int step) const
    {
        POINT point = CenterOf(row);
        point.x += step % 5 - 2;
        return point;
    }

    HostRepaint Move(POINT point)
    {
        return DispatchHostPointerMessage(window_, WM_MOUSEMOVE, 0, MAKELPARAM(point.x, point.y));
    }

    void Settle()
    {
        DrainWindowQueue(Hwnd());
        ClearUpdateRegion(Hwnd());
        hovers_.clear();
        g_paintCount = 0;
    }

  private:
    const MenuFlyoutItem &Item(int row) const
    {
        return row == kRowA ? *first_ : *second_;
    }

    ProbeWindow window_;
    std::shared_ptr<MenuFlyoutItem> first_;
    std::shared_ptr<MenuFlyoutItem> second_;
    std::vector<HoverEvent> hovers_;
};

class CandidateProbe
{
  public:
    explicit CandidateProbe(float dpi)
        : window_(dpi, PixelsFromDips(kMenuWidthDip, dpi), PixelsFromDips(kMenuHeightDip, dpi)),
          list_(std::make_shared<CandidateList>(kCandidateItemHeightDip))
    {
        list_->AddItem(MakeCandidate(L"1", L"候选一"));
        list_->AddItem(MakeCandidate(L"2", L"候选二"));
        list_->AddItem(MakeCandidate(L"3", L"候选三"));
        auto scene = std::make_unique<Scene>();
        scene->SetRoot(list_);
        window_.SetScene(std::move(scene));
        DrainWindowQueue(Hwnd());
        ClearUpdateRegion(Hwnd());
        g_paintCount = 0;
    }

    HWND Hwnd() const
    {
        return window_.GetHandle();
    }

    CandidateList &List()
    {
        return *list_;
    }

    POINT CenterOf(size_t index) const
    {
        const RECT pixels = window_.DipsToClientPixels(list_->GetItemBounds(index));
        return {(pixels.left + pixels.right) / 2, (pixels.top + pixels.bottom) / 2};
    }

    POINT PointIn(size_t index, int step) const
    {
        POINT point = CenterOf(index);
        point.x += step % 5 - 2;
        return point;
    }

    HostRepaint Move(POINT point)
    {
        return DispatchHostPointerMessage(window_, WM_MOUSEMOVE, 0, MAKELPARAM(point.x, point.y));
    }

  private:
    static CandidateList::Item MakeCandidate(const wchar_t *label, const wchar_t *text)
    {
        CandidateList::Item item;
        item.label = label;
        item.text = text;
        return item;
    }

    ProbeWindow window_;
    std::shared_ptr<CandidateList> list_;
};
class ToolbarProbe
{
  public:
    explicit ToolbarProbe(float dpi)
        : window_(dpi, PixelsFromDips(kMenuWidthDip, dpi), PixelsFromDips(kMenuHeightDip, dpi)),
          first_(std::make_shared<ToolbarIconButton>(0, L"", L"中", kToolbarButtonDip, kToolbarButtonDip)),
          second_(std::make_shared<ToolbarIconButton>(0, L"", L"英", kToolbarButtonDip, kToolbarButtonDip))
    {
        auto column = std::make_shared<StackPanel>(2.0f);
        column->AddChild(first_);
        column->AddChild(second_);
        auto scene = std::make_unique<Scene>();
        scene->SetRoot(column);
        window_.SetScene(std::move(scene));
        DrainWindowQueue(Hwnd());
        ClearUpdateRegion(Hwnd());
    }

    HWND Hwnd() const
    {
        return window_.GetHandle();
    }

    POINT CenterOf(int row) const
    {
        const RECT pixels = window_.DipsToClientPixels((row == kRowA ? *first_ : *second_).GetBounds());
        return {(pixels.left + pixels.right) / 2, (pixels.top + pixels.bottom) / 2};
    }

    POINT PointIn(int row, int step) const
    {
        POINT point = CenterOf(row);
        point.x += step % 5 - 2;
        return point;
    }

    HostRepaint Move(POINT point)
    {
        return DispatchHostPointerMessage(window_, WM_MOUSEMOVE, 0, MAKELPARAM(point.x, point.y));
    }

  private:
    ProbeWindow window_;
    std::shared_ptr<ToolbarIconButton> first_;
    std::shared_ptr<ToolbarIconButton> second_;
};
} // namespace

TEST_CASE(host_pointer_thousand_moves_paint_once_per_hover_change)
{
    constexpr int kMoves = 1000;
    constexpr int kStepsThatChangeHover = 3;
    for (float dpi : kDpis)
    {
        MenuProbe probe(dpi);
        for (int step = 0; step < kMoves; ++step)
        {
            const int row = (step >= 300 && step < 700) ? kRowB : kRowA;
            REQUIRE(probe.Move(probe.PointIn(row, step)) == HostRepaint::OnPaint);
            DrainWindowQueue(probe.Hwnd());
        }
        REQUIRE(probe.Hovers().size() == 5);
        REQUIRE(g_paintCount == kStepsThatChangeHover);
    }
}

TEST_CASE(candidate_pointer_moves_with_hover_arming_stay_clean)
{
    constexpr int kMoves = 200;
    for (float dpi : kDpis)
    {
        CandidateProbe probe(dpi);
        REQUIRE(probe.Move(probe.CenterOf(0)) == HostRepaint::OnPaint);
        REQUIRE(UpdateRegionPending(probe.Hwnd()));
        ClearUpdateRegion(probe.Hwnd());
        for (int step = 0; step < kMoves; ++step)
        {
            probe.List().SetHoverEnabled(true);
            REQUIRE(probe.Move(probe.PointIn(0, step)) == HostRepaint::OnPaint);
        }
        REQUIRE(!UpdateRegionPending(probe.Hwnd()));
    }
}

TEST_CASE(toolbar_pointer_moves_inside_button_keep_update_region_clear)
{
    for (float dpi : kDpis)
    {
        ToolbarProbe probe(dpi);
        REQUIRE(probe.Move(probe.CenterOf(kRowA)) == HostRepaint::OnPaint);
        REQUIRE(UpdateRegionPending(probe.Hwnd()));
        ClearUpdateRegion(probe.Hwnd());
        for (int step = 0; step < 200; ++step)
        {
            REQUIRE(probe.Move(probe.PointIn(kRowA, step)) == HostRepaint::OnPaint);
        }
        REQUIRE(!UpdateRegionPending(probe.Hwnd()));
    }
}
