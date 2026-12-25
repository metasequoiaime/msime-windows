#pragma once

#include <utility>

namespace FanyImeUi
{
class FloatingToolbarPlacementPolicy
{
  public:
    void DisplayChanged()
    {
        restore_pending_ = true;
    }

    void DragStarted()
    {
        moved_by_user_ = false;
    }

    void DragMoved()
    {
        moved_by_user_ = true;
    }

    bool DragEnded()
    {
        const bool moved = std::exchange(moved_by_user_, false);
        if (moved)
        {
            restore_pending_ = false;
        }
        return moved;
    }

    bool RestorePending() const
    {
        return restore_pending_;
    }

    bool TakeRestore(bool dragging)
    {
        return !dragging && std::exchange(restore_pending_, false);
    }

  private:
    bool restore_pending_ = false;
    bool moved_by_user_ = false;
};
} // namespace FanyImeUi
