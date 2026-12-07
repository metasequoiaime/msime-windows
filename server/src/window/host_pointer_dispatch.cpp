#include "window/host_pointer_dispatch.h"

namespace FanyImeUi
{
HostRepaint DispatchHostPointerMessage(msimeui::Window &window, UINT message, WPARAM wParam, LPARAM lParam)
{
    window.DispatchImportedMessage(message, wParam, lParam);
    return message == WM_MOUSEMOVE ? HostRepaint::OnPaint : HostRepaint::Now;
}
} // namespace FanyImeUi
