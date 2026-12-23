#include "tests/includes/test_framework.h"
#include "window/shadow_overlay.h"

#include <cmath>
#include <d2d1.h>
#include <dwmapi.h>
#include <vector>
#include <wincodec.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;
using namespace FanyImeUi;

namespace
{
bool InsideRounded(float x, float y, float l, float t, float r, float b, float radius)
{
    if (x < l || x > r || y < t || y > b)
    {
        return false;
    }
    const float dx = (std::max)({l + radius - x, x - (r - radius), 0.0f});
    const float dy = (std::max)({t + radius - y, y - (b - radius), 0.0f});
    return dx * dx + dy * dy <= radius * radius;
}

struct Owner
{
    HWND hwnd = nullptr;
    Owner(int x, int y, int width, int height, DWORD extraStyle = 0)
    {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | extraStyle, L"STATIC", L"", WS_POPUP, x, y, width,
                               height, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        const BOOL cloak = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
    }
    ~Owner()
    {
        if (IsWindow(hwnd))
        {
            DestroyWindow(hwnd);
        }
    }
};

std::unique_ptr<ShadowOverlay> MakeOverlay(HWND owner, int *paints = nullptr, int *clips = nullptr)
{
    return ShadowOverlay::Create(
        owner,
        [paints](msimeui::DeviceResources &resources) {
            if (paints && resources.GetRenderTarget())
            {
                ++*paints;
            }
        },
        [clips](HWND) {
            if (clips)
            {
                ++*clips;
            }
        });
}

RECT RectOf(HWND hwnd)
{
    RECT rect{};
    GetWindowRect(hwnd, &rect);
    return rect;
}
} // namespace

TEST_CASE(card_region_keeps_every_card_pixel_and_drops_the_margin)
{
    for (const float scale : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f})
    {
        for (const float radiusDip : {0.0f, 4.0f, 8.0f, 17.5f})
        {
            const RECT card{static_cast<LONG>(std::floor(15.3f * scale)), static_cast<LONG>(std::floor(13.3f * scale)),
                            static_cast<LONG>(std::ceil(216.7f * scale)), static_cast<LONG>(std::ceil(49.7f * scale))};
            const float radius = radiusDip * scale;
            const HRGN region = CreateCardRegion(card, radius);
            REQUIRE(region != nullptr);
            bool keepsCard = true;
            bool dropsOutside = true;
            for (LONG y = card.top - 4; y < card.bottom + 4; ++y)
            {
                for (LONG x = card.left - 4; x < card.right + 4; ++x)
                {
                    bool touched = false;
                    for (int sy = 0; sy <= 4 && !touched; ++sy)
                    {
                        for (int sx = 0; sx <= 4 && !touched; ++sx)
                        {
                            touched =
                                InsideRounded(x + 0.1f + sx * 0.2f, y + 0.1f + sy * 0.2f, static_cast<float>(card.left),
                                              static_cast<float>(card.top), static_cast<float>(card.right),
                                              static_cast<float>(card.bottom), radius);
                        }
                    }
                    const bool kept = PtInRegion(region, x, y) != FALSE;
                    keepsCard = keepsCard && (!touched || kept);
                    const bool outsideRect = x < card.left || x >= card.right || y < card.top || y >= card.bottom;
                    dropsOutside = dropsOutside && (!outsideRect || !kept);
                }
            }
            REQUIRE(keepsCard);
            REQUIRE(dropsOutside);
            if (radius >= 12.0f)
            {
                REQUIRE(!PtInRegion(region, card.left + 1, card.top + 1));
                REQUIRE(!PtInRegion(region, card.right - 2, card.bottom - 2));
            }
            DeleteObject(region);
        }
    }
}

TEST_CASE(clearing_the_card_region_removes_exactly_the_pixels_the_toolbar_window_keeps)
{
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    {
        ComPtr<IWICImagingFactory> wic;
        ComPtr<ID2D1Factory> factory;
        REQUIRE(
            SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))));
        REQUIRE(SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())));
        for (const float dpi : {96.0f, 120.0f, 144.0f, 168.0f, 192.0f})
        {
            ComPtr<IWICBitmap> bitmap;
            REQUIRE(SUCCEEDED(wic->CreateBitmap(64, 48, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap)));
            ComPtr<ID2D1RenderTarget> target;
            REQUIRE(SUCCEEDED(factory->CreateWicBitmapRenderTarget(
                bitmap.Get(),
                D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), dpi, dpi),
                target.GetAddressOf())));
            const RECT card{7, 5, 55, 41};
            const HRGN region = CreateCardRegion(card, 11.0f);
            target->BeginDraw();
            target->Clear(D2D1::ColorF(1, 0, 0, 1));
            ClearRegion(target.Get(), region);
            REQUIRE(SUCCEEDED(target->EndDraw()));
            std::vector<BYTE> pixels(64 * 48 * 4);
            REQUIRE(SUCCEEDED(bitmap->CopyPixels(nullptr, 64 * 4, static_cast<UINT>(pixels.size()), pixels.data())));
            bool exact = true;
            for (int y = 0; y < 48; ++y)
            {
                for (int x = 0; x < 64; ++x)
                {
                    const int alpha = pixels[(y * 64 + x) * 4 + 3];
                    exact = exact && alpha == (PtInRegion(region, x, y) ? 0 : 255);
                }
            }
            DeleteObject(region);
            REQUIRE(exact);
        }
    }
    if (SUCCEEDED(com))
    {
        CoUninitialize();
    }
}

