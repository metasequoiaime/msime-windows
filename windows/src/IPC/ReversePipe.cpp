#include "ReversePipe.h"
#include "../Utils/ModuleLifetime.h"
#include <new>

bool WriteOverlappedWithTimeout(HANDLE hPipeHandle, const void *data, DWORD size, DWORD &bytesWritten, DWORD timeoutMs)
{
    OVERLAPPED overlapped = {};
    overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!overlapped.hEvent)
    {
        return false;
    }

    BOOL writeResult = WriteFile(hPipeHandle, data, size, &bytesWritten, &overlapped);
    if (!writeResult && GetLastError() == ERROR_IO_PENDING)
    {
        const DWORD waitResult = WaitForSingleObject(overlapped.hEvent, timeoutMs);
        if (waitResult == WAIT_OBJECT_0)
        {
            writeResult = GetOverlappedResult(hPipeHandle, &overlapped, &bytesWritten, FALSE);
        }
        else
        {
            CancelIoEx(hPipeHandle, &overlapped);
            // Cancellation can lose a race with normal completion. Preserve a
            // successfully completed write instead of closing a healthy pipe.
            writeResult = GetOverlappedResult(hPipeHandle, &overlapped, &bytesWritten, TRUE);
        }
    }

    CloseHandle(overlapped.hEvent);
    return writeResult && bytesWritten == size;
}

namespace
{
struct PhraseAckWrite
{
    QuickPhrasePipe::Ack ack;
    HANDLE pipe = nullptr;
    HMODULE module = nullptr;
};

void CALLBACK WritePhraseAck(PTP_CALLBACK_INSTANCE instance, PVOID context)
{
    auto *write = static_cast<PhraseAckWrite *>(context);
    FreeLibraryWhenCallbackReturns(instance, write->module);
    DWORD written = 0;
    // The server expires this exact transfer if its ACK never arrives.
    WriteOverlappedWithTimeout(write->pipe, &write->ack, sizeof(write->ack), written, QuickPhrasePipe::TimeoutMs);
    CloseHandle(write->pipe);
    delete write;
}

bool QueuePhraseAck(HANDLE pipe, const QuickPhrasePipe::Ack &ack)
{
    // The polling thread can close or replace its pipe as soon as we return.
    // The callback owns the original endpoint and never accesses TIP or TLS state.
    auto *write = new (std::nothrow) PhraseAckWrite{ack};
    if (!write)
        return false;
    if (DuplicateHandle(GetCurrentProcess(), pipe, GetCurrentProcess(), &write->pipe, 0, FALSE, DUPLICATE_SAME_ACCESS))
    {
        write->module = PinThisModuleForCallback();
        if (write->module)
        {
            if (TrySubmitThreadpoolCallback(WritePhraseAck, write, nullptr))
                return true;
            FreeLibrary(write->module);
        }
        CloseHandle(write->pipe);
    }
    delete write;
    return false;
}
} // namespace

QuickPhrasePipe::Result ReceivePhraseFrame(HANDLE pipe, const QuickPhrasePipe::Frame &frame, uint64_t focus,
                                           QuickPhrasePipe::Receiver &receiver, std::wstring &completed)
{
    const auto result = receiver.Append(frame, focus, GetTickCount64());
    if (result == QuickPhrasePipe::Result::Complete)
    {
        const auto &bytes = receiver.Bytes();
        if (bytes.find('\0') != std::string::npos)
            return QuickPhrasePipe::Result::Invalid;
        const int size = static_cast<int>(bytes.size());
        completed.resize(size);
        const int units =
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), size, completed.data(), size);
        if (!units)
            return QuickPhrasePipe::Result::Invalid;
        completed.resize(units);
    }
    if (result == QuickPhrasePipe::Result::AckWindow || result == QuickPhrasePipe::Result::Complete)
    {
        if (!QueuePhraseAck(pipe, receiver.Acknowledge()))
            return QuickPhrasePipe::Result::Invalid;
    }
    return result;
}

QuickPhrasePipe::Result ReceiveWorkerPhraseFrame(HANDLE pipe, const QuickPhrasePipe::Frame &frame, uint64_t focus,
                                                 uint64_t currentEpoch, uint64_t &transferEpoch,
                                                 QuickPhrasePipe::Receiver &receiver, std::wstring &completed)
{
    if (!focus || frame.focus != focus)
        return QuickPhrasePipe::Result::More;
    if (frame.offset == 0)
        transferEpoch = currentEpoch;
    else if (currentEpoch != transferEpoch)
        transferEpoch = 0;
    // The transport still needs every window ACK after this composition ends.
    // Suppress delivery until a new transfer starts under a live epoch.
    const auto result = ReceivePhraseFrame(pipe, frame, focus, receiver, completed);
    if (result == QuickPhrasePipe::Result::Complete && !transferEpoch)
    {
        completed.clear();
        return QuickPhrasePipe::Result::More;
    }
    return result;
}
