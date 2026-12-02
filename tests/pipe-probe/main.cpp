#include <Windows.h>
#include "ipc_negotiation.h"
#include "quick_phrase_pipe.h"

#include <cstring>

#include <iostream>
#include <stdexcept>
#include <string>

class Pipe
{
  public:
    explicit Pipe(const wchar_t *name)
    {
        const auto deadline = GetTickCount64() + 15000;
        while (GetTickCount64() < deadline)
        {
            handle_ = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (handle_ != INVALID_HANDLE_VALUE)
            {
                DWORD mode = PIPE_READMODE_MESSAGE | PIPE_NOWAIT;
                if (SetNamedPipeHandleState(handle_, &mode, nullptr, nullptr))
                    return;
                CloseHandle(handle_);
                handle_ = INVALID_HANDLE_VALUE;
                throw std::runtime_error("Could not configure probe pipe");
            }
            Sleep(10);
        }
        throw std::runtime_error("Server did not open its pipe within 15 seconds");
    }
    ~Pipe()
    {
        if (handle_ != INVALID_HANDLE_VALUE)
            CloseHandle(handle_);
    }
    Pipe(const Pipe &) = delete;
    Pipe &operator=(const Pipe &) = delete;

    template <typename T> void Write(const T &packet)
    {
        DWORD written = 0;
        if (!WriteFile(handle_, &packet, sizeof(packet), &written, nullptr) || written != sizeof(packet))
            throw std::runtime_error("Could not write a complete probe frame");
    }

    template <typename T> T Read()
    {
        const auto deadline = GetTickCount64() + 5000;
        while (GetTickCount64() < deadline)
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
            else if (GetLastError() != ERROR_NO_DATA)
                throw std::runtime_error("Probe pipe disconnected before its expected reply");
            Sleep(5);
        }
        throw std::runtime_error("Server did not acknowledge the probe within 5 seconds");
    }

  private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};

void Require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

// CI seeds its staging copy of msime.db with two phrases under the same code.
void ProbeQuickPhrase(Pipe &main, Pipe &replies, uint64_t client, uint64_t focus, bool allow_long)
{
    FanyImeNamedpipeData key{};
    key.client_id = client;
    key.request_id = focus;
    for (const char ch : std::string("Kmsimeqptest"))
    {
        ++key.request_id;
        key.keycode = ch == 'K' ? 'K' : ch - 'a' + 'A';
        key.wch = ch;
        key.modifiers_down = FanyImePipeFlags::UiLess | (ch == 'K' ? 1u : 0u);
        main.Write(key);
        const auto reply = replies.Read<FanyImeNamedpipeDataToTsf>();
        Require(reply.msg_type == FanyImeReplyType::UiLessComposition && reply.request_id == key.request_id,
                "Quick phrase preedit or candidate page missing");
    }

    ++key.request_id;
    key.keycode = VK_SPACE;
    key.wch = L' ';
    main.Write(key);
    QuickPhrasePipe::Receiver receiver;
    for (;;)
    {
        const auto reply = replies.Read<FanyImeNamedpipeDataToTsf>();
        Require(reply.request_id == key.request_id, "Quick phrase commit lost its request ID");
        if (!allow_long)
        {
            Require(reply.msg_type == FanyImeReplyType::Normal && std::wstring(reply.candidate_string) == L"short",
                    "Client without long commits could not select the short phrase");
            return;
        }
        Require(reply.msg_type == FanyImeReplyType::QuickPhraseFrame, "Missing long quick phrase commit frame");
        QuickPhrasePipe::Frame frame;
        std::memcpy(&frame, reply.candidate_string, sizeof(frame));
        const auto state = receiver.Append(frame, focus, GetTickCount64());
        Require(state != QuickPhrasePipe::Result::Invalid, "Invalid long quick phrase commit frame");
        if (state == QuickPhrasePipe::Result::Complete || state == QuickPhrasePipe::Result::AckWindow)
            replies.Write(receiver.Acknowledge());
        if (state == QuickPhrasePipe::Result::Complete)
        {
            const std::string tail = "\t\n\xF0\x9F\x98\x80\xE6\x9C\xAB";
            Require(receiver.Bytes() == std::string(65536 - tail.size(), 'a') + tail, "Full quick phrase differs");
            return;
        }
    }
}

