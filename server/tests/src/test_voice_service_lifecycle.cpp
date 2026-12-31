// The generated control, cancellation, chunk delivery and finalization bodies
// are production code. Only device/network/target/pipe/UI boundaries are doubles.
#include "voice-input/voice_commit_policy.h"
#include "voice-input/voice_control_policy.h"
#include "voice-input/voice_insert_receipts.h"
#include "voice-input/voice_recording_lock.h"
#include "engine/contracts/voice_insert_receipt.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#define CHECK(condition)                                                                                               \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(condition))                                                                                              \
            throw std::runtime_error(#condition);                                                                      \
    } while (false)
#define DIAG_LOGF(...) ((void)0)
using UINT = unsigned;
using ControlCommand = VoiceInput::ControlPolicy::Command;
using ControlRequest = VoiceInput::ControlPolicy::Request;
constexpr unsigned kSampleRate = 16000;
namespace Global::DataFromServerMsgTypeToTsfWorkerThread
{
constexpr UINT InsertText = 1, CancelVoiceComposition = 2, CommitVoiceComposition = 3, InsertVoiceText = 4;
}
struct FanyImeNamedpipeDataToTsfWorkerThread
{
    wchar_t data[200];
};
struct VoiceInputConfig
{
    bool end_sound = false;
    bool copy_to_clipboard = false;
    std::string commit_mode = "tsf", asr_provider;
};
struct RecognitionResult
{
    std::string text, error;
};
namespace metasequoia::voice
{
struct AudioCapture
{
    int stops = 0;
    void stop()
    {
        ++stops;
    }
    bool callback_failed()
    {
        return false;
    }
};
} // namespace metasequoia::voice
// 录音期间边收边识别的会话（豆包或本地流式）的替身。
struct StreamingAsr
{
    std::string Finish()
    {
        return "recognized";
    }
    std::string LastError()
    {
        return {};
    }
    void Cancel()
    {
    }
};
struct WaveOverlay
{
    enum class CompactStatus
    {
        None,
        Recognizing,
        Processing
    };
    void set_listening(bool)
    {
    }
    void set_input_level(float)
    {
    }
    void hide()
    {
    }
    void show()
    {
    }
    void set_compact_status(CompactStatus)
    {
    }
    void set_show_transcript(bool)
    {
    }
    void set_transcript(const std::wstring &)
    {
    }
    void set_actions_visible(bool)
    {
    }
};
struct ResultCard
{
    int shows = 0;
    std::wstring text;
    void reset(std::uint64_t)
    {
        text.clear();
    }
    void show(std::uint64_t, const std::wstring &value)
    {
        ++shows;
        text = value;
    }
};
struct CuePlayer
{
    void shutdown()
    {
    }
    void play_end()
    {
    }
};
struct Host
{
    WaveOverlay overlay;
    ResultCard result_card;
    CuePlayer cue_player;
} g_host;
constexpr auto kVoiceInsertReceiptTimeout = std::chrono::milliseconds(5);
using VoiceInput::RecordingLock;
#include "voice_service_state.h"
VoiceSession g_session;
VoiceInput::Target g_target;
std::wstring g_inserted;
std::function<void()> g_during_capture, g_during_recognition;
bool g_fast_valid = true, g_route_valid = true;
bool g_host_accepts_delivery = true;
bool g_negotiates_receipts = true, g_host_rejects_delivery = false;
std::function<void()> g_before_host_receipt;
int g_pipe_attempts = 0, g_pipe_fail_at = 0, g_host_reject_at = 0, g_cancels = 0, g_send_input = 0;
std::atomic<int> g_recognitions{0};
namespace VoiceInput
{
bool IsLocalAsrProvider(const std::string &provider)
{
    return provider == "local";
}
bool IsTargetCurrentFast(const Target &target)
{
    return g_fast_valid && SameTarget(target, g_target);
}
} // namespace VoiceInput
VoiceInput::Target CaptureVoiceTarget()
{
    if (auto callback = std::exchange(g_during_capture, {}))
        callback();
    return g_target;
}
bool IsPipeRouteCurrent(const VoiceInput::Target &target)
{
    return g_route_valid && VoiceInput::HasBoundRoute(target);
}
bool ClientNegotiatedVoiceInsertReceipt(std::uint64_t)
{
    return g_negotiates_receipts;
}
bool SendToTsfWorkerThreadClientViaNamedpipe(std::uint64_t client, std::uint64_t, UINT type, const std::wstring &text)
{
    if (type == Global::DataFromServerMsgTypeToTsfWorkerThread::CancelVoiceComposition)
    {
        ++g_cancels;
        return true;
    }
    if (++g_pipe_attempts == g_pipe_fail_at)
        return false;
    if (type == Global::DataFromServerMsgTypeToTsfWorkerThread::InsertVoiceText)
    {
        const auto payload = FanyImeVoiceInsert::Decode(text);
        CHECK(payload.receipt != 0 && payload.focus == g_target.focus_token);
        const bool rejects = g_host_rejects_delivery || g_pipe_attempts == g_host_reject_at;
        const bool accepts = g_host_accepts_delivery && !rejects;
        if (accepts)
            g_inserted += payload.text;
        if (g_before_host_receipt)
            g_before_host_receipt();
        if (accepts || rejects)
            g_session.composition.receipts.Record(client, payload.receipt, accepts);
    }
    else if (g_host_accepts_delivery)
        g_inserted += text;
    return true;
}
bool SendVoiceCompositionToTsfWorker(std::uint64_t client, std::uint64_t epoch, UINT type, const std::wstring &text)
{
    return SendToTsfWorkerThreadClientViaNamedpipe(client, epoch, type, text);
}
bool FastVerifiedSendInput(const std::wstring &, const VoiceInput::Target &)
{
    ++g_send_input;
    return true;
}
int g_clipboard_copies = 0;
std::wstring g_clipboard;
bool g_ctrl_v_succeeds = true;
bool CopyUnicodeTextToClipboard(const std::wstring &text)
{
    ++g_clipboard_copies;
    g_clipboard = text;
    return true;
}
bool CommitCtrlVViaClipboard(const std::wstring &, const VoiceInput::Target &, std::uint64_t)
{
    return g_ctrl_v_succeeds;
}
std::wstring string_to_wstring(const std::string &text)
{
    return {text.begin(), text.end()};
}
VoiceInputConfig GetConfiguredVoiceInput()
{
    return {};
}
void RestoreSystemAudioIfMuted()
{
}
enum class VoiceNoticeKind
{
    Error,
    SettingsNeeded,
};
void ShowVoiceNotice(std::wstring, VoiceNoticeKind = VoiceNoticeKind::Error)
{
}
void Sleep(unsigned)
{
}
RecognitionResult Recognize(const std::vector<float> &, const VoiceInputConfig &)
{
    ++g_recognitions;
    if (g_during_recognition)
        g_during_recognition();
    return {"recognized", {}};
}
bool ShouldPolish(const std::string &, const VoiceInputConfig &)
{
    return false;
}
std::string Polish(const std::string &text, const VoiceInputConfig &)
{
    return text;
}
bool StartRecording()
{
    std::lock_guard<std::mutex> lock(g_session.composition.send_mutex);
    ++g_session.id;
    g_session.composition.owner_session = g_session.id;
    g_session.composition.owner = g_target;
    g_session.recording = true;
    return true;
}
void StopRecording(std::uint64_t, std::uintptr_t = 0);
void CancelRecording(std::uintptr_t = 0);
void CancelRecordingForSession(std::uint64_t, std::uintptr_t = 0);
void DiscardRecording(const VoiceInputConfig &);
#include "voice_service_source.h"

