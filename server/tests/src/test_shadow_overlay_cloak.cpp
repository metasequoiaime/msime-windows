#include "window/shadow_overlay.h"

#include <cstdio>
#include <dwmapi.h>

using namespace FanyImeUi;

namespace
{
constexpr int kSkipped = 77;

HWND MakeOwner()
{
    return CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, -4000, -4000, 300, 90,
                           nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
}

void SetCloak(HWND hwnd, BOOL cloak)
{
    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
}

bool IsCloaked(HWND hwnd)
{
    DWORD value = 0;
    return SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &value, sizeof(value))) && value != 0;
}

bool DwmCanCloak()
{
    const HWND probe = MakeOwner();
    SetCloak(probe, TRUE);
    const bool cloaked = IsCloaked(probe);
    DestroyWindow(probe);
    return cloaked;
}

int Run(HWND owner)
{
    SetCloak(owner, TRUE);
    ShowWindow(owner, SW_SHOWNA);
    auto overlay = ShadowOverlay::Create(owner, [](msimeui::DeviceResources &) {}, [](HWND) {});
    if (!overlay)
    {
        std::fprintf(stderr, "[FAIL] the overlay could not be created\n");
        return 1;
    }
    const BOOL states[] = {TRUE, FALSE, TRUE};
    for (const BOOL cloak : states)
    {
        SetCloak(owner, cloak);
        overlay->Follow();
        if (IsCloaked(overlay->Handle()) != (cloak != FALSE))
        {
            std::fprintf(stderr, "[FAIL] owner cloak=%d was not mirrored by the overlay\n", cloak);
            return 1;
        }
    }
    std::printf("[PASS] shadow_overlay_mirrors_the_owner_cloak\n");
    return 0;
}
} // namespace

int main()
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!DwmCanCloak())
    {
        std::printf("[SKIP] DWM cannot cloak windows in this session\n");
        return kSkipped;
    }
    const HWND owner = MakeOwner();
    const int result = Run(owner);
    DestroyWindow(owner);
    return result;
}
