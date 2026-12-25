#include "Key/CaretAnchorPolicy.h"

int main()
{
    // Do not use assert: Release builds must execute these checks too.
    if (KeyEventPayloadWriteMask(false) != 0b000111u)
        return 1;
    if (KeyEventPayloadWriteMask(true) != 0b001111u)
        return 2;
    if (!IsUsableCaretExtent(10, 20, 10, 40))
        return 3;
    if (IsUsableCaretExtent(10, 20, 10, 20))
        return 4;
    if (IsUsableCaretExtent(0, 0, 0, 0))
        return 5;
    if (IsUsableCaretExtent(12, 20, 10, 40))
        return 6;
    struct ExtentCase
    {
        int left, top, right, bottom;
        bool clipped;
        CaretExtentVerdict expected;
    };
    const ExtentCase extents[] = {
        {10, 20, 10, 40, true, CaretExtentVerdict::Anchor},    {-100, 20, -100, 40, true, CaretExtentVerdict::Anchor},
        {10, 20, 10, 40, false, CaretExtentVerdict::Anchor},   {10, 20, 30, 40, true, CaretExtentVerdict::Anchor},
        {10, 20, 30, 40, false, CaretExtentVerdict::Anchor},   {10, 20, 30, 20, true, CaretExtentVerdict::OffScreen},
        {10, 40, 30, 20, true, CaretExtentVerdict::OffScreen}, {30, 20, 10, 40, true, CaretExtentVerdict::OffScreen},
        {0, 0, 0, 0, true, CaretExtentVerdict::OffScreen},     {0, 0, 0, 0, false, CaretExtentVerdict::Anchor},
    };
    int code = 10;
    for (const ExtentCase &c : extents)
    {
        if (JudgeCaretExtent(c.clipped, c.left, c.top, c.right, c.bottom) != c.expected)
            return code;
        ++code;
    }
    if (JudgeFailedCaretQuery(true, true) != CaretExtentVerdict::Keep)
        return 30;
    if (JudgeFailedCaretQuery(true, false) != CaretExtentVerdict::OffScreen)
        return 31;
    if (JudgeFailedCaretQuery(false, true) != CaretExtentVerdict::OffScreen)
        return 32;
    return 0;
}