void WaitForRecognition()
{
    for (auto &task : g_session.network_tasks)
        task.get();
    g_session.network_tasks.clear();
}
void Reset()
{
    WaitForRecognition();
    g_session.control.commands.clear();
    g_session.id = 1;
    g_session.recording = true;
    g_session.starting = g_session.abort_start = g_session.composition.streaming = false;
    g_session.ime_active = true;
    g_session.lock.state = 0;
    g_session.recorded_frames = kSampleRate;
    g_session.capture.stops = 0;
    g_host.result_card = {};
    g_target = {};
    g_session.composition.owner = {};
    g_session.composition.owner_session = 0;
    g_during_capture = g_during_recognition = {};
    g_fast_valid = g_route_valid = g_host_accepts_delivery = true;
    g_negotiates_receipts = true;
    g_host_rejects_delivery = false;
    g_before_host_receipt = {};
    g_pipe_attempts = g_pipe_fail_at = g_host_reject_at = g_cancels = g_send_input = g_recognitions = 0;
    g_inserted.clear();
    g_clipboard_copies = 0;
    g_clipboard.clear();
    g_ctrl_v_succeeds = true;
}
void BindOwner()
{
    g_target.editable = true;
    g_target.foreground = 1;
    g_target.focus = 2;
    g_target.client = 3;
    g_target.epoch = 4;
    g_target.focus_token = 5;
    g_session.composition.owner = g_target;
    g_session.composition.owner_session = 1;
    g_session.composition.streaming = true;
}
void RunPending()
{
    EnqueueControlCommand(ControlCommand::Exit);
    ControlLoop();
}
void TestQueuedStopCannotAdoptCancelledSession()
{
    for (auto command : {ControlCommand::Stop, ControlCommand::Toggle})
    {
        Reset();
        BindOwner();
        EnqueueControlCommand(command);
        EnqueueCancelFromUi();
        CHECK(g_session.control.commands.front().session_cookie == 1);
        CHECK(g_session.control.commands.back().session_cookie == 2);
        RunPending();
        WaitForRecognition();
        CHECK(!g_session.recording && g_session.capture.stops == 1);
        CHECK(g_recognitions == 0 && g_host.result_card.shows == 0 && g_pipe_attempts == 0);
        CHECK(g_cancels == 1 && g_session.composition.owner_session == 0);
    }
}
void TestSessionAndLockFences()
{
    Reset();
    g_session.lock.state = 3; // Applied ticket 2 belongs to the cancelled recording.
    EnqueueControlCommand(ControlCommand::Toggle, 2);
    EnqueueCancelFromUi();
    CHECK(g_session.control.commands.front().session_cookie == 1);
    CHECK(g_session.control.commands.front().lock_ticket == 2);
    CHECK(g_session.control.commands.back().session_cookie == 2);
    CHECK(g_session.control.commands.back().lock_ticket == 2);
    RunPending();
    CHECK(!g_session.recording && g_session.capture.stops == 1 && g_recognitions == 0);
    CHECK(g_session.lock.state == 0);

    Reset();
    g_session.id = 3;
    g_session.lock.state = 5; // A newer recording owns applied ticket 4.
    StopRecording(1, 2);
    CancelRecordingForSession(2, 2);
    CHECK(g_session.recording && g_session.lock.state == 5 && g_session.capture.stops == 0);

    g_session.lock.state = 6; // New pending Lock must survive a valid Stop of ticket 2.
    StopRecording(3, 2);
    CHECK(!g_session.recording && g_session.lock.state == 6);
    ApplyLockRequest(6);
    CHECK(g_session.lock.state == 0);
    WaitForRecognition();
}

