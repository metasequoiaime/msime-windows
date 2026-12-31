#include "Ipc.h"
#include <debugapi.h>
#include <handleapi.h>
#include <minwindef.h>
#include <atomic>
#include <winbase.h>
#include <winnt.h>
#include <AclAPI.h>
#include <Sddl.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <iterator>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>
#include "ipc.h"
#include "engine/contracts/ipc_negotiation.h"
#include "config/host_settings_view.h"
#include "engine/contracts/long_commit_text.h"
#include "ipc/active_client_state.h"
#include "ipc/event_listener.h"
#include "ipc/outbound_session_state.h"
#include "ipc/pipe_write_policy.h"
#include "ipc/terminal_deactivation_policy.h"
#include "statistics/stats_pipe.h"
#include "utils/common_utils.h"
#include "config/ime_config.h"
#include "fmt/xchar.h"

// IPC logging is compiled out. The macros still have to *mention* their arguments, otherwise every
// parameter of the log helpers below is unreferenced (C4100). sizeof keeps the arguments in an
// unevaluated context, so nothing is computed and no side effect runs — only the name is used.
template <typename... Args> int FanyIpcDiscardLogArgs(const Args &...);
#define FANY_IPC_LOG_RAW(message) ((void)sizeof(FanyIpcDiscardLogArgs(message)))
#define FANY_IPC_LOGF(...) ((void)sizeof(FanyIpcDiscardLogArgs(__VA_ARGS__)))

static HANDLE hMapFile = nullptr;
static void *pBuf;
static FanyImeSharedMemoryData *sharedData;

static bool canUseSharedMemory = true;

namespace
{
class PipeEndpoint
{
  public:
    explicit PipeEndpoint(HANDLE pipe) : pipe_(pipe)
    {
    }

    ~PipeEndpoint()
    {
        Shutdown();
        if (pipe_ && pipe_ != INVALID_HANDLE_VALUE)
        {
            CloseHandle(pipe_);
        }
    }

    PipeEndpoint(const PipeEndpoint &) = delete;
    PipeEndpoint &operator=(const PipeEndpoint &) = delete;

    HANDLE handle() const
    {
        return pipe_;
    }

    void Shutdown()
    {
        if (!shutting_down_.exchange(true) && pipe_ && pipe_ != INVALID_HANDLE_VALUE)
        {
            // Do not close here: a writer may still hold a shared reference. Disconnecting
            // wakes blocked pipe I/O, and the handle is closed exactly once by the destructor.
            DisconnectNamedPipe(pipe_);
        }
    }

    bool Write(const void *data, DWORD data_size, DWORD &bytes_written, DWORD &write_error)
    {
        std::lock_guard lock(write_mutex_);
        bytes_written = 0;
        if (shutting_down_.load())
        {
            write_error = ERROR_PIPE_NOT_CONNECTED;
            return false;
        }

        const BOOL result = WriteFile(pipe_, data, data_size, &bytes_written, nullptr);
        if (!result)
        {
            write_error = GetLastError();
            return false;
        }
        if (!FanyImeIpc::IsCompleteMessageFrameWrite(true, bytes_written, data_size))
        {
            write_error = bytes_written == 0 ? ERROR_NO_DATA : ERROR_WRITE_FAULT;
            return false;
        }
        write_error = ERROR_SUCCESS;
        return true;
    }

    HANDLE ReleaseHandle()
    {
        std::lock_guard lock(write_mutex_);
        shutting_down_.store(true);
        const HANDLE released = pipe_;
        pipe_ = INVALID_HANDLE_VALUE;
        return released;
    }

  private:
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    std::mutex write_mutex_;
    std::atomic_bool shutting_down_ = false;
};

class PipeControlHandle
{
  public:
    explicit PipeControlHandle(HANDLE pipe) : pipe_(pipe)
    {
    }

    ~PipeControlHandle()
    {
        Disconnect();
        if (pipe_ && pipe_ != INVALID_HANDLE_VALUE)
        {
            CloseHandle(pipe_);
        }
    }

    PipeControlHandle(const PipeControlHandle &) = delete;
    PipeControlHandle &operator=(const PipeControlHandle &) = delete;

    void Disconnect()
    {
        if (!disconnected_.exchange(true) && pipe_ && pipe_ != INVALID_HANDLE_VALUE)
        {
            DisconnectNamedPipe(pipe_);
        }
    }

  private:
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    std::atomic_bool disconnected_ = false;
};

struct PipeClientSession
{
    FanyImeProtocol::Negotiation protocol;
    HANDLE main_pipe = INVALID_HANDLE_VALUE;
    HANDLE main_control_pipe = INVALID_HANDLE_VALUE;
    uint64_t main_registration_id = 0;
    std::shared_ptr<PipeEndpoint> to_tsf_pipe;
    uint64_t to_tsf_registration_id = 0;
    bool to_tsf_ready = false;
    std::shared_ptr<PipeEndpoint> to_tsf_worker_thread_pipe;
    uint64_t to_tsf_worker_thread_registration_id = 0;
    bool to_tsf_worker_thread_ready = false;
    uint64_t focus_token = 0;
    uint64_t inactive_focus_token = 0;
    FanyImeIpc::OutboundSessionState outbound_state;
    // Last FocusFieldState; valid only while focus_field_token == focus_token.
    uint64_t focus_field_token = 0;
    uint32_t focus_field_serial = 0;
    bool focus_field_editable = false;
};

std::mutex g_pipe_clients_mutex;
std::condition_variable g_pipe_clients_cv;
std::unordered_map<uint64_t, PipeClientSession> g_pipe_clients;
FanyImeIpc::ActiveClientState g_active_client_state;
uint64_t g_next_pipe_registration_id = 0;

std::mutex g_pipe_handlers_mutex;
std::condition_variable g_pipe_handlers_cv;
std::unordered_map<uint64_t, std::shared_ptr<PipeControlHandle>> g_pipe_handlers;
uint64_t g_next_pipe_handler_id = 0;
size_t g_active_pipe_handler_count = 0;
bool g_pipe_handlers_shutting_down = false;

uint64_t NextPipeRegistrationIdLocked()
{
    ++g_next_pipe_registration_id;
    if (g_next_pipe_registration_id == 0)
    {
        ++g_next_pipe_registration_id;
    }
    return g_next_pipe_registration_id;
}

uint64_t NextPipeHandlerIdLocked()
{
    ++g_next_pipe_handler_id;
    if (g_next_pipe_handler_id == 0)
    {
        ++g_next_pipe_handler_id;
    }
    return g_next_pipe_handler_id;
}

void LogPipeWriteFailure(const wchar_t *pipe_name, UINT msg_type, DWORD write_error, DWORD bytes_written,
                         DWORD expected_bytes)
{
    FANY_IPC_LOGF(L"[msime]: [ipc] WriteFile failed on {}: gle={}, msg_type={}, bytes_written={}, expected_bytes={}",
                  pipe_name, write_error, msg_type, bytes_written, expected_bytes);
}

void LogPipeDisconnected(const wchar_t *pipe_name, UINT msg_type)
{
    FANY_IPC_LOGF(L"[msime]: [ipc] Attempted to write to disconnected pipe {}: msg_type={}", pipe_name, msg_type);
}

void LogPipeWriteTarget(const wchar_t *pipe_name, uint64_t client_id, UINT msg_type, const std::wstring &payload)
{
    FANY_IPC_LOGF(L"[msime]: [ipc] write target: pipe={}, client_id={}, msg_type={}, payload={}", pipe_name, client_id,
                  msg_type, payload);
}

// The account the server process runs as. It owns every pipe name the server publishes, and besides LocalSystem it is
// the only account the pipe DACL admits.
std::wstring GetProcessUserSidString()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    {
        return std::wstring();
    }

    DWORD needed = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    std::wstring sid;
    std::vector<BYTE> token_user(needed);
    if (needed != 0 && GetTokenInformation(token, TokenUser, token_user.data(), needed, &needed))
    {
        LPWSTR sid_text = nullptr;
        if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(token_user.data())->User.Sid, &sid_text))
        {
            sid.assign(sid_text);
            LocalFree(sid_text);
        }
    }
    CloseHandle(token);
    return sid;
}

HANDLE CreateNamedPipeInstance(const wchar_t *pipe_name, DWORD out_buffer_size, DWORD in_buffer_size,
                               DWORD max_instances = PIPE_UNLIMITED_INSTANCES, bool claim_name = false)
{
    // Names this process has already published. Only the very first instance of a name may carry
    // FILE_FLAG_FIRST_PIPE_INSTANCE, which is what turns a name some other process got to first into a loud
    // CreateNamedPipe failure instead of a silent second instance answering half of the client connections. A failed
    // creation is deliberately not recorded, so a squatted name keeps failing instead of eventually joining.
    static std::mutex owned_names_mutex;
    static std::vector<std::wstring> owned_names;

    const std::wstring sddl = FanyImeIpc::BuildPipeSecurityDescriptorSddl(GetProcessUserSidString());
    if (sddl.empty())
    {
        SetLastError(ERROR_ACCESS_DENIED);
        return INVALID_HANDLE_VALUE;
    }

    PSECURITY_DESCRIPTOR pd = nullptr;
    SECURITY_ATTRIBUTES sa = {};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &pd, NULL))
    {
        return INVALID_HANDLE_VALUE;
    }
    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.lpSecurityDescriptor = pd;
    sa.bInheritHandle = FALSE;

    const std::lock_guard<std::mutex> owned_names_guard(owned_names_mutex);
    const bool owns_name =
        !claim_name && std::find(owned_names.begin(), owned_names.end(), pipe_name) != owned_names.end();

    HANDLE pipe = CreateNamedPipe(pipe_name, PIPE_ACCESS_DUPLEX | (owns_name ? 0u : FILE_FLAG_FIRST_PIPE_INSTANCE),
                                  PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                  max_instances, out_buffer_size, in_buffer_size, 0, &sa);

    if (pipe != INVALID_HANDLE_VALUE && !owns_name)
    {
        owned_names.emplace_back(pipe_name);
    }

    if (pd)
    {
        LocalFree(pd);
    }
    return pipe;
}

