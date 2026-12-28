#pragma once

#include "window/shadow_overlay.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>
#include <windows.h>

namespace FanyImeUi
{
struct CandidateOutline
{
    RECT card{};
    float radiusPx = 0.0f;
    std::vector<RECT> extras;
    bool paintsOutside = false;
    std::int64_t animationFrame = 0;
};

class CandidateClickThrough
{
  public:
    using OverlayFactory = std::function<std::unique_ptr<ShadowOverlay>(HWND, ShadowOverlay::Painter)>;

    static constexpr UINT_PTR kSettleTimerId = 0x0A13;
    static constexpr UINT kSettleMs = 300;
    static constexpr int kMaxOverlayFailures = 3;

    CandidateClickThrough(HWND host, ShadowOverlay::Painter outsidePainter, OverlayFactory factory = {});

    void Change();
    void Dismiss();
    bool TakeSettleTimer(UINT_PTR timerId);
    void Clip(const CandidateOutline &outline, float dpi);
    void BeforePresent(const CandidateOutline &outline);
    void AfterPresent(const CandidateOutline &outline);
    void Follow();
    void Reset();
    HWND OverlayWindow() const;

  private:
    void Restore();
    bool ClipHost(const CandidateOutline &outline);
    bool Paint(const CandidateOutline &outline);
    void DropOverlay();

    HWND host_ = nullptr;
    ShadowOverlay::Painter outsidePainter_;
    OverlayFactory factory_;
    std::unique_ptr<ShadowOverlay> overlay_;
    std::optional<CandidateOutline> clipped_;
    const CandidateOutline *painting_ = nullptr;
    int overlayFailures_ = 0;
};
} // namespace FanyImeUi
