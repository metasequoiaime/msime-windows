#pragma once

#include <Windows.h>
#include <chrono>
#include <cstddef>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace FanyImeIpc
{
struct ClaimedPipeListener
{
    std::wstring wake_name;
    std::function<HANDLE()> claim;
    std::function<void(HANDLE)> listen;
};

inline void RunClaimedPipeListeners(const std::vector<ClaimedPipeListener> &listeners, HANDLE stop_event,
                                    std::chrono::milliseconds retry_interval, void (*wake)(const wchar_t *),
                                    const std::function<void(DWORD)> &report_unavailable)
{
    std::vector<HANDLE> claimed;
    bool reported = false;
    while (WaitForSingleObject(stop_event, 0) == WAIT_TIMEOUT)
    {
        DWORD error = ERROR_SUCCESS;
        for (const auto &listener : listeners)
        {
            const HANDLE pipe = listener.claim();
            if (pipe == INVALID_HANDLE_VALUE)
            {
                error = GetLastError();
                break;
            }
            claimed.push_back(pipe);
        }
        if (claimed.size() == listeners.size())
        {
            break;
        }
        for (const HANDLE pipe : claimed)
        {
            CloseHandle(pipe);
        }
        claimed.clear();
        if (!reported)
        {
            report_unavailable(error);
            reported = true;
        }
        WaitForSingleObject(stop_event, static_cast<DWORD>(retry_interval.count()));
    }

    std::vector<std::thread> threads;
    for (std::size_t i = 0; i < claimed.size(); ++i)
    {
        threads.emplace_back(listeners[i].listen, claimed[i]);
    }
    WaitForSingleObject(stop_event, INFINITE);
    for (std::size_t i = 0; i < threads.size(); ++i)
    {
        while (WaitForSingleObject(threads[i].native_handle(), 10) == WAIT_TIMEOUT)
        {
            wake(listeners[i].wake_name.c_str());
        }
        threads[i].join();
    }
}
} // namespace FanyImeIpc