TEST_CASE(shadow_overlay_is_a_click_through_unowned_window_that_never_takes_focus)
{
    Owner owner(120, 120, 300, 90);
    const HWND foreground = GetForegroundWindow();
    auto overlay = MakeOverlay(owner.hwnd);
    REQUIRE(overlay != nullptr);
    const HWND hwnd = overlay->Handle();
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const LONG_PTR wanted =
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    REQUIRE_EQ(style & wanted, wanted);
    REQUIRE((style & WS_EX_APPWINDOW) == 0);
    REQUIRE(GetWindow(hwnd, GW_OWNER) == nullptr);
    ShowWindow(owner.hwnd, SW_SHOWNA);
    overlay->Follow();
    REQUIRE_EQ(GetForegroundWindow(), foreground);
    BYTE alpha = 0;
    DWORD flags = 0;
    REQUIRE(GetLayeredWindowAttributes(hwnd, nullptr, &alpha, &flags));
    REQUIRE_EQ(static_cast<int>(alpha), 255);
}

TEST_CASE(shadow_overlay_follows_the_owner_position_size_and_visibility)
{
    Owner owner(120, 120, 300, 90);
    int clips = 0;
    auto overlay = MakeOverlay(owner.hwnd, nullptr, &clips);
    REQUIRE(overlay != nullptr);
    const HWND hwnd = overlay->Handle();
    overlay->Follow();
    REQUIRE(!IsWindowVisible(hwnd));

    ShowWindow(owner.hwnd, SW_SHOWNA);
    overlay->Follow();
    REQUIRE(IsWindowVisible(hwnd));
    RECT expected = RectOf(owner.hwnd);
    RECT actual = RectOf(hwnd);
    REQUIRE(EqualRect(&expected, &actual));
    REQUIRE(clips >= 1);

    const int clipsBefore = clips;
    SetWindowPos(owner.hwnd, nullptr, 260, 200, 420, 110, SWP_NOZORDER | SWP_NOACTIVATE);
    overlay->Follow();
    expected = RectOf(owner.hwnd);
    actual = RectOf(hwnd);
    REQUIRE(EqualRect(&expected, &actual));
    REQUIRE(clips > clipsBefore);

    ShowWindow(owner.hwnd, SW_HIDE);
    overlay->Follow();
    REQUIRE(!IsWindowVisible(hwnd));
}

bool IsAbove(HWND upper, HWND lower)
{
    for (HWND next = GetWindow(upper, GW_HWNDNEXT); next; next = GetWindow(next, GW_HWNDNEXT))
    {
        if (next == lower)
        {
            return true;
        }
    }
    return false;
}

bool IsTopmostWindow(HWND hwnd)
{
    return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}

ShadowOverlay *followedOverlay = nullptr;

