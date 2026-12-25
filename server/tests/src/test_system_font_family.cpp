#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "config/ime_config.h"
#include "tests/includes/test_framework.h"
#include <algorithm>

TEST_CASE(system_font_dropdown_uses_directwrite_family_names)
{
    const auto &families = GetSystemFontFamilies();
    REQUIRE(!families.empty());
    REQUIRE(std::is_sorted(families.begin(), families.end()));
}

TEST_CASE(every_dropdown_font_resolves_to_itself)
{
    std::string renamed;
    for (const auto &name : GetSystemFontFamilies())
    {
        if (ResolveSystemFontFamilyForCss(name) != name)
            renamed += name + "; ";
    }
    REQUIRE_EQ(renamed, std::string());
}

TEST_CASE(gdi_face_names_resolve_to_a_directwrite_family)
{
    REQUIRE_EQ(ResolveSystemFontFamilyForCss("Segoe UI Semibold"), std::string("Segoe UI"));
    const auto &families = GetSystemFontFamilies();
    if (std::binary_search(families.begin(), families.end(), std::string("Sitka Text")))
        REQUIRE_EQ(ResolveSystemFontFamilyForCss("Sitka Text Semibold"), std::string("Sitka Text"));
}

TEST_CASE(legacy_tsanger_face_name_resolves_to_css_family_when_installed)
{
    const auto &families = GetSystemFontFamilies();
    const auto installed = std::find(families.begin(), families.end(), std::string("仓耳今楷05"));
    if (installed != families.end())
    {
        REQUIRE_EQ(ResolveSystemFontFamilyForCss("仓耳今楷05 W03"), std::string("仓耳今楷05"));
        REQUIRE_EQ(ResolveSystemFontFamilyForCss("仓耳今楷05"), std::string("仓耳今楷05"));
    }
}
