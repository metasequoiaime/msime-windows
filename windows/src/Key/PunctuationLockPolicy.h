#pragma once

// A "follow" delivery recomputes only what a lock left behind: it also arrives on every reconnect,
// where recomputing unconditionally would undo a manual punctuation toggle.
inline bool ShouldResyncPunctuationForLock(bool locked, bool heldByLock)
{
    return locked || heldByLock;
}

inline bool PunctuationLockChanged(int current, int applied)
{
    return current != applied;
}

inline bool ShouldRestoreLockedPunctuation(bool locked, bool lockedChinese, bool compartmentChinese)
{
    return locked && lockedChinese != compartmentChinese;
}
