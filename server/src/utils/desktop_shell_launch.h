#pragma once

#include <Windows.h>
#include <exdisp.h>
#include <objbase.h>
#include <oleauto.h>
#include <shldisp.h>
#include <shlobj.h>

#include <vector>

#pragma comment(lib, "Ole32.lib")
#pragma comment(lib, "OleAut32.lib")

namespace DesktopShellLaunch
{
inline bool IsCurrentProcessPrivileged()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return true;

    bool privileged = false;
    DWORD ui_access = 0;
    DWORD size = sizeof(ui_access);
    if (GetTokenInformation(token, TokenUIAccess, &ui_access, sizeof(ui_access), &size) && ui_access != 0)
        privileged = true;
    if (!privileged)
    {
        TOKEN_ELEVATION elevation{};
        size = sizeof(elevation);
        if (GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) &&
            elevation.TokenIsElevated != 0)
            privileged = true;
    }
    if (!privileged)
    {
        DWORD needed = 0;
        GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &needed);
        if (needed != 0)
        {
            std::vector<BYTE> buffer(needed);
            if (GetTokenInformation(token, TokenIntegrityLevel, buffer.data(), needed, &needed))
            {
                PSID label_sid = reinterpret_cast<TOKEN_MANDATORY_LABEL *>(buffer.data())->Label.Sid;
                const PUCHAR count = label_sid ? GetSidSubAuthorityCount(label_sid) : nullptr;
                if (count && *count > 0 &&
                    *GetSidSubAuthority(label_sid, static_cast<DWORD>(*count - 1)) >= SECURITY_MANDATORY_HIGH_RID)
                    privileged = true;
            }
        }
    }
    CloseHandle(token);
    return privileged;
}

// 经非提权桌面外壳（explorer.exe）启动程序，避免 MetasequoiaImeServer.exe 的
// uiAccess=true 或高完整性令牌被传递到设置窗口或外部应用。
inline bool LaunchViaDesktopShell(const wchar_t *file, const wchar_t *parameters, const wchar_t *directory)
{
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IShellWindows *shell_windows = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&shell_windows))) ||
        !shell_windows)
    {
        if (SUCCEEDED(com))
            CoUninitialize();
        return false;
    }

    bool launched = false;
    VARIANT empty{};
    VariantInit(&empty);
    long hwnd = 0;
    IDispatch *desktop_dispatch = nullptr;
    const HRESULT found =
        shell_windows->FindWindowSW(&empty, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &desktop_dispatch);
    if (SUCCEEDED(found) && desktop_dispatch)
    {
        IServiceProvider *service_provider = nullptr;
        if (SUCCEEDED(desktop_dispatch->QueryInterface(IID_PPV_ARGS(&service_provider))) && service_provider)
        {
            IShellBrowser *shell_browser = nullptr;
            if (SUCCEEDED(service_provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&shell_browser))) &&
                shell_browser)
            {
                IShellView *shell_view = nullptr;
                if (SUCCEEDED(shell_browser->QueryActiveShellView(&shell_view)) && shell_view)
                {
                    IDispatch *bg_dispatch = nullptr;
                    if (SUCCEEDED(shell_view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&bg_dispatch))) &&
                        bg_dispatch)
                    {
                        IShellFolderViewDual *folder_view = nullptr;
                        if (SUCCEEDED(bg_dispatch->QueryInterface(IID_PPV_ARGS(&folder_view))) && folder_view)
                        {
                            IDispatch *app_dispatch = nullptr;
                            if (SUCCEEDED(folder_view->get_Application(&app_dispatch)) && app_dispatch)
                            {
                                IShellDispatch2 *shell_dispatch = nullptr;
                                if (SUCCEEDED(app_dispatch->QueryInterface(IID_PPV_ARGS(&shell_dispatch))) &&
                                    shell_dispatch)
                                {
                                    BSTR bstr_file = SysAllocString(file);
                                    VARIANT var_args{};
                                    VARIANT var_dir{};
                                    VARIANT var_verb{};
                                    VARIANT var_show{};
                                    VariantInit(&var_args);
                                    VariantInit(&var_dir);
                                    VariantInit(&var_verb);
                                    VariantInit(&var_show);
                                    if (parameters && *parameters != L'\0')
                                    {
                                        var_args.vt = VT_BSTR;
                                        var_args.bstrVal = SysAllocString(parameters);
                                    }
                                    if (directory && *directory != L'\0')
                                    {
                                        var_dir.vt = VT_BSTR;
                                        var_dir.bstrVal = SysAllocString(directory);
                                    }
                                    var_verb.vt = VT_BSTR;
                                    var_verb.bstrVal = SysAllocString(L"open");
                                    var_show.vt = VT_I4;
                                    var_show.lVal = SW_SHOWNORMAL;
                                    const bool args_ok = !(parameters && *parameters != L'\0') || var_args.bstrVal;
                                    const bool dir_ok = !(directory && *directory != L'\0') || var_dir.bstrVal;
                                    if (bstr_file && var_verb.bstrVal && args_ok && dir_ok)
                                    {
                                        // 前台权在本进程手里，不转交的话新窗口会被压在后面。转交失败不影响启动。
                                        CoAllowSetForegroundWindow(shell_dispatch, nullptr);
                                        launched = SUCCEEDED(shell_dispatch->ShellExecute(bstr_file, var_args, var_dir,
                                                                                          var_verb, var_show));
                                    }
                                    SysFreeString(bstr_file);
                                    VariantClear(&var_args);
                                    VariantClear(&var_dir);
                                    VariantClear(&var_verb);
                                    VariantClear(&var_show);
                                    shell_dispatch->Release();
                                }
                                app_dispatch->Release();
                            }
                            folder_view->Release();
                        }
                        bg_dispatch->Release();
                    }
                    shell_view->Release();
                }
                shell_browser->Release();
            }
            service_provider->Release();
        }
        desktop_dispatch->Release();
    }
    shell_windows->Release();
    if (SUCCEEDED(com))
        CoUninitialize();
    return launched;
}
} // namespace DesktopShellLaunch
