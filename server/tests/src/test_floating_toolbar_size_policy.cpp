#include "tests/includes/test_framework.h"
#include "window/floating_toolbar_size_policy.h"

TEST_CASE(floating_toolbar_design_size_grows_with_optional_buttons_scale_and_font)
{
    REQUIRE_EQ(FanyImeUi::FloatingToolbarDesignWidthDip(0, 1.0, 24), 59);
    REQUIRE_EQ(FanyImeUi::FloatingToolbarDesignWidthDip(7, 1.0, 24), 269);
    REQUIRE_EQ(FanyImeUi::FloatingToolbarDesignWidthDip(3, 1.5, 18), 168);
    REQUIRE_EQ(FanyImeUi::FloatingToolbarDesignHeightDip(1.0, 24), 35);
    REQUIRE_EQ(FanyImeUi::FloatingToolbarDesignHeightDip(1.5, 18), 39);
}
