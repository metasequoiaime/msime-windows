#include "window/shadow_overlay.h"

#include <algorithm>
#include <cmath>
#include <d2d1.h>
#include <d2d1_1.h>
#include <dwmapi.h>
#include <utility>
#include <vector>

namespace FanyImeUi
{
namespace
{
constexpr wchar_t kOverlayClassName[] = L"metasequoiaime_shadow_overlay";

bool IsTopmost(HWND hwnd)
{
    return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}
} // namespace

HRGN CreateCardRegion(const RECT &cardPx, float radiusPx)
{
    const LONG width = cardPx.right - cardPx.left;
    const LONG height = cardPx.bottom - cardPx.top;
    const float radius = (std::max)(0.0f, (std::min)(radiusPx, static_cast<float>((std::min)(width, height)) * 0.5f));
    const LONG rows = static_cast<LONG>(std::floor(radius));
    HRGN region = CreateRectRgn(cardPx.left, cardPx.top + rows, cardPx.right, cardPx.bottom - rows);
    HRGN row = CreateRectRgn(0, 0, 0, 0);
    if (!region || !row)
    {
        return region;
    }
    for (LONG index = 0; index < rows; ++index)
    {
        const float dy = radius - static_cast<float>(index + 1);
        const LONG inset = static_cast<LONG>(std::floor(radius - std::sqrt(radius * radius - dy * dy)));
        for (const LONG y : {cardPx.top + index, cardPx.bottom - 1 - index})
        {
            SetRectRgn(row, cardPx.left + inset, y, cardPx.right - inset, y + 1);
            CombineRgn(region, region, row, RGN_OR);
        }
    }
    DeleteObject(row);
    return region;
}

void ClearRegion(ID2D1RenderTarget *target, HRGN region)
{
    const DWORD size = region ? GetRegionData(region, 0, nullptr) : 0;
    std::vector<BYTE> buffer(size);
    auto *data = reinterpret_cast<RGNDATA *>(buffer.data());
    if (!target || size == 0 || GetRegionData(region, size, data) == 0)
    {
        return;
    }
    float dpiX = 96.0f;
    float dpiY = 96.0f;
    target->GetDpi(&dpiX, &dpiY);
    const RECT *rects = reinterpret_cast<const RECT *>(data->Buffer);
    for (DWORD index = 0; index < data->rdh.nCount; ++index)
    {
        const RECT &rect = rects[index];
        target->PushAxisAlignedClip(D2D1::RectF(rect.left * 96.0f / dpiX, rect.top * 96.0f / dpiY,
                                                rect.right * 96.0f / dpiX, rect.bottom * 96.0f / dpiY),
                                    D2D1_ANTIALIAS_MODE_ALIASED);
        target->Clear(D2D1::ColorF(0, 0.0f));
        target->PopAxisAlignedClip();
    }
}

std::unique_ptr<ShadowOverlay> ShadowOverlay::Create(HWND owner, Painter painter, ScreenClip clip)
{
    std::unique_ptr<ShadowOverlay> overlay(new ShadowOverlay(owner, std::move(painter), std::move(clip)));
    if (!overlay->CreateHost())
    {
        return nullptr;
    }
    return overlay;
}

ShadowOverlay::ShadowOverlay(HWND owner, Painter painter, ScreenClip clip)
    : owner_(owner), painter_(std::move(painter)), clip_(std::move(clip))
{
}

ShadowOverlay::~ShadowOverlay()
{
    if (hwnd_)
    {
        DestroyWindow(hwnd_);
    }
}

bool ShadowOverlay::CreateHost()
{
    RECT rect{};
    if (!owner_ || !GetWindowRect(owner_, &rect))
    {
        return false;
    }
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW windowClass{sizeof(windowClass)};
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = kOverlayClassName;
    if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        return false;
    }
    CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                    kOverlayClassName, L"", WS_POPUP, rect.left, rect.top, rect.right - rect.left,
                    rect.bottom - rect.top, nullptr, nullptr, instance, this);
    return hwnd_ && SetLayeredWindowAttributes(hwnd_, 0, 255, LWA_ALPHA);
}

