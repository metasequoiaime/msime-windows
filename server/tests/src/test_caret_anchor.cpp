#include "global/caret_anchor.h"
#include "tests/includes/test_framework.h"

#include <atomic>
#include <thread>

TEST_CASE(caret_anchor_keeps_both_coordinates_including_negative_ones)
{
    CaretAnchor anchor;
    REQUIRE_EQ(anchor.Load().x, 100);
    REQUIRE_EQ(anchor.Load().y, 100);
    anchor.Store(-1920, -100000);
    REQUIRE_EQ(anchor.Load().x, -1920);
    REQUIRE_EQ(anchor.Load().y, -100000);
    anchor.Store(5, 7);
    REQUIRE_EQ(anchor.Load().x, 5);
    REQUIRE_EQ(anchor.Load().y, 7);
}

TEST_CASE(caret_anchor_reader_never_sees_half_of_two_writes)
{
    CaretAnchor anchor;
    anchor.Store(1, 1);
    std::atomic<bool> done{false};
    std::thread writer([&] {
        for (int i = 0; i < 200000; ++i)
        {
            const int value = (i & 1) ? -i : i;
            anchor.Store(value, value);
        }
        done = true;
    });
    bool torn = false;
    while (!done)
    {
        const POINT point = anchor.Load();
        torn = torn || point.x != point.y;
    }
    writer.join();
    REQUIRE(!torn);
}
