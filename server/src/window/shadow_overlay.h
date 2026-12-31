#pragma once

#include "msimeui/DeviceResources.h"

#include <functional>
#include <memory>
#include <optional>
#include <tuple>
#include <windows.h>

namespace FanyImeUi
{
HRGN CreateCardRegion(const RECT &cardPx, float radiusPx);

void ClearRegion(ID2D1RenderTarget *target, HRGN region);

class ShadowOverlay
{
  public:
    using Painter = std::function<void(msimeui::DeviceResources &)>;
    using ScreenClip = std::function<void(HWND)>;
    using PaintKey = std::tuple<float, float, float, float, float, float, bool, LONG, LONG, UINT>;

    static std::unique_ptr<ShadowOverlay> Create(HWND owner, Painter painter, ScreenClip clip);
    ~ShadowOverlay();
    ShadowOverlay(const ShadowOverlay &) = delete;
    ShadowOverlay &operator=(const ShadowOverlay &) = delete;

    void Follow();
    bool Repaint();
    void SetDpi(float dpi);
    void PaintIfChanged(const PaintKey &key);
    void Invalidate();
    HWND Handle() const;

  private:
    ShadowOverlay(HWND owner, Painter painter, ScreenClip clip);
    bool CreateHost();
    void PlaceAboveOwner(const RECT &rect);
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

    HWND owner_ = nullptr;
    HWND hwnd_ = nullptr;
    Painter painter_;
    ScreenClip clip_;
    msimeui::DeviceResources resources_;
    std::optional<PaintKey> painted_;
    float dpi_ = 0.0f;
};
} // namespace FanyImeUi
