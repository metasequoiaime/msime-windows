#include "system_audio_muter.h"
#include "system_audio_ducking_policy.h"
#include "utils/common_utils.h"

#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace
{
struct MutedSession
{
    ISimpleAudioVolume *volume = nullptr;
    std::wstring identifier;
    bool was_muted = false;
    std::optional<VoiceInput::DuckedVolume> ducked;
};

class SessionNotification;

std::mutex g_mutex;
std::vector<MutedSession> g_muted;
IAudioSessionManager2 *g_manager = nullptr;
SessionNotification *g_notification = nullptr;
bool g_active = false;
bool g_com_owned = false;
int g_keep_percent = 0;

std::string ToUtf8(const std::wstring &text)
{
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (bytes <= 1)
        return {};
    std::string utf8(static_cast<size_t>(bytes - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, utf8.data(), bytes, nullptr, nullptr);
    return utf8;
}

std::wstring FromUtf8(const std::string &text)
{
    const int count = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (count <= 1)
        return {};
    std::wstring wide(static_cast<size_t>(count - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide.data(), count);
    return wide;
}

std::wstring StateFilePath()
{
    return CommonUtils::get_ime_data_path_w() + L"\\voice_system_audio_mute_state.txt";
}

void PersistStateLocked()
{
    std::ofstream output(StateFilePath().c_str(), std::ios::binary | std::ios::trunc);
    if (!output)
        return;
    for (const MutedSession &session : g_muted)
    {
        const std::string identifier = ToUtf8(session.identifier);
        if (identifier.empty())
            continue;
        if (session.ducked)
            output << "d\t" << session.ducked->original << '\t' << session.ducked->target << '\t'
                   << ToUtf8(session.ducked->app) << '\t' << identifier << '\n';
        else
            output << (session.was_muted ? '1' : '0') << '\t' << identifier << '\n';
    }
}

void ClearStateFile()
{
    DeleteFileW(StateFilePath().c_str());
}

// 实例标识认一条会话，应用标识认同一个应用的所有会话：Windows 按应用记住音量，应用重开后实例标识会变。
std::wstring SessionIdentifier(IAudioSessionControl *session, bool per_app = false)
{
    IAudioSessionControl2 *control = nullptr;
    if (FAILED(session->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void **>(&control))) ||
        !control)
        return {};
    LPWSTR identifier = nullptr;
    std::wstring result;
    if (SUCCEEDED(per_app ? control->GetSessionIdentifier(&identifier)
                          : control->GetSessionInstanceIdentifier(&identifier)) &&
        identifier)
    {
        result = identifier;
        CoTaskMemFree(identifier);
    }
    control->Release();
    return result;
}

bool IsCurrentProcessSession(IAudioSessionControl *session)
{
    IAudioSessionControl2 *control = nullptr;
    if (FAILED(session->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void **>(&control))) ||
        !control)
        return false;
    DWORD process_id = 0;
    const HRESULT result = control->GetProcessId(&process_id);
    control->Release();
    return SUCCEEDED(result) && process_id == GetCurrentProcessId();
}

bool HasIdentifierLocked(const std::wstring &identifier)
{
    if (identifier.empty())
        return false;
    for (const MutedSession &session : g_muted)
    {
        if (session.identifier == identifier)
            return true;
    }
    return false;
}

bool SilenceLocked(IAudioSessionControl *session, ISimpleAudioVolume *volume, VoiceInput::SessionSeen seen,
                   MutedSession &entry)
{
    if (g_keep_percent == 0)
        return SUCCEEDED(volume->SetMute(TRUE, nullptr));

    float current = 0.0f;
    if (FAILED(volume->GetMasterVolume(&current)) || current <= 0.0f)
        return false;
    std::vector<VoiceInput::DuckedVolume> ducked;
    for (const MutedSession &other : g_muted)
    {
        if (other.ducked)
            ducked.push_back(*other.ducked);
    }
    const std::wstring app = SessionIdentifier(session, true);
    const float original = VoiceInput::DuckOriginalVolume(current, app, ducked, seen);
    const float target = VoiceInput::DuckTargetVolume(original, g_keep_percent);
    if (FAILED(volume->SetMasterVolume(target, nullptr)))
        return false;
    entry.ducked = VoiceInput::DuckedVolume{app, original, target};
    return true;
}

void MuteSession(IAudioSessionControl *session, VoiceInput::SessionSeen seen)
{
    if (!session || IsCurrentProcessSession(session))
        return;

    ISimpleAudioVolume *volume = nullptr;
    if (FAILED(session->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void **>(&volume))) || !volume)
        return;

    BOOL muted = FALSE;
    if (FAILED(volume->GetMute(&muted)) || muted != FALSE)
    {
        volume->Release();
        return;
    }

    const std::wstring identifier = SessionIdentifier(session);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        MutedSession entry{volume, identifier, false, std::nullopt};
        if (!g_active || HasIdentifierLocked(identifier) || !SilenceLocked(session, volume, seen, entry))
        {
            volume->Release();
            return;
        }
        g_muted.push_back(std::move(entry));
        PersistStateLocked();
    }
}