void ShutdownEndpoints(std::vector<std::shared_ptr<PipeEndpoint>> endpoints)
{
    for (const auto &endpoint : endpoints)
    {
        if (endpoint)
        {
            endpoint->Shutdown();
        }
    }
}

bool ConfigureReversePipeForBoundedWrites(HANDLE pipe)
{
    if (!pipe || pipe == INVALID_HANDLE_VALUE)
    {
        SetLastError(ERROR_INVALID_HANDLE);
        return false;
    }

    // Reverse writes run synchronously while the routing mutex is held. The
    // server handle must therefore be nonblocking before it is published or
    // before the PipeReady ACK is attempted. For a message pipe with a full
    // buffer, PIPE_NOWAIT makes WriteFile return immediately with zero bytes.
    DWORD mode = PIPE_READMODE_MESSAGE | PIPE_NOWAIT;
    return SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr) != FALSE;
}

template <size_t N> bool CopyPipeText(wchar_t (&destination)[N], const std::wstring &source)
{
    if (source.size() >= N)
    {
        return false;
    }
    std::copy(source.begin(), source.end(), destination);
    destination[source.size()] = L'\0';
    return true;
}
} // namespace

int InitIpc()
{
    //
    // Shared memory
    //
    canUseSharedMemory = true;
    pBuf = nullptr;
    sharedData = nullptr;

    SetLastError(ERROR_SUCCESS);
    hMapFile = CreateFileMappingW(       //
        INVALID_HANDLE_VALUE,            //
        nullptr,                         //
        PAGE_READWRITE,                  //
        0,                               //
        static_cast<DWORD>(BUFFER_SIZE), //
        FANY_IME_SHARED_MEMORY           //
    );                                   //

    const bool alreadyExists = hMapFile && GetLastError() == ERROR_ALREADY_EXISTS;
    if (hMapFile)
    {
        pBuf = MapViewOfFile(    //
            hMapFile,            //
            FILE_MAP_ALL_ACCESS, //
            0,                   //
            0,                   //
            BUFFER_SIZE          //
        );                       //
    }

    if (!hMapFile || !pBuf)
    {
#ifdef FANY_DEBUG
        (void)0;
#endif
        canUseSharedMemory = false;
        pBuf = nullptr;
        sharedData = nullptr;
        if (hMapFile)
        {
            CloseHandle(hMapFile);
            hMapFile = nullptr;
        }
    }
    else
    {
        sharedData = static_cast<FanyImeSharedMemoryData *>(pBuf);
        // Only initialize the shared memory when first created.
        if (!alreadyExists)
        {
            *sharedData = {};
            sharedData->point[0] = 100;
            sharedData->point[1] = 100;
        }
    }

    //
    // Events, create here
    //
    for (size_t i = 0; i < FANY_IME_EVENT_ARRAY.size(); ++i)
    {
        hEvents[i] = CreateEventW(          //
            nullptr,                        //
            FALSE,                          //
            FALSE,                          // Auto reset
            FANY_IME_EVENT_ARRAY[i].c_str() //
        );                                  //
        if (!hEvents[i])
        {
// Error handling
#ifdef FANY_DEBUG
            (void)0;
#endif
        }
    }

    return 0;
}

HANDLE CreateMainNamedPipeInstance(FanyImeIpc::PipeNames names, bool claim_name)
{
    // The TSF side writes Main with PIPE_NOWAIT, so a burst that outruns this
    // quota is refused and tears the session down. Hosts such as WeChat fire a
    // dozen layout changes per key; 4 KiB held only 13 frames.
    constexpr DWORD kMainPipeInboundFrames = 128;
    const std::wstring pipe_name = FanyImeIpc::BuildPipeName(FANY_IME_NAMED_PIPE, names);
    return CreateNamedPipeInstance(pipe_name.c_str(), BUFFER_SIZE,
                                   static_cast<DWORD>(sizeof(FanyImeNamedpipeData) * kMainPipeInboundFrames),
                                   PIPE_UNLIMITED_INSTANCES, claim_name);
}

HANDLE CreateAuxNamedPipeInstance(FanyImeIpc::PipeNames names, bool claim_name)
{
    const std::wstring pipe_name = FanyImeIpc::BuildPipeName(FANY_IME_AUX_NAMED_PIPE, names);
    return CreateNamedPipeInstance(pipe_name.c_str(), static_cast<DWORD>(FANY_IME_AUX_REPLY_MAX_BYTES), 128, 1,
                                   claim_name);
}

HANDLE CreateTsfDiagnosticNamedPipeInstance(FanyImeIpc::PipeNames names, bool claim_name)
{
    const std::wstring pipe_name = FanyImeIpc::BuildPipeName(FANY_IME_TSF_DIAGNOSTIC_NAMED_PIPE, names);
    return CreateNamedPipeInstance(pipe_name.c_str(), 128, static_cast<DWORD>(FANY_IME_TSF_DIAGNOSTIC_MAX_FRAME_BYTES),
                                   1, claim_name);
}

HANDLE CreateStatsNamedPipeInstance()
{
    // The name carries the session id, so fast user switching and RDP sessions
    // get separate listeners instead of racing for one machine-global name.
    const std::wstring pipe_name = MsimeStats::BuildStatsPipeName(MsimeStats::CurrentStatsSessionId());
    return CreateNamedPipeInstance(pipe_name.c_str(), 128, static_cast<DWORD>(FANY_IME_STATS_MAX_FRAME_BYTES), 1);
}

HANDLE CreateVoiceControlNamedPipeInstance()
{
    const std::wstring pipe_name = FanyImeIpc::BuildSessionPipeName(FANY_IME_VOICE_CONTROL_NAMED_PIPE);
    return CreateNamedPipeInstance(pipe_name.c_str(), 512, 512, 1);
}

HANDLE CreateToTsfNamedPipeInstance(FanyImeIpc::PipeNames names, bool claim_name)
{
    const std::wstring pipe_name = FanyImeIpc::BuildPipeName(FANY_IME_TO_TSF_NAMED_PIPE, names);
    return CreateNamedPipeInstance(
        pipe_name.c_str(), static_cast<DWORD>(sizeof(FanyImeNamedpipeDataToTsf) * FANY_IME_TO_TSF_PIPE_FRAME_CAPACITY),
        static_cast<DWORD>(sizeof(FanyImePipeHello)), PIPE_UNLIMITED_INSTANCES, claim_name);
}

HANDLE CreateToTsfWorkerThreadNamedPipeInstance(FanyImeIpc::PipeNames names, bool claim_name)
{
    const std::wstring pipe_name = FanyImeIpc::BuildPipeName(FANY_IME_TO_TSF_WORKER_THREAD_NAMED_PIPE, names);
    return CreateNamedPipeInstance(
        pipe_name.c_str(),
        static_cast<DWORD>(sizeof(FanyImeNamedpipeDataToTsfWorkerThread) * FANY_IME_TO_TSF_WORKER_PIPE_FRAME_CAPACITY),
        static_cast<DWORD>(sizeof(FanyImePipeHello)), PIPE_UNLIMITED_INSTANCES, claim_name);
}

int InitNamedPipe()
{
    //
    // Named Pipe
    //

    // Nmaedpipe for IME communication
    hPipe = CreateMainNamedPipeInstance();

    // Nmaedpipe for reconnecting main pipe
    hAuxPipe = CreateAuxNamedPipeInstance();

    // Short-lived, batch-only TSF diagnostic transport. It is independent of
    // Aux so logging can never delay lifecycle or settings notifications.
    hTsfDiagnosticPipe = CreateTsfDiagnosticNamedPipeInstance();
    hVoiceControlPipe = CreateVoiceControlNamedPipeInstance();

    // Namedpipe for passing data from this process to TSF process
    hToTsfPipe = CreateToTsfNamedPipeInstance();

    // Namedpipe for sending msg to TSF side
    hToTsfWorkerThreadPipe = CreateToTsfWorkerThreadNamedPipeInstance();

    if (hPipe == INVALID_HANDLE_VALUE)
    {
#ifdef FANY_DEBUG
        (void)0;
#endif
        FANY_IPC_LOGF(L"[msime]: [ipc] CreateNamedPipe failed for main pipe: gle={}", GetLastError());
    }
    else
    {
#ifdef FANY_DEBUG
        (void)0;
#endif
        FANY_IPC_LOG_RAW(L"[msime]: [ipc] Main named pipe created");
    }

    if (hAuxPipe == INVALID_HANDLE_VALUE)
    {
#ifdef FANY_DEBUG
        (void)0;
#endif
        FANY_IPC_LOGF(L"[msime]: [ipc] CreateNamedPipe failed for aux pipe: gle={}", GetLastError());
    }
    else
    {
#ifdef FANY_DEBUG
        (void)0;
#endif
        FANY_IPC_LOG_RAW(L"[msime]: [ipc] Aux named pipe created");
    }

    if (hToTsfPipe == INVALID_HANDLE_VALUE)
    {
#ifdef FANY_DEBUG
        (void)0;
#endif
        FANY_IPC_LOGF(L"[msime]: [ipc] CreateNamedPipe failed for to-tsf pipe: gle={}", GetLastError());
    }
    else
    {
#ifdef FANY_DEBUG
        (void)0;
#endif
        FANY_IPC_LOG_RAW(L"[msime]: [ipc] To-tsf named pipe created");
    }

    if (hToTsfWorkerThreadPipe == INVALID_HANDLE_VALUE)
    {
#ifdef FANY_DEBUG
        (void)0;
#endif
        FANY_IPC_LOGF(L"[msime]: [ipc] CreateNamedPipe failed for to-tsf-worker pipe: gle={}", GetLastError());
    }
    else
    {
#ifdef FANY_DEBUG
        (void)0;
#endif
        FANY_IPC_LOG_RAW(L"[msime]: [ipc] To-tsf-worker named pipe created");
    }

    return 0;
}

