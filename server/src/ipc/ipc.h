#pragma once

#include "ipc_protocol_limits.h"
#include "voice_composition_pipe.h"
#include "global/caret_anchor.h"

#include <Windows.h>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <filesystem>
#include <string>
#include <vector>

#include "engine/contracts/windows_ipc.h"

namespace FanyImeIpc
{
// A pipe client only connects and exchanges frames. FILE_CREATE_PIPE_INSTANCE shares its bit with FILE_APPEND_DATA,
// so plain FILE_GENERIC_WRITE would also let the holder add an instance to a pipe name this server already owns and
// answer connections in the server's place.
inline constexpr DWORD kPipeClientAccessMask =
    (FILE_GENERIC_READ | FILE_GENERIC_WRITE) & ~static_cast<DWORD>(FILE_CREATE_PIPE_INSTANCE);
static_assert(kPipeClientAccessMask == 0x0012019Bu,
              "The connect-only pipe mask must stay equal to the hexadecimal form spelled in the SDDL below");

// The pipe namespace is machine-global and shared across sessions, so a DACL that grants Everyone lets any local
// account both connect to the server and add instances to its pipe names. The DACL is therefore limited to
// LocalSystem, the account this server runs as, and app containers, the last of which get connect-only rights so UWP
// text input still reaches the server. The low mandatory label keeps low integrity and app container hosts able to
// write to the pipe. The owner is spelled out because app container hosts identify the server by it: a full
// administrator token (UAC off, built-in Administrator) would otherwise make BUILTIN\Administrators the owner.
// Returns an empty string when the owner SID is unknown; the caller must fail pipe creation instead
// of falling back to a permissive descriptor.
inline std::wstring BuildPipeSecurityDescriptorSddl(const std::wstring &owner_sid)
{
    if (owner_sid.empty())
    {
        return std::wstring();
    }

    return L"O:" + owner_sid + L"S:(ML;;NW;;;LW)D:(A;;FA;;;SY)(A;;FA;;;" + owner_sid + L")(A;;0x12019b;;;AC)";
}

inline DWORD CurrentPipeSessionId()
{
    DWORD session_id = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session_id);
    return session_id;
}

inline std::wstring BuildSessionPipeName(const wchar_t *base_name)
{
    return FanyImeBuildSessionPipeName(base_name, static_cast<uint32_t>(CurrentPipeSessionId()));
}

enum class PipeNames
{
    Session,
    Legacy,
};

inline std::wstring BuildPipeName(const wchar_t *base_name, PipeNames names)
{
    return names == PipeNames::Legacy ? std::wstring(base_name) : BuildSessionPipeName(base_name);
}