void Probe(unsigned sequence, bool legacy, bool incompatible, uint32_t optional_caps = 0, bool phrase_fixture = false)
{
    const auto client = (static_cast<std::uint64_t>(GetCurrentProcessId()) << 32) | sequence;
    Pipe replies(FANY_IME_TO_TSF_NAMED_PIPE);
    FanyImePipeHello endpoint{};
    endpoint.client_id = client;
    endpoint.pipe_role = FanyImePipeRole::ToTsf;
    replies.Write(endpoint);
    Require(replies.Read<FanyImeNamedpipeDataToTsf>().msg_type == FanyImeReplyType::PipeReady,
            "Reply endpoint was not registered");
    Pipe workers(FANY_IME_TO_TSF_WORKER_THREAD_NAMED_PIPE);
    endpoint.pipe_role = FanyImePipeRole::ToTsfWorkerThread;
    workers.Write(endpoint);
    Require(workers.Read<FanyImeNamedpipeDataToTsfWorkerThread>().msg_type == FanyImeWorkerReplyType::PipeReady,
            "Worker endpoint was not registered");

    Pipe main(FANY_IME_NAMED_PIPE);
    auto hello = FanyImeProtocol::Hello(client, sequence, FanyImeProtocol::Capabilities | optional_caps);
    if (legacy)
    {
        hello = {};
        hello.client_id = client;
        hello.event_type = FanyImePipeEventType::ClientHello;
    }
    if (incompatible)
        ++hello.wch;
    main.Write(hello);
    if (!legacy)
    {
        const auto acknowledgement = replies.Read<FanyImeNamedpipeDataToTsf>();
        Require(acknowledgement.request_id == sequence, "Registration correlation was lost");
        if (incompatible)
        {
            Require(acknowledgement.msg_type == FanyImeReplyType::ProtocolMismatch,
                    "Server accepted an incompatible major protocol");
            return;
        }
        Require(FanyImeProtocol::AcceptReply(acknowledgement, sequence), "Versioned registration failed");
        constexpr auto optional = FanyImeProtocol::CharacterSetShortcut | FanyImeProtocol::LongQuickPhrase;
        Require((FanyImeProtocol::ReplyCapabilities(acknowledgement) & optional) == optional_caps,
                "Optional probe capabilities were not negotiated correctly");
    }

    FanyImeNamedpipeData activation{};
    activation.event_type = FanyImePipeEventType::ClientActivated;
    activation.client_id = client;
    activation.request_id = sequence + 100;
    main.Write(activation);
    bool activated = false;
    for (int count = 0; count < 32; ++count)
    {
        const auto reply = workers.Read<FanyImeNamedpipeDataToTsfWorkerThread>();
        if (reply.msg_type == FanyImeWorkerReplyType::FocusSessionReady)
        {
            Require(std::wstring(reply.data) == std::to_wstring(activation.request_id), "Focus token changed");
            activated = true;
            break;
        }
    }
    Require(activated, "Compatible client did not reach the active session barrier");
    if (phrase_fixture)
        ProbeQuickPhrase(main, replies, client, activation.request_id,
                         (optional_caps & FanyImeProtocol::LongQuickPhrase) != 0);
    activation.event_type = FanyImePipeEventType::ClientDeactivated;
    main.Write(activation);
}

int main(int argc, char **argv)
{
    try
    {
        Probe(1, false, false);
        Probe(2, true, false);
        Probe(3, false, true);
        Probe(4, false, false); // reconnect after the rejected client
        Probe(5, false, false, FanyImeProtocol::CharacterSetShortcut);
        if (argc == 2 && std::string(argv[1]) == "--quick-phrase")
        {
            Probe(6, false, false, FanyImeProtocol::LongQuickPhrase, true);
            Probe(7, false, false, 0, true);
            std::cout << "65,536-byte quick phrase and short-only client passed\n";
        }
        std::cout << "Real Server: new client, legacy client, version rejection, reconnect and optional shortcut capability passed\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