int CloseIpc()
{
    //
    // Shared memory
    //
    if (pBuf)
    {
        UnmapViewOfFile(pBuf);
        pBuf = nullptr;
    }
    sharedData = nullptr;
    canUseSharedMemory = false;

    if (hMapFile)
    {
        CloseHandle(hMapFile);
        hMapFile = nullptr;
    }

    //
    // Events
    //
    const auto closeEvents = [](std::vector<HANDLE> &events) {
        for (HANDLE &eventHandle : events)
        {
            if (eventHandle && eventHandle != INVALID_HANDLE_VALUE)
            {
                CloseHandle(eventHandle);
            }
            eventHandle = nullptr;
        }
    };
    closeEvents(hEvents);

    return 0;
}

/**
 * @brief Close named pipe
 *
 * @return int
 */
int CloseNamedPipe()
{
    if (hPipe != INVALID_HANDLE_VALUE)
    {
        CloseHandle(hPipe);
        hPipe = INVALID_HANDLE_VALUE;
    }
    if (hVoiceControlPipe != INVALID_HANDLE_VALUE)
    {
        CloseHandle(hVoiceControlPipe);
        hVoiceControlPipe = INVALID_HANDLE_VALUE;
    }
    return 0;
}

int OpenToTsfNamedPipe()
{
    hToTsfPipe = CreateToTsfNamedPipeInstance();
    return 0;
}

int CloseToTsfNamedPipe()
{
    if (hToTsfPipe != INVALID_HANDLE_VALUE)
    {
        CloseHandle(hToTsfPipe);
        hToTsfPipe = INVALID_HANDLE_VALUE;
    }
    return 0;
}

int CloseAuxNamedPipe()
{
    if (hAuxPipe != INVALID_HANDLE_VALUE)
    {
        CloseHandle(hAuxPipe);
        hAuxPipe = INVALID_HANDLE_VALUE;
    }
    return 0;
}

int OpenToTsfWorkerThreadNamedPipe()
{
    hToTsfWorkerThreadPipe = CreateToTsfWorkerThreadNamedPipeInstance();
    return 0;
}

int CloseToTsfWorkerThreadNamedPipe()
{
    if (hToTsfWorkerThreadPipe != INVALID_HANDLE_VALUE)
    {
        CloseHandle(hToTsfWorkerThreadPipe);
        hToTsfWorkerThreadPipe = INVALID_HANDLE_VALUE;
    }
    return 0;
}

uint64_t BeginPipeClientHandler(HANDLE pipe)
{
    if (!pipe || pipe == INVALID_HANDLE_VALUE)
    {
        return 0;
    }

    HANDLE controlPipe = INVALID_HANDLE_VALUE;
    if (!DuplicateHandle(GetCurrentProcess(), pipe, GetCurrentProcess(), &controlPipe, 0, FALSE, DUPLICATE_SAME_ACCESS))
    {
        return 0;
    }

    auto control = std::make_shared<PipeControlHandle>(controlPipe);
    std::lock_guard lock(g_pipe_handlers_mutex);
    if (g_pipe_handlers_shutting_down)
    {
        return 0;
    }

    const uint64_t handlerId = NextPipeHandlerIdLocked();
    g_pipe_handlers.emplace(handlerId, std::move(control));
    ++g_active_pipe_handler_count;
    return handlerId;
}

void EndPipeClientHandler(uint64_t handler_id)
{
    if (handler_id == 0)
    {
        return;
    }

    std::shared_ptr<PipeControlHandle> control;
    {
        std::lock_guard lock(g_pipe_handlers_mutex);
        auto it = g_pipe_handlers.find(handler_id);
        if (it == g_pipe_handlers.end())
        {
            return;
        }
        control = std::move(it->second);
        g_pipe_handlers.erase(it);
        if (g_active_pipe_handler_count != 0)
        {
            --g_active_pipe_handler_count;
        }
    }
    g_pipe_handlers_cv.notify_all();
}

uint64_t RegisterMainPipeClient(uint64_t client_id, HANDLE pipe)
{
    if (client_id == 0 || !pipe || pipe == INVALID_HANDLE_VALUE)
    {
        return 0;
    }

    HANDLE control_pipe = INVALID_HANDLE_VALUE;
    if (!DuplicateHandle(GetCurrentProcess(), pipe, GetCurrentProcess(), &control_pipe, 0, FALSE,
                         DUPLICATE_SAME_ACCESS))
    {
        return 0;
    }

    HANDLE replaced_control_pipe = INVALID_HANDLE_VALUE;
    uint64_t registration_id = 0;
    uint64_t invalidation_epoch = 0;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        auto &session = g_pipe_clients[client_id];
        replaced_control_pipe = session.main_control_pipe;
        if (g_active_client_state.is_current(client_id))
        {
            // A new main connection is a new logical session even when the
            // PID/TID-derived client id is unchanged. Advancing the epoch here
            // invalidates queued work and late replies from the old reader.
            session.inactive_focus_token = session.focus_token;
            invalidation_epoch = g_active_client_state.deactivate(client_id);
        }
        session.focus_token = 0;
        session.focus_field_token = 0;
        session.main_pipe = pipe;
        session.main_control_pipe = control_pipe;
        control_pipe = INVALID_HANDLE_VALUE;
        session.main_registration_id = NextPipeRegistrationIdLocked();
        registration_id = session.main_registration_id;
    }

    if (control_pipe && control_pipe != INVALID_HANDLE_VALUE)
    {
        CloseHandle(control_pipe);
    }
    if (replaced_control_pipe && replaced_control_pipe != INVALID_HANDLE_VALUE)
    {
        DisconnectNamedPipe(replaced_control_pipe);
        CloseHandle(replaced_control_pipe);
    }
    FanyNamedPipe::EnqueuePipeSessionInvalidatedTask(client_id, invalidation_epoch);
    g_pipe_clients_cv.notify_all();
    return registration_id;
}

namespace
{
bool SharedMemoryAvailable()
{
    return canUseSharedMemory && sharedData != nullptr && pBuf != nullptr && hMapFile != nullptr;
}
} // namespace

bool NegotiateMainPipeClient(const FanyImeNamedpipeData &hello, uint64_t registration_id)
{
    const auto protocol = FanyImeProtocol::Negotiate(
        hello, FanyImeProtocol::Capabilities | FanyImeProtocol::CharacterSetShortcut |
                   FanyImeProtocol::CompositionRestore | FanyImeProtocol::CaretStateIndicator |
                   FanyImeProtocol::LanguageSwitchRequest | FanyImeProtocol::InputStateShortcuts |
                   FanyImeProtocol::JapaneseCandidateKeys | FanyImeProtocol::JapaneseScriptKeys |
                   FanyImeProtocol::JapaneseUnitEditing | FanyImeProtocol::JapaneseKanaLayout |
                   FanyImeProtocol::JapaneseStandaloneMarks | FanyImeProtocol::JapaneseModeShortcut |
                   FanyImeProtocol::ReverseTemporaryInput | FanyImeProtocol::TemporaryJapaneseLongVowel |
                   FanyImeProtocol::ServerCompositionCancel | FanyImeProtocol::FocusFieldAttestation |
                   FanyImeProtocol::VoiceInsertReceipt | FanyImeProtocol::LongCommitText |
                   FanyImeProtocol::VerbatimCandidate | FanyImeProtocol::JapaneseBracketCandidates |
                   FanyImeProtocol::LanguageSwitchTarget | FanyImeProtocol::HostSettingsSnapshot |
                   FanyImeProtocol::ServerLanguageSwitchHotkey | FanyImeProtocol::JapaneseScriptComposition);
    std::lock_guard lock(g_pipe_clients_mutex);
    auto it = g_pipe_clients.find(hello.client_id);
    if (it == g_pipe_clients.end() || registration_id == 0 || it->second.main_registration_id != registration_id)
        return false;
    auto &session = it->second;
    session.protocol = protocol;
    if (protocol.legacy)
        return protocol.accepted;
    if (!session.to_tsf_pipe || !session.to_tsf_ready)
        return false;
    const auto reply = FanyImeProtocol::Reply(hello, protocol);
    DWORD written = 0;
    DWORD error = ERROR_SUCCESS;
    // Tie the ACK to this main registration while the registry lock excludes
    // endpoint replacement. No activation or candidate result can precede it.
    return session.to_tsf_pipe->Write(&reply, sizeof(reply), written, error) && written == sizeof(reply) &&
           protocol.accepted;
}

