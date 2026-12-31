#include "ipc/candidate_state_reply.h"
#include "tests/includes/test_framework.h"

TEST_CASE(candidate_state_reply_carries_the_page_the_highlight_and_the_input)
{
    typing::CompositionView composition;
    composition.raw_input_with_cases = "nihao";
    composition.segmented_pinyin = "ni'hao";
    composition.caret_position = 5;
    Global::CandidatePageSnapshot page;
    page.page_words = {L"你好", L"a,\"b\""};
    page.page_views = {{"你好", "(nh)", " 🤖", "hello", true}, {"a,\"b\"", "", "", "", false}};
    page.selected_index_in_page = 1;
    page.page_index = 2;
    page.page_count = 9;
    page.has_next_page = true;
    page.generation = 7;
    const auto reply = nlohmann::json::parse(FanyImeIpc::BuildCandidateStateReply(
        {composition, page, FanyImeIpc::WindowPhase::Shown, 6, (std::uint64_t{4321} << 32) | 9, 4 | 1, false}));
    REQUIRE(reply.at("visible") == true);
    REQUIRE(reply.at("phase") == "shown");
    REQUIRE(reply.at("generation") == 7);
    REQUIRE(reply.at("painted_generation") == 6);
    REQUIRE(reply.at("client_pid") == 4321);
    REQUIRE(reply.at("raw") == "nihao");
    REQUIRE(reply.at("segmented") == "ni'hao");
    REQUIRE(reply.at("selected") == 1);
    REQUIRE(reply.at("page") == 2);
    REQUIRE(reply.at("has_next_page") == true);
    REQUIRE_EQ(reply.at("candidates").size(), std::size_t{2});
    REQUIRE(reply.at("candidates")[0].at("text") == "你好");
    REQUIRE(reply.at("candidates")[0].at("translation") == "hello");
    REQUIRE(reply.at("candidates")[0].at("fixed") == true);
    REQUIRE(reply.at("candidates")[1].at("text") == "a,\"b\"");
    REQUIRE(reply.at("mode").at("ime_open") == true);
    REQUIRE(reply.at("mode").at("full_width") == false);
    REQUIRE(reply.at("mode").at("native_punctuation") == true);
}

TEST_CASE(candidate_state_reply_is_empty_after_hiding_and_survives_broken_utf8)
{
    typing::CompositionView composition;
    Global::CandidatePageSnapshot page;
    const auto hidden = nlohmann::json::parse(
        FanyImeIpc::BuildCandidateStateReply({composition, page, FanyImeIpc::WindowPhase::Hidden}));
    REQUIRE(hidden.at("visible") == false);
    REQUIRE(hidden.at("candidates").empty());
    REQUIRE(hidden.at("mode").is_null());

    composition.raw_input_with_cases = "\xff";
    REQUIRE(nlohmann::json::accept(
        FanyImeIpc::BuildCandidateStateReply({composition, page, FanyImeIpc::WindowPhase::Hidden})));
}