// Verifies the process at the other end of a named pipe belongs to the same
// user, is not an AppContainer, runs at Medium+ integrity, and optionally
// matches a sibling executable next to the current process binary.
inline bool VerifyPipePeerProcess(HANDLE pipe, bool peer_is_server, const wchar_t *required_sibling_exe = nullptr)
{
    ULONG peer_pid = 0;
    const BOOL got_pid =
        peer_is_server ? GetNamedPipeServerProcessId(pipe, &peer_pid) : GetNamedPipeClientProcessId(pipe, &peer_pid);
    if (!got_pid || peer_pid == 0)
    {
        return false;
    }

    HANDLE peer_process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, peer_pid);
    if (!peer_process)
    {
        return false;
    }

    const auto query_image = [](HANDLE process, std::wstring &path) {
        std::wstring buffer(MAX_PATH, L'\0');
        for (;;)
        {
            DWORD size = static_cast<DWORD>(buffer.size());
            if (QueryFullProcessImageNameW(process, 0, buffer.data(), &size))
            {
                buffer.resize(size);
                path = std::move(buffer);
                return true;
            }
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || buffer.size() >= 32768)
            {
                return false;
            }
            buffer.resize(buffer.size() * 2);
        }
    };

    bool verified = false;
    HANDLE peer_token = nullptr;
    HANDLE self_token = nullptr;
    if (OpenProcessToken(peer_process, TOKEN_QUERY, &peer_token) &&
        OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &self_token))
    {
        DWORD peer_user_size = 0;
        DWORD self_user_size = 0;
        DWORD label_size = 0;
        GetTokenInformation(peer_token, TokenUser, nullptr, 0, &peer_user_size);
        GetTokenInformation(self_token, TokenUser, nullptr, 0, &self_user_size);
        GetTokenInformation(peer_token, TokenIntegrityLevel, nullptr, 0, &label_size);
        std::vector<BYTE> peer_user(peer_user_size);
        std::vector<BYTE> self_user(self_user_size);
        std::vector<BYTE> label_buf(label_size);
        DWORD is_app_container = 1;
        DWORD is_app_container_size = sizeof(is_app_container);
        if (peer_user_size != 0 && self_user_size != 0 && label_size != 0 &&
            GetTokenInformation(peer_token, TokenUser, peer_user.data(), peer_user_size, &peer_user_size) &&
            GetTokenInformation(self_token, TokenUser, self_user.data(), self_user_size, &self_user_size) &&
            EqualSid(reinterpret_cast<TOKEN_USER *>(peer_user.data())->User.Sid,
                     reinterpret_cast<TOKEN_USER *>(self_user.data())->User.Sid) &&
            GetTokenInformation(peer_token, TokenIsAppContainer, &is_app_container, sizeof(is_app_container),
                                &is_app_container_size) &&
            is_app_container == 0 &&
            GetTokenInformation(peer_token, TokenIntegrityLevel, label_buf.data(), label_size, &label_size))
        {
            PSID label_sid = reinterpret_cast<TOKEN_MANDATORY_LABEL *>(label_buf.data())->Label.Sid;
            const PUCHAR count = label_sid ? GetSidSubAuthorityCount(label_sid) : nullptr;
            if (count && *count > 0 &&
                *GetSidSubAuthority(label_sid, static_cast<DWORD>(*count - 1)) >= SECURITY_MANDATORY_MEDIUM_RID)
            {
                if (required_sibling_exe == nullptr || peer_pid == GetCurrentProcessId())
                {
                    verified = true;
                }
                else
                {
                    std::wstring peer_image;
                    std::wstring self_image;
                    if (query_image(peer_process, peer_image) && query_image(GetCurrentProcess(), self_image))
                    {
                        const std::filesystem::path expected =
                            std::filesystem::path(self_image).parent_path() / required_sibling_exe;
                        verified = _wcsicmp(peer_image.c_str(), expected.c_str()) == 0;
                    }
                }
            }
        }
    }
    if (self_token)
    {
        CloseHandle(self_token);
    }
    if (peer_token)
    {
        CloseHandle(peer_token);
    }
    CloseHandle(peer_process);
    return verified;
}
} // namespace FanyImeIpc

inline constexpr DWORD FANY_IME_TO_TSF_PIPE_FRAME_CAPACITY = 64;
inline constexpr DWORD FANY_IME_TO_TSF_WORKER_PIPE_FRAME_CAPACITY = 96;
inline HANDLE hPipe = INVALID_HANDLE_VALUE;
inline HANDLE hToTsfPipe = INVALID_HANDLE_VALUE;
inline HANDLE hToTsfWorkerThreadPipe = INVALID_HANDLE_VALUE;
inline HANDLE hAuxPipe = INVALID_HANDLE_VALUE;
inline HANDLE hTsfDiagnosticPipe = INVALID_HANDLE_VALUE;
inline HANDLE hVoiceControlPipe = INVALID_HANDLE_VALUE;

inline std::vector<HANDLE> hEvents(FANY_IME_EVENT_ARRAY.size());

static_assert(sizeof(FanyImeNamedpipeDataToTsf) * FANY_IME_TO_TSF_PIPE_FRAME_CAPACITY >=
                  sizeof(FanyImeNamedpipeDataToTsf) * 64,
              "The TSF reply pipe must buffer at least 64 complete replies");
static_assert(sizeof(FanyImeNamedpipeDataToTsfWorkerThread) * FANY_IME_TO_TSF_WORKER_PIPE_FRAME_CAPACITY >=
                  sizeof(FanyImeNamedpipeDataToTsfWorkerThread) * 16,
              "The TSF worker pipe must buffer at least 16 complete notifications");

int InitIpc();
bool NegotiateMainPipeClient(const FanyImeNamedpipeData &hello, uint64_t registration_id);
int CloseIpc();
int InitNamedPipe();
int CloseNamedPipe();
HANDLE CreateMainNamedPipeInstance(FanyImeIpc::PipeNames names = FanyImeIpc::PipeNames::Session,
                                   bool claim_name = false);
HANDLE CreateAuxNamedPipeInstance(FanyImeIpc::PipeNames names = FanyImeIpc::PipeNames::Session,
                                  bool claim_name = false);
HANDLE CreateTsfDiagnosticNamedPipeInstance(FanyImeIpc::PipeNames names = FanyImeIpc::PipeNames::Session,
                                            bool claim_name = false);
// Session-suffixed statistics channel; the TSF DLL is the only client.
HANDLE CreateStatsNamedPipeInstance();
HANDLE CreateVoiceControlNamedPipeInstance();
HANDLE CreateToTsfNamedPipeInstance(FanyImeIpc::PipeNames names = FanyImeIpc::PipeNames::Session,
                                    bool claim_name = false);
