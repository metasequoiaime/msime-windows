#include "ipc/ai_context_policy.h"
#include "typing/input_history.h"
#include "tests/includes/test_framework.h"

#include <string>

TEST_CASE(input_history_never_records_what_is_committed_in_a_sensitive_field)
{
    typing::InputHistory history;
    history.OnFocus(1, 1, true);
    REQUIRE(history.SensitiveField());
    REQUIRE(!history.Append("hunter2"));
    REQUIRE(history.Text().empty());
    history.OnFocus(1, 1, false);
    REQUIRE(history.Append("ni"));
    history.OnFocus(1, 1, true);
    REQUIRE(!history.Append("hunter2"));
    REQUIRE_EQ(history.Text(), std::string("ni"));
}

TEST_CASE(input_history_keeps_only_the_bounded_tail)
{
    typing::InputHistory history;
    history.OnFocus(1, 1, false);
    history.Append(std::string(4000, 'a'));
    REQUIRE(history.Text().size() <= FanyImeIpc::kAiContextMaxBytes);
}

TEST_CASE(input_history_is_cleared_when_the_focus_moves)
{
    typing::InputHistory history;
    REQUIRE(!history.OnFocus(1, 1, false));
    history.Append("ni");
    REQUIRE(!history.OnFocus(1, 1, false));
    REQUIRE_EQ(history.Text(), std::string("ni"));
    REQUIRE(history.OnFocus(1, 2, false));
    REQUIRE(history.Text().empty());
    history.Append("hao");
    REQUIRE(history.OnFocus(2, 2, false));
    REQUIRE(history.Text().empty());
}
