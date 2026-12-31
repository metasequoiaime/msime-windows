#include "utils/dr_dict_lookup.h"

#include "utils/desktop_shell_launch.h"
#include "utils/dr_dict_lookup_policy.h"

#include <objbase.h>
#include <shellapi.h>

#include <thread>
#include <utility>

namespace DrDictLookup
{
namespace
{
// App Paths 里登记的 DR Dict 路径；没登记或文件不在时为空。
std::wstring RegisteredExecutable()
{
    const std::wstring key = std::wstring(L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\") + kExecutable;
    for (const HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE})
    {
        wchar_t path[1024]{};
        DWORD bytes = sizeof(path);
        if (RegGetValueW(root, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, path, &bytes) != ERROR_SUCCESS)
            continue;
        std::wstring executable = path;
        if (executable.size() >= 2 && executable.front() == L'"' && executable.back() == L'"')
            executable = executable.substr(1, executable.size() - 2);
        const DWORD attributes = GetFileAttributesW(executable.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY))
            return executable;
    }
    return {};
}

// 做法与 DR Reader 的「查词典」一致（dr-reader app/src/application.cpp 的 lookup_in_dr_dict）：
// 已运行的 DR Dict 经 WM_COPYDATA 交给它的弹窗宿主；否则用 --lookup 启动它。
void Lookup(const std::wstring &word, const Placement &placement)
{
    if (HWND popup = FindWindowW(kPopupWindowClass, nullptr))
    {
        DWORD process = 0;
        GetWindowThreadProcessId(popup, &process);
        // 弹窗要拿到焦点：前台进程（候选右键时就是本进程，快捷键时是 TSF 所在的宿主，TSF 那边也放行了一次）
        // 才有资格放行。
        if (process != 0)
            AllowSetForegroundWindow(process);
        const std::string payload = BuildCopyDataPayload(word, placement);
        COPYDATASTRUCT data{static_cast<ULONG_PTR>(kLookupRequest), static_cast<DWORD>(payload.size()),
                            const_cast<char *>(payload.data())};
        DWORD_PTR handled = 0;
        if (SendMessageTimeoutW(popup, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG, 3000,
                                &handled) &&
            handled)
        {
            return;
        }
    }

    const std::wstring arguments = BuildLaunchArguments(word, placement);
    if (DesktopShellLaunch::IsCurrentProcessPrivileged())
    {
        // 资源管理器找不到程序时会弹报错框，框关掉之前调用不返回，所以先确认登记的程序在。
        const std::wstring executable = RegisteredExecutable();
        if (!executable.empty())
            DesktopShellLaunch::LaunchViaDesktopShell(executable.c_str(), arguments.c_str(), nullptr);
        return;
    }

    // ShellExecuteEx 要求调用线程初始化 COM（App Paths 解析、关联程序都可能走 shell 扩展）。
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    info.lpVerb = L"open";
    info.lpFile = kExecutable;
    info.lpParameters = arguments.c_str();
    info.nShow = SW_SHOWNORMAL;
    // 没装或从没运行过 DR Dict 时 App Paths 里没有登记，这里静默失败：设置页的说明已经写明要先运行一次。
    (void)ShellExecuteExW(&info);
    if (SUCCEEDED(com))
        CoUninitialize();
}

void LookupAsync(std::wstring word, Placement placement)
{
    word = NormalizeWord(word);
    if (word.empty())
        return;
    try
    {
        std::thread([word = std::move(word), placement = std::move(placement)]() { Lookup(word, placement); }).detach();
    }
    catch (...)
    {
        // 起不了线程就放弃这一次查询，不能让异常落到窗口过程或按键工作线程里。
    }
}
} // namespace

void LookupAtPointer(std::wstring word, POINT at)
{
    Placement placement;
    placement.x = at.x;
    placement.y = at.y;
    LookupAsync(std::move(word), std::move(placement));
}

void LookupFromKeyboard(std::wstring word, std::optional<RECT> caret)
{
    Placement placement;
    placement.keyboard = true;
    if (caret)
    {
        placement.caret = CaretRect{caret->left, caret->top, caret->right, caret->bottom};
        // 旧版 DR Dict 不认 caret，只按 x/y 开：给它光标行的左下角，也比鼠标位置接近。
        placement.x = caret->left;
        placement.y = caret->bottom;
    }
    else
    {
        POINT at{};
        GetCursorPos(&at);
        placement.x = at.x;
        placement.y = at.y;
    }
    LookupAsync(std::move(word), std::move(placement));
}
} // namespace DrDictLookup
