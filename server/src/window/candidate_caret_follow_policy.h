#pragma once

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

namespace FanyImeUi
{
class FirstKeyPlacement
{
  public:
    void EndComposition()
    {
        nextShowStartsComposition_ = true;
        firstKeyPreedit_.reset();
    }

    void NoteShow(std::wstring_view preedit)
    {
        if (nextShowStartsComposition_)
        {
            nextShowStartsComposition_ = false;
            firstKeyPreedit_.emplace(preedit);
        }
        else if (firstKeyPreedit_ && *firstKeyPreedit_ != preedit)
        {
            firstKeyPreedit_.reset();
        }
    }

    bool AwaitsCaretCorrection() const
    {
        return firstKeyPreedit_.has_value();
    }

  private:
    bool nextShowStartsComposition_ = true;
    std::optional<std::wstring> firstKeyPreedit_;
};

inline bool ShouldFollowCandidateCaret(POINT placed, POINT reported, float scale, bool cardPaintedVisible,
                                       bool awaitsCaretCorrection)
{
    const double pxPerDip = scale > 0.0f ? static_cast<double>(scale) : 1.0;
    const auto toPx = [pxPerDip](double dip) { return (std::max)(1, static_cast<int>(std::lround(dip * pxPerDip))); };
    const int lineChangePx = toPx(cardPaintedVisible ? 48.0 : 12.0);
    if (std::abs(reported.y - placed.y) >= lineChangePx)
    {
        return true;
    }
    return awaitsCaretCorrection && std::abs(reported.x - placed.x) >= toPx(24.0);
}
} // namespace FanyImeUi
