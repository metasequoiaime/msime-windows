#pragma once

#include "engine/contracts/romaji_preedit.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace FanyImeUi
{
struct CandidateFramePreedit
{
    std::wstring text;
    std::size_t caret = 0;
    japanese::PreeditRange confirmed;
    bool rowHidden = false;
    std::wstring marked;
};

inline CandidateFramePreedit CollectFramePreedit(std::wstring marked, japanese::PreeditRange markedConfirmed,
                                                 bool styleEmpty)
{
    CandidateFramePreedit preedit;
    preedit.rowHidden = styleEmpty;
    if (!styleEmpty)
    {
        preedit.text = marked;
        preedit.confirmed = markedConfirmed;
        const std::size_t marker = preedit.text.find(L'\uE000');
        if (marker != std::wstring::npos)
        {
            preedit.caret = marker;
            preedit.text.erase(marker, 1);
        }
        else
        {
            preedit.caret = preedit.text.size();
        }
    }
    preedit.marked = std::move(marked);
    return preedit;
}

enum class CandidateFrameOutcome
{
    Shown,
    AwaitingAnchor,
    Failed,
};

struct CandidateFrameResult
{
    CandidateFrameOutcome outcome = CandidateFrameOutcome::Failed;
    std::uint64_t generation = 0;
    int pageStart = 0;
    int shownCount = -1;

    bool Shown() const
    {
        return outcome == CandidateFrameOutcome::Shown;
    }
};

template <class Painted, class Fitted>
void ReportCandidateFrame(const CandidateFrameResult &result, Painted &&painted, Fitted &&fitted)
{
    if (!result.Shown())
    {
        return;
    }
    painted(result.generation, result.shownCount);
    if (result.shownCount > 0)
    {
        fitted(result.generation, result.pageStart, result.shownCount);
    }
}
} // namespace FanyImeUi
