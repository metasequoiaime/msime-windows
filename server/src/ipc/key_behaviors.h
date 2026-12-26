#pragma once

#include "ipc/candidate_choice.h"
#include "ipc/top_commit_hide_ledger.h"
#include "log/candidate_diag_log.h"
#include "typing/key_event.h"
#include "typing/key_meaning.h"
#include "typing/key_request.h"
#include "typing/key_snapshot.h"
#include "typing/typing_session.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <variant>

namespace event_listener_detail
{
// 不属于当前候选列表的文字的输出形式：繁体字符集下做简转繁，日语方案原样输出。这类文字有只有一条译义时
// 直接上屏的那条译义、AI 上下文、按键原串。当前候选列表里的某条候选（含译文页上列出的译义）不要用它，
// 用 CandidateOutputText；造词前缀用 creating_word.prefix_text。
std::string CandidateTextForOutput(const std::string &text);
// 按键动作依据的页与界面动作的目标词，规则见 ipc/candidate_choice.h。
FanyImeIpc::ActingPage ActingCandidatePage();
} // namespace event_listener_detail

namespace FanyNamedPipe
{
// event_listener.cpp
bool SendUiLessCompositionToClient(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id);

struct Reply
{
    typing::KeyReply reply;
    std::optional<std::wstring> text = std::nullopt;
    std::function<void()> then = {};
};

struct UiLessPage
{
    std::function<void()> then = {};
};

struct NoReply
{
    template <std::size_t N> explicit NoReply(const char (&literal)[N]) : reason(literal)
    {
    }

    const char *reason;
};

using KeyOutcome = std::variant<Reply, UiLessPage, NoReply>;

// 按键延迟必须用高精度单调时钟。GetTickCount64 每个系统 tick 才前进一次（约 15.6 ms），
// 分辨不出 8 ms 阈值以下的差异。steady_clock 在 Windows 上走 QPC。
using KeyLatencyClock = std::chrono::steady_clock;
inline constexpr double kSlowStageThresholdMs = 8.0;

inline double ElapsedMilliseconds(KeyLatencyClock::time_point start,
                                  KeyLatencyClock::time_point end = KeyLatencyClock::now())
{
    return std::chrono::duration<double, std::milli>(end - start).count();
}

// HandleImeKey 的分段计时打点：构造记起点，Stop() 或析构时耗时 >=8ms 才打一条
// stage=handle-<sub> 分段日志（阈值、字段集与 ScopedServerKeyLatency 一致）。部分调用点
// 落在 if 条件里，RAII 作用域包不住条件求值，那些点用 Stop() 显式收口；Stop() 只生效
// 一次，之后析构不再打点。红线：行内仅 stage 名/request_id/client/epoch/elapsed_ms，
// 不得出现按键、候选词、预编辑或提交文本。
struct ScopedKeyStage
{
    ScopedKeyStage(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id, const wchar_t *stage)
        : client_id_(client_id), activation_epoch_(activation_epoch), request_id_(request_id), stage_(stage)
    {
    }

    ~ScopedKeyStage()
    {
        Stop();
    }

    ScopedKeyStage(const ScopedKeyStage &) = delete;
    ScopedKeyStage &operator=(const ScopedKeyStage &) = delete;

    void Stop()
    {
        if (!stopped_)
        {
            stopped_ = true;
            const double elapsed_ms = ElapsedMilliseconds(started_at_);
            if (elapsed_ms >= kSlowStageThresholdMs)
            {
                DIAG_LOGF(L"[key-latency] side=server stage={} request={} client={} epoch={} elapsed_ms={:.3f}", stage_,
                          request_id_, client_id_, activation_epoch_, elapsed_ms);
            }
        }
    }

