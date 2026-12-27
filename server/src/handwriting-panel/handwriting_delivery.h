#pragma once

#include "engine/contracts/send_input_marker.h"

#include <Windows.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace HandwritingDelivery
{
enum class SelectAction
{
    DirectCommit,
    CopyToClipboard,
};

enum class DeliveryOutcome
{
    Committed,
    Copied,
    FallbackCopiedNoTarget,
    FallbackCopiedSendBlocked,
    PartialCommit,
    ClipboardFailed,
};

inline SelectAction ParseSelectActionValue(std::string_view value)
{
    return value == "copy" ? SelectAction::CopyToClipboard : SelectAction::DirectCommit;
}

// Who would receive synthetic input right now.
enum class Target
{
    None,    // no window that takes text
    Blocked, // a window of higher integrity: UIPI drops the input and SendInput does not say so
    Ready,
};

// The shell and our own settings window are foreground windows without being where the user wants
// the text. Opening the board from the settings page leaves the settings window in front.
inline bool IsTextTargetWindowClass(std::wstring_view window_class)
{
    for (const std::wstring_view excluded :
         {L"MetasequoiaImeSettingsWindow", L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
          L"NotifyIconOverflowWindow", L"TopLevelWindowForOverflowXamlIsland"})
    {
        if (window_class == excluded)
            return false;
    }
    return true;
}

// Builds a single KEYEVENTF_UNICODE key-down/key-up sequence covering every UTF-16 code unit
// (including surrogate pairs for rare CJK Extension B+ characters). The marker keeps our own TSF
// DLL from composing letters or converting punctuation the user already picked.
inline std::vector<INPUT> BuildUnicodeInputs(std::wstring_view text)
{
    std::vector<INPUT> inputs;
    inputs.reserve(text.size() * 2);
    for (wchar_t ch : text)
    {
        INPUT down{};
        down.type = INPUT_KEYBOARD;
        down.ki.wVk = 0;
        down.ki.wScan = ch;
        down.ki.dwFlags = KEYEVENTF_UNICODE;
        down.ki.dwExtraInfo = FanyImeSendInputMarker::kFinalText;

        INPUT up = down;
        up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;

        inputs.push_back(down);
        inputs.push_back(up);
    }
    return inputs;
}

inline bool ShouldClearCanvas(DeliveryOutcome outcome)
{
    return outcome == DeliveryOutcome::Committed;
}

template <typename SendFn, typename CopyFn>
DeliveryOutcome DeliverCandidate(SelectAction action, Target target, std::wstring_view text, SendFn &&send_inputs,
                                 CopyFn &&copy_to_clipboard)
{
    if (text.empty())
    {
        return DeliveryOutcome::ClipboardFailed;
    }
    if (action == SelectAction::CopyToClipboard)
    {
        return copy_to_clipboard(text) ? DeliveryOutcome::Copied : DeliveryOutcome::ClipboardFailed;
    }
    if (target == Target::None)
    {
        return copy_to_clipboard(text) ? DeliveryOutcome::FallbackCopiedNoTarget : DeliveryOutcome::ClipboardFailed;
    }
    if (target == Target::Blocked)
    {
        return copy_to_clipboard(text) ? DeliveryOutcome::FallbackCopiedSendBlocked : DeliveryOutcome::ClipboardFailed;
    }

    std::vector<INPUT> inputs = BuildUnicodeInputs(text);
    const UINT requested = static_cast<UINT>(inputs.size());
    const UINT injected = send_inputs(inputs);
    if (injected == requested)
    {
        return DeliveryOutcome::Committed;
    }
    if (injected == 0)
    {
        return copy_to_clipboard(text) ? DeliveryOutcome::FallbackCopiedSendBlocked : DeliveryOutcome::ClipboardFailed;
    }
    return DeliveryOutcome::PartialCommit;
}
} // namespace HandwritingDelivery
