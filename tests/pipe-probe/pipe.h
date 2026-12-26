#pragma once

#include <Windows.h>

#include <optional>
#include <stdexcept>
#include <string>

// The Server closed its end; a client can rebuild its session.
struct Disconnected : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

class Pipe
{
  public:
    // A non-zero server_pid refuses any other process behind the pipe name, such
    // as an installed Server.
    explicit Pipe(const wchar_t *name, DWORD server_pid = 0)
    {
        const auto deadline = GetTickCount64() + 90000;
        while (GetTickCount64() < deadline)
        {
            handle_ = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (handle_ != INVALID_HANDLE_VALUE)
            {
                DWORD mode = PIPE_READMODE_MESSAGE | PIPE_NOWAIT;
                ULONG owner = 0;
                if (server_pid != 0 && (!GetNamedPipeServerProcessId(handle_, &owner) || owner != server_pid))
                    Fail("Another Server owns the pipe; quit the installed input method "
                         "first");
                if (!SetNamedPipeHandleState(handle_, &mode, nullptr, nullptr))
                    Fail("Could not configure probe pipe");
                return;
            }
            Sleep(10);
        }
        throw std::runtime_error("Server did not open its pipe within 90 seconds");
    }
    ~Pipe()
    {
        CloseHandle(handle_);
    }
    Pipe(const Pipe &) = delete;
    Pipe &operator=(const Pipe &) = delete;

    // From here on TryRead waits for the next frame; CancelSynchronousIo on the reading thread ends the wait.
    void Block()
    {
        DWORD mode = PIPE_READMODE_MESSAGE | PIPE_WAIT;
        if (!SetNamedPipeHandleState(handle_, &mode, nullptr, nullptr))
            throw std::runtime_error("Could not configure probe pipe");
    }

    template <typename T> void Write(const T &packet)
    {
        DWORD written = 0;
        if (!WriteFile(handle_, &packet, sizeof(packet), &written, nullptr) || written != sizeof(packet))
            throw Disconnected("Could not write a complete probe frame, error " + std::to_string(GetLastError()));
    }

    template <typename T> std::optional<T> TryRead()
    {
        T packet{};
        DWORD read = 0;
        if (ReadFile(handle_, &packet, sizeof(packet), &read, nullptr))
        {
            if (read == sizeof(packet))
                return packet;
            if (read != 0)
                throw std::runtime_error("Truncated probe frame");
        }
        else if (GetLastError() != ERROR_NO_DATA && GetLastError() != ERROR_OPERATION_ABORTED)
            throw Disconnected("Probe pipe disconnected before its expected reply, error " +
                               std::to_string(GetLastError()));
        return std::nullopt;
    }

    // A Server started on freshly copied dictionaries can take far longer to
    // answer its first client.
    template <typename T> T Read(DWORD timeout_ms = 5000)
    {
        const auto deadline = GetTickCount64() + timeout_ms;
        while (GetTickCount64() < deadline)
        {
            if (const auto packet = TryRead<T>())
                return *packet;
            Sleep(1);
        }
        throw std::runtime_error("Server sent nothing within " + std::to_string(timeout_ms) + " ms");
    }

  private:
    [[noreturn]] void Fail(const char *message)
    {
        CloseHandle(handle_);
        throw std::runtime_error(message);
    }

    HANDLE handle_ = INVALID_HANDLE_VALUE;
};
