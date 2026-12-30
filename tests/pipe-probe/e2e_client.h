#pragma once

#include <Windows.h>

#include "ipc_negotiation.h"
#include "multilingual_input.h"
#include "pipe.h"
#include "uiless_page.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

struct Key
{
    UINT code;
    wchar_t ch;
    std::uint32_t modifiers = 0;
};

inline const Key Space{VK_SPACE, L' '};
inline const Key Backspace{VK_BACK, L'\b'};
inline const Key EscapeKey{VK_ESCAPE, L'\x1b'};
inline const Key Enter{VK_RETURN, L'\r'};
inline const Key PinyinEnter{VK_RETURN, L'\r', 1u};
inline const Key NextPage{VK_OEM_PLUS, L'='};
inline const Key PreviousPage{VK_OEM_MINUS, L'-'};
inline const Key Down{VK_DOWN, 0};
inline const Key Semicolon{VK_OEM_1, L';'};
inline const Key LanguageSwitch{VK_SHIFT, 0, FanyImeMultilingualInput::EncodeLanguageSwitchRequest(true, false)};
inline Key Digit(std::size_t digit)
{
    return {static_cast<UINT>('0' + digit), static_cast<wchar_t>(L'0' + digit)};
}

inline std::string Utf8(std::wstring_view text)
{
    std::string out(static_cast<std::size_t>(WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                                                 nullptr, 0, nullptr, nullptr)),
                    '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(),
                        static_cast<int>(out.size()), nullptr, nullptr);
    return out;
}

inline void Expect(bool condition, const std::string &what)
{
    if (!condition)
        throw std::runtime_error(what);
}

inline DWORD g_server_pid = 0;
inline constexpr DWORD kStartupMs = 90000;
inline constexpr DWORD kReplyMs = 30000;
inline constexpr int kConnectAttempts = 5;

// What the Server says is on the candidate page right now, as UTF-8 JSON.
inline std::string ReadCandidateState()
{
    DWORD session_id = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session_id);
    const std::wstring name = FanyImeBuildSessionPipeName(FANY_IME_AUX_NAMED_PIPE, session_id);
    std::wstring request = FANY_IME_AUX_CANDIDATE_STATE;
    std::string reply(FANY_IME_AUX_REPLY_MAX_BYTES, '\0');
    DWORD read = 0;
    Expect(CallNamedPipeW(name.c_str(), request.data(), static_cast<DWORD>(request.size() * sizeof(wchar_t)),
                          reply.data(), static_cast<DWORD>(reply.size()), &read, kReplyMs),
           "no candidate state, error " + std::to_string(GetLastError()));
    reply.resize(read);
    return reply;
}

// One TSF client as the DLL attaches: both reverse pipes, a versioned hello on
// Main, then an activation.
class Client
{
  public:
    // ui_less is a host that draws its own candidates: it gets every page in the
    // key replies, so tests can see them. A thread of 0 takes a fresh client id.
    explicit Client(bool ui_less = true, std::uint32_t thread = 0, bool old_names = false)
        : ui_less_(ui_less), old_names_(old_names)
    {
        for (int attempt = 1;; ++attempt)
        {
            const char *step = "";
            try
            {
                Connect(thread != 0 ? thread : NextThread(), step);
                return;
            }
            catch (const Disconnected &error)
            {
                Expect(attempt < kConnectAttempts, "no session after " + std::to_string(attempt) +
                                                       " attempts, last during " + step + ": " + error.what());
                std::cout << "  reconnect: dropped during " << step << " (attempt " << attempt << ")\n";
                Sleep(50);
            }
        }
    }

    void Activate()
    {
        const std::uint64_t token = next_request_++;
        Notify(FanyImePipeEventType::ClientActivated, token, ui_less_ ? 1 : 0);
        while (AwaitWorker(FanyImeWorkerReplyType::FocusSessionReady, "the focus session", kStartupMs) !=
               std::to_wstring(token))
        {
        }
        Status(true);
    }

    // The status the DLL reports: Chinese or English, halfwidth, Chinese
    // punctuation.
    void Status(bool chinese)
    {
        FanyImeNamedpipeData packet{};
        packet.event_type = FanyImePipeEventType::StatusSnapshot;
        packet.client_id = id_;
        packet.keycode = chinese ? 1 : 0;
        packet.pinyin_length = 1;
        packet.pinyin_string[0] = L'1';
        link_->main->Write(packet);
    }

    void Notify(std::uint32_t event, std::uint64_t request = 0, std::uint32_t keycode = 0)
    {
        FanyImeNamedpipeData packet{};
        packet.event_type = event;
        packet.client_id = id_;
        packet.request_id = request;
        packet.keycode = keycode;
        link_->main->Write(packet);
    }