bool ClientNegotiatedCompositionRestore(uint64_t client_id)
{
    // A legacy (unversioned) client is reported with the server's own capability
    // set by FanyImeProtocol::Negotiate, so "legacy" has to exclude it here: an
    // old DLL treats an unknown reply type as a transport fault, not as a frame
    // to ignore. Only a versioned hello that advertised the bit may receive
    // CompositionRestored.
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::CompositionRestore) != 0;
}

bool ClientSpeaksVersionedProtocol(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy;
}

bool ClientNegotiatedHostSettings(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::HostSettingsSnapshot) != 0;
}

bool ClientNegotiatedCaretStateIndicator(uint64_t client_id)
{
    // Legacy clients are excluded for the same reason as above: their key
    // packets carry the struct-default point, not a resolved caret anchor.
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::CaretStateIndicator) != 0;
}

bool ClientNegotiatedLanguageSwitchRequest(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::LanguageSwitchRequest) != 0;
}

bool ClientNegotiatedLanguageSwitchTarget(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::LanguageSwitchTarget) != 0;
}

bool ClientNegotiatedInputStateShortcuts(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::InputStateShortcuts) != 0;
}

bool ClientNegotiatedTemporaryJapanese(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::TemporaryJapaneseLongVowel) != 0;
}

bool ClientNegotiatedJapaneseCandidateKeys(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::JapaneseCandidateKeys) != 0;
}

bool ClientNegotiatedJapaneseBracketCandidates(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::JapaneseBracketCandidates) != 0;
}

bool ClientNegotiatedJapaneseKanaLayout(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::JapaneseKanaLayout) != 0;
}

bool ClientNegotiatedJapaneseUnitEditing(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::JapaneseUnitEditing) != 0;
}

bool ClientNegotiatedJapaneseScriptKeys(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::JapaneseScriptKeys) != 0;
}

bool ClientNegotiatedJapaneseScriptComposition(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::JapaneseScriptComposition) != 0;
}

bool ClientNegotiatedJapaneseModeShortcut(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::JapaneseModeShortcut) != 0;
}

bool ClientNegotiatedReverseTemporaryInput(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::ReverseTemporaryInput) != 0;
}

bool ClientNegotiatedServerCompositionCancel(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::ServerCompositionCancel) != 0;
}

bool ClientNegotiatedLongCommitText(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::LongCommitText) != 0;
}

bool ClientNegotiatedVerbatimCandidate(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::VerbatimCandidate) != 0;
}

bool ClientNegotiatedVoiceInsertReceipt(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::VoiceInsertReceipt) != 0;
}

void RecordPipeClientFocusField(uint64_t client_id, uint64_t main_registration_id, uint64_t focus_token,
                                uint32_t serial, bool editable)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    if (focus_token == 0 || it == g_pipe_clients.end() || main_registration_id == 0 ||
        it->second.main_registration_id != main_registration_id || it->second.protocol.legacy ||
        (it->second.protocol.capabilities & FanyImeProtocol::FocusFieldAttestation) == 0)
    {
        return;
    }
    it->second.focus_field_token = focus_token;
    it->second.focus_field_serial = serial;
    it->second.focus_field_editable = editable;
}

uint64_t RegisterToTsfPipeClient(uint64_t client_id, HANDLE pipe)
{
    if (client_id == 0 || !pipe || pipe == INVALID_HANDLE_VALUE)
    {
        return 0;
    }
    if (!ConfigureReversePipeForBoundedWrites(pipe))
    {
        FANY_IPC_LOGF(L"[msime]: [ipc] failed to configure to-tsf PIPE_NOWAIT: client_id={}, gle={}", client_id,
                      GetLastError());
        return 0;
    }

    auto newEndpoint = std::make_shared<PipeEndpoint>(pipe);
    std::shared_ptr<PipeEndpoint> replacedEndpoint;
    std::shared_ptr<PipeEndpoint> failedEndpoint;
    uint64_t registration_id = 0;
    DWORD bytesWritten = 0;
    DWORD writeError = ERROR_SUCCESS;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        auto &session = g_pipe_clients[client_id];
        replacedEndpoint = std::move(session.to_tsf_pipe);
        const uint64_t replacedRegistrationId = session.to_tsf_registration_id;
        const bool replacedReady = session.to_tsf_ready;

        session.to_tsf_pipe = newEndpoint;
        session.to_tsf_registration_id = NextPipeRegistrationIdLocked();
        session.to_tsf_ready = false;

        // The ready ACK is written while the registry lock is held, so every
        // other reply sender is excluded and this is necessarily the first
        // frame on the newly published reverse endpoint.
        FanyImeNamedpipeDataToTsf readyPacket = {};
        readyPacket.msg_type = Global::DataFromServerMsgType::PipeReady;
        if (newEndpoint->Write(&readyPacket, sizeof(readyPacket), bytesWritten, writeError))
        {
            session.to_tsf_ready = true;
            session.outbound_state.mark_recovered(FanyImeIpc::OutboundRoute::Reply);
            registration_id = session.to_tsf_registration_id;
        }
        else
        {
            failedEndpoint = std::move(session.to_tsf_pipe);
            session.to_tsf_pipe = std::move(replacedEndpoint);
            session.to_tsf_registration_id = replacedRegistrationId;
            session.to_tsf_ready = replacedReady;
            if (session.main_pipe == INVALID_HANDLE_VALUE && !session.to_tsf_pipe && !session.to_tsf_worker_thread_pipe)
            {
                g_pipe_clients.erase(client_id);
            }
        }
    }

    if (failedEndpoint)
    {
        LogPipeWriteFailure(L"to-tsf-ready", Global::DataFromServerMsgType::PipeReady, writeError, bytesWritten,
                            sizeof(FanyImeNamedpipeDataToTsf));
        // Restore ownership to the handler so the zero-return path retains the
        // same close contract as every other registration failure.
        (void)failedEndpoint->ReleaseHandle();
        return 0;
    }
    if (replacedEndpoint)
    {
        replacedEndpoint->Shutdown();
    }
    g_pipe_clients_cv.notify_all();
    return registration_id;
}

uint64_t RegisterToTsfWorkerThreadPipeClient(uint64_t client_id, HANDLE pipe)
{
    if (client_id == 0 || !pipe || pipe == INVALID_HANDLE_VALUE)
    {
        return 0;
    }
    if (!ConfigureReversePipeForBoundedWrites(pipe))
    {
        FANY_IPC_LOGF(L"[msime]: [ipc] failed to configure to-tsf-worker PIPE_NOWAIT: client_id={}, gle={}", client_id,
                      GetLastError());
        return 0;
    }

    auto new_endpoint = std::make_shared<PipeEndpoint>(pipe);
    std::shared_ptr<PipeEndpoint> replaced_endpoint;
    std::shared_ptr<PipeEndpoint> failed_endpoint;
    uint64_t registration_id = 0;
    DWORD bytes_written = 0;
    DWORD write_error = ERROR_SUCCESS;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        auto &session = g_pipe_clients[client_id];
        replaced_endpoint = std::move(session.to_tsf_worker_thread_pipe);
        const uint64_t replaced_registration_id = session.to_tsf_worker_thread_registration_id;
        const bool replaced_ready = session.to_tsf_worker_thread_ready;

        session.to_tsf_worker_thread_pipe = new_endpoint;
        session.to_tsf_worker_thread_registration_id = NextPipeRegistrationIdLocked();
        session.to_tsf_worker_thread_ready = false;

        // The ready ACK is written under the registry lock, so it is the first
        // frame and no status/focus/candidate writer can race ahead of it.
        FanyImeNamedpipeDataToTsfWorkerThread ready_packet = {};
        ready_packet.msg_type = Global::DataFromServerMsgTypeToTsfWorkerThread::PipeReady;
        if (new_endpoint->Write(&ready_packet, sizeof(ready_packet), bytes_written, write_error))
        {
            session.to_tsf_worker_thread_ready = true;
            session.outbound_state.mark_recovered(FanyImeIpc::OutboundRoute::Worker);
            registration_id = session.to_tsf_worker_thread_registration_id;
        }
        else
        {
            failed_endpoint = std::move(session.to_tsf_worker_thread_pipe);
            session.to_tsf_worker_thread_pipe = std::move(replaced_endpoint);
            session.to_tsf_worker_thread_registration_id = replaced_registration_id;
            session.to_tsf_worker_thread_ready = replaced_ready;
            if (session.main_pipe == INVALID_HANDLE_VALUE && !session.to_tsf_pipe && !session.to_tsf_worker_thread_pipe)
            {
                g_pipe_clients.erase(client_id);
            }
        }
    }
    if (failed_endpoint)
    {
        LogPipeWriteFailure(L"to-tsf-worker-ready", Global::DataFromServerMsgTypeToTsfWorkerThread::PipeReady,
                            write_error, bytes_written, sizeof(FanyImeNamedpipeDataToTsfWorkerThread));
        // Preserve the registration_id == 0 close contract for the handler.
        (void)failed_endpoint->ReleaseHandle();
        return 0;
    }
    if (replaced_endpoint)
    {
        replaced_endpoint->Shutdown();
    }
    g_pipe_clients_cv.notify_all();
    return registration_id;
}