    uint64_t client_id_;
    uint64_t activation_epoch_;
    uint64_t request_id_;
    const wchar_t *stage_;
    KeyLatencyClock::time_point started_at_ = KeyLatencyClock::now();
    bool stopped_ = false;
};

struct KeyOrigin
{
    uint64_t client_id;
    uint64_t activation_epoch;
    uint64_t request_id;
};

struct SettleScope
{
    const typing::KeyRequest &request;
    const KeyOrigin &origin;
    typing::TypingSession &session;
    FanyImeIpc::TopCommitHideLedger &top_commit_hides;
    typing::KeyProgress &progress;
};

struct EditedComposition
{
    bool composition_restored = false;
    bool retreat_shape_before_key = false;
};

using KeyRule = std::optional<typing::KeyMeaning> (*)(const typing::KeyRequest &, const typing::KeySnapshot &);

struct KeySettle
{
    bool (*applies)(const typing::KeyRequest &, const typing::KeySnapshot &);
    void (*apply)(SettleScope &);
};

using KeyStep = std::variant<KeyRule, KeySettle>;

typing::KeyMeaning InterpretKey(const typing::KeyRequest &request, typing::KeySnapshot &snapshot,
                                const std::function<void(const KeySettle &, typing::KeySnapshot &)> &settle);

void LeaveSubPage(SettleScope &scope);
void PrepareJapaneseCandidatePage(SettleScope &scope);
void DropBracketList(SettleScope &scope);
void NormalizeRModeCaret(SettleScope &scope);

KeyOutcome Perform(const typing::SwitchLanguage &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session);
KeyOutcome Perform(const typing::ToggleEnglish &meaning, const typing::KeyRequest &request);
KeyOutcome Perform(const typing::ToggleCharacterSet &meaning, const typing::KeyRequest &request);
KeyOutcome Perform(const typing::LookUpHighlighted &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   const typing::CandidateList &list);
KeyOutcome Perform(const typing::CommitGloss &meaning, const typing::KeyRequest &request,
                   typing::TypingSession &session);
KeyOutcome Perform(const typing::EditKana &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session);
KeyOutcome Perform(const typing::StartBracketList &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session);
KeyOutcome Perform(const typing::CommitText &meaning, const typing::KeyRequest &request);
KeyOutcome Perform(const typing::CommitHighlighted &meaning, const typing::KeyRequest &request,
                   const typing::TypingSession &session);
KeyOutcome Perform(const typing::Decline &meaning, const typing::KeyRequest &request, typing::Composition &composition);
KeyOutcome Perform(const typing::CommitPunctuation &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session);
KeyOutcome Perform(const typing::CommitZhuyin &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session);
KeyOutcome Perform(const typing::SelectZhuyin &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session);
KeyOutcome Perform(const typing::FeedZhuyin &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session);
KeyOutcome Perform(const typing::CancelCreatingWord &meaning, const typing::KeyRequest &request,
                   typing::TypingSession &session);
KeyOutcome Perform(const typing::ResetComposition &meaning, const typing::KeyRequest &request);
KeyOutcome Perform(const typing::Select &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session, FanyImeIpc::TopCommitHideLedger &top_commit_hides);
KeyOutcome Perform(const typing::Edit &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session, FanyImeIpc::TopCommitHideLedger &top_commit_hides);
KeyOutcome Perform(const typing::Browse &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session, FanyImeIpc::TopCommitHideLedger &top_commit_hides);
KeyOutcome Perform(const typing::AppendSymbol &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session, FanyImeIpc::TopCommitHideLedger &top_commit_hides);
KeyOutcome Perform(const typing::ForwardToEngine &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session, FanyImeIpc::TopCommitHideLedger &top_commit_hides);

bool PushCommitAndContinue(const KeyOrigin &origin, std::size_t consumed, const std::wstring &text,
                           FanyImeIpc::TopCommitHideLedger *hide_ledger);
std::optional<KeyOutcome> AutoCommitUniqueWubiCode(const KeyOrigin &origin, typing::TypingSession &session,
                                                   FanyImeIpc::TopCommitHideLedger &top_commit_hides);
std::optional<KeyOutcome> TopCommitWubiCode(char letter, const KeyOrigin &origin, typing::TypingSession &session,
                                            FanyImeIpc::TopCommitHideLedger &top_commit_hides);
std::optional<KeyOutcome> FinishKeystroke(const typing::KeystrokeTail &tail, const KeyOrigin &origin,
                                          typing::TypingSession &session,
                                          FanyImeIpc::TopCommitHideLedger &top_commit_hides,
                                          const EditedComposition &edited = {});
void PublishCaretMove(const KeyOrigin &origin, typing::TypingSession &session, bool client_supports_restore);

typing::KeySnapshot TakeKeySnapshot(const typing::TypingSession &session, const typing::KeyRequest &request,
                                    bool ask_paging_helpcode = false, const typing::KeyProgress &progress = {});
bool ApplyCompositionChange(const typing::CompositionChange &change, const typing::KeyRequest &request,
                            typing::TypingSession &session, bool client_supports_restore);
void PublishRestoredCompositionCandidates(uint64_t client_id, uint64_t activation_epoch);
} // namespace FanyNamedPipe