void RestoreVolume(ISimpleAudioVolume *volume, const MutedSession &session)
{
    if (!session.ducked)
    {
        volume->SetMute(session.was_muted ? TRUE : FALSE, nullptr);
        return;
    }
    float current = 0.0f;
    if (FAILED(volume->GetMasterVolume(&current)))
        return;
    if (const auto original = VoiceInput::DuckRestoreVolume(current, *session.ducked))
        volume->SetMasterVolume(*original, nullptr);
}

void MuteExistingSessions(IAudioSessionManager2 *manager)
{
    IAudioSessionEnumerator *enumerator = nullptr;
    if (FAILED(manager->GetSessionEnumerator(&enumerator)) || !enumerator)
        return;
    int count = 0;
    if (SUCCEEDED(enumerator->GetCount(&count)))
    {
        for (int i = 0; i < count; ++i)
        {
            IAudioSessionControl *session = nullptr;
            if (SUCCEEDED(enumerator->GetSession(i, &session)) && session)
            {
                MuteSession(session, VoiceInput::SessionSeen::AtStart);
                session->Release();
            }
        }
    }
    enumerator->Release();
}

IAudioSessionManager2 *CreateSessionManager()
{
    IMMDeviceEnumerator *enumerator = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void **>(&enumerator))) ||
        !enumerator)
        return nullptr;

    IMMDevice *device = nullptr;
    const HRESULT device_result = enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device);
    enumerator->Release();
    if (FAILED(device_result) || !device)
        return nullptr;

    IAudioSessionManager2 *manager = nullptr;
    const HRESULT manager_result =
        device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&manager));
    device->Release();
    if (FAILED(manager_result))
        return nullptr;
    return manager;
}

void RestoreSessions(IAudioSessionManager2 *manager, const std::vector<MutedSession> &sessions)
{
    if (!manager)
        return;
    IAudioSessionEnumerator *enumerator = nullptr;
    if (FAILED(manager->GetSessionEnumerator(&enumerator)) || !enumerator)
        return;

    std::vector<VoiceInput::DuckedVolume> ducked;
    for (const MutedSession &muted : sessions)
    {
        if (muted.ducked)
            ducked.push_back(*muted.ducked);
    }

    int count = 0;
    enumerator->GetCount(&count);
    for (int i = 0; i < count; ++i)
    {
        IAudioSessionControl *session = nullptr;
        if (FAILED(enumerator->GetSession(i, &session)) || !session)
            continue;
        const std::wstring identifier = SessionIdentifier(session);
        ISimpleAudioVolume *volume = nullptr;
        if (!identifier.empty() &&
            SUCCEEDED(session->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void **>(&volume))) &&
            volume)
        {
            const auto record =
                std::find_if(sessions.begin(), sessions.end(),
                             [&identifier](const MutedSession &muted) { return muted.identifier == identifier; });
            float current = 0.0f;
            if (record != sessions.end())
                RestoreVolume(volume, *record);
            else if (SUCCEEDED(volume->GetMasterVolume(&current)))
            {
                if (const auto original =
                        VoiceInput::DuckRecoverVolume(current, SessionIdentifier(session, true), ducked))
                    volume->SetMasterVolume(*original, nullptr);
            }
            volume->Release();
        }
        session->Release();
    }
    enumerator->Release();
}