PipeClientUnregisterResult UnregisterPipeClientHandle(uint64_t client_id, UINT pipe_role, HANDLE pipe,
                                                      uint64_t registration_id)
{
    PipeClientUnregisterResult result;
    if (client_id == 0 || registration_id == 0)
    {
        return result;
    }

    std::vector<std::shared_ptr<PipeEndpoint>> endpoints_to_shutdown;
    HANDLE main_control_pipe_to_close = INVALID_HANDLE_VALUE;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        auto it = g_pipe_clients.find(client_id);
        if (it == g_pipe_clients.end())
        {
            return result;
        }

        if (pipe_role == FanyImePipeRole::Main && it->second.main_pipe == pipe &&
            it->second.main_registration_id == registration_id)
        {
            result.removed = true;
            main_control_pipe_to_close = it->second.main_control_pipe;
            it->second.main_pipe = INVALID_HANDLE_VALUE;
            it->second.main_control_pipe = INVALID_HANDLE_VALUE;
            it->second.main_registration_id = 0;
            if (g_active_client_state.is_current(client_id))
            {
                it->second.inactive_focus_token = it->second.focus_token;
                result.deactivation_epoch = g_active_client_state.deactivate(client_id);
            }
            it->second.focus_token = 0;
        }
        else if (pipe_role == FanyImePipeRole::ToTsf && it->second.to_tsf_pipe &&
                 it->second.to_tsf_pipe->handle() == pipe && it->second.to_tsf_registration_id == registration_id)
        {
            result.removed = true;
            endpoints_to_shutdown.push_back(std::move(it->second.to_tsf_pipe));
            it->second.to_tsf_registration_id = 0;
            it->second.to_tsf_ready = false;
            it->second.outbound_state.mark_failed(FanyImeIpc::OutboundRoute::Reply);
            if (g_active_client_state.is_current(client_id))
            {
                it->second.inactive_focus_token = it->second.focus_token;
                result.deactivation_epoch = g_active_client_state.deactivate(client_id);
                it->second.focus_token = 0;
            }
        }
        else if (pipe_role == FanyImePipeRole::ToTsfWorkerThread && it->second.to_tsf_worker_thread_pipe &&
                 it->second.to_tsf_worker_thread_pipe->handle() == pipe &&
                 it->second.to_tsf_worker_thread_registration_id == registration_id)
        {
            result.removed = true;
            endpoints_to_shutdown.push_back(std::move(it->second.to_tsf_worker_thread_pipe));
            it->second.to_tsf_worker_thread_registration_id = 0;
            it->second.to_tsf_worker_thread_ready = false;
            it->second.outbound_state.mark_failed(FanyImeIpc::OutboundRoute::Worker);
            if (g_active_client_state.is_current(client_id))
            {
                it->second.inactive_focus_token = it->second.focus_token;
                result.deactivation_epoch = g_active_client_state.deactivate(client_id);
                it->second.focus_token = 0;
            }
        }

        if (it->second.main_pipe == INVALID_HANDLE_VALUE && !it->second.to_tsf_pipe &&
            !it->second.to_tsf_worker_thread_pipe)
        {
            g_pipe_clients.erase(it);
        }
    }

    if (result.removed)
    {
        g_pipe_clients_cv.notify_all();
    }
    if (main_control_pipe_to_close && main_control_pipe_to_close != INVALID_HANDLE_VALUE)
    {
        CloseHandle(main_control_pipe_to_close);
    }
    ShutdownEndpoints(std::move(endpoints_to_shutdown));
    return result;
}

namespace
{
bool IsRegistrationCurrentLocked(uint64_t client_id, UINT pipe_role, uint64_t registration_id)
{
    auto it = g_pipe_clients.find(client_id);
    if (client_id == 0 || registration_id == 0 || it == g_pipe_clients.end())
    {
        return false;
    }
    if (pipe_role == FanyImePipeRole::Main)
    {
        return it->second.main_registration_id == registration_id;
    }
    if (pipe_role == FanyImePipeRole::ToTsf)
    {
        return it->second.to_tsf_registration_id == registration_id;
    }
    if (pipe_role == FanyImePipeRole::ToTsfWorkerThread)
    {
        return it->second.to_tsf_worker_thread_registration_id == registration_id;
    }
    return false;
}
} // namespace

bool IsPipeClientRegistrationCurrent(uint64_t client_id, UINT pipe_role, uint64_t registration_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    return IsRegistrationCurrentLocked(client_id, pipe_role, registration_id);
}

uint64_t WaitForPipeClientChange(uint64_t client_id, UINT pipe_role, uint64_t registration_id,
                                 uint64_t known_main_registration_id, std::chrono::milliseconds timeout,
                                 const std::atomic_bool &running)
{
    std::unique_lock lock(g_pipe_clients_mutex);
    const auto main_registration_id = [client_id] {
        const auto it = g_pipe_clients.find(client_id);
        return it == g_pipe_clients.end() ? uint64_t{0} : it->second.main_registration_id;
    };
    g_pipe_clients_cv.wait_for(lock, timeout, [&] {
        return !running || !IsRegistrationCurrentLocked(client_id, pipe_role, registration_id) ||
               main_registration_id() != known_main_registration_id;
    });
    return main_registration_id();
}

PipeClientActivation ActivatePipeClient(uint64_t client_id, uint64_t main_registration_id, bool wait_for_reverse_pipe,
                                        uint64_t focus_token, bool update_focus_token)
{
    std::unique_lock lock(g_pipe_clients_mutex);
    const auto routeReady = [&] {
        const auto it = g_pipe_clients.find(client_id);
        return client_id != 0 && main_registration_id != 0 && it != g_pipe_clients.end() &&
               it->second.main_pipe != INVALID_HANDLE_VALUE &&
               it->second.main_registration_id == main_registration_id && it->second.to_tsf_pipe &&
               it->second.to_tsf_registration_id != 0 && it->second.to_tsf_ready &&
               it->second.to_tsf_worker_thread_pipe && it->second.to_tsf_worker_thread_registration_id != 0 &&
               it->second.to_tsf_worker_thread_ready && !it->second.outbound_state.is_dirty();
    };

    if (wait_for_reverse_pipe && !routeReady())
    {
        g_pipe_clients_cv.wait_for(lock, std::chrono::milliseconds(100), routeReady);
    }
    if (!routeReady())
    {
        return {};
    }

    auto &session = g_pipe_clients.find(client_id)->second;
    if ((update_focus_token && focus_token == 0) || (!update_focus_token && session.focus_token == 0))
    {
        // Explicit activation must introduce a nonzero focus token, and an
        // implicit key fallback may only reuse a token from an already fenced
        // session. Never create an active epoch that cannot be acknowledged
        // on the worker pipe.
        return {};
    }
    const FanyImeIpc::ActiveClientTransition previous = g_active_client_state.snapshot();
    // Do not clear the displaced client's already-acknowledged focus token.
    // TextInputHost.exe temporarily becomes the active TSF client for Win+.,
    // but Windows does not reliably send the original application another
    // OnSetFocus/OnSetThreadFocus callback when the panel closes. Its first
    // real KeyEvent is therefore the only foreground signal available and
    // must be allowed to reuse that previously fenced token for implicit
    // activation. Explicit suspension/deactivation and pipe invalidation still
    // clear the owning session's token in their respective paths.
    const bool new_focus_session = update_focus_token && session.focus_token != focus_token;
    if (update_focus_token)
    {
        session.focus_token = focus_token;
    }
    const FanyImeIpc::ActiveClientTransition transition = new_focus_session && previous.client_id == client_id
                                                              ? g_active_client_state.renew(client_id)
                                                              : g_active_client_state.activate(client_id);
    if (transition.client_id != 0)
    {
        session.inactive_focus_token = 0;
    }
    return {transition.client_id, transition.epoch, transition.changed, session.focus_token};
}

uint64_t DeactivatePipeClient(uint64_t client_id, uint64_t main_registration_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    auto it = g_pipe_clients.find(client_id);
    if (client_id == 0 || main_registration_id == 0 || it == g_pipe_clients.end() ||
        it->second.main_registration_id != main_registration_id)
    {
        return 0;
    }
    const uint64_t epoch = g_active_client_state.deactivate(client_id);
    if (epoch != 0)
    {
        it->second.inactive_focus_token = it->second.focus_token;
        it->second.focus_token = 0;
    }
    return epoch;
}

uint64_t DeactivatePipeClientByFocusToken(uint64_t client_id, uint64_t focus_token)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    if (it == g_pipe_clients.end())
    {
        return 0;
    }

    const FanyImeIpc::ActiveClientTransition active = g_active_client_state.snapshot();
    const uint64_t inactive_epoch = g_active_client_state.terminal_deactivation_epoch(client_id);
    if (!FanyImeIpc::CanApplyTerminalDeactivationFallback(client_id, focus_token, active.client_id,
                                                          it->second.focus_token, inactive_epoch != 0,
                                                          it->second.inactive_focus_token))
    {
        return 0;
    }

    if (active.client_id == client_id)
    {
        const uint64_t epoch = g_active_client_state.deactivate(client_id);
        if (epoch != 0)
        {
            it->second.inactive_focus_token = it->second.focus_token;
            it->second.focus_token = 0;
        }
        return epoch;
    }
    return inactive_epoch;
}

uint64_t ResolvePipeClientTerminalDeactivationEpoch(uint64_t client_id, uint64_t transition_epoch)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    return g_active_client_state.terminal_deactivation_epoch(client_id, transition_epoch);
}

