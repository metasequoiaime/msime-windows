#pragma once
#include <windows.h>

// A loader reference on this DLL for work that runs after the TIP may be gone (thread-pool callbacks, threads):
// DllAddRef only answers DllCanUnloadNow, which a host is free to bypass. Release with
// FreeLibraryWhenCallbackReturns / FreeLibraryAndExitThread. nullptr on failure.
inline HMODULE PinThisModuleForCallback()
{
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(&PinThisModuleForCallback), &module))
    {
        return nullptr;
    }
    return module;
}