    std::uint64_t Send(const Key &key)
    {
        FanyImeNamedpipeData packet{};
        packet.event_type = FanyImePipeEventType::KeyEvent;
        packet.client_id = id_;
        packet.request_id = next_request_++;
        packet.keycode = key.code;
        packet.wch = key.ch;
        packet.modifiers_down = key.modifiers;
        link_->main->Write(packet);
        return packet.request_id;
    }

    struct Reply
    {
        std::uint32_t type;
        std::wstring text;
    };

    // Sends a key and returns the frame that answers it; any frame answering
    // something else is a failure.
    Reply Press(const Key &key, const std::string &step)
    {
        const std::uint64_t request = Send(key);
        const auto deadline = GetTickCount64() + kReplyMs;
        while (GetTickCount64() < deadline)
        {
            const auto frame = link_->replies->TryRead<FanyImeNamedpipeDataToTsf>();
            if (!frame)
            {
                Sleep(1);
                continue;
            }
            if (frame->request_id == FANY_IME_UNSOLICITED_REQUEST_ID)
                continue;
            Expect(frame->request_id == request, step + ": got the reply to request " +
                                                     std::to_string(frame->request_id) + " instead of " +
                                                     std::to_string(request));
            const Reply reply{frame->msg_type, frame->candidate_string};
            if (reply.type == FanyImeReplyType::UiLessComposition)
                ShowPage(reply.text);
            return reply;
        }
        throw std::runtime_error(step + ": no reply to request " + std::to_string(request) + " in time");
    }

    void Type(std::string_view letters)
    {
        for (const char letter : letters)
        {
            const bool upper = letter >= 'A' && letter <= 'Z';
            const Key key{static_cast<UINT>(upper ? letter : letter - 'a' + 'A'), static_cast<wchar_t>(letter),
                          upper ? 1u : 0u};
            if (ui_less_)
                Press(key, "typing " + std::string(letters));
            else
                Send(key);
        }
    }

    std::wstring Commit(const Key &key, const std::string &step, std::uint32_t type = FanyImeReplyType::Normal)
    {
        const Reply reply = Press(key, step);
        Expect(reply.type == type, step + ": reply type " + std::to_string(reply.type) + " \"" + Utf8(reply.text) +
                                       "\" instead of type " + std::to_string(type));
        words.clear();
        preedit.clear();
        return reply.text;
    }

    void ExpectCommit(const Key &key, std::wstring text, const std::string &step,
                      std::uint32_t type = FanyImeReplyType::Normal)
    {
        const std::wstring committed = Commit(key, step, type);
        Expect(committed == text, step + ": committed \"" + Utf8(committed) + "\" instead of \"" + Utf8(text) + "\"");
    }

    // Commits one character nobody else typed; anything left over from before
    // would change the text.
    void ExpectClean(const std::string &step)
    {
        Type("wo");
        ExpectCommit(Space, L"我", step);
    }

    void ExpectNoFrame(const std::string &step)
    {
        while (const auto frame = link_->replies->TryRead<FanyImeNamedpipeDataToTsf>())
            Expect(frame->request_id == FANY_IME_UNSOLICITED_REQUEST_ID,
                   step + ": this client received \"" + Utf8(frame->candidate_string) + "\"");
    }

    // The activation answer travels on the worker pipe behind anything pushed before it.
    void ExpectNoSecondCommit()
    {
        Activate();
    }

