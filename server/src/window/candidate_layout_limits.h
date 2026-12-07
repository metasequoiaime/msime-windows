#pragma once

#include <algorithm>

// 候选窗一次显示的尺寸上限，只在这里算一次：量版式、截掉放不下的候选、定宿主窗口大小、
// 绘制前重新排版都用同一份。各处自己按半屏再算一遍会出错：固定宽度或固定高度超过半屏时，
// 截断是按放开的上限算的，绘制却被截回半屏，最后一行就落到了卡片外面。
// 纯计算，不读配置也不查显示器，方便单独测试。

struct CandidateLayoutInputs
{
    // 光标所在显示器工作区的物理像素尺寸。
    double workAreaWidthPx = 0.0;
    double workAreaHeightPx = 0.0;
    // 每 DIP 多少物理像素；不大于 0 时按 1。
    float scale = 1.0f;
    bool horizontal = false;
    // 横排强制单行：宽度上限放开到整个工作区宽度。
    bool singleLine = false;
    // 横排固定宽度 / 竖排固定高度：卡片尺寸是工作区的 ratio 倍。另一种排列下不起作用。
    bool fixedWidth = false;
    double fixedWidthRatio = 0.0;
    bool fixedHeight = false;
    double fixedHeightRatio = 0.0;
    // 皮肤要求的卡片最小宽度。
    float cardMinWidthDip = 0.0f;
    // 卡片外围留给阴影的边距，算在宿主窗口里、不算在卡片里。
    float framePadHorizontalDip = 0.0f;
    float framePadVerticalDip = 0.0f;
};

struct CandidateLayoutLimits
{
    // 根场景（含阴影边距）可以排到多大。
    float maxWidthDip = 0.0f;
    float maxHeightDip = 0.0f;
    // 固定宽度 / 固定高度时卡片钉死的尺寸，没开为 0。
    float fixedCardWidthDip = 0.0f;
    float fixedCardHeightDip = 0.0f;

    bool FixedWidth() const
    {
        return fixedCardWidthDip > 0.0f;
    }
    bool FixedHeight() const
    {
        return fixedCardHeightDip > 0.0f;
    }
};

inline constexpr float kCandidateMinCardHeightDip = 36.0f;
// 拿不到显示器尺寸时的保底上限。
inline constexpr float kCandidateFallbackMaxWidthDip = 480.0f;
inline constexpr float kCandidateFallbackMaxHeightDip = 640.0f;

inline CandidateLayoutLimits ComputeCandidateLayoutLimits(const CandidateLayoutInputs &in)
{
    CandidateLayoutLimits out;
    const double scale = in.scale > 0.0f ? static_cast<double>(in.scale) : 1.0;
    const double workWidthDip = (std::max)(1.0, in.workAreaWidthPx) / scale;
    const double workHeightDip = (std::max)(1.0, in.workAreaHeightPx) / scale;
    // 平常最多占工作区的一半；横排强制单行时宽度放开到整个工作区，只在超出屏幕时才换行。
    double maxWidthDip = workWidthDip * (in.horizontal && in.singleLine ? 1.0 : 0.5);
    double maxHeightDip = workHeightDip * 0.5;
    if (in.horizontal && in.fixedWidth && in.fixedWidthRatio > 0.0)
    {
        const double card = (std::max)(static_cast<double>(in.cardMinWidthDip), workWidthDip * in.fixedWidthRatio);
        out.fixedCardWidthDip = static_cast<float>(card);
        maxWidthDip = card + in.framePadHorizontalDip;
    }
    if (!in.horizontal && in.fixedHeight && in.fixedHeightRatio > 0.0)
    {
        const double card =
            (std::max)(static_cast<double>(kCandidateMinCardHeightDip), workHeightDip * in.fixedHeightRatio);
        out.fixedCardHeightDip = static_cast<float>(card);
        maxHeightDip = card + in.framePadVerticalDip;
    }
    // 不论怎么放开都不超过整个工作区；卡片本身再让出阴影边距，宿主才放得进工作区。
    if (maxWidthDip > workWidthDip)
    {
        maxWidthDip = workWidthDip;
        if (out.FixedWidth())
            out.fixedCardWidthDip =
                static_cast<float>((std::max)(1.0, workWidthDip - static_cast<double>(in.framePadHorizontalDip)));
    }
    if (maxHeightDip > workHeightDip)
    {
        maxHeightDip = workHeightDip;
        if (out.FixedHeight())
            out.fixedCardHeightDip =
                static_cast<float>((std::max)(1.0, workHeightDip - static_cast<double>(in.framePadVerticalDip)));
    }
    out.maxWidthDip = maxWidthDip > 1.0 ? static_cast<float>(maxWidthDip) : kCandidateFallbackMaxWidthDip;
    out.maxHeightDip = maxHeightDip > 1.0 ? static_cast<float>(maxHeightDip) : kCandidateFallbackMaxHeightDip;
    return out;
}
