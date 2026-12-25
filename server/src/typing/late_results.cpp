#include "typing/late_results.h"

#include <utility>

namespace typing
{
namespace
{
using V = Verdict;

constexpr Verdict kCloud[] = {V::Disabled,       V::StaleRequest, V::NoSession,    V::SubPageOpen, V::UserSelecting,
                              V::EmptyCandidate, V::CreatingWord, V::InputChanged, V::EmptyList,   V::NoEngineQuery};
constexpr Verdict kAi[] = {V::NoEngineQuery, V::StaleRequest,      V::Disabled,         V::EmptyCandidate,
                           V::NoSession,     V::UnsupportedScheme, V::IncompletePinyin, V::HelpcodeActive,
                           V::CreatingWord,  V::InputChanged,      V::SubPageOpen,      V::UserSelecting};
constexpr Verdict kJevPick[] = {V::InputChanged, V::HighlightMoved};
constexpr Verdict kJevRefresh[] = {V::Disabled,  V::NoSession,     V::StaleRequest,
                                   V::OwnerGone, V::NoEngineQuery, V::InputChanged};
constexpr Verdict kEnglish[] = {V::NotDedicatedEnglish, V::StaleRequest, V::NoSession,    V::InputChanged,
                                V::CreatingWord,        V::SubPageOpen,  V::UserSelecting};
constexpr Verdict kMixed[] = {V::Disabled,      V::StaleRequest,      V::NoSession,    V::EnglishMode, V::SubPageOpen,
                              V::UserSelecting, V::UnsupportedScheme, V::InputChanged, V::CreatingWord};
constexpr Verdict kGloss[] = {V::StaleRequest,     V::Disabled,    V::UiLess,
                              V::NothingRequested, V::SubPageOpen, V::UnsupportedScheme};
constexpr Verdict kPhoneticRepaint[] = {V::NothingFound, V::NoSession, V::EmptyList, V::UiLess, V::SubPageOpen};
constexpr Verdict kRescore[] = {V::NoSession,    V::SubPageOpen, V::UserSelecting,
                                V::CreatingWord, V::EmptyList,   V::OwnerGone};
constexpr Verdict kIdleRequery[] = {V::NoSession,     V::EnglishMode,  V::UnsupportedScheme, V::SubPageOpen,
                                    V::UserSelecting, V::CreatingWord, V::EmptyList,         V::OwnerGone};

struct Checks
{
    const Verdict *first = nullptr;
    std::size_t count = 0;

