#include "ipc/pipe_monitor_pace.h"
#include "tests/includes/test_framework.h"

using namespace FanyImeIpc;
using namespace std::chrono_literals;

TEST_CASE(pipe_monitor_stays_idle_until_the_main_pipe_of_its_client_changes)
{
    PipeMonitorPace pace;
    const std::chrono::steady_clock::time_point start{1h};
    REQUIRE(pace.NextWait(0, start) >= 1s);
    REQUIRE(pace.NextWait(7, start) <= 20ms);
    REQUIRE(pace.NextWait(7, start + 2s) >= 1s);
    REQUIRE(pace.NextWait(0, start + 3s) <= 20ms);
    REQUIRE(pace.NextWait(0, start + 3s + 500ms) <= 20ms);
    REQUIRE(pace.NextWait(0, start + 5s) >= 1s);
}