void TestCancelDuringRecognition()
{
    Reset();
    std::promise<void> entered, release;
    auto started = entered.get_future();
    auto proceed = release.get_future().share();
    g_during_recognition = [&] {
        entered.set_value();
        proceed.wait();
    };
    StopRecording(1);
    const bool running = started.wait_for(std::chrono::seconds(30)) == std::future_status::ready;
    EnqueueCancelFromUi();
    RunPending();
    release.set_value();
    WaitForRecognition();
    CHECK(running && g_recognitions == 1);
    CHECK(g_host.result_card.shows == 0 && g_pipe_attempts == 0);
}
void TestCancelBeforeStopAndQueuedToggles()
{
    Reset();
    EnqueueCancelFromUi();
    EnqueueControlCommand(ControlCommand::Stop);
    RunPending();
    CHECK(!g_session.recording && g_session.capture.stops == 1 && g_recognitions == 0);
    for (auto first : {ControlCommand::Start, ControlCommand::Toggle})
    {
        Reset();
        g_session.recording = false;
        EnqueueControlCommand(first);
        EnqueueControlCommand(ControlCommand::Toggle);
        RunPending();
        WaitForRecognition();
        CHECK(!g_session.recording && g_recognitions == 1 && g_session.capture.stops == 1);
    }
}
void TestFinalTargetCaptureCancellation()
{
    Reset();
    g_during_capture = [] { EnqueueCancelFromUi(); };
    CommitRecognizedText("late", {}, false, {}, 1);
    CHECK(g_host.result_card.shows == 0 && g_pipe_attempts == 0);
    // Even a result that would use the card stays silent once cancelled.
    CommitRecognizedText("late again", {}, false, {}, 1);
    CHECK(g_host.result_card.shows == 0);
}
void TestStaleCancelPreservesNewRecording()
{
    Reset();
    EnqueueControlCommand(ControlCommand::Start);
    EnqueueCancelFromUi();
    RunPending();
    CHECK(g_session.recording && g_session.id == 3 && g_session.composition.owner_session == 3);
    CHECK(g_session.capture.stops == 0 && g_cancels == 0);
}
void TestOwnerCancellationFences()
{
    for (int scenario = 0; scenario != 4; ++scenario)
    {
        Reset();
        BindOwner();
        g_session.recording = false;
        g_session.id = 2; // UI cookie differs from the owner recording.
        if (scenario == 1)
            g_route_valid = false;
        if (scenario == 2)
            ++g_target.focus;
        if (scenario == 3)
            g_during_capture = [] { g_session.composition.owner_session = 3; };
        CancelRecordingForSession(2);
        CHECK(g_cancels == (scenario == 0 ? 1 : 0));
        CHECK(g_session.composition.owner_session == (scenario == 3 ? 3 : 0));
    }
}
void TestTsfPartialDeliveryKeepsFullCard()
{
    Reset();
    BindOwner();
    g_pipe_fail_at = 2;
    const std::string original(220, 'a');
    CommitRecognizedText(original, {}, false, g_target, 1);
    CHECK(g_pipe_attempts == 2 && !g_inserted.empty() && g_inserted.size() < original.size());
    CHECK(g_host.result_card.shows == 1 && g_host.result_card.text == string_to_wstring(original));
    CHECK(g_send_input == 0);
}
void TestTsfOnlyShowsCardWhenHostDoesNotConfirm()
{
    for (int host_result : {0, 1, 2})
    {
        Reset();
        BindOwner();
        const bool host_accepts_delivery = host_result == 1;
        g_host_accepts_delivery = host_accepts_delivery;
        g_host_rejects_delivery = host_result == 2;
        CommitRecognizedText("voice", {}, false, g_target, 1);
        CHECK(g_pipe_attempts == 1);
        CHECK(g_inserted == (host_accepts_delivery ? L"voice" : L""));
        CHECK(g_host.result_card.shows == (host_accepts_delivery ? 0 : 1));
        CHECK(g_host.result_card.text == (host_accepts_delivery ? L"" : L"voice"));
        CHECK(g_send_input == 0);
    }
}