uint64_t DeactivatePipeRouteForForegroundClient(uint64_t client_id, uint64_t main_registration_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    if (client_id == 0 || main_registration_id == 0 || it == g_pipe_clients.end() ||
        it->second.main_registration_id != main_registration_id)
    {
        return 0;
    }
    // The displaced owner keeps its acknowledged focus token, exactly as when
    // another activation displaces it: its next real key may implicitly
    // reactivate the route without a transport reset.
    const uint64_t epoch = g_active_client_state.retire_for_terminal_deactivation(client_id);
    if (epoch != 0 && it->second.focus_token != 0)
    {
        it->second.inactive_focus_token = it->second.focus_token;
        it->second.focus_token = 0;
    }
    return epoch;
}

PipeClientActivation GetActivePipeClient()
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const FanyImeIpc::ActiveClientTransition snapshot = g_active_client_state.snapshot();
    PipeClientActivation active{snapshot.client_id, snapshot.epoch, false, 0};
    const auto session = g_pipe_clients.find(snapshot.client_id);
    if (session != g_pipe_clients.end())
    {
        active.focus_token = session->second.focus_token;
        // A state reported under an older focus session says nothing about
        // the current one; a fresh activation always reports again.
        if (active.focus_token != 0 && session->second.focus_field_token == active.focus_token)
        {
            active.focus_field_known = true;
            active.focus_field_editable = session->second.focus_field_editable;
            active.focus_field_serial = session->second.focus_field_serial;
        }
    }
    return active;
}

bool IsActivePipeClient(uint64_t client_id, uint64_t activation_epoch)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    return g_active_client_state.is_current(client_id, activation_epoch);
}

bool IsPipeActivationCurrent(uint64_t client_id, uint64_t activation_epoch)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    return g_active_client_state.matches(client_id, activation_epoch);
}

namespace
{
// client_id is pid << 32 | tid of the TSF thread. A match against the foreground
// window's thread, or the thread owning its keyboard focus, means the user is
// looking at this TIP.
//
// The focused control does not have to live in the foreground window's process.
// UWP-style apps are framed by ApplicationFrameHost, so GetForegroundWindow()
// returns the frame while the TSF client sits in the app process: Settings is the
// frame from ApplicationFrameHost with the focused control in SystemSettings.exe.
// Thread ids are unique per system, so the focus match compares the thread alone.
bool ClientOwnsForegroundInput(HWND foreground, uint64_t client_id)
{
    DWORD process_id = 0;
    const DWORD thread_id = GetWindowThreadProcessId(foreground, &process_id);
    if (thread_id == 0)
    {
        return false;
    }

    const DWORD client_process_id = static_cast<DWORD>(client_id >> 32);
    const DWORD client_thread_id = static_cast<DWORD>(client_id & 0xFFFFFFFFull);
    if (client_thread_id == thread_id && client_process_id == process_id)
    {
        return true;
    }

    GUITHREADINFO info{sizeof(info)};
    if (!GetGUIThreadInfo(thread_id, &info) || !info.hwndFocus)
    {
        return false;
    }
    return GetWindowThreadProcessId(info.hwndFocus, nullptr) == client_thread_id;
}
} // namespace

bool IsForegroundInputThreadConnectedPipeClient()
{
    const HWND foreground = GetForegroundWindow();
    if (!foreground)
    {
        return false;
    }

    // Snapshot under the lock, then ask Windows about each thread outside it:
    // GUITHREADINFO crosses into another process, and the pipe threads must not
    // queue behind that.
    std::vector<uint64_t> clients;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        clients.reserve(g_pipe_clients.size());
        for (const auto &entry : g_pipe_clients)
        {
            clients.push_back(entry.first);
        }
    }

    for (const uint64_t client_id : clients)
    {
        if (ClientOwnsForegroundInput(foreground, client_id))
        {
            return true;
        }
    }
    return false;
}

bool PipeClientOwnsForegroundInput(uint64_t client_id)
{
    const HWND foreground = GetForegroundWindow();
    if (!foreground || client_id == 0)
    {
        return false;
    }
    return ClientOwnsForegroundInput(foreground, client_id);
}

PipeClientActivation LanguageSwitchHotkeyTarget()
{
    const PipeClientActivation active = GetActivePipeClient();
    if (!PipeClientOwnsForegroundInput(active.client_id))
    {
        return {};
    }
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(active.client_id);
    if (it == g_pipe_clients.end() || it->second.protocol.legacy ||
        (it->second.protocol.capabilities & FanyImeProtocol::ServerLanguageSwitchHotkey) == 0)
    {
        return {};
    }
    return active;
}

void ShutdownPipeClients()
{
    std::vector<std::shared_ptr<PipeControlHandle>> handler_controls;
    {
        std::lock_guard lock(g_pipe_handlers_mutex);
        g_pipe_handlers_shutting_down = true;
        handler_controls.reserve(g_pipe_handlers.size());
        for (const auto &[handler_id, control] : g_pipe_handlers)
        {
            (void)handler_id;
            handler_controls.push_back(control);
        }
    }

    std::vector<std::shared_ptr<PipeEndpoint>> endpoints_to_shutdown;
    std::vector<HANDLE> main_control_pipes_to_disconnect;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        for (auto &[client_id, session] : g_pipe_clients)
        {
            (void)client_id;
            if (session.main_control_pipe && session.main_control_pipe != INVALID_HANDLE_VALUE)
            {
                main_control_pipes_to_disconnect.push_back(session.main_control_pipe);
                session.main_control_pipe = INVALID_HANDLE_VALUE;
            }
            if (session.to_tsf_pipe)
            {
                endpoints_to_shutdown.push_back(std::move(session.to_tsf_pipe));
            }
            if (session.to_tsf_worker_thread_pipe)
            {
                endpoints_to_shutdown.push_back(std::move(session.to_tsf_worker_thread_pipe));
            }
        }
        g_pipe_clients.clear();
        g_active_client_state.deactivate_current();
    }
    g_pipe_clients_cv.notify_all();

    ShutdownEndpoints(std::move(endpoints_to_shutdown));
    for (HANDLE main_control_pipe : main_control_pipes_to_disconnect)
    {
        DisconnectNamedPipe(main_control_pipe);
        CloseHandle(main_control_pipe);
    }

    for (const auto &control : handler_controls)
    {
        if (control)
        {
            control->Disconnect();
        }
    }

    std::unique_lock handlerLock(g_pipe_handlers_mutex);
    const bool handlersStopped = g_pipe_handlers_cv.wait_for(handlerLock, std::chrono::seconds(3),
                                                             [] { return g_active_pipe_handler_count == 0; });
    if (!handlersStopped)
    {
        FANY_IPC_LOGF(L"[msime]: [ipc] timed out waiting for {} pipe client handlers", g_active_pipe_handler_count);
    }
}

int WriteDataToSharedMemory(              //
    const std::wstring &candidate_string, //
    bool write_flag                       //
)
{
    if (!write_flag)
    {
        return 0;
    }

    if (!SharedMemoryAvailable())
    {
        return 0;
    }
    if (candidate_string.size() >= std::size(sharedData->candidate_string))
    {
        return -1;
    }
    wcscpy_s(sharedData->candidate_string, candidate_string.c_str());
    return 0;
}

void StoreCaretAnchor(const FanyImeNamedpipeData &packet)
{
    Global::caret_anchor.Store(packet.point[0], packet.point[1]);
}

std::wstring PacketPinyin(const FanyImeNamedpipeData &packet)
{
    const int length = std::clamp(packet.pinyin_length, 0, static_cast<int>(std::size(packet.pinyin_string)) - 1);
    return std::wstring(packet.pinyin_string, static_cast<size_t>(length));
}

namespace
{
// Writes packets to the client's ToTsf endpoint back to back in one critical
// section, so no other reply can land between them. The writes are NOWAIT: a
// full pipe fails at once instead of stalling every other client behind the
// registry mutex, and any failure tears the route down exactly as a single
// failed reply always did.
bool SendToTsfPackets(uint64_t client_id, uint64_t activation_epoch, UINT msg_type,
                      const std::vector<FanyImeNamedpipeDataToTsf> &packets)
{
    if (packets.empty())
    {
        return false;
    }

    std::shared_ptr<PipeEndpoint> endpoint;
    DWORD bytes_written = 0;
    DWORD write_error = ERROR_SUCCESS;
    bool write_succeeded = false;
    bool failed_endpoint_removed = false;
    uint64_t invalidation_epoch = 0;
    {
        // Keep routing validation and the bounded NOWAIT write atomic with
        // respect to active-client and endpoint replacement.
        std::lock_guard lock(g_pipe_clients_mutex);
        auto it = g_pipe_clients.find(client_id);
        if (g_active_client_state.matches(client_id, activation_epoch) && it != g_pipe_clients.end() &&
            it->second.to_tsf_pipe && it->second.to_tsf_registration_id != 0 && it->second.to_tsf_ready)
        {
            endpoint = it->second.to_tsf_pipe;
            write_succeeded = true;
            for (const auto &packet : packets)
            {
                bytes_written = 0;
                if (!endpoint->Write(&packet, sizeof(packet), bytes_written, write_error))
                {
                    write_succeeded = false;
                    break;
                }
            }
            if (!write_succeeded)
            {
                // Remove the failed route and invalidate the exact epoch in
                // the same critical section as validation/write. A delayed
                // failure can therefore never deactivate a newer same-client
                // activation.
                it->second.to_tsf_pipe.reset();
                it->second.to_tsf_registration_id = 0;
                it->second.to_tsf_ready = false;
                it->second.outbound_state.mark_failed(FanyImeIpc::OutboundRoute::Reply);
                invalidation_epoch = g_active_client_state.invalidate(client_id, activation_epoch);
                if (invalidation_epoch != 0)
                {
                    it->second.inactive_focus_token = it->second.focus_token;
                    it->second.focus_token = 0;
                }
                failed_endpoint_removed = true;
            }
        }
    }

    if (!endpoint)
    {
#ifdef FANY_DEBUG
        (void)0;
#endif
        LogPipeDisconnected(L"to-tsf", msg_type);
        return false;
    }
    if (!write_succeeded)
    {
#ifdef FANY_DEBUG
        (void)0;
#endif
        LogPipeWriteFailure(L"to-tsf", msg_type, write_error, bytes_written, sizeof(FanyImeNamedpipeDataToTsf));
        if (failed_endpoint_removed)
        {
            endpoint->Shutdown();
            g_pipe_clients_cv.notify_all();
            FanyNamedPipe::EnqueuePipeSessionInvalidatedTask(client_id, invalidation_epoch);
        }
        return false;
    }
    return true;
}
} // namespace

