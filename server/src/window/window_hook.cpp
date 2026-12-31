#include "global/globals.h"
#include "window_hook.h"
#include "config/ime_config.h"
#include "ime_windows.h"
#include "settings/settings_launcher.h"
#include "utils/window_utils.h"
#include "window/floating_toolbar_presenter.h"
#include "defines/globals.h"
#include "defines/defines.h"
#include "ipc/event_listener.h"
#include "ipc/ipc.h"
#include "window/hotkey_claim.h"
#include "window/language_switch_hotkey_policy.h"
#include "watchdog/watchdog_protocol.h"
#include "log/ftb_diag_log.h"
#include <atomic>
#include <fmt/xchar.h>
#include <winuser.h>

void OnWinEvent(HWND hwnd, DWORD event);

namespace
{
std::atomic<int> g_caps_lock{0};
// Low-level hooks get every typematic repeat of a held key with no repeat
// flag, but Windows toggles Caps Lock only on the first press.
bool g_caps_key_held = false;
FanyImeUi::LanguageSwitchHotkey g_language_switch_hotkey;

void PublishServerCapsLockState(int enabled)
{
    if (::host_windows.toolbar && IsWindow(::host_windows.toolbar))
    {
        PostMessage(::host_windows.toolbar, UPDATE_FTB_CAPS_LOCK, static_cast<WPARAM>(enabled), 0);
    }
}
} // namespace

void InitServerCapsLockState()
{
    g_caps_lock.store((GetKeyState(VK_CAPITAL) & 0x0001) != 0 ? 1 : 0, std::memory_order_relaxed);
}

int GetServerCapsLockState()
{
    return g_caps_lock.load(std::memory_order_relaxed);
}

void SyncServerCapsLockState(bool enabled)
{
    const int next = enabled ? 1 : 0;
    if (g_caps_lock.exchange(next, std::memory_order_relaxed) != next)
    {
        PublishServerCapsLockState(next);
    }
}