void TestOlderTsfKeepsPipeOnlyBehavior()
{
    Reset();
    BindOwner();
    g_negotiates_receipts = false;
    CommitRecognizedText("voice", {}, false, g_target, 1);
    CHECK(g_pipe_attempts == 1 && g_inserted == L"voice");
    CHECK(g_host.result_card.shows == 0 && g_send_input == 0);
}

void TestAllTsfChunksConfirmedDoesNotShowCard()
{
    Reset();
    BindOwner();
    const std::string original(360, 'a');
    CommitRecognizedText(original, {}, false, g_target, 1);
    CHECK(g_pipe_attempts == 3 && g_inserted == string_to_wstring(original));
    CHECK(g_host.result_card.shows == 0 && g_send_input == 0);
}

void TestReceiptTimeoutDoesNotShowStaleCard()
{
    Reset();
    BindOwner();
    g_host_accepts_delivery = false;
    g_before_host_receipt = [] { ++g_session.id; };
    CommitRecognizedText("voice", {}, false, g_target, 1);
    CHECK(g_host.result_card.shows == 0);
}

void TestRejectedChunkStopsLaterChunks()
{
    Reset();
    BindOwner();
    g_host_reject_at = 1;
    const std::string original(360, 'a');
    CommitRecognizedText(original, {}, false, g_target, 1);
    // A later chunk must never land after the first one was refused, or the
    // field would hold the text with its beginning missing.
    CHECK(g_pipe_attempts == 1 && g_inserted.empty());
    CHECK(g_host.result_card.shows == 1 && g_host.result_card.text == string_to_wstring(original));
}