    template <std::size_t N> static Checks Of(const Verdict (&row)[N])
    {
        return {row, N};
    }
    const Verdict *begin() const
    {
        return first;
    }
    const Verdict *end() const
    {
        return first + count;
    }
};

Checks ChecksFor(Source source)
{
    switch (source)
    {
    case Source::Cloud:
        return Checks::Of(kCloud);
    case Source::Ai:
        return Checks::Of(kAi);
    case Source::JevPick:
        return Checks::Of(kJevPick);
    case Source::JevRefresh:
        return Checks::Of(kJevRefresh);
    case Source::English:
        return Checks::Of(kEnglish);
    case Source::Mixed:
        return Checks::Of(kMixed);
    case Source::Gloss:
        return Checks::Of(kGloss);
    case Source::PhoneticRepaint:
        return Checks::Of(kPhoneticRepaint);
    case Source::Rescore:
        return Checks::Of(kRescore);
    case Source::IdleRequery:
        return Checks::Of(kIdleRequery);
    }
    return {};
}

std::size_t Slot(Requester requester)
{
    return static_cast<std::size_t>(requester);
}

std::optional<Requester> RecordedRequester(Source source)
{
    if (source == Source::Cloud)
        return Requester::Cloud;
    if (source == Source::Ai || source == Source::JevRefresh)
        return Requester::Ai;
    return std::nullopt;
}
} // namespace

std::uint64_t LateResults::Issue(Requester requester, std::optional<FanyImeIpc::AsyncRequestOrigin> request,
                                 const std::function<void(std::uint64_t)> &start)
{
    return IssueComposedUnderLock(requester, [&] { return std::move(request); }, start);
}

std::uint64_t LateResults::IssueComposedUnderLock(
    Requester requester, const std::function<std::optional<FanyImeIpc::AsyncRequestOrigin>()> &compose,
    const std::function<void(std::uint64_t)> &start)
{
    std::lock_guard lock(mutex_);
    std::optional<FanyImeIpc::AsyncRequestOrigin> request = compose();
    Request &record = requests_[Slot(requester)];
    ++record.generation;
    start(record.generation);
    record.origin = request ? std::move(*request) : FanyImeIpc::AsyncRequestOrigin{};
    if (request)
        record.origin.generation = record.generation;
    return record.generation;
}

FanyImeIpc::AsyncRequestOrigin LateResults::Find(Requester requester, const std::string &input,
                                                 std::uint64_t generation) const
{
    std::lock_guard lock(mutex_);
    const Request &record = requests_[Slot(requester)];
    if (record.origin.matches(input, generation))
        return record.origin;
    return {};
}

Verdict LateResults::Judge(Source source, const LateContext &context) const
{
    return Judge(source, {}, context);
}

Verdict LateResults::Judge(Source source, const RequestStamp &stamp, const LateContext &context) const
{
    for (const Verdict reason : ChecksFor(source))
    {
        if (Refuses(reason, source, stamp, context))
            return reason;
    }
    return Verdict::Accept;
}

bool LateResults::Refuses(Verdict reason, Source source, const RequestStamp &stamp, const LateContext &context) const
{
    switch (reason)
    {
    case Verdict::Accept:
        return false;
    case Verdict::Disabled:
        return !context.enabled;
    case Verdict::StaleRequest:
        if (const auto requester = RecordedRequester(source))
            return Find(*requester, stamp.input, stamp.generation).client_id == 0;
        return !context.backend_current;
    case Verdict::NoEngineQuery:
        return !context.has_engine_query;
    case Verdict::NoSession:
        return !context.has_session;
    case Verdict::SubPageOpen:
        return context.sub_page_open;
    case Verdict::UserSelecting:
        return context.user_selecting && !(source == Source::English && english_answer_pending_);
    case Verdict::HighlightMoved:
        return context.highlight_moved;
    case Verdict::CreatingWord:
        return context.creating_word;
    case Verdict::InputChanged:
        return !context.input_matches;
    case Verdict::EmptyCandidate:
        return context.candidate_empty;
    case Verdict::EmptyList:
        return context.list_empty;
    case Verdict::UnsupportedScheme:
        return !context.supported_scheme;
    case Verdict::IncompletePinyin:
        return !context.complete_pinyin;
    case Verdict::HelpcodeActive:
        return context.helpcode_active;
    case Verdict::EnglishMode:
        return context.english_mode;
    case Verdict::NotDedicatedEnglish:
        return !context.dedicated_english;
    case Verdict::UiLess:
        return context.ui_less;
    case Verdict::NothingRequested:
        return !context.translations_requested;
    case Verdict::NothingFound:
        return !context.found_any;
    case Verdict::OwnerGone:
        return !context.owner_current;
    }
    return false;
}

void LateResults::ExpectEnglishAnswer(bool expected)
{
    english_answer_pending_ = expected;
}

bool LateResults::ShouldHoldShow(bool creating_word, bool sub_page_open) const
{
    return english_answer_pending_ && !creating_word && !sub_page_open;
}

bool LateResults::TryAcquireRescore(const std::string &input)
{
    return rescore_budget_.TryAcquire(input);
}

void LateResults::ResetRescoreBudget()
{
    rescore_budget_.Reset();
}

int LateResults::RescoreRequests() const
{
    return rescore_budget_.count();
}

void RunIdleRequery(const LateResults &late, bool typing_in_progress, const IdleRequeryActions &actions)
{
    if (typing_in_progress)
        return;
    const LateContext context = actions.context();
    if (late.Judge(Source::IdleRequery, context) == Verdict::Accept)
    {
        actions.requery();
        return;
    }
    // 重查被跳过时效果档必须放回来，否则这条组合剩下的展开/翻页查询都按打字中的
    // 配置走，停手后整句候选依然不出现。
    if (context.has_session)
        actions.restore_configuration();
}
} // namespace typing
