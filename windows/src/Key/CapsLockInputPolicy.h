#pragma once

#include "../../../engine/contracts/zhuyin_key_policy.h"

inline bool ShouldPassCapsLockAlphabet(bool capsLockOn, bool inputInProgress, unsigned virtualKey, wchar_t character,
                                       bool zhuyinActive = false)
{
    if (FanyImeZhuyin::ShouldPassCapsLockKey(zhuyinActive, capsLockOn, inputInProgress, virtualKey, character))
    {
        return true;
    }
    return capsLockOn && !inputInProgress && virtualKey >= L'A' && virtualKey <= L'Z' &&
           ((character >= L'A' && character <= L'Z') || (character >= L'a' && character <= L'z'));
}
