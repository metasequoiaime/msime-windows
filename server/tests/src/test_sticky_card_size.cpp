#include "tests/includes/test_framework.h"
#include "window/sticky_card_size.h"

#include <optional>

namespace
{
using FanyImeUi::StickyCardSize;

constexpr StickyCardSize::Limits kFree{1000.0f, false, false};

StickyCardSize Holding(float width, float height)
{
    StickyCardSize card;
    REQUIRE(!card.Apply(L"ni'hao", 0, false, {width, height}, kFree));
    return card;
}

void RequireHeld(const std::optional<StickyCardSize::Size> &held, float width, float height)
{
    REQUIRE(held.has_value());
    REQUIRE_EQ(held->width, width);
    REQUIRE_EQ(held->height, height);
}

TEST_CASE(sticky_card_keeps_its_size_while_the_same_frame_gets_slightly_smaller)
{
    auto card = Holding(300.0f, 200.0f);
    RequireHeld(card.Apply(L"ni'hao", 0, false, {250.0f, 180.0f}, kFree), 300.0f, 200.0f);
    RequireHeld(card.Apply(L"ni'hao", 0, false, {210.0f, 140.0f}, kFree), 300.0f, 200.0f);
}

TEST_CASE(sticky_card_follows_the_content_below_seven_tenths_of_the_kept_size)
{
    auto card = Holding(300.0f, 200.0f);
    REQUIRE(!card.Apply(L"ni'hao", 0, false, {209.0f, 139.0f}, kFree));
    RequireHeld(card.Apply(L"ni'hao", 0, false, {200.0f, 130.0f}, kFree), 209.0f, 139.0f);
}

TEST_CASE(sticky_card_grows_with_the_content)
{
    auto card = Holding(300.0f, 200.0f);
    REQUIRE(!card.Apply(L"ni'hao", 0, false, {340.0f, 240.0f}, kFree));
    RequireHeld(card.Apply(L"ni'hao", 0, false, {300.0f, 200.0f}, kFree), 340.0f, 240.0f);
}

TEST_CASE(sticky_card_starts_over_for_another_input_page_or_expansion)
{
    auto typed = Holding(300.0f, 200.0f);
    REQUIRE(!typed.Apply(L"ni'hao'a", 0, false, {250.0f, 180.0f}, kFree));
    auto paged = Holding(300.0f, 200.0f);
    REQUIRE(!paged.Apply(L"ni'hao", 1, false, {250.0f, 180.0f}, kFree));
    auto expanded = Holding(300.0f, 200.0f);
    REQUIRE(!expanded.Apply(L"ni'hao", 0, true, {250.0f, 180.0f}, kFree));
    REQUIRE(!expanded.Apply(L"ni'hao", 0, false, {240.0f, 170.0f}, kFree));
}

TEST_CASE(sticky_card_width_that_follows_the_content_is_never_held)
{
    auto card = Holding(300.0f, 200.0f);
    RequireHeld(card.Apply(L"ni'hao", 0, false, {250.0f, 180.0f}, {1000.0f, true, false}), 250.0f, 200.0f);
}

TEST_CASE(sticky_card_height_that_follows_the_content_is_never_held)
{
    auto card = Holding(300.0f, 200.0f);
    RequireHeld(card.Apply(L"ni'hao", 0, false, {250.0f, 180.0f}, {1000.0f, false, true}), 300.0f, 180.0f);
}
} // namespace
