#include "typing/late_results.h"
#include "tests/includes/test_framework.h"

#include <chrono>
#include <future>
#include <set>
#include <string>
#include <utility>

namespace
{
using typing::LateContext;
using typing::LateResults;
using typing::Requester;
using typing::Source;
using typing::Verdict;

constexpr Source kSources[] = {Source::Cloud,   Source::Ai,         Source::JevPick, Source::JevRefresh,
                               Source::English, Source::Mixed,      Source::Gloss,   Source::PhoneticRepaint,
                               Source::Rescore, Source::IdleRequery};

FanyImeIpc::AsyncRequestOrigin Request(const std::string &input)
{
    return {1001, 7, 0, input};
}

std::uint64_t Issue(LateResults &late, Requester requester, const std::string &input)
{
    return late.Issue(requester, Request(input), [](std::uint64_t) {});
}

// 要靠请求记录判收的来源发一次请求；其余来源用不到代次。
typing::RequestStamp Stamp(LateResults &late, Source source)
{
    if (source != Source::Cloud && source != Source::Ai && source != Source::JevRefresh)
        return {"nihao", 0};
    return {"nihao", Issue(late, source == Source::Cloud ? Requester::Cloud : Requester::Ai, "nihao")};
}

struct Field
{
    Verdict reason;
    bool LateContext::*member;
    bool passing;
};

const Field kFields[] = {
    {Verdict::Disabled, &LateContext::enabled, true},
    {Verdict::NoEngineQuery, &LateContext::has_engine_query, true},
    {Verdict::NoSession, &LateContext::has_session, true},
    {Verdict::SubPageOpen, &LateContext::sub_page_open, false},
    {Verdict::UserSelecting, &LateContext::user_selecting, false},
    {Verdict::HighlightMoved, &LateContext::highlight_moved, false},
    {Verdict::CreatingWord, &LateContext::creating_word, false},
    {Verdict::InputChanged, &LateContext::input_matches, true},
    {Verdict::EmptyCandidate, &LateContext::candidate_empty, false},
    {Verdict::EmptyList, &LateContext::list_empty, false},
    {Verdict::UnsupportedScheme, &LateContext::supported_scheme, true},
    {Verdict::IncompletePinyin, &LateContext::complete_pinyin, true},
    {Verdict::HelpcodeActive, &LateContext::helpcode_active, false},
    {Verdict::EnglishMode, &LateContext::english_mode, false},
    {Verdict::NotDedicatedEnglish, &LateContext::dedicated_english, true},
    {Verdict::UiLess, &LateContext::ui_less, false},
    {Verdict::NothingRequested, &LateContext::translations_requested, true},
    {Verdict::NothingFound, &LateContext::found_any, true},
    {Verdict::OwnerGone, &LateContext::owner_current, true},
    {Verdict::StaleRequest, &LateContext::backend_current, true},
};

LateContext Passing()
{
    LateContext context;
    for (const Field &field : kFields)
        context.*field.member = field.passing;
    return context;
}
} // namespace

TEST_CASE(late_results_candidates_are_refused_once_the_list_has_moved_on)
{
    const std::set<Verdict> movedOn{Verdict::InputChanged, Verdict::UserSelecting, Verdict::SubPageOpen,
                                    Verdict::CreatingWord, Verdict::NoSession};
    for (const Source source : {Source::Cloud, Source::Ai, Source::English, Source::Mixed})
    {
        LateResults late;
        const typing::RequestStamp stamp = Stamp(late, source);
        REQUIRE(late.Judge(source, stamp, Passing()) == Verdict::Accept);
        for (const Field &field : kFields)
        {
            LateContext context = Passing();
            context.*field.member = !field.passing;
            if (movedOn.count(field.reason) != 0)
                REQUIRE(late.Judge(source, stamp, context) != Verdict::Accept);
        }
    }
}