bool SendToTsfClientViaNamedpipe(uint64_t client_id, uint64_t activation_epoch, UINT msg_type, uint64_t request_id,
                                 const std::wstring &pipeData)
{
    std::vector<FanyImeNamedpipeDataToTsf> packets(1);
    FanyImeNamedpipeDataToTsf &packet = packets.front();
    packet.msg_type = msg_type;
    packet.request_id = request_id;
    if (!CopyPipeText(packet.candidate_string, pipeData))
    {
        FANY_IPC_LOGF(L"[msime]: [ipc] to-tsf payload too long: client_id={}, msg_type={}, chars={}", client_id,
                      msg_type, pipeData.size());
        return false;
    }
    LogPipeWriteTarget(L"to-tsf", client_id, msg_type, pipeData);
    return SendToTsfPackets(client_id, activation_epoch, msg_type, packets);
}

bool SendLongCommitTextToTsfClient(uint64_t client_id, uint64_t activation_epoch, UINT base_type, uint64_t request_id,
                                   const std::wstring &text)
{
    // A whole text has to fit the reply pipe with room left for replies the
    // client has not read yet; otherwise the NOWAIT burst could fail midway.
    static_assert(FanyImeLongCommitText::kMaxFrames * 2 <= FANY_IME_TO_TSF_PIPE_FRAME_CAPACITY,
                  "A long commit must fit in half of the ToTsf pipe buffer");
    static std::atomic<unsigned int> generation{1};
    unsigned int next = generation.fetch_add(1, std::memory_order_relaxed);
    if (next == 0 || next > 0xFFFFu)
    {
        generation.store(2, std::memory_order_relaxed);
        next = 1;
    }
    const std::vector<std::wstring> payloads =
        FanyImeLongCommitText::Encode(text, static_cast<wchar_t>(next), static_cast<std::uint32_t>(base_type));
    if (payloads.empty())
    {
        FANY_IPC_LOGF(L"[msime]: [ipc] long commit rejected: client_id={}, chars={}", client_id, text.size());
        return false;
    }
    std::vector<FanyImeNamedpipeDataToTsf> packets(payloads.size());
    for (size_t i = 0; i < payloads.size(); ++i)
    {
        packets[i].msg_type = FanyImeReplyType::CommitLongText;
        packets[i].request_id = request_id;
        if (!CopyPipeText(packets[i].candidate_string, payloads[i]))
        {
            return false;
        }
    }
    return SendToTsfPackets(client_id, activation_epoch, FanyImeReplyType::CommitLongText, packets);
}

namespace
{
bool SendWorkerPackets(uint64_t client_id, uint64_t activation_epoch, bool require_active,
                       const std::vector<FanyImeNamedpipeDataToTsfWorkerThread> &packets)
{
    if (packets.empty())
    {
        return true;
    }

    std::shared_ptr<PipeEndpoint> endpoint;
    DWORD bytes_written = 0;
    DWORD write_error = ERROR_SUCCESS;
    bool write_succeeded = false;
    bool failed_endpoint_removed = false;
    uint64_t invalidation_epoch = 0;
    UINT failed_msg_type = packets.front().msg_type;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        auto it = g_pipe_clients.find(client_id);
        const bool route_is_current = !require_active || g_active_client_state.matches(client_id, activation_epoch);
        if (client_id != 0 && route_is_current && it != g_pipe_clients.end() && it->second.to_tsf_worker_thread_pipe &&
            it->second.to_tsf_worker_thread_registration_id != 0 && it->second.to_tsf_worker_thread_ready)
        {
            endpoint = it->second.to_tsf_worker_thread_pipe;
            write_succeeded = true;
            for (const auto &packet : packets)
            {
                if (!endpoint->Write(&packet, sizeof(packet), bytes_written, write_error))
                {
                    write_succeeded = false;
                    failed_msg_type = packet.msg_type;
                    const FanyImeIpc::ActiveClientTransition active = g_active_client_state.snapshot();
                    it->second.to_tsf_worker_thread_pipe.reset();
                    it->second.to_tsf_worker_thread_registration_id = 0;
                    it->second.to_tsf_worker_thread_ready = false;
                    it->second.outbound_state.mark_failed(FanyImeIpc::OutboundRoute::Worker);
                    if (active.client_id == client_id)
                    {
                        invalidation_epoch = g_active_client_state.invalidate(client_id, active.epoch);
                        if (invalidation_epoch != 0)
                        {
                            it->second.inactive_focus_token = it->second.focus_token;
                            it->second.focus_token = 0;
                        }
                    }
                    failed_endpoint_removed = true;
                    break;
                }
            }
        }
    }

    if (!endpoint)
    {
        LogPipeDisconnected(L"to-tsf-worker", failed_msg_type);
        return false;
    }
    if (!write_succeeded)
    {
        LogPipeWriteFailure(L"to-tsf-worker", failed_msg_type, write_error, bytes_written,
                            sizeof(FanyImeNamedpipeDataToTsfWorkerThread));
        if (failed_endpoint_removed)
        {
            endpoint->Shutdown();
            g_pipe_clients_cv.notify_all();
            FanyNamedPipe::EnqueuePipeSessionInvalidatedTask(client_id, invalidation_epoch);
        }
        return false;
    }
    return true;
}

bool SendWorkerPacket(uint64_t client_id, uint64_t activation_epoch, bool require_active, UINT msg_type,
                      const std::wstring &pipe_data)
{
    if (msg_type == FanyImeWorkerReplyType::TemporaryJapanesePolicyChanged &&
        !ClientNegotiatedTemporaryJapanese(client_id))
        return true;
    FanyImeNamedpipeDataToTsfWorkerThread packet = {};
    packet.msg_type = msg_type;
    std::wstring policyPayload;
    if (msg_type == FanyImeWorkerReplyType::TemporaryJapanesePolicyChanged && !pipe_data.empty())
    {
        auto policy = FanyImeTemporaryJapanese::FromPayload(pipe_data.front());
        if (!ClientNegotiatedJapaneseKanaLayout(client_id))
            policy &= FanyImeTemporaryJapanese::Allowed | FanyImeTemporaryJapanese::EnglishCandidates;
        if (!ClientNegotiatedJapaneseUnitEditing(client_id))
            policy &= ~FanyImeTemporaryJapanese::EditByKana;
        policyPayload.assign(1, FanyImeTemporaryJapanese::ToPayload(policy));
    }
    if (!CopyPipeText(packet.data, policyPayload.empty() ? pipe_data : policyPayload))
    {
        FANY_IPC_LOGF(L"[msime]: [ipc] to-tsf-worker payload too long: client_id={}, msg_type={}, chars={}", client_id,
                      msg_type, pipe_data.size());
        return false;
    }
    LogPipeWriteTarget(L"to-tsf-worker", client_id, msg_type, pipe_data);

    std::shared_ptr<PipeEndpoint> endpoint;
    DWORD bytes_written = 0;
    DWORD write_error = ERROR_SUCCESS;
    bool write_succeeded = false;
    bool failed_endpoint_removed = false;
    uint64_t invalidation_epoch = 0;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        auto it = g_pipe_clients.find(client_id);
        const bool route_is_current = !require_active || g_active_client_state.matches(client_id, activation_epoch);
        if (client_id != 0 && route_is_current && it != g_pipe_clients.end() && it->second.to_tsf_worker_thread_pipe &&
            it->second.to_tsf_worker_thread_registration_id != 0 && it->second.to_tsf_worker_thread_ready)
        {
            endpoint = it->second.to_tsf_worker_thread_pipe;
            write_succeeded = endpoint->Write(&packet, sizeof(packet), bytes_written, write_error);
            if (!write_succeeded)
            {
                const FanyImeIpc::ActiveClientTransition active = g_active_client_state.snapshot();
                it->second.to_tsf_worker_thread_pipe.reset();
                it->second.to_tsf_worker_thread_registration_id = 0;
                it->second.to_tsf_worker_thread_ready = false;
                it->second.outbound_state.mark_failed(FanyImeIpc::OutboundRoute::Worker);
                if (active.client_id == client_id)
                {
                    invalidation_epoch = g_active_client_state.invalidate(client_id, active.epoch);
                    if (invalidation_epoch != 0)
                    {
                        it->second.inactive_focus_token = it->second.focus_token;
                        it->second.focus_token = 0;
                    }
                }
                failed_endpoint_removed = true;
            }
        }
    }

    if (!endpoint)
    {
#ifdef FANY_DEBUG
        (void)0;
#endif
        LogPipeDisconnected(L"to-tsf-worker", msg_type);
        return false;
    }
    if (!write_succeeded)
    {
#ifdef FANY_DEBUG
        (void)0;
#endif
        LogPipeWriteFailure(L"to-tsf-worker", msg_type, write_error, bytes_written, sizeof(packet));
        if (failed_endpoint_removed)
        {
            endpoint->Shutdown();
            g_pipe_clients_cv.notify_all();
            FanyNamedPipe::EnqueuePipeSessionInvalidatedTask(client_id, invalidation_epoch);
        }
        return false;
    }
    return true;
}
} // namespace

