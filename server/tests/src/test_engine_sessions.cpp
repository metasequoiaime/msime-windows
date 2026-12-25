#include "typing/engine_sessions.h"
#include "src/session/engine_input_session.h"
#include "tests/includes/test_framework.h"

#include <memory>

namespace
{
typing::EngineSessions::Create Making(SchemeType scheme, int &made)
{
    return [scheme, &made] {
        ++made;
        return std::make_shared<EngineInputSession>(scheme);
    };
}
} // namespace

TEST_CASE(engine_sessions_return_to_the_same_session_after_temporary_input_and_language_switches)
{
    typing::EngineSessions sessions;
    int made = 0;
    sessions.Rebuild(Making(SchemeType::Quanpin, made));
    const auto first = sessions.Active();

    sessions.EnterTemporary(Making(SchemeType::JapaneseRomaji, made));
    REQUIRE(sessions.Active() != first);
    REQUIRE(sessions.Persistent() == first);
    sessions.LeaveTemporary();
    REQUIRE(sessions.Active() == first);
    sessions.LeaveTemporary();
    REQUIRE(sessions.Active() == first);

    sessions.SwitchTo(SchemeType::Quanpin, Making(SchemeType::Quanpin, made));
    REQUIRE_EQ(made, 2);
    sessions.SwitchTo(SchemeType::JapaneseRomaji, Making(SchemeType::JapaneseRomaji, made));
    const auto japanese = sessions.Active();
    sessions.SwitchTo(SchemeType::Quanpin, Making(SchemeType::Quanpin, made));
    REQUIRE(sessions.Active() == first);
    sessions.SwitchTo(SchemeType::JapaneseRomaji, Making(SchemeType::JapaneseRomaji, made));
    REQUIRE(sessions.Active() == japanese);
    REQUIRE_EQ(made, 3);

    sessions.Rebuild(Making(SchemeType::Quanpin, made));
    sessions.SwitchTo(SchemeType::JapaneseRomaji, Making(SchemeType::JapaneseRomaji, made));
    REQUIRE(sessions.Active() != japanese);
    const auto rebuilt_japanese = sessions.Active();
    sessions.LeaveTemporary();
    REQUIRE(sessions.Active() == rebuilt_japanese);
}
