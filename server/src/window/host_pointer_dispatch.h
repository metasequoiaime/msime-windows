#pragma once

#include "msimeui/Window.h"

namespace FanyImeUi
{
enum class HostRepaint
{
    OnPaint,
    Now,
};

HostRepaint DispatchHostPointerMessage(msimeui::Window &window, UINT message, WPARAM wParam, LPARAM lParam);
} // namespace FanyImeUi
