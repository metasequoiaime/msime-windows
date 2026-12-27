#include "window/candidate_click_through.h"

#include <algorithm>
#include <dwmapi.h>
#include <utility>

namespace FanyImeUi
{
namespace
{
HRGN CreateOutlineRegion(const CandidateOutline &outline)
{
    HRGN region = CreateCardRegion(outline.card, outline.radiusPx);
    for (const RECT &extra : outline.extras)
    {
        HRGN part = CreateRectRgnIndirect(&extra);
        if (region && part)
        {
            CombineRgn(region, region, part, RGN_OR);
        }
        if (part)
        {
            DeleteObject(part);
        }
    }
    return region;
}

bool SameShape(const CandidateOutline &left, const CandidateOutline &right)
{
    const auto equal = [](const RECT &a, const RECT &b) { return EqualRect(&a, &b) != FALSE; };
    return equal(left.card, right.card) && left.radiusPx == right.radiusPx &&
           left.paintsOutside == right.paintsOutside &&
           std::equal(left.extras.begin(), left.extras.end(), right.extras.begin(), right.extras.end(), equal);
}
} // namespace

CandidateClickThrough::CandidateClickThrough(HWND host, ShadowOverlay::Painter outsidePainter, OverlayFactory factory)
    : host_(host), outsidePainter_(std::move(outsidePainter)), factory_(std::move(factory))
{
    if (!factory_)
    {
        factory_ = [](HWND owner, ShadowOverlay::Painter painter) {
            return ShadowOverlay::Create(owner, std::move(painter), [](HWND) {});
        };
    }
}

void CandidateClickThrough::Change()
{
    Restore();
    SetTimer(host_, kSettleTimerId, kSettleMs, nullptr);
}

void CandidateClickThrough::Dismiss()
{
    KillTimer(host_, kSettleTimerId);
    Restore();
}

bool CandidateClickThrough::TakeSettleTimer(UINT_PTR timerId)
{
    if (timerId != kSettleTimerId)
    {
        return false;
    }
    KillTimer(host_, kSettleTimerId);
    return true;
}

void CandidateClickThrough::Clip(const CandidateOutline &outline, float dpi)
{
    if (clipped_)
    {
        return;
    }
    if (!outline.paintsOutside)
    {
        overlay_.reset();
    }
    else
    {
        if (overlayFailures_ >= kMaxOverlayFailures)
        {
            return;
        }
        if (!overlay_)
        {
            overlay_ = factory_(host_, [this](msimeui::DeviceResources &resources) {
                if (!painting_)
                {
                    return;
                }
                outsidePainter_(resources);
                HRGN inside = CreateOutlineRegion(*painting_);
                ClearRegion(resources.GetRenderTarget(), inside);
                if (inside)
                {
                    DeleteObject(inside);
                }
            });
        }
        RECT host{};
        if (!overlay_ || !GetWindowRect(host_, &host))
        {
            DropOverlay();
            return;
        }
        overlay_->SetDpi(dpi);
        SetWindowPos(overlay_->Handle(), nullptr, host.left, host.top, host.right - host.left, host.bottom - host.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (!Paint(outline))
        {
            DropOverlay();
            return;
        }
        DwmFlush();
        overlay_->Follow();
    }
    if (!ClipHost(outline))
    {
        DropOverlay();
        return;
    }
    clipped_ = outline;
}

void CandidateClickThrough::BeforePresent(const CandidateOutline &outline)
{
    if (clipped_ && !SameShape(*clipped_, outline))
    {
        Change();
    }
}

void CandidateClickThrough::AfterPresent(const CandidateOutline &outline)
{
    if (!clipped_ || !overlay_ || clipped_->animationFrame == outline.animationFrame)
    {
        return;
    }
    clipped_->animationFrame = outline.animationFrame;
    if (!Paint(outline))
    {
        DropOverlay();
    }
}

void CandidateClickThrough::Follow()
{
    if (clipped_ && overlay_)
    {
        overlay_->Follow();
    }
}

void CandidateClickThrough::Reset()
{
    Restore();
    overlay_.reset();
    overlayFailures_ = 0;
}

HWND CandidateClickThrough::OverlayWindow() const
{
    return overlay_ ? overlay_->Handle() : nullptr;
}

void CandidateClickThrough::Restore()
{
    if (!clipped_)
    {
        return;
    }
    clipped_.reset();
    SetWindowRgn(host_, nullptr, FALSE);
    if (overlay_)
    {
        ShowWindow(overlay_->Handle(), SW_HIDE);
    }
    DwmFlush();
}

bool CandidateClickThrough::ClipHost(const CandidateOutline &outline)
{
    HRGN region = CreateOutlineRegion(outline);
    if (!region)
    {
        return false;
    }
    if (SetWindowRgn(host_, region, FALSE))
    {
        return true;
    }
    DeleteObject(region);
    return false;
}

bool CandidateClickThrough::Paint(const CandidateOutline &outline)
{
    painting_ = &outline;
    const bool drawn = overlay_->Repaint();
    painting_ = nullptr;
    if (drawn)
    {
        overlayFailures_ = 0;
    }
    return drawn;
}

void CandidateClickThrough::DropOverlay()
{
    Restore();
    overlay_.reset();
    ++overlayFailures_;
}
} // namespace FanyImeUi
