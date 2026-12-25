#pragma once

#include "ipc/async_request_origin.h"
#include "ipc/candidate_rescore_budget.h"

#include <array>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace typing
{
enum class Source
{
    Cloud,
    Ai,
    JevPick,
    JevRefresh,
    English,
    Mixed,
    Gloss,
    PhoneticRepaint,
    Rescore,
    IdleRequery,
};

enum class Verdict
{
    Accept,
    Disabled,
    StaleRequest,
    NoEngineQuery,
    NoSession,
    SubPageOpen,
    UserSelecting,
    HighlightMoved,
    CreatingWord,
    InputChanged,
    EmptyCandidate,
    EmptyList,
    UnsupportedScheme,
    IncompletePinyin,
    HelpcodeActive,
    EnglishMode,
    NotDedicatedEnglish,
    UiLess,
    NothingRequested,
    NothingFound,
    OwnerGone,
};

struct LateContext
{
    bool enabled = false;
    bool backend_current = false;
    bool has_session = false;
    bool sub_page_open = true;
    bool user_selecting = true;
    bool highlight_moved = true;
    bool creating_word = true;
    bool input_matches = false;
    bool candidate_empty = true;
    bool list_empty = true;
    bool has_engine_query = false;
    bool supported_scheme = false;
    bool complete_pinyin = false;
    bool helpcode_active = true;
    bool english_mode = true;
    bool dedicated_english = false;
    bool ui_less = true;
    bool translations_requested = false;
    bool found_any = false;
    bool owner_current = false;
};

struct RequestStamp
{
    std::string input;
    std::uint64_t generation = 0;
};

// 会向后台模块发请求、因而有请求记录的来源。
enum class Requester
{
    Cloud,
    Ai,
    English,
    Mixed,
};

class LateResults
{
  public:
    std::uint64_t Issue(Requester requester, std::optional<FanyImeIpc::AsyncRequestOrigin> request,
                        const std::function<void(std::uint64_t)> &start);
    std::uint64_t IssueComposedUnderLock(Requester requester,
                                         const std::function<std::optional<FanyImeIpc::AsyncRequestOrigin>()> &compose,
                                         const std::function<void(std::uint64_t)> &start);
    FanyImeIpc::AsyncRequestOrigin Find(Requester requester, const std::string &input, std::uint64_t generation) const;

    // 判断表各行里的先后只决定报哪个原因，不影响收不收。
    Verdict Judge(Source source, const LateContext &context) const;
    Verdict Judge(Source source, const RequestStamp &stamp, const LateContext &context) const;

    // Dedicated English queries (English mode, Y mode) publish a placeholder page
    // while the dictionary lookup is in flight: empty in English mode, the bare
    // typed word in Y mode (see PrepareCandidateList). Painting it collapsed the
    // card to one row, and ApplyEnglishCandidates grew it back a moment later — a
    // height flash on every keystroke. The English worker answers every non-empty
    // input (no match becomes the raw fallback) and that answer requests its own
    // show, so the placeholder is never worth painting. Set by PrepareCandidateList
    // for each dedicated query, cleared when its answer is applied.
    void ExpectEnglishAnswer(bool expected);
    bool ShouldHoldShow(bool creating_word, bool sub_page_open) const;

    // 同一输入的重排回包会连着来：每次都在任务线程上重算整页，但第一页通常两三批就定了。给每个输入一个
    // 上限，超出的批次只让引擎缓存变新，下一键自然读到；组合边界（提交/隐藏）要重置，避免同一串重新输入
    // 时继承上一段用掉的额度。
    bool TryAcquireRescore(const std::string &input);
    void ResetRescoreBudget();
    int RescoreRequests() const;

  private:
    static constexpr std::size_t kRequesters = static_cast<std::size_t>(Requester::Mixed) + 1;

    struct Request
    {
        std::uint64_t generation = 0;
        FanyImeIpc::AsyncRequestOrigin origin;
    };

    bool Refuses(Verdict reason, Source source, const RequestStamp &stamp, const LateContext &context) const;

    mutable std::mutex mutex_;
    std::array<Request, kRequesters> requests_;
    bool english_answer_pending_ = false;
    FanyImeIpc::RescoreRequeryBudget rescore_budget_;
};

struct IdleRequeryActions
{
    std::function<LateContext()> context;
    std::function<void()> restore_configuration;
    std::function<void()> requery;
};

// 停手到点的那次重查：打字中什么都不做；不收时只在有会话时放回效果档。
void RunIdleRequery(const LateResults &late, bool typing_in_progress, const IdleRequeryActions &actions);
} // namespace typing
