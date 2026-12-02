#include "IPC/ReversePipe.h"
#include <iostream>
#include <stdexcept>

namespace
{
void Require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

class PipePair
{
  public:
    PipePair()
    {
        const auto name = L"\\\\.\\pipe\\msime-test-phrase-" + std::to_wstring(GetCurrentProcessId());
        server = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                  PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT, 1, 4096, 4096, 0, nullptr);
        Require(server != INVALID_HANDLE_VALUE, "create test server");
        client = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OVERLAPPED, nullptr);
        Require(client != INVALID_HANDLE_VALUE, "connect test client");
        Require(ConnectNamedPipe(server, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED, "accept test client");
    }
    ~PipePair()
    {
        if (client != INVALID_HANDLE_VALUE)
            CloseHandle(client);
        CloseHandle(server);
    }
    QuickPhrasePipe::Ack ReadAck()
    {
        QuickPhrasePipe::Ack ack{};
        DWORD size = 0;
        Require(ReadFile(server, &ack, sizeof(ack), &size, nullptr) && size == sizeof(ack), "read ACK");
        return ack;
    }
    HANDLE client = INVALID_HANDLE_VALUE;
    HANDLE server = INVALID_HANDLE_VALUE;
};

void CheckBackpressure()
{
    PipePair pipe;
    DWORD mode = PIPE_READMODE_MESSAGE | PIPE_NOWAIT;
    Require(SetNamedPipeHandleState(pipe.client, &mode, nullptr, nullptr), "set nonblocking writes");
    QuickPhrasePipe::Ack filler{};
    DWORD written = 0;
    unsigned count = 0;
    while (WriteOverlappedWithTimeout(pipe.client, &filler, sizeof(filler), written))
    {
        Require(++count < 65536, "test pipe did not fill");
    }
    Require(count && !written, "fill the client write quota");
    mode = PIPE_READMODE_MESSAGE | PIPE_WAIT;
    Require(SetNamedPipeHandleState(pipe.client, &mode, nullptr, nullptr), "restore blocking pipe mode");
    QuickPhrasePipe::Receiver receiver;
    std::wstring text;
    const auto frame = QuickPhrasePipe::Encode("test", 0, 7, 1);
    Require(ReceivePhraseFrame(pipe.client, frame, 1, receiver, text) == QuickPhrasePipe::Result::Complete &&
                text == L"test",
            "poll must deliver before the server drains its pipe");
    CloseHandle(pipe.client);
    pipe.client = INVALID_HANDLE_VALUE;
    Sleep(100);
    while (count--)
        Require(pipe.ReadAck().transfer == 0, "drain original messages");
    const auto ack = pipe.ReadAck();
    Require(ack.transfer == 7 && ack.next == 4, "queued ACK must reach the original registration");
}

void CheckWorkerEpoch()
{
    using namespace QuickPhrasePipe;
    PipePair pipe;
    Receiver receiver;
    uint64_t epoch = 0;
    const std::string oldText(WindowBytes * 2 + 1, 'a');
    std::wstring completed;
    for (uint32_t offset = 0; offset < oldText.size(); offset += ChunkBytes)
    {
        const auto frame = Encode(oldText, offset, 10, 5);
        const auto result =
            ReceiveWorkerPhraseFrame(pipe.client, frame, 5, offset < ChunkBytes ? 1 : 2, epoch, receiver, completed);
        Require(result != Result::Invalid && result != Result::Complete && completed.empty(),
                "an expired composition must not receive text");
        const auto next = (std::min)(offset + ChunkBytes, static_cast<uint32_t>(oldText.size()));
        if (next % WindowBytes == 0 || next == oldText.size())
        {
            const auto ack = pipe.ReadAck();
            Require(ack.transfer == 10 && ack.next == next, "drain every window of the retired transfer");
        }
    }
    Require(ReceiveWorkerPhraseFrame(pipe.client, Encode("new", 0, 11, 5), 5, 2, epoch, receiver, completed) ==
                    Result::Complete &&
                completed == L"new" && epoch == 2,
            "deliver the next selection on the same pipe");
    Require(pipe.ReadAck().transfer == 11, "acknowledge the next selection");
}
} // namespace

int main()
{
    try
    {
        CheckBackpressure();
        CheckWorkerEpoch();
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