bool IsKeyPressed(int vk)
{
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

void RestartServerProcess()
{
    if (g_hHook)
        UnhookWindowsHookEx(g_hHook);
    DiagnosticLog::Flush();
    ExitProcess(WatchdogProtocol::kRestartExitCode);
}

LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam)
{
    if (nCode == HC_ACTION && (wParam == WM_KEYUP || wParam == WM_SYSKEYUP) &&
        reinterpret_cast<KBDLLHOOKSTRUCT *>(lParam)->vkCode == VK_CAPITAL)
    {
        g_caps_key_held = false;
    }
    if (nCode == HC_ACTION && (wParam == WM_KEYUP || wParam == WM_SYSKEYUP))
    {
        g_language_switch_hotkey.OnKeyUp(reinterpret_cast<KBDLLHOOKSTRUCT *>(lParam)->vkCode);
    }

    // When Alt is held, Windows normally reports the following non-system key
    // as WM_SYSKEYDOWN rather than WM_KEYDOWN.  Handle both; otherwise all of
    // the Ctrl+Shift+Alt shortcuts depend on modifier press order.
    if (nCode == HC_ACTION && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN))
    {
        KBDLLHOOKSTRUCT *p = (KBDLLHOOKSTRUCT *)lParam;

        if (p->vkCode == VK_CAPITAL && (p->flags & LLKHF_UP) == 0 && !g_caps_key_held)
        {
            g_caps_key_held = true;
            const int next = g_caps_lock.load(std::memory_order_relaxed) ? 0 : 1;
            g_caps_lock.store(next, std::memory_order_relaxed);
            PublishServerCapsLockState(next);
        }

        bool ctrl = IsKeyPressed(VK_CONTROL);
        bool alt = IsKeyPressed(VK_MENU);
        bool shift = IsKeyPressed(VK_SHIFT);
        bool win = IsKeyPressed(VK_LWIN) || IsKeyPressed(VK_RWIN);

        // Ctrl+Alt+Space 切换语言：和 Ctrl+Alt+Enter 一样，按着 Alt 的键很多宿主不交给 TSF。只在开关勾选、
        // 前台输入框用的是水杉、别的程序没注册这个全局热键时吃掉；吃掉之后 TSF 收不到这一下，不会再切第二次。
        PipeClientActivation switch_target;
        const auto language_switch = g_language_switch_hotkey.OnKeyDown(
            p->vkCode, {ctrl, alt, shift, win},
            [&] {
                if (GetConfiguredSwitchLanguageCtrlAltSpaceEnabled())
                {
                    switch_target = LanguageSwitchHotkeyTarget();
                }
                return switch_target.client_id;
            },
            [] { return IsHotKeyClaimed(MOD_CONTROL | MOD_ALT, VK_SPACE); });
        if (language_switch.toggle_client != 0)
        {
            FanyNamedPipe::EnqueueLanguageSwitchHotkey(switch_target.client_id, switch_target.epoch);
        }
        if (language_switch.consume)
        {
            return 1;
        }

        // Ctrl + Shift + Win + K opens the standalone screen keyboard. Consume the
        // shortcut so the foreground application does not receive a stray K.
        if (ctrl && shift && win && !alt && p->vkCode == 'K')
        {
            OpenKeyboardPanelApplication();
            return 1;
        }

        //
        // Ctrl + Shift + Alt + T to terminate
        //
        if (ctrl && shift && alt && p->vkCode == 'T')
        {
            CloseSettingsApplication();
            CloseEmojiPanelApplication();
            CloseKeyboardPanelApplication();
            CloseHandwritingPanelApplication();
            DiagnosticLog::Flush();
            ExitProcess(WatchdogProtocol::kStopExitCode);
        }

        //
        // Ctrl + Shift + Alt + R to restart
        //
        if (ctrl && shift && alt && p->vkCode == 'R')
        {
            RestartServerProcess();
        }

        //
        // Ctrl + Shift + Alt + C to clear ime engine cache
        //
        if (ctrl && shift && alt && p->vkCode == 'C')
        {
            PostMessage(::host_windows.candidate, WM_CLEAR_IME_ENGINE_CACHE, 0, 0);
        }

        //
        // Ctrl + Alt + Shift + 1-8 to delete candidate
        //
        if (!FanyNamedPipe::IsCandidateWindowOnScreen())
        {
            return CallNextHookEx(g_hHook, nCode, wParam, lParam);
        }

        // DR Dict 查预编辑：Ctrl+Alt+Enter（不带 Shift、Win）。必须在钩子里认：Edge / Chrome 不把按着 Alt 的
        // 键交给 TSF，输入法根本收不到这颗回车。候选窗不显示时上面已经放行，应用自己的 Ctrl+Alt+Enter 不受
        // 影响；开关关着也放行。这里只排一个任务就返回，取预编辑、查词、清组合都在工作线程上做。
        if (ctrl && alt && !shift && !win && p->vkCode == VK_RETURN && GetConfiguredDrDictLookupPreeditHotkey())
        {
            FanyNamedPipe::EnqueueDictionaryPreeditLookup();
            return 1;
        }
        if (ctrl && alt && shift)
        {
            // 只处理主键盘数字
            int idx = -1;
            if (p->vkCode >= '1' && p->vkCode <= '8')
                idx = p->vkCode - '1';

            if (idx >= 0)
            {
// 执行候选项删除逻辑，PostMessage 给窗口过程去执行
#ifdef FANY_DEBUG
                (void)0;
#endif
                // 代次在按下这一刻取：等界面线程处理到消息时再取，中间的重画会让删除落到别的词上，而删除收不回。
                PostMessage(::host_windows.candidate, WM_DELETE_CANDIDATE, idx + 1,
                            static_cast<LPARAM>(FanyNamedPipe::LastPaintedCandidatePageGeneration()));
                // This is an IME command, not text intended for the foreground
                // application.  Consuming it also prevents an Alt+number side
                // effect in the application.
                return 1;
            }
        }
    }

    // 放行其他程序
    return CallNextHookEx(g_hHook, nCode, wParam, lParam);
}

LRESULT CALLBACK LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam)
{
    if (nCode >= 0)
    {
        if (wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN)
        {
            MSLLHOOKSTRUCT *p = (MSLLHOOKSTRUCT *)lParam;
            POINT pt = p->pt;

            RECT rc;
            GetWindowRect(::host_windows.menu, &rc);
            if (!PtInRect(&rc, pt))
            {
                FTB_DIAG_LOGF(L"menu hide on click-outside {}", DescribeTrayMenuHostState());
                ShowWindow(::host_windows.menu, SW_HIDE);
            }
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

void CALLBACK WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG, DWORD, DWORD)
{
    if (idObject != OBJID_WINDOW || !hwnd)
        return;

    if (event == EVENT_OBJECT_LOCATIONCHANGE || event == EVENT_SYSTEM_FOREGROUND)
    {
        OnWinEvent(hwnd, event);
    }
}

void OnWinEvent(HWND hwnd, DWORD event)
{
    if (!IsWindow(hwnd) || !IsWindowVisible(hwnd))
        return;

    // Stay out of the way while the toolbar cannot paint: without a presenter
    // the host is only ever cloaked, so the check below would act on a toolbar
    // that is not on screen and leave it marked hidden for fullscreen, asking for a
    // restore nobody wanted.
    if (!FloatingToolbarPresenter::Instance().IsBound())
        return;

    HideOrRestoreFloatingToolbarForFullscreen(GetForegroundWindow());

    // Ownership belongs to the focused window, so only a real foreground change
    // can answer it. Location changes fire per caret move and stay cheap.
    if (event == EVENT_SYSTEM_FOREGROUND)
    {
        ScheduleFloatingToolbarForegroundReconcile();
    }
}
