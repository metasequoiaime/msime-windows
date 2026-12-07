#pragma once
#include <string_view>

namespace japanese
{
enum class PreeditStyle : unsigned char
{
    Segmented,
    Raw,
    Kana
};

constexpr std::string_view PreeditStyleName(PreeditStyle style)
{
    switch (style)
    {
    case PreeditStyle::Raw:
        return "raw";
    case PreeditStyle::Kana:
        return "kana";
    default:
        return "segmented";
    }
}

constexpr PreeditStyle ParsePreeditStyle(std::string_view name)
{
    if (name == "raw")
        return PreeditStyle::Raw;
    if (name == "segmented")
        return PreeditStyle::Segmented;
    return PreeditStyle::Kana;
}
} // namespace japanese
