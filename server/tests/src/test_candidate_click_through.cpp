#include "tests/includes/test_framework.h"
#include "window/candidate_click_through.h"

#include <dwmapi.h>

using namespace FanyImeUi;

namespace
{
struct Com
{
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~Com()
    {
        if (SUCCEEDED(result))
        {
            CoUninitialize();
        }
    }
};

struct Host
{
    Com com;
    HWND hwnd = nullptr;
    Host()
    {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, 120, 120, 320, 192,
                               nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        const BOOL cloak = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
        ShowWindow(hwnd, SW_SHOWNA);
    }
    ~Host()
    {
        DestroyWindow(hwnd);
    }
    bool Keeps(LONG x, LONG y) const
    {
        const HRGN region = CreateRectRgn(0, 0, 0, 0);
        const int kind = GetWindowRgn(hwnd, region);
        const bool kept = kind == ERROR || PtInRegion(region, x, y);
        DeleteObject(region);
        return kept;
    }
    bool Whole() const
    {
        const HRGN region = CreateRectRgn(0, 0, 0, 0);
        const bool whole = GetWindowRgn(hwnd, region) == ERROR;
        DeleteObject(region);
        return whole;
    }
    int SettleTimers(CandidateClickThrough &through) const
    {
        int fired = 0;
        const ULONGLONG end = GetTickCount64() + CandidateClickThrough::kSettleMs * 4;
        while (GetTickCount64() < end)
        {
            MSG message;
            while (PeekMessageW(&message, hwnd, WM_TIMER, WM_TIMER, PM_REMOVE))
            {
                fired += through.TakeSettleTimer(message.wParam);
            }
            Sleep(5);
        }
        return fired;
    }
};

struct Counters
{
    int paints = 0;
    int creations = 0;
};

CandidateClickThrough Make(const Host &host, Counters &counters, bool fail = false)
{
    return CandidateClickThrough(
        host.hwnd, [&counters](msimeui::DeviceResources &) { ++counters.paints; },
        [&counters, fail](HWND hwnd, ShadowOverlay::Painter painter) -> std::unique_ptr<ShadowOverlay> {
            ++counters.creations;
            if (fail)
            {
                return nullptr;
            }
            return ShadowOverlay::Create(hwnd, std::move(painter), [](HWND) {});
        });
}

CandidateOutline Card(LONG left, LONG top, LONG right, LONG bottom)
{
    CandidateOutline outline;
    outline.card = {left, top, right, bottom};
    outline.paintsOutside = true;
    return outline;
}

bool OverlayShown(const CandidateClickThrough &through)
{
    return through.OverlayWindow() && IsWindowVisible(through.OverlayWindow());
}
} // namespace

TEST_CASE(clipped_candidate_host_keeps_only_the_card_and_its_extras)
{
    Host host;
    Counters counters;
    auto through = Make(host, counters);
    CandidateOutline outline = Card(32, 20, 232, 100);
    outline.extras = {{200, 60, 310, 180}, {40, 90, 90, 160}};
    through.Clip(outline, 96.0f);
    REQUIRE(host.Keeps(32, 20));
    REQUIRE(host.Keeps(231, 99));
    REQUIRE(host.Keeps(309, 179));
    REQUIRE(host.Keeps(89, 159));
    REQUIRE(!host.Keeps(31, 60));
    REQUIRE(!host.Keeps(232, 30));
    REQUIRE(!host.Keeps(100, 19));
    REQUIRE(!host.Keeps(150, 150));
    REQUIRE(OverlayShown(through));
    REQUIRE_EQ(counters.paints, 1);
    RECT hostRect{};
    RECT overlayRect{};
    GetWindowRect(host.hwnd, &hostRect);
    GetWindowRect(through.OverlayWindow(), &overlayRect);
    REQUIRE(EqualRect(&hostRect, &overlayRect));
}

TEST_CASE(a_change_makes_the_candidate_host_whole_until_it_settles)
{
    Host host;
    Counters counters;
    auto through = Make(host, counters);
    const CandidateOutline outline = Card(32, 20, 232, 100);
    through.Clip(outline, 96.0f);
    through.Change();
    REQUIRE(host.Whole());
    REQUIRE(!OverlayShown(through));
    through.Follow();
    REQUIRE(!OverlayShown(through));
    REQUIRE(!through.TakeSettleTimer(1));
    REQUIRE_EQ(host.SettleTimers(through), 1);
    through.Clip(outline, 96.0f);
    REQUIRE(!host.Whole());
    REQUIRE(OverlayShown(through));
    REQUIRE_EQ(counters.paints, 2);
    REQUIRE_EQ(counters.creations, 1);
}