bool SendToTsfWorkerThreadClientViaNamedpipe(uint64_t client_id, UINT msg_type, const std::wstring &pipeData)
{
    return SendWorkerPacket(client_id, 0, false, msg_type, pipeData);
}

bool SendToTsfWorkerThreadClientViaNamedpipe(uint64_t client_id, uint64_t activation_epoch, UINT msg_type,
                                             const std::wstring &pipeData)
{
    return SendWorkerPacket(client_id, activation_epoch, true, msg_type, pipeData);
}

bool SendVoiceCompositionToTsfWorker(uint64_t client_id, uint64_t activation_epoch, UINT msg_type,
                                     const std::wstring &text)
{
    static std::atomic<unsigned int> generation{1};
    unsigned int next = generation.fetch_add(1, std::memory_order_relaxed);
    if (next == 0 || next > 0xFFFFu)
    {
        generation.store(1, std::memory_order_relaxed);
        next = 1;
    }
    const std::vector<std::wstring> payloads =
        FanyImeVoiceCompositionPipe::EncodeSnapshot(text, static_cast<wchar_t>(next));
    if (payloads.empty())
    {
        return false;
    }
    std::vector<FanyImeNamedpipeDataToTsfWorkerThread> packets;
    packets.reserve(payloads.size());
    for (const std::wstring &payload : payloads)
    {
        FanyImeNamedpipeDataToTsfWorkerThread packet = {};
        packet.msg_type = msg_type;
        if (!CopyPipeText(packet.data, payload))
        {
            return false;
        }
        packets.push_back(packet);
    }
    return SendWorkerPackets(client_id, activation_epoch, true, packets);
}

void SendToTsfViaNamedpipe(UINT msg_type, const std::wstring &pipeData)
{
    const PipeClientActivation active = GetActivePipeClient();
    if (active.client_id == 0)
    {
        LogPipeDisconnected(L"to-tsf", msg_type);
        return;
    }
    SendToTsfClientViaNamedpipe(active.client_id, active.epoch, msg_type, 0, pipeData);
}

void SendToTsfWorkerThreadViaNamedpipe(UINT msg_type, const std::wstring &pipeData)
{
    const PipeClientActivation active = GetActivePipeClient();
    if (active.client_id == 0)
    {
        LogPipeDisconnected(L"to-tsf-worker", msg_type);
        return;
    }
    SendWorkerPacket(active.client_id, active.epoch, true, msg_type, pipeData);
}

void BroadcastConfiguredInputModeState(uint64_t excluded_input_mode_client_id)
{
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::InputModeChanged,
                                           GetActiveInputMode() == "japanese" ? L"1" : L"0",
                                           excluded_input_mode_client_id);
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::ZhuyinSchemeChanged,
                                           GetConfiguredActiveInputScheme() == SchemeType::Zhuyin ? L"1" : L"0");
    BroadcastToTsfWorkerThreadViaNamedpipe(
        Global::DataFromServerMsgTypeToTsfWorkerThread::ZhuyinCandidateListOpenChanged, L"0");
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeChanged,
                                           FormatMidSentenceHelpcodeWorkerPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(
        Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeSemicolonChanged,
        FormatMidSentenceHelpcodeSemicolonWorkerPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::DirectHelpcodeChanged,
                                           FormatDirectHelpcodeWorkerPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(
        Global::DataFromServerMsgTypeToTsfWorkerThread::DirectHelpcodeEndTriggerChanged,
        FormatDirectHelpcodeEndTriggerWorkerPayload());
    // 生效的翻页触发组随方案变（日语模式、换到五笔时为 0），切换输入模式时一并重发。
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::PagingHelpcodeKeysChanged,
                                           FormatPagingHelpcodeWorkerPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(
        Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeUppercaseChanged,
        FormatMidSentenceHelpcodeUppercaseWorkerPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::EndHelpcodeTriggersChanged,
                                           FormatEndHelpcodeTriggersWorkerPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(FanyImeWorkerReplyType::TemporaryJapanesePolicyChanged,
                                           FanyNamedPipe::TemporaryJapanesePolicyPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::VModeChanged,
                                           FormatVModeWorkerPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::DateTimeModeChanged,
                                           FormatDateTimeModeWorkerPayload());
    // 生效的二三候选键随方案变（全拼的单引号、日语和注音为 0）。
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::CandidateSelectKeysChanged,
                                           FormatCandidateSelectKeysWorkerPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::PagingCommaPeriodChanged,
                                           FormatPagingCommaPeriodWorkerPayload());
}

namespace
{
std::vector<uint64_t> ReadyWorkerClients(uint64_t excluded_client_id)
{
    std::vector<uint64_t> client_ids;
    std::lock_guard lock(g_pipe_clients_mutex);
    client_ids.reserve(g_pipe_clients.size());
    for (const auto &[client_id, session] : g_pipe_clients)
    {
        if (client_id != 0 && client_id != excluded_client_id && session.to_tsf_worker_thread_pipe &&
            session.to_tsf_worker_thread_registration_id != 0 && session.to_tsf_worker_thread_ready)
        {
            client_ids.push_back(client_id);
        }
    }
    return client_ids;
}
} // namespace

void BroadcastToTsfWorkerThreadViaNamedpipe(UINT msg_type, const std::wstring &pipeData, uint64_t excluded_client_id)
{
    for (const uint64_t client_id : ReadyWorkerClients(excluded_client_id))
    {
        SendToTsfWorkerThreadClientViaNamedpipe(client_id, msg_type, pipeData);
    }
}

namespace
{
bool SendHostSettingsPublication(uint64_t client_id, uint64_t activation_epoch,
                                 const HostSettingsPublication &publication)
{
    std::vector<FanyImeNamedpipeDataToTsfWorkerThread> packets;
    for (const std::wstring &frame : FanyImeHostSettings::Encode(publication.settings, publication.revision))
    {
        FanyImeNamedpipeDataToTsfWorkerThread packet = {};
        packet.msg_type = FanyImeWorkerReplyType::HostSettingsSnapshot;
        if (!CopyPipeText(packet.data, frame))
        {
            return false;
        }
        packets.push_back(packet);
    }
    return SendWorkerPackets(client_id, activation_epoch, activation_epoch != 0, packets);
}
} // namespace

bool SendHostSettings(uint64_t client_id, uint64_t activation_epoch)
{
    if (!ClientNegotiatedHostSettings(client_id))
    {
        return false;
    }
    const std::optional<HostSettingsPublication> publication = CurrentHostSettings();
    return publication && SendHostSettingsPublication(client_id, activation_epoch, *publication);
}

void BroadcastHostSettingsIfChanged()
{
    const std::optional<HostSettingsPublication> publication = TakeHostSettingsToBroadcast();
    if (!publication)
    {
        return;
    }
    for (const uint64_t client_id : ReadyWorkerClients(0))
    {
        if (ClientNegotiatedHostSettings(client_id))
        {
            SendHostSettingsPublication(client_id, 0, *publication);
        }
    }
}

bool SendLanguageSwitchState(uint64_t client_id, uint64_t activation_epoch)
{
    // During an upgrade a host can keep an older DLL loaded. It ignores frames
    // above its MaxKnown, and a client that has not negotiated yet gets the
    // settings again on activation.
    const auto send = [&](std::uint32_t msg_type, const std::wstring &payload) {
        return activation_epoch != 0
                   ? SendToTsfWorkerThreadClientViaNamedpipe(client_id, activation_epoch, msg_type, payload)
                   : SendToTsfWorkerThreadClientViaNamedpipe(client_id, msg_type, payload);
    };
    bool sent = false;
    if (ClientNegotiatedLanguageSwitchRequest(client_id))
    {
        // The three-language cycle feature is gone; legacy clients stay on
        // their binary default-language/English toggle.
        sent |= send(Global::DataFromServerMsgTypeToTsfWorkerThread::LegacyLanguageCycleChanged, L"0");
    }
    if (ClientNegotiatedLanguageSwitchTarget(client_id))
    {
        sent |=
            send(Global::DataFromServerMsgTypeToTsfWorkerThread::LanguageSwitchTargetChanged,
                 std::wstring(1, FanyImeMultilingualInput::EncodeTargetPayload(GetConfiguredLanguageSwitchTarget())));
    }
    return sent;
}

void BroadcastLanguageSwitchState()
{
    std::vector<uint64_t> client_ids;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        client_ids.reserve(g_pipe_clients.size());
        for (const auto &[client_id, session] : g_pipe_clients)
        {
            if (client_id != 0 && session.to_tsf_worker_thread_pipe &&
                session.to_tsf_worker_thread_registration_id != 0 && session.to_tsf_worker_thread_ready)
            {
                client_ids.push_back(client_id);
            }
        }
    }
    for (const uint64_t client_id : client_ids)
    {
        SendLanguageSwitchState(client_id);
    }
}