LRESULT CALLBACK FollowingOwnerProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_WINDOWPOSCHANGED && followedOverlay)
    {
        followedOverlay->Follow();
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

TEST_CASE(shadow_overlay_followed_from_the_owner_window_procedure_stays_just_above_it_across_bands)
{
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = FollowingOwnerProc;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.lpszClassName = L"msime_test_following_owner";
    RegisterClassW(&windowClass);
    const HWND owner = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, windowClass.lpszClassName, L"", WS_POPUP,
                                       120, 120, 300, 90, nullptr, nullptr, windowClass.hInstance, nullptr);
    const BOOL cloak = TRUE;
    DwmSetWindowAttribute(owner, DWMWA_CLOAK, &cloak, sizeof(cloak));
    auto overlay = MakeOverlay(owner);
    REQUIRE(overlay != nullptr);
    followedOverlay = overlay.get();
    ShowWindow(owner, SW_SHOWNA);
    REQUIRE(IsWindowVisible(overlay->Handle()));
    for (const HWND band : {HWND_TOPMOST, HWND_NOTOPMOST, HWND_TOPMOST})
    {
        SetWindowPos(owner, band, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        const bool topmost = band == HWND_TOPMOST;
        REQUIRE(IsTopmostWindow(owner) == topmost);
        REQUIRE(IsTopmostWindow(overlay->Handle()) == topmost);
        REQUIRE(IsAbove(overlay->Handle(), owner));
    }
    SetWindowPos(overlay->Handle(), HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    overlay->Follow();
    REQUIRE(IsAbove(overlay->Handle(), owner));
    REQUIRE(IsTopmostWindow(overlay->Handle()));
    followedOverlay = nullptr;
    overlay.reset();
    DestroyWindow(owner);
}

TEST_CASE(shadow_overlay_paints_on_request_and_leaves_no_window_behind)
{
    Owner owner(120, 120, 300, 90);
    ShowWindow(owner.hwnd, SW_SHOWNA);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    REQUIRE(SUCCEEDED(com));
    int paints = 0;
    auto overlay = MakeOverlay(owner.hwnd, &paints);
    REQUIRE(overlay != nullptr);
    overlay->Follow();
    overlay->Repaint();
    REQUIRE_EQ(paints, 1);
    SetWindowPos(owner.hwnd, nullptr, 0, 0, 500, 130, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    overlay->Follow();
    overlay->Repaint();
    REQUIRE_EQ(paints, 2);
    const HWND hwnd = overlay->Handle();
    overlay.reset();
    REQUIRE(!IsWindow(hwnd));

    auto orphan = MakeOverlay(owner.hwnd, &paints);
    REQUIRE(orphan != nullptr);
    const HWND orphanHwnd = orphan->Handle();
    DestroyWindow(owner.hwnd);
    orphan->Follow();
    REQUIRE(!IsWindow(orphanHwnd));
    REQUIRE(orphan->Handle() == nullptr);
    orphan->Follow();
    orphan->Repaint();
    REQUIRE_EQ(paints, 2);
    orphan.reset();
    CoUninitialize();
}

namespace
{
const ShadowOverlay::PaintKey kKey{1.0f, 2.0f, 200.0f, 36.0f, 8.0f, 1.0f, true, 300, 90, 96};
}

TEST_CASE(shadow_overlay_repaints_unchanged_content_until_a_paint_actually_succeeds)
{
    Owner owner(120, 120, 300, 90);
    ShowWindow(owner.hwnd, SW_SHOWNA);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    REQUIRE(SUCCEEDED(com));
    {
        int paints = 0;
        auto overlay = ShadowOverlay::Create(
            owner.hwnd,
            [&paints](msimeui::DeviceResources &resources) {
                if (++paints == 1)
                {
                    resources.GetRenderTarget()->PushAxisAlignedClip(D2D1::RectF(0, 0, 1, 1),
                                                                     D2D1_ANTIALIAS_MODE_ALIASED);
                }
            },
            [](HWND) {});
        REQUIRE(overlay != nullptr);
        overlay->Follow();
        overlay->PaintIfChanged(kKey);
        REQUIRE_EQ(paints, 1);
        overlay->PaintIfChanged(kKey);
        REQUIRE_EQ(paints, 2);
        overlay->PaintIfChanged(kKey);
        REQUIRE_EQ(paints, 2);
    }
    CoUninitialize();
}

TEST_CASE(shadow_overlay_repaints_the_last_good_content_after_a_failed_paint_of_other_content)
{
    Owner owner(120, 120, 300, 90);
    ShowWindow(owner.hwnd, SW_SHOWNA);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    REQUIRE(SUCCEEDED(com));
    {
        int paints = 0;
        auto overlay = ShadowOverlay::Create(
            owner.hwnd,
            [&paints](msimeui::DeviceResources &resources) {
                if (++paints == 2)
                {
                    resources.GetRenderTarget()->PushAxisAlignedClip(D2D1::RectF(0, 0, 1, 1),
                                                                     D2D1_ANTIALIAS_MODE_ALIASED);
                }
            },
            [](HWND) {});
        REQUIRE(overlay != nullptr);
        overlay->Follow();
        ShadowOverlay::PaintKey other = kKey;
        std::get<6>(other) = false;
        overlay->PaintIfChanged(kKey);
        overlay->PaintIfChanged(other);
        overlay->PaintIfChanged(kKey);
        REQUIRE_EQ(paints, 3);
    }
    CoUninitialize();
}

TEST_CASE(shadow_overlay_repaints_unchanged_content_after_its_device_is_invalidated)
{
    Owner owner(120, 120, 300, 90);
    ShowWindow(owner.hwnd, SW_SHOWNA);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    REQUIRE(SUCCEEDED(com));
    {
        int paints = 0;
        auto overlay = MakeOverlay(owner.hwnd, &paints);
        REQUIRE(overlay != nullptr);
        overlay->Follow();
        overlay->PaintIfChanged(kKey);
        overlay->PaintIfChanged(kKey);
        REQUIRE_EQ(paints, 1);
        overlay->Invalidate();
        overlay->PaintIfChanged(kKey);
        REQUIRE_EQ(paints, 2);
        ShadowOverlay::PaintKey changed = kKey;
        std::get<5>(changed) = 0.5f;
        overlay->PaintIfChanged(changed);
        REQUIRE_EQ(paints, 3);
    }
    CoUninitialize();
}
