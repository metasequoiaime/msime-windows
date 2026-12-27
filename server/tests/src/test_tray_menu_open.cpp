#include "tests/includes/test_framework.h"

#include "settings/settings_launcher.h"
#include "window/tray_menu_mouse_hook.h"

#include <windows.h>

namespace
{
int g_installs = 0;
int g_removes = 0;

TrayMenuMouseHook g_hook{[]() {
                             ++g_installs;
                             return reinterpret_cast<HHOOK>(1);
                         },
                         [](HHOOK) -> BOOL {
                             ++g_removes;
                             return TRUE;
                         }};

LRESULT CALLBACK MenuProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    g_hook.FollowMenuWindow(message, lParam);
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

HWND OpenMenu()
{
    static const ATOM atom = [] {
        WNDCLASSW wc{};
        wc.lpfnWndProc = MenuProc;
        wc.lpszClassName = L"MetasequoiaTrayMenuHookProbe";
        return RegisterClassW(&wc);
    }();
    const HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, MAKEINTATOM(atom), L"", WS_POPUP, -20000,
                                      -20000, 8, 8, nullptr, nullptr, nullptr, nullptr);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    g_hook.Open();
    return hwnd;
}

HANDLE g_release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
HANDLE g_launched = CreateSemaphoreW(nullptr, 0, 3, nullptr);
DWORD g_launchThread = 0;
} // namespace

HWND FindApplicationWindow(const wchar_t *)
{
    return nullptr;
}

void LaunchExecutable(const wchar_t *, const wchar_t *, const wchar_t *)
{
    g_launchThread = GetCurrentThreadId();
    WaitForSingleObject(g_release, 5000);
    ReleaseSemaphore(g_launched, 1, nullptr);
}

TEST_CASE(tray_menu_mouse_hook_lives_exactly_while_the_menu_is_open)
{
    const HWND menu = OpenMenu();
    g_hook.Open();
    SetWindowPos(menu, nullptr, 0, 0, 16, 16, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    REQUIRE(g_installs == 1 && g_removes == 0);
    ShowWindow(menu, SW_HIDE);
    REQUIRE(g_removes == 1);
    ShowWindow(menu, SW_SHOWNOACTIVATE);
    g_hook.Open();
    SetWindowPos(menu, nullptr, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    REQUIRE(g_installs == 2 && g_removes == 2);
    DestroyWindow(menu);
    DestroyWindow(OpenMenu());
    REQUIRE(g_installs == 3 && g_removes == 3);
}

TEST_CASE(application_launch_does_not_hold_the_calling_thread)
{
    ResetEvent(g_release);
    const ULONGLONG started = GetTickCount64();
    OpenSettingsApplication();
    OpenSettingsAboutApplication();
    OpenEmojiPanelApplication();
    REQUIRE(GetTickCount64() - started < 2000);
    SetEvent(g_release);
    for (int launch = 0; launch < 3; ++launch)
    {
        REQUIRE(WaitForSingleObject(g_launched, 5000) == WAIT_OBJECT_0);
    }
    REQUIRE(g_launchThread != GetCurrentThreadId());
}
