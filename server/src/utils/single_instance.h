#pragma once

#include <windows.h>
#include <sddl.h>

namespace CommonUtils
{
class SingleInstanceGuard
{
  public:
    explicit SingleInstanceGuard(const wchar_t *mutex_name) noexcept
    {
        // SDDL: D:(A;;GA;;;OW)(A;;GA;;;SY) — restrict mutex access to the
        // current user (Owner) and SYSTEM, preventing same-session users
        // from hijacking the single-instance guard.
        PSECURITY_DESCRIPTOR sd = nullptr;
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"D:(A;;GA;;;OW)(A;;GA;;;SY)", SDDL_REVISION_1, &sd, nullptr))
        {
            SECURITY_ATTRIBUTES sa{};
            sa.nLength = sizeof(sa);
            sa.lpSecurityDescriptor = sd;
            sa.bInheritHandle = FALSE;
            handle_ = CreateMutexW(&sa, FALSE, mutex_name);
            creation_error_ = GetLastError();
            LocalFree(sd);
        }
        else
        {
            creation_error_ = GetLastError();
        }
    }

    ~SingleInstanceGuard()
    {
        if (handle_)
            CloseHandle(handle_);
    }

    SingleInstanceGuard(const SingleInstanceGuard &) = delete;
    SingleInstanceGuard &operator=(const SingleInstanceGuard &) = delete;

    [[nodiscard]] bool is_valid() const noexcept
    {
        return handle_ != nullptr;
    }
    [[nodiscard]] bool already_running() const noexcept
    {
        return is_valid() && creation_error_ == ERROR_ALREADY_EXISTS;
    }

  private:
    HANDLE handle_ = nullptr;
    DWORD creation_error_ = ERROR_SUCCESS;
};
} // namespace CommonUtils
