#include "settings_launcher.h"

#ifdef MSIME_SERVER_DIAGNOSTIC_LOG
#include "log/candidate_diag_log.h"
#endif
#include "utils/desktop_shell_launch.h"
#include "utils/serial_task_runner.h"

#include <Windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <filesystem>

#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Ole32.lib")

#ifdef MSIME_SETTINGS_LAUNCHER_TEST
HWND FindApplicationWindow(const wchar_t *window_class);
void LaunchExecutable(const wchar_t *path, const wchar_t *argument, const wchar_t *directory);
#endif

namespace
{
constexpr wchar_t kSettingsWindowClass[] = L"MetasequoiaImeSettingsWindow";
constexpr wchar_t kEmojiPanelWindowClass[] = L"msimeui.EmojiPanel";
constexpr wchar_t kKeyboardPanelWindowClass[] = L"msimeui.KeyboardDemo";
constexpr wchar_t kHandwritingPanelWindowClass[] = L"msimeui.HandwritingDemo";
constexpr UINT kActivateSettings = WM_APP + 1;
constexpr UINT kOpenSettingsAbout = WM_APP + 2;
constexpr UINT kQuitSettings = WM_APP + 5;
constexpr UINT kOpenSettingsVoice = WM_APP + 7;

#ifndef MSIME_SETTINGS_LAUNCHER_TEST
HWND FindApplicationWindow(const wchar_t *window_class)
{
    return FindWindowW(window_class, nullptr);
}

void LaunchExecutable(const wchar_t *path, const wchar_t *argument, const wchar_t *directory)
{
    // 权限偏高时才经资源管理器降权。普通权限直接启动：子进程要继承环境变量，开发版靠它指定独立的数据目录。
    if (DesktopShellLaunch::IsCurrentProcessPrivileged())
    {
        if (!DesktopShellLaunch::LaunchViaDesktopShell(path, argument, directory))
        {
#ifdef MSIME_SERVER_DIAGNOSTIC_LOG
            DIAG_LOGF(L"launch via desktop shell failed: {}", std::filesystem::path(path).filename().wstring());
#endif
        }
        return;
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ShellExecuteW(nullptr, L"open", path, argument, directory, SW_SHOWNORMAL);
    if (SUCCEEDED(com))
        CoUninitialize();
}
#endif

void RunOffCallerThread(void (*job)())
{
    try
    {
        static SerialTaskRunner launches;
        launches.Post(job);
    }
    catch (...)
    {
    }
}

void LaunchSibling(const wchar_t *executable_name, const wchar_t *argument)
{
    std::wstring module_path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, module_path.data(), static_cast<DWORD>(module_path.size()));
    if (length == 0 || length >= module_path.size())
    {
        return;
    }
    module_path.resize(length);

    const std::filesystem::path application_path = std::filesystem::path(module_path).parent_path() / executable_name;
    LaunchExecutable(application_path.c_str(), argument, application_path.parent_path().c_str());
}

// activate 为 false 时只把已有窗口带到最前，不抢当前输入框的焦点；新启动的面板由它自己决定不激活。
void OpenSiblingApplication(const wchar_t *executable_name, const wchar_t *window_class, bool activate = true)
{
    if (const HWND existing_window = FindApplicationWindow(window_class))
    {
        if (!activate)
        {
            ShowWindow(existing_window, SW_SHOWNOACTIVATE);
            SetWindowPos(existing_window, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            return;
        }
        ShowWindow(existing_window, SW_SHOWNORMAL);
        SetForegroundWindow(existing_window);
        return;
    }
    LaunchSibling(executable_name, nullptr);
}

bool CloseApplication(const wchar_t *window_class)
{
    const HWND application_window = FindWindowW(window_class, nullptr);
    return !application_window || PostMessageW(application_window, WM_CLOSE, 0, 0) != FALSE;
}

// 设置窗口被关闭后只是隐藏，进程会再留一段时间。重新打开必须把消息投给它自己处理，
// 不能在这边直接 ShowWindow：那样它的延迟退出定时器不会取消，窗口会在用户面前被销毁，
// 而且 SW_SHOWNORMAL 还会把之前最大化的窗口还原掉。
// 打开设置并停在某一页：已在运行就投对应消息，否则带参数启动（参数与消息由 settings_app.cpp 解释）。
void OpenSettingsSection(UINT message, const wchar_t *argument)
{
    if (const HWND existing_window = FindApplicationWindow(kSettingsWindowClass))
    {
        PostMessageW(existing_window, message, 0, 0);
        SetForegroundWindow(existing_window);
        return;
    }
    LaunchSibling(L"MetasequoiaImeSettings.exe", argument);
}
} // namespace

void OpenSettingsApplication()
{
    RunOffCallerThread([]() { OpenSettingsSection(kActivateSettings, nullptr); });
}

void OpenSettingsAboutApplication()
{
    RunOffCallerThread([]() { OpenSettingsSection(kOpenSettingsAbout, L"--about"); });
}

void OpenSettingsVoiceApplication()
{
    RunOffCallerThread([]() { OpenSettingsSection(kOpenSettingsVoice, L"--voice"); });
}

// 这是真正要求退出的通道（Server 自己也要终止），所以发 kQuitSettings 而不是 WM_CLOSE
// ——后者现在只把窗口隐藏起来，会把设置进程留在 Server 之后。
bool CloseSettingsApplication()
{
    const HWND application_window = FindWindowW(kSettingsWindowClass, nullptr);
    return !application_window || PostMessageW(application_window, kQuitSettings, 0, 0) != FALSE;
}

void OpenEmojiPanelApplication()
{
    RunOffCallerThread([]() { OpenSiblingApplication(L"MetasequoiaImeEmojiPanel.exe", kEmojiPanelWindowClass); });
}

bool CloseEmojiPanelApplication()
{
    return CloseApplication(kEmojiPanelWindowClass);
}

void OpenKeyboardPanelApplication()
{
    RunOffCallerThread([]() { OpenSiblingApplication(L"MetasequoiaImeKeyboardPanel.exe", kKeyboardPanelWindowClass); });
}

bool CloseKeyboardPanelApplication()
{
    return CloseApplication(kKeyboardPanelWindowClass);
}

void OpenHandwritingPanelApplication()
{
    RunOffCallerThread(
        []() { OpenSiblingApplication(L"MetasequoiaImeHandwritingPanel.exe", kHandwritingPanelWindowClass, false); });
}

bool CloseHandwritingPanelApplication()
{
    return CloseApplication(kHandwritingPanelWindowClass);
}