LRESULT CALLBACK ShadowOverlay::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        auto *self = static_cast<ShadowOverlay *>(reinterpret_cast<CREATESTRUCTW *>(lParam)->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    else if (message == WM_NCDESTROY)
    {
        if (auto *self = reinterpret_cast<ShadowOverlay *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)))
        {
            self->hwnd_ = nullptr;
        }
    }
    else if (message == WM_ERASEBKGND)
    {
        return 1;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void ShadowOverlay::Follow()
{
    if (!hwnd_)
    {
        return;
    }
    if (!IsWindow(owner_))
    {
        DestroyWindow(hwnd_);
        return;
    }
    RECT rect{};
    if (!IsWindowVisible(owner_) || !GetWindowRect(owner_, &rect))
    {
        ShowWindow(hwnd_, SW_HIDE);
        return;
    }
    DWORD cloaked = 0;
    DwmGetWindowAttribute(owner_, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    const BOOL cloak = cloaked != 0;
    DwmSetWindowAttribute(hwnd_, DWMWA_CLOAK, &cloak, sizeof(cloak));
    PlaceAboveOwner(rect);
    clip_(hwnd_);
}

void ShadowOverlay::PlaceAboveOwner(const RECT &rect)
{
    const bool topmost = IsTopmost(owner_);
    if (IsTopmost(hwnd_) != topmost)
    {
        SetWindowPos(hwnd_, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    const HWND above = GetWindow(owner_, GW_HWNDPREV);
    UINT flags = SWP_NOACTIVATE | SWP_SHOWWINDOW;
    HWND insertAfter = above;
    if (above == hwnd_)
    {
        flags |= SWP_NOZORDER;
    }
    else if (!above || IsTopmost(above) != topmost)
    {
        insertAfter = topmost ? HWND_TOPMOST : HWND_TOP;
    }
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (!SetWindowPos(hwnd_, insertAfter, rect.left, rect.top, width, height, flags))
    {
        SetWindowPos(hwnd_, topmost ? HWND_TOPMOST : HWND_TOP, rect.left, rect.top, width, height,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

bool ShadowOverlay::Repaint()
{
    if (!hwnd_)
    {
        return false;
    }
    resources_.SetDpiOverride(dpi_ > 0.0f ? dpi_ : static_cast<FLOAT>(GetDpiForWindow(owner_)));
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        RECT client{};
        if (!resources_.EnsureForComposition(hwnd_) || !GetClientRect(hwnd_, &client))
        {
            return false;
        }
        resources_.Resize(static_cast<UINT>((std::max)(1L, client.right)),
                          static_cast<UINT>((std::max)(1L, client.bottom)));
        resources_.BeginFrame();
        if (!resources_.BeginDraw())
        {
            return false;
        }
        resources_.GetRenderTarget()->Clear(D2D1::ColorF(0, 0.0f));
        painter_(resources_);
        const HRESULT drawn = resources_.EndDraw();
        if (SUCCEEDED(drawn) && SUCCEEDED(resources_.Present()))
        {
            return true;
        }
        resources_.DiscardTarget();
        if (drawn != D2DERR_RECREATE_TARGET)
        {
            break;
        }
    }
    return false;
}

void ShadowOverlay::SetDpi(float dpi)
{
    dpi_ = dpi;
}

void ShadowOverlay::PaintIfChanged(const PaintKey &key)
{
    if (painted_ == key)
    {
        return;
    }
    painted_.reset();
    if (Repaint())
    {
        painted_ = key;
    }
}

void ShadowOverlay::Invalidate()
{
    painted_.reset();
    resources_.DiscardTarget();
}

HWND ShadowOverlay::Handle() const
{
    return hwnd_;
}
} // namespace FanyImeUi
