#include "tests/includes/test_framework.h"

#include "window/candidate_layout_limits.h"

#include <cmath>

namespace
{
bool Near(float actual, double expected)
{
    return std::abs(static_cast<double>(actual) - expected) < 0.01;
}

// 3840×2160 的工作区、150% 缩放：2560×1440 DIP。阴影边距与候选窗一致（左右 32、上 20 下 40）。
CandidateLayoutInputs Inputs4k150(bool horizontal)
{
    CandidateLayoutInputs in;
    in.workAreaWidthPx = 3840.0;
    in.workAreaHeightPx = 2160.0;
    in.scale = 1.5f;
    in.horizontal = horizontal;
    in.cardMinWidthDip = 160.0f;
    in.framePadHorizontalDip = 64.0f;
    in.framePadVerticalDip = 60.0f;
    return in;
}
} // namespace

TEST_CASE(CandidateLayoutLimitsDefaultToHalfTheWorkArea)
{
    const CandidateLayoutLimits limits = ComputeCandidateLayoutLimits(Inputs4k150(false));
    REQUIRE(Near(limits.maxWidthDip, 1280.0));
    REQUIRE(Near(limits.maxHeightDip, 720.0));
    REQUIRE(!limits.FixedWidth());
    REQUIRE(!limits.FixedHeight());
}

TEST_CASE(CandidateLayoutLimitsSingleLineOpensTheWholeWidthOnlyWhenHorizontal)
{
    CandidateLayoutInputs in = Inputs4k150(true);
    in.singleLine = true;
    REQUIRE(Near(ComputeCandidateLayoutLimits(in).maxWidthDip, 2560.0));
    in.horizontal = false;
    REQUIRE(Near(ComputeCandidateLayoutLimits(in).maxWidthDip, 1280.0));
}

TEST_CASE(CandidateLayoutLimitsFixedHeightPastHalfTheScreenRaisesTheHeightCap)
{
    // 5/8 屏高超过半屏：上限必须跟着放开到卡片加阴影边距，不能再按半屏截，
    // 否则截断候选时按 900 DIP 的卡片算，绘制时卡片却被截回 720 DIP。
    CandidateLayoutInputs in = Inputs4k150(false);
    in.fixedHeight = true;
    in.fixedHeightRatio = 0.625;
    const CandidateLayoutLimits limits = ComputeCandidateLayoutLimits(in);
    REQUIRE(Near(limits.fixedCardHeightDip, 900.0));
    REQUIRE(Near(limits.maxHeightDip, 960.0));
    REQUIRE(limits.maxHeightDip > 720.0f);
    // 固定高度只管竖排。
    in.horizontal = true;
    REQUIRE(!ComputeCandidateLayoutLimits(in).FixedHeight());
}

TEST_CASE(CandidateLayoutLimitsFixedWidthPastHalfTheScreenRaisesTheWidthCap)
{
    CandidateLayoutInputs in = Inputs4k150(true);
    in.fixedWidth = true;
    in.fixedWidthRatio = 0.75;
    const CandidateLayoutLimits limits = ComputeCandidateLayoutLimits(in);
    REQUIRE(Near(limits.fixedCardWidthDip, 1920.0));
    REQUIRE(Near(limits.maxWidthDip, 1984.0));
    // 固定宽度只管横排。
    in.horizontal = false;
    REQUIRE(!ComputeCandidateLayoutLimits(in).FixedWidth());
}

TEST_CASE(CandidateLayoutLimitsFixedWidthNeverGoesBelowTheSkinMinimum)
{
    CandidateLayoutInputs in = Inputs4k150(true);
    in.fixedWidth = true;
    in.fixedWidthRatio = 0.125;
    in.cardMinWidthDip = 400.0f;
    REQUIRE(Near(ComputeCandidateLayoutLimits(in).fixedCardWidthDip, 400.0));
}

TEST_CASE(CandidateLayoutLimitsNeverExceedTheWorkArea)
{
    // 很矮的工作区上 3/4 屏高再加阴影边距会超出工作区：上限截在工作区，卡片让出边距。
    CandidateLayoutInputs in = Inputs4k150(false);
    in.workAreaHeightPx = 150.0;
    in.scale = 1.0f;
    in.fixedHeight = true;
    in.fixedHeightRatio = 0.75;
    const CandidateLayoutLimits limits = ComputeCandidateLayoutLimits(in);
    REQUIRE(Near(limits.maxHeightDip, 150.0));
    REQUIRE(Near(limits.fixedCardHeightDip, 90.0));
}

TEST_CASE(CandidateLayoutLimitsFollowTheScale)
{
    CandidateLayoutInputs in = Inputs4k150(false);
    in.fixedHeight = true;
    in.fixedHeightRatio = 0.5;
    for (const float scale : {1.0f, 1.25f, 1.5f, 2.0f})
    {
        in.scale = scale;
        const CandidateLayoutLimits limits = ComputeCandidateLayoutLimits(in);
        REQUIRE(Near(limits.fixedCardHeightDip, 1080.0 / scale));
        REQUIRE(Near(limits.maxWidthDip, 1920.0 / scale));
    }
    // 拿不到缩放时按 1。
    in.scale = 0.0f;
    REQUIRE(Near(ComputeCandidateLayoutLimits(in).fixedCardHeightDip, 1080.0));
}