    // A commit push that nothing is waiting for would put text on the screen a second time, so it is a failure.
    std::wstring AwaitWorker(std::uint32_t type, const std::string &step, DWORD timeout_ms = kReplyMs)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        std::unique_lock lock(link_->mutex);
        for (;;)
        {
            while (!link_->pushed.empty())
            {
                const auto frame = link_->pushed.front();
                link_->pushed.pop_front();
                if (frame.msg_type == type)
                    return frame.data;
                Expect(frame.msg_type != FanyImeWorkerReplyType::CommitCandidateAndContinue,
                       step + ": an extra commit was pushed: \"" + Utf8(frame.data) + "\"");
            }
            if (!link_->lost.empty())
                throw Disconnected(step + ": " + link_->lost);
            Expect(link_->arrived.wait_until(lock, deadline) == std::cv_status::no_timeout,
                   step + ": nothing arrived on the worker pipe within " + std::to_string(timeout_ms) + " ms");
        }
    }

    bool Has(const std::wstring &word) const
    {
        for (const auto &shown : words)
            if (shown == word)
                return true;
        return false;
    }

    // Selects the word by its digit, turning pages until it shows up.
    Reply Pick(const std::wstring &word, const std::string &step)
    {
        for (int page = 0; page < 30; ++page)
        {
            for (std::size_t i = 0; i < words.size(); ++i)
                if (words[i] == word)
                    return Press(Digit(i + 1), step);
            Press(NextPage, step);
        }
        throw std::runtime_error(step + ": \"" + Utf8(word) + "\" is not among the first 30 pages");
    }

    // After a partial pick the new page comes on the worker pipe.
    void ShowRemainder(const std::string &step)
    {
        ShowPage(AwaitWorker(FanyImeWorkerReplyType::UiLessCandidatesChanged, step));
    }

    std::wstring preedit;
    std::vector<std::wstring> words;
    int selection = 0;

  private:
    // One attempt's pipes and the thread reading the worker pipe.
    struct Link
    {
        std::optional<Pipe> replies;
        std::optional<Pipe> worker;
        std::optional<Pipe> main;
        std::mutex mutex;
        std::condition_variable arrived;
        std::deque<FanyImeNamedpipeDataToTsfWorkerThread> pushed;
        std::string lost;
        std::atomic<bool> stop{false};
        std::atomic<bool> done{false};
        std::thread reader;

        void Read()
        {
            try
            {
                while (!stop)
                    if (const auto frame = worker->TryRead<FanyImeNamedpipeDataToTsfWorkerThread>())
                    {
                        const std::lock_guard lock(mutex);
                        pushed.push_back(*frame);
                        arrived.notify_all();
                    }
            }
            catch (const std::exception &error)
            {
                const std::lock_guard lock(mutex);
                lost = error.what();
                arrived.notify_all();
            }
            done = true;
        }

        ~Link()
        {
            stop = true;
            if (!reader.joinable())
                return;
            for (; !done; Sleep(1))
                CancelSynchronousIo(reader.native_handle());
            reader.join();
        }
    };

    // Each pipe opens only when its hello is due: the Server drops a connection that stays silent for two seconds.
    void Connect(std::uint32_t thread, const char *&step)
    {
        DWORD session_id = 0;
        ProcessIdToSessionId(GetCurrentProcessId(), &session_id);
        const auto name = [this, session_id](const wchar_t *base) {
            return old_names_ ? std::wstring(base)
                              : FanyImeBuildSessionPipeName(base, static_cast<uint32_t>(session_id));
        };
        const std::wstring to_tsf_pipe = name(FANY_IME_TO_TSF_NAMED_PIPE);
        const std::wstring worker_pipe = name(FANY_IME_TO_TSF_WORKER_THREAD_NAMED_PIPE);
        const std::wstring main_pipe = name(FANY_IME_NAMED_PIPE);

        link_ = std::make_unique<Link>();
        id_ = (static_cast<std::uint64_t>(GetCurrentProcessId()) << 32) | thread;
        next_request_ = 1;
        FanyImePipeHello endpoint{};
        endpoint.client_id = id_;

        step = "reply pipe registration";
        link_->replies.emplace(to_tsf_pipe.c_str(), g_server_pid);
        endpoint.pipe_role = FanyImePipeRole::ToTsf;
        link_->replies->Write(endpoint);
        Expect(link_->replies->Read<FanyImeNamedpipeDataToTsf>(kStartupMs).msg_type == FanyImeReplyType::PipeReady,
               "reply pipe was not registered");

        step = "worker pipe registration";
        link_->worker.emplace(worker_pipe.c_str(), g_server_pid);
        endpoint.pipe_role = FanyImePipeRole::ToTsfWorkerThread;
        link_->worker->Write(endpoint);
        // Registration pushes more settings frames than the pipe holds and the Server drops a session whose pipe
        // fills up, so a blocking reader has to be waiting already, as the DLL's worker thread is.
        link_->worker->Block();
        link_->reader = std::thread([link = link_.get()] { link->Read(); });
        AwaitWorker(FanyImeWorkerReplyType::PipeReady, step, kStartupMs);

        step = "protocol negotiation";
        link_->main.emplace(main_pipe.c_str(), g_server_pid);
        const std::uint64_t hello = next_request_++;
        link_->main->Write(FanyImeProtocol::Hello(id_, hello,
                                                  FanyImeProtocol::Capabilities | FanyImeProtocol::CompositionRestore |
                                                      FanyImeProtocol::LanguageSwitchRequest));
        Expect(FanyImeProtocol::AcceptReply(link_->replies->Read<FanyImeNamedpipeDataToTsf>(kStartupMs), hello),
               "protocol negotiation failed");

        step = "the focus session";
        Activate();
    }

    static std::uint32_t NextThread()
    {
        static std::uint32_t next = 1;
        return next++;
    }

    void ShowPage(const std::wstring &payload)
    {
        const auto page = FanyImeUiLessPage::Parse(payload);
        preedit = page.preedit;
        selection = page.selection;
        words.clear();
        for (std::size_t at = 0; at < page.page.size();)
        {
            const std::size_t comma = std::min(page.page.find(L',', at), page.page.size());
            words.push_back(page.page.substr(at, comma - at));
            at = comma + 1;
        }
    }

    bool ui_less_;
    bool old_names_;
    std::uint64_t id_ = 0;
    std::uint64_t next_request_ = 1;
    std::unique_ptr<Link> link_;
};
