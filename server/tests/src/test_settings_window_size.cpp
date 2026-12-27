#include "tests/includes/test_framework.h"

#include "settings/settings_window_size.h"

using namespace settings_window_size;

namespace
{
Display MakeDisplay(LONG width, LONG height, int dpi)
{
    // 任务栏 48 DIP；Windows 11 的不可见边框左右下各 7 DIP 左右。
    return {{width, height}, {width, height - MulDiv(48, dpi, 96)}, {MulDiv(14, dpi, 96), MulDiv(7, dpi, 96)}, dpi};
}
} // namespace

TEST_CASE(settings_window_default_size_special_cases_only_4k_at_150_percent)
{
    const Display special = MakeDisplay(3840, 2160, 144);
    const SIZE visible = DefaultSize(special);
    REQUIRE_EQ(visible.cx - special.frame.cx, 1417L);
    REQUIRE_EQ(visible.cy - special.frame.cy, 1144L);

    struct Case
    {
        LONG width, height;
        int dpi;
        LONG expected_width, expected_height;
    };
    for (const Case &item :
         {Case{1920, 1080, 96, 900, 710}, Case{1920, 1080, 120, 1125, 888}, Case{2560, 1440, 144, 1350, 1065},
          Case{3840, 2160, 192, 1800, 1420}, Case{3840, 2160, 96, 900, 710}})
    {
        const Display display = MakeDisplay(item.width, item.height, item.dpi);
        const SIZE size = FitToDisplay(DefaultSize(display), display);
        REQUIRE_EQ(size.cx, item.expected_width);
        REQUIRE_EQ(size.cy, item.expected_height);
    }
}

TEST_CASE(settings_window_size_stays_inside_the_work_area)
{
    const Display display = MakeDisplay(1920, 1080, 144);
    const SIZE size = FitToDisplay(DefaultSize(display), display);
    REQUIRE_EQ(size.cx, 1350L);
    REQUIRE_EQ(size.cy - display.frame.cy, display.work.cy);

    const SIZE tiny = FitToDisplay({10, 10}, display);
    REQUIRE_EQ(tiny.cx, 900L);
    REQUIRE_EQ(tiny.cy, 600L);
}

TEST_CASE(settings_window_remembered_size_follows_dpi)
{
    const SettingsWindowSize saved{1501, 1203, 144, false};
    const SIZE same = ScaleToDpi(saved, 144);
    REQUIRE_EQ(same.cx, 1501L);
    REQUIRE_EQ(same.cy, 1203L);
    const SIZE larger = ScaleToDpi(saved, 192);
    REQUIRE_EQ(larger.cx, 2001L);
    REQUIRE_EQ(larger.cy, 1604L);

    REQUIRE(IsSameSize(saved, {1501, 1203, 144, false}));
    REQUIRE(IsSameSize(saved, {2002, 1603, 192, false}));
    REQUIRE(!IsSameSize(saved, {1520, 1203, 144, false}));
    REQUIRE(!IsSameSize(saved, {1501, 1203, 144, true}));
}
