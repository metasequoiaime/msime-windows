#pragma once

#include <algorithm>
#include <optional>
#include <string>

namespace FanyImeUi
{
// Below this fraction of the kept extent, the page really got smaller (fewer or
// shorter candidates) and the card follows it; above it, the difference is a
// late addition coming or going and the card keeps its size.
inline constexpr float kStickyCardShrinkRatio = 0.7f;

inline float StickyCardExtent(float kept, float natural)
{
    return natural >= kept || natural < kept * kStickyCardShrinkRatio ? natural : kept;
}

// Late additions to the page (translations, cloud/AI/English merges) change
// the card's size between two frames of the same input, and the eye reads
// that as flicker even though every frame is complete. For one input
// (preedit + caret + page) the card therefore only grows; it shrinks back
// only when the natural size falls well below the kept one (a page that
// really got smaller). Another keystroke, caret move or page turn is a
// different page and starts from its natural size, as does Hide();
// carrying the old size over leaves blank rows at the bottom.
class StickyCardSize
{
  public:
    struct Size
    {
        float width = 0.0f;
        float height = 0.0f;
    };

    struct Limits
    {
        float maxWidthDip = 0.0f;
        // fit_content 的卡片严格跟随文字宽度，只保留高度的只增不减。
        // 固定宽度的卡片本来就是定宽，不用再撑。
        bool widthFollowsContent = false;
        // 固定高度的卡片本来就是定高，不用再撑。
        bool heightFollowsContent = false;
    };

    std::optional<Size> Apply(const std::wstring &markedPreedit, int pageIndex, bool expanded, Size natural,
                              const Limits &limits)
    {
        std::wstring key = markedPreedit;
        key += L'#';
        key += std::to_wstring(pageIndex);
        // 展开与收起是两种尺寸，不能互相撑住。
        if (expanded)
            key += L"#expanded";
        if (key != key_)
        {
            key_ = std::move(key);
            kept_ = {};
        }
        kept_.width = limits.widthFollowsContent
                          ? natural.width
                          : (std::min)(StickyCardExtent(kept_.width, natural.width), limits.maxWidthDip);
        kept_.height = limits.heightFollowsContent ? natural.height : StickyCardExtent(kept_.height, natural.height);
        if (kept_.width > natural.width + 0.5f || kept_.height > natural.height + 0.5f)
        {
            return kept_;
        }
        return std::nullopt;
    }

    void Reset()
    {
        key_.clear();
        kept_ = {};
    }

  private:
    std::wstring key_;
    Size kept_;
};
} // namespace FanyImeUi