TEST_CASE(a_dismissed_candidate_host_is_whole_and_leaves_no_timer)
{
    Host host;
    Counters counters;
    auto through = Make(host, counters);
    through.Clip(Card(32, 20, 232, 100), 96.0f);
    through.Change();
    through.Dismiss();
    REQUIRE(host.Whole());
    REQUIRE(!OverlayShown(through));
    REQUIRE_EQ(host.SettleTimers(through), 0);
}

TEST_CASE(a_present_with_a_new_shape_restores_the_whole_window_first)
{
    Host host;
    Counters counters;
    auto through = Make(host, counters);
    const CandidateOutline outline = Card(32, 20, 232, 100);
    through.Clip(outline, 96.0f);
    through.BeforePresent(outline);
    through.AfterPresent(outline);
    REQUIRE(!host.Whole());
    REQUIRE_EQ(counters.paints, 1);
    CandidateOutline submenu = outline;
    submenu.extras = {{200, 60, 310, 180}};
    CandidateOutline wider = outline;
    wider.card.right = 300;
    CandidateOutline rounder = outline;
    rounder.radiusPx = 8.0f;
    for (const CandidateOutline &changed : {submenu, wider, rounder})
    {
        through.Clip(outline, 96.0f);
        through.BeforePresent(changed);
        REQUIRE(host.Whole());
        REQUIRE(!OverlayShown(through));
    }
}

TEST_CASE(an_animation_frame_repaints_the_overlay_without_unclipping)
{
    Host host;
    Counters counters;
    auto through = Make(host, counters);
    CandidateOutline outline = Card(32, 20, 232, 100);
    through.Clip(outline, 96.0f);
    outline.animationFrame = 7;
    through.BeforePresent(outline);
    through.AfterPresent(outline);
    through.AfterPresent(outline);
    REQUIRE(!host.Whole());
    REQUIRE_EQ(counters.paints, 2);
}

TEST_CASE(candidate_skin_without_outside_content_is_clipped_without_an_overlay)
{
    Host host;
    Counters counters;
    auto through = Make(host, counters);
    CandidateOutline outline = Card(32, 20, 232, 100);
    outline.paintsOutside = false;
    through.Clip(outline, 96.0f);
    REQUIRE(!host.Whole());
    REQUIRE_EQ(counters.creations, 0);
    REQUIRE(through.OverlayWindow() == nullptr);
}

TEST_CASE(a_failed_overlay_repaint_drops_the_overlay_and_rebuilds_it_next_time)
{
    Host host;
    Counters counters;
    auto through = Make(host, counters);
    CandidateOutline outline = Card(32, 20, 232, 100);
    through.Clip(outline, 96.0f);
    const HWND first = through.OverlayWindow();
    DestroyWindow(first);
    outline.animationFrame = 1;
    through.AfterPresent(outline);
    REQUIRE(host.Whole());
    REQUIRE(through.OverlayWindow() == nullptr);
    through.Clip(outline, 96.0f);
    REQUIRE(!host.Whole());
    REQUIRE_EQ(counters.creations, 2);
}

TEST_CASE(candidate_overlay_is_abandoned_after_repeated_failures)
{
    Host host;
    Counters counters;
    auto through = Make(host, counters, true);
    const CandidateOutline outline = Card(32, 20, 232, 100);
    for (int i = 0; i < 6; ++i)
    {
        through.Change();
        through.Clip(outline, 96.0f);
        REQUIRE(host.Whole());
    }
    REQUIRE_EQ(counters.creations, CandidateClickThrough::kMaxOverlayFailures);
    through.Reset();
    through.Clip(outline, 96.0f);
    REQUIRE_EQ(counters.creations, CandidateClickThrough::kMaxOverlayFailures + 1);
}

TEST_CASE(a_candidate_host_that_refuses_its_region_is_not_recorded_as_clipped)
{
    Host host;
    Counters counters;
    auto through = Make(host, counters);
    CandidateOutline outline = Card(32, 20, 232, 100);
    outline.paintsOutside = false;
    DestroyWindow(host.hwnd);
    through.Clip(outline, 96.0f);
    outline.paintsOutside = true;
    through.Clip(outline, 96.0f);
    REQUIRE_EQ(counters.creations, 1);
}

TEST_CASE(candidate_click_through_does_not_accumulate_window_resources)
{
    Host host;
    Counters counters;
    auto through = Make(host, counters);
    through.Clip(Card(32, 20, 232, 100), 96.0f);
    through.Change();
    const DWORD gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD user = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    for (int i = 0; i < 500; ++i)
    {
        through.Clip(Card(32, 20, 200 + i % 90, 100 + i % 40), 96.0f);
        SetWindowPos(host.hwnd, nullptr, 120 + i % 30, 120, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        through.Follow();
        if (i % 5 == 0)
        {
            through.Dismiss();
        }
        else
        {
            through.Change();
        }
    }
    through.Dismiss();
    REQUIRE(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) <= gdi + 4);
    REQUIRE(GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS) <= user + 2);
}