TEST_CASE(late_results_drop_answers_that_arrive_late_or_out_of_order)
{
    LateResults late;
    for (const auto &[requester, source] :
         {std::pair{Requester::Cloud, Source::Cloud}, std::pair{Requester::Ai, Source::Ai}})
    {
        const typing::RequestStamp first{"ni", Issue(late, requester, "ni")};
        const typing::RequestStamp second{"nihao", Issue(late, requester, "nihao")};
        REQUIRE(late.Judge(source, first, Passing()) == Verdict::StaleRequest);
        REQUIRE(late.Judge(source, second, Passing()) == Verdict::Accept);
        const typing::RequestStamp again{"ni", Issue(late, requester, "ni")};
        REQUIRE(late.Judge(source, first, Passing()) == Verdict::StaleRequest);
        REQUIRE(late.Judge(source, again, Passing()) == Verdict::Accept);

        std::uint64_t handed = 0;
        const auto cleared =
            late.Issue(requester, std::nullopt, [&](std::uint64_t generation) { handed = generation; });
        REQUIRE_EQ(handed, cleared);
        REQUIRE_EQ(cleared, again.generation + 1);
        REQUIRE(late.Judge(source, again, Passing()) == Verdict::StaleRequest);
        REQUIRE_EQ(late.Find(requester, "", cleared).client_id, 0u);
    }
    const auto english = Issue(late, Requester::English, "tes");
    REQUIRE_EQ(late.Find(Requester::English, "tes", english).client_id, 1001u);
    REQUIRE_EQ(late.Find(Requester::Mixed, "tes", english).client_id, 0u);
}

TEST_CASE(late_results_hold_the_show_and_ignore_the_highlight_while_english_is_pending)
{
    LateResults late;
    LateContext selecting = Passing();
    selecting.user_selecting = true;
    REQUIRE(!late.ShouldHoldShow(false, false));
    late.ExpectEnglishAnswer(true);
    REQUIRE(late.ShouldHoldShow(false, false));
    REQUIRE(!late.ShouldHoldShow(true, false));
    REQUIRE(!late.ShouldHoldShow(false, true));
    REQUIRE(late.Judge(Source::English, selecting) == Verdict::Accept);
    REQUIRE(late.Judge(Source::Mixed, selecting) == Verdict::UserSelecting);
    late.ExpectEnglishAnswer(false);
    REQUIRE(!late.ShouldHoldShow(false, false));
    REQUIRE(late.Judge(Source::English, selecting) == Verdict::UserSelecting);
}

TEST_CASE(late_results_a_field_nobody_filled_in_refuses)
{
    for (const Field &field : kFields)
        REQUIRE_EQ(LateContext{}.*field.member, !field.passing);
    for (const Source source : kSources)
    {
        LateResults late;
        const typing::RequestStamp stamp = Stamp(late, source);
        REQUIRE(late.Judge(source, stamp, LateContext{}) != Verdict::Accept);
    }
}

TEST_CASE(late_results_an_answer_asked_about_while_the_backend_starts_finds_the_new_record)
{
    LateResults late;
    std::future<std::uint64_t> asked;
    late.Issue(Requester::Ai, Request("nihao"), [&](std::uint64_t generation) {
        asked = std::async(std::launch::async,
                           [&late, generation] { return late.Find(Requester::Ai, "nihao", generation).client_id; });
        asked.wait_for(std::chrono::milliseconds(100));
    });
    REQUIRE_EQ(asked.get(), 1001u);
}

TEST_CASE(late_results_idle_requery_does_nothing_while_typing_and_restores_only_a_live_session)
{
    LateResults late;
    LateContext state = Passing();
    int asked = 0;
    int restored = 0;
    int requeried = 0;
    typing::IdleRequeryActions actions;
    actions.context = [&] {
        ++asked;
        return state;
    };
    actions.restore_configuration = [&] { ++restored; };
    actions.requery = [&] { ++requeried; };

    state.sub_page_open = true;
    typing::RunIdleRequery(late, true, actions);
    REQUIRE_EQ(asked + restored + requeried, 0);
    typing::RunIdleRequery(late, false, actions);
    REQUIRE_EQ(restored, 1);
    REQUIRE_EQ(requeried, 0);

    state = Passing();
    state.has_session = false;
    typing::RunIdleRequery(late, false, actions);
    REQUIRE_EQ(restored, 1);
    REQUIRE_EQ(requeried, 0);

    state = Passing();
    typing::RunIdleRequery(late, false, actions);
    REQUIRE_EQ(restored, 1);
    REQUIRE_EQ(requeried, 1);
}
