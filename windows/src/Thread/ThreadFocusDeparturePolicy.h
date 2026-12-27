#pragma once

#include "../Composition/InlinePreview.h"
#include "../IPC/LocalResetText.h"

class ThreadFocusDeparture
{
  public:
    bool Note(unsigned long foregroundProcessId, unsigned long focusProcessId, unsigned long currentProcessId)
    {
        const bool elsewhere = foregroundProcessId != currentProcessId;
        const bool focusElsewhere = focusProcessId != 0 && focusProcessId != currentProcessId;
        mayHaveLeft_ = mayHaveLeft_ || elsewhere || focusElsewhere;
        return elsewhere && foregroundProcessId != 0;
    }

    bool TakeServerCopyLost(bool lostOtherwise)
    {
        const bool lost = mayHaveLeft_ || lostOtherwise;
        mayHaveLeft_ = false;
        return lost;
    }

  private:
    bool mayHaveLeft_ = false;
};

inline LocalResetText DocumentSwitchResetText(InlinePreview preview)
{
    return preview == InlinePreview::Spelling ? LocalResetText::Discard : LocalResetText::Keep;
}