HANDLE CreateToTsfWorkerThreadNamedPipeInstance(FanyImeIpc::PipeNames names = FanyImeIpc::PipeNames::Session,
                                                bool claim_name = false);
int OpenToTsfNamedPipe();
int CloseToTsfNamedPipe();
int OpenToTsfWorkerThreadNamedPipe();
int CloseToTsfWorkerThreadNamedPipe();
int CloseAuxNamedPipe();
int WriteDataToSharedMemory(              //
    const std::wstring &candidate_string, //
    bool write_flag                       //
);
void StoreCaretAnchor(const FanyImeNamedpipeData &packet);
std::wstring PacketPinyin(const FanyImeNamedpipeData &packet);
uint64_t RegisterMainPipeClient(uint64_t client_id, HANDLE pipe);
uint64_t RegisterToTsfPipeClient(uint64_t client_id, HANDLE pipe);
// True only when this main-pipe client's versioned hello advertised the
// optional CompositionRestore capability. Server-to-client replies that older
// DLLs would reject must be gated on it.
bool ClientNegotiatedCompositionRestore(uint64_t client_id);
bool ClientNegotiatedJapaneseCandidateKeys(uint64_t client_id);
bool ClientNegotiatedJapaneseBracketCandidates(uint64_t client_id);
bool ClientNegotiatedJapaneseUnitEditing(uint64_t client_id);
bool ClientNegotiatedJapaneseKanaLayout(uint64_t client_id);
bool ClientNegotiatedJapaneseScriptKeys(uint64_t client_id);
bool ClientNegotiatedJapaneseScriptComposition(uint64_t client_id);
bool ClientNegotiatedJapaneseModeShortcut(uint64_t client_id);
bool ClientNegotiatedReverseTemporaryInput(uint64_t client_id);
// True only for a versioned client that advertised CaretStateIndicator, i.e.
// its character-set shortcut KeyEvent carries a caret anchor in point[].
bool ClientNegotiatedCaretStateIndicator(uint64_t client_id);
bool ClientSpeaksVersionedProtocol(uint64_t client_id);
// Only clients that advertised the language-switch destination reply can receive it.
bool ClientNegotiatedLanguageSwitchRequest(uint64_t client_id);
bool ClientNegotiatedLanguageSwitchTarget(uint64_t client_id);
bool ClientNegotiatedHostSettings(uint64_t client_id);
bool ClientNegotiatedInputStateShortcuts(uint64_t client_id);
bool ClientNegotiatedTemporaryJapanese(uint64_t client_id);
// Whether the client handles the CancelComposition worker opcode (FanyImeProtocol::ServerCompositionCancel).
bool ClientNegotiatedServerCompositionCancel(uint64_t client_id);
// Records a FocusFieldState from this client's current Main registration. Only
// a versioned client that negotiated FocusFieldAttestation is recorded.
void RecordPipeClientFocusField(uint64_t client_id, uint64_t main_registration_id, uint64_t focus_token,
                                uint32_t serial, bool editable);
uint64_t RegisterToTsfWorkerThreadPipeClient(uint64_t client_id, HANDLE pipe);
uint64_t BeginPipeClientHandler(HANDLE pipe);
void EndPipeClientHandler(uint64_t handler_id);
struct PipeClientActivation
{
    uint64_t client_id = 0;
    uint64_t epoch = 0;
    bool changed = false;
    uint64_t focus_token = 0;
    // The client's last FocusFieldState (FanyImeProtocol::FocusFieldAttestation),
    // filled by GetActivePipeClient only when it was reported for focus_token.
    bool focus_field_known = false;
    bool focus_field_editable = false;
    uint32_t focus_field_serial = 0;
};

struct PipeClientUnregisterResult
{
    bool removed = false;
    uint64_t deactivation_epoch = 0;
};

PipeClientUnregisterResult UnregisterPipeClientHandle(uint64_t client_id, UINT pipe_role, HANDLE pipe,
                                                      uint64_t registration_id);
bool IsPipeClientRegistrationCurrent(uint64_t client_id, UINT pipe_role, uint64_t registration_id);
uint64_t WaitForPipeClientChange(uint64_t client_id, UINT pipe_role, uint64_t registration_id,
                                 uint64_t known_main_registration_id, std::chrono::milliseconds timeout,
                                 const std::atomic_bool &running);
bool ClientNegotiatedVoiceInsertReceipt(uint64_t client_id);
PipeClientActivation ActivatePipeClient(uint64_t client_id, uint64_t main_registration_id,
                                        bool wait_for_reverse_pipe = false, uint64_t focus_token = 0,
                                        bool update_focus_token = false);