void TestCancelBetweenChunksStopsDelivery()
{
    Reset();
    BindOwner();
    g_before_host_receipt = [] { ++g_session.id; };
    const std::string original(360, 'a');
    CommitRecognizedText(original, {}, false, g_target, 1);
    CHECK(g_pipe_attempts == 1 && g_host.result_card.shows == 0);
}

void TestAbandonSettlesOnlyThatClient()
{
    VoiceInput::VoiceInsertReceipts tracker;
    const auto other = tracker.Begin(8, 1);
    // Settled at once: a long timeout must not be run out.
    auto shortest = std::chrono::steady_clock::duration::max();
    for (int attempt = 0; attempt < 5 && shortest >= std::chrono::seconds(5); ++attempt)
    {
        const auto mine = tracker.Begin(7, 1);
        tracker.Abandon(7);
        const auto started = std::chrono::steady_clock::now();
        CHECK(!tracker.Wait(mine, std::chrono::seconds(10)));
        shortest = (std::min)(shortest, std::chrono::steady_clock::now() - started);
    }
    CHECK(shortest < std::chrono::seconds(5));
    tracker.Record(8, other, true);
    CHECK(tracker.Wait(other, std::chrono::milliseconds(0)));
}

void TestReceiptTrackingIsClientAndChunkSpecific()
{
    VoiceInput::VoiceInsertReceipts tracker;
    const auto first = tracker.Begin(7, 2);
    tracker.Record(7, first + 1, true);
    tracker.Record(7, first + 1, true);
    tracker.Record(8, first, true);
    CHECK(!tracker.Wait(first, std::chrono::milliseconds(0)));
    const auto second = tracker.Begin(7, 2);
    tracker.Record(7, first, true);
    tracker.Record(7, second + 1, true);
    tracker.Record(7, second, true);
    CHECK(tracker.Wait(second, std::chrono::milliseconds(0)));
}

void TestCopyToClipboardAccompaniesTheCommit()
{
    VoiceInputConfig config;
    Reset();
    BindOwner();
    CommitRecognizedText("voice", config, false, g_target, 1);
    CHECK(g_inserted == L"voice" && g_clipboard_copies == 0);

    config.copy_to_clipboard = true;
    Reset();
    BindOwner();
    CommitRecognizedText("voice", config, false, g_target, 1);
    CHECK(g_inserted == L"voice" && g_clipboard_copies == 1 && g_clipboard == L"voice");

    // 没有可输入的目标时文字留在结果卡片，剪贴板里同样要有。
    Reset();
    CommitRecognizedText("voice", config, false, {}, 1);
    CHECK(g_host.result_card.shows == 1 && g_clipboard_copies == 1 && g_clipboard == L"voice");

    // 已取消的录音不碰剪贴板。
    Reset();
    g_during_capture = [] { EnqueueCancelFromUi(); };
    CommitRecognizedText("late", config, false, {}, 1);
    CHECK(g_clipboard_copies == 0);

    config.commit_mode = "ctrl_v";
    for (const bool pasted : {true, false})
    {
        Reset();
        BindOwner();
        g_ctrl_v_succeeds = pasted;
        CommitRecognizedText("voice", config, false, g_target, 1);
        CHECK(g_clipboard_copies == (pasted ? 0 : 1));
        CHECK(g_host.result_card.shows == (pasted ? 0 : 1));
    }
}

int main()
{
    try
    {
        TestQueuedStopCannotAdoptCancelledSession();
        TestSessionAndLockFences();
        TestCancelDuringRecognition();
        TestCancelBeforeStopAndQueuedToggles();
        TestFinalTargetCaptureCancellation();
        TestStaleCancelPreservesNewRecording();
        TestOwnerCancellationFences();
        TestTsfPartialDeliveryKeepsFullCard();
        TestTsfOnlyShowsCardWhenHostDoesNotConfirm();
        TestOlderTsfKeepsPipeOnlyBehavior();
        TestAllTsfChunksConfirmedDoesNotShowCard();
        TestReceiptTimeoutDoesNotShowStaleCard();
        TestReceiptTrackingIsClientAndChunkSpecific();
        TestRejectedChunkStopsLaterChunks();
        TestCancelBetweenChunksStopsDelivery();
        TestAbandonSettlesOnlyThatClient();
        TestCopyToClipboardAccompaniesTheCommit();
        std::cout << "PASS voice service cancellation, owner and delivery regressions\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
}
