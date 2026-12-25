#pragma once

namespace FanyImeIpc
{
enum class WindowPhase
{
    Hidden,
    AwaitingAnchor,
    Shown,
    PaintFailed,
};

constexpr bool IsOnScreen(WindowPhase phase) noexcept
{
    return phase == WindowPhase::AwaitingAnchor || phase == WindowPhase::Shown;
}
} // namespace FanyImeIpc