uint64_t DeactivatePipeClient(uint64_t client_id, uint64_t main_registration_id);
uint64_t DeactivatePipeClientByFocusToken(uint64_t client_id, uint64_t focus_token);
uint64_t ResolvePipeClientTerminalDeactivationEpoch(uint64_t client_id, uint64_t transition_epoch = 0);
// Terminal deactivation from a client that does not own routing, accepted only
// because it comes from the user's foreground thread. See the call site.
uint64_t DeactivatePipeRouteForForegroundClient(uint64_t client_id, uint64_t main_registration_id);
PipeClientActivation GetActivePipeClient();
bool IsActivePipeClient(uint64_t client_id, uint64_t activation_epoch = 0);
bool IsPipeActivationCurrent(uint64_t client_id, uint64_t activation_epoch);
// Whether the focused window's input thread belongs to a TSF client that is still
// connected. This is the usable "the window being looked at runs this IME"
// question: ownership (the active client) cannot answer it, because a route-only
// suspension clears the active client on every focus change inside a host while
// the TIP stays loaded and keeps its pipes.
bool IsForegroundInputThreadConnectedPipeClient();
// Whether this one client owns the focused window's input thread: its thread, or
// the thread owning that window's keyboard focus (a child window on an attached
// input queue). Shared with the pipe routing checks.
bool PipeClientOwnsForegroundInput(uint64_t client_id);
// The activation that should switch language for a Ctrl+Alt+Space caught now: the active client, when it owns the
// foreground input and negotiated ServerLanguageSwitchHotkey. client_id is 0 otherwise.
PipeClientActivation LanguageSwitchHotkeyTarget();
void ShutdownPipeClients();
bool SendToTsfClientViaNamedpipe(uint64_t client_id, uint64_t activation_epoch, UINT msg_type, uint64_t request_id,
                                 const std::wstring &pipeData);
// Whether the client assembles CommitLongText frames (FanyImeProtocol::LongCommitText).
bool ClientNegotiatedLongCommitText(uint64_t client_id);
// Whether the client understands NormalVerbatim candidate replies and keeps quick phrases out of width conversion.
bool ClientNegotiatedVerbatimCandidate(uint64_t client_id);
// The reply to request_id as a commit text longer than one ToTsf packet. base_type is Normal, CommitExactText or
// NormalVerbatim: the reply the assembled text stands for. All frames are written in one critical section, so they
// reach the client contiguously and ahead of any later reply; false means nothing usable was delivered.
bool SendLongCommitTextToTsfClient(uint64_t client_id, uint64_t activation_epoch, UINT base_type, uint64_t request_id,
                                   const std::wstring &text);
bool SendToTsfWorkerThreadClientViaNamedpipe(uint64_t client_id, UINT msg_type, const std::wstring &pipeData);
bool SendToTsfWorkerThreadClientViaNamedpipe(uint64_t client_id, uint64_t activation_epoch, UINT msg_type,
                                             const std::wstring &pipeData);
// Full-snapshot voice composition. Frames are written under one worker lock so
// the TIP can assemble them before touching ITfComposition.
bool SendVoiceCompositionToTsfWorker(uint64_t client_id, uint64_t activation_epoch, UINT msg_type,
                                     const std::wstring &text);
void SendToTsfViaNamedpipe(UINT msg_type, const std::wstring &pipeData);
void SendToTsfWorkerThreadViaNamedpipe(UINT msg_type, const std::wstring &pipeData);
// Config-style notifications must reach every connected TIP, not only the
// currently focused client (settings UI often steals activation).
void BroadcastToTsfWorkerThreadViaNamedpipe(UINT msg_type, const std::wstring &pipeData,
                                            uint64_t excluded_client_id = 0);
// Sends active language and scheme-dependent key policies without reloading a session.
void BroadcastConfiguredInputModeState(uint64_t excluded_input_mode_client_id = 0);
// Sends the legacy cycle flag ("0") to clients that negotiated LanguageSwitchRequest and
// LanguageSwitchTargetChanged to clients that negotiated LanguageSwitchTarget.
// A non-zero activation_epoch also requires that activation to be current.
bool SendLanguageSwitchState(uint64_t client_id, uint64_t activation_epoch = 0);
void BroadcastLanguageSwitchState();
bool SendHostSettings(uint64_t client_id, uint64_t activation_epoch = 0);
void BroadcastHostSettingsIfChanged();

namespace Global
{
inline CaretAnchor caret_anchor;

namespace DataFromServerMsgType = FanyImeReplyType;

namespace DataFromServerMsgTypeToTsfWorkerThread = FanyImeWorkerReplyType;

} // namespace Global