bool ParseVolume(const std::string &text, float &value)
{
    return std::from_chars(text.data(), text.data() + text.size(), value).ec == std::errc{};
}

void RestoreFromDisk()
{
    std::ifstream input(StateFilePath().c_str(), std::ios::binary);
    if (!input)
        return;

    std::vector<MutedSession> recorded;
    std::string line;
    while (std::getline(input, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        std::vector<std::string> fields;
        for (size_t start = 0;;)
        {
            const size_t tab = line.find('\t', start);
            fields.push_back(line.substr(start, tab == std::string::npos ? tab : tab - start));
            if (tab == std::string::npos)
                break;
            start = tab + 1;
        }
        MutedSession session;
        if (fields.size() == 5 && fields[0] == "d")
        {
            VoiceInput::DuckedVolume ducked;
            if (!ParseVolume(fields[1], ducked.original) || !ParseVolume(fields[2], ducked.target))
                continue;
            ducked.app = FromUtf8(fields[3]);
            session.ducked = std::move(ducked);
        }
        else if (fields.size() == 2)
        {
            session.was_muted = fields[0] == "1";
        }
        else
        {
            continue;
        }
        session.identifier = FromUtf8(fields.back());
        if (session.identifier.empty())
            continue;
        recorded.push_back(std::move(session));
    }
    input.close();
    if (recorded.empty())
    {
        ClearStateFile();
        return;
    }

    IAudioSessionManager2 *manager = CreateSessionManager();
    if (manager)
    {
        RestoreSessions(manager, recorded);
        manager->Release();
    }
    ClearStateFile();
}

void ReleaseMutedLocked()
{
    for (MutedSession &session : g_muted)
    {
        if (!session.volume)
            continue;
        RestoreVolume(session.volume, session);
        session.volume->Release();
        session.volume = nullptr;
    }
    g_muted.clear();
}

class SessionNotification final : public IAudioSessionNotification
{
  public:
    SessionNotification() = default;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **object) override
    {
        if (!object)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == __uuidof(IAudioSessionNotification))
        {
            *object = static_cast<IAudioSessionNotification *>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return ref_count_.fetch_add(1) + 1;
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG remaining = ref_count_.fetch_sub(1) - 1;
        if (remaining == 0)
            delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE OnSessionCreated(IAudioSessionControl *session) override
    {
        MuteSession(session, VoiceInput::SessionSeen::Opened);
        return S_OK;
    }

  private:
    ~SessionNotification() = default;
    std::atomic<ULONG> ref_count_{1};
};

void TeardownActiveMute()
{
    IAudioSessionManager2 *manager = nullptr;
    SessionNotification *notification = nullptr;
    bool com_owned = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_active)
            return;
        g_active = false;
        manager = g_manager;
        g_manager = nullptr;
        notification = g_notification;
        g_notification = nullptr;
        com_owned = g_com_owned;
        g_com_owned = false;
        ReleaseMutedLocked();
    }
    ClearStateFile();
    if (manager && notification)
        manager->UnregisterSessionNotification(notification);
    if (notification)
        notification->Release();
    if (manager)
        manager->Release();
    if (com_owned)
        CoUninitialize();
}
} // namespace

void VoiceInput::MuteOtherSystemAudio(int keep_percent)
{
    RestoreOtherSystemAudio();

    const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool com_owned = init == S_OK;
    if (FAILED(init) && init != RPC_E_CHANGED_MODE && init != S_FALSE)
        return;

    IAudioSessionManager2 *manager = CreateSessionManager();
    if (!manager)
    {
        if (com_owned)
            CoUninitialize();
        return;
    }

    SessionNotification *notification = new SessionNotification();
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_active = true;
        g_keep_percent = std::clamp(keep_percent, 0, 90);
        g_manager = manager;
        g_notification = notification;
        g_com_owned = com_owned;
    }

    manager->RegisterSessionNotification(notification);
    MuteExistingSessions(manager);
}

void VoiceInput::RestoreOtherSystemAudio()
{
    TeardownActiveMute();

    const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool com_owned = init == S_OK;
    if (FAILED(init) && init != RPC_E_CHANGED_MODE && init != S_FALSE)
        return;
    RestoreFromDisk();
    if (com_owned)
        CoUninitialize();
}
