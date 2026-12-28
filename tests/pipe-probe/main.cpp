#include <Windows.h>
#include "ipc_negotiation.h"
#include "pipe.h"

#include <iostream>
#include <stdexcept>
#include <string>

void Require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

void Probe(unsigned sequence, bool legacy, bool incompatible, bool character_set_shortcut = false,
           bool old_names = false)
{
    DWORD session_id = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session_id);
    const auto name = [old_names, session_id](const wchar_t *base) {
        return old_names ? std::wstring(base) : FanyImeBuildSessionPipeName(base, static_cast<uint32_t>(session_id));
    };
    const std::wstring to_tsf_pipe = name(FANY_IME_TO_TSF_NAMED_PIPE);
    const std::wstring worker_pipe = name(FANY_IME_TO_TSF_WORKER_THREAD_NAMED_PIPE);
    const std::wstring main_pipe = name(FANY_IME_NAMED_PIPE);

    const auto client = (static_cast<std::uint64_t>(GetCurrentProcessId()) << 32) | sequence;
    Pipe replies(to_tsf_pipe.c_str());
    FanyImePipeHello endpoint{};
    endpoint.client_id = client;
    endpoint.pipe_role = FanyImePipeRole::ToTsf;
    replies.Write(endpoint);
    Require(replies.Read<FanyImeNamedpipeDataToTsf>().msg_type == FanyImeReplyType::PipeReady,
            "Reply endpoint was not registered");
    Pipe workers(worker_pipe.c_str());
    endpoint.pipe_role = FanyImePipeRole::ToTsfWorkerThread;
    workers.Write(endpoint);
    Require(workers.Read<FanyImeNamedpipeDataToTsfWorkerThread>().msg_type == FanyImeWorkerReplyType::PipeReady,
            "Worker endpoint was not registered");

    Pipe main(main_pipe.c_str());
    auto hello = FanyImeProtocol::Hello(
        client, sequence,
        FanyImeProtocol::Capabilities | (character_set_shortcut ? FanyImeProtocol::CharacterSetShortcut : 0u));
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
        Require(((FanyImeProtocol::ReplyCapabilities(acknowledgement) & FanyImeProtocol::CharacterSetShortcut) != 0) ==
                    character_set_shortcut,
                "Character-set shortcut capability was not negotiated correctly");
    }

    FanyImeNamedpipeData activation{};
    activation.event_type = FanyImePipeEventType::ClientActivated;
    activation.client_id = client;
    activation.request_id = sequence + 100;
    main.Write(activation);
    bool activated = false;
    // Registration sends every persisted TSF setting before FocusSessionReady.
    // Keep enough slack for those frames (and future settings) while still
    // bounding a stuck worker pipe.
    for (int count = 0; count < 128; ++count)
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
    activation.event_type = FanyImePipeEventType::ClientDeactivated;
    main.Write(activation);
}

int main()
{
    try
    {
        Probe(1, false, false);
        Probe(2, true, false);
        Probe(3, false, true);
        Probe(4, false, false); // reconnect after the rejected client
        Probe(5, false, false, true);
        Probe(6, false, false, false, true);
        std::cout << "Real Server: new client, legacy client, version rejection, reconnect, optional shortcut capability "
                     "and unsuffixed pipe names passed\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
