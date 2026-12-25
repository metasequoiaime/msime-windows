#pragma once

#include <cstdint>

namespace FanyImeFocusRecovery
{
struct RetryDelays
{
    std::uint32_t baseMs = 0;
    std::uint32_t maxMs = 0;
};

template <typename Host> void ResumeServerSession(Host &host, const RetryDelays &delays)
{
    host.StopRetryTimer();
    host.SetRetryDelayMs(delays.baseMs);
    host.ForgetFailures();
    host.LeaveServerUnavailableFallback();
    host.SendStatusSnapshot();
    host.DrainDeferredKeys();
}

template <typename Host> void BackOffAndRetry(Host &host, const RetryDelays &delays)
{
    const std::uint32_t doubled = host.RetryDelayMs() * 2;
    host.SetRetryDelayMs(doubled < delays.maxMs ? doubled : delays.maxMs);
    host.ArmRetryTimer();
}

template <typename Host> void HandleReconnectMessage(Host &host, const RetryDelays &delays)
{
    // Main and reply-pipe failures invalidate only their own TLS handle.
    // Preserve a healthy worker read and let ConnectToAllNamedpipe reopen
    // just the missing channel(s).
    if (!host.IsThreadFocused())
    {
        host.StopRetryTimer();
        return;
    }
    if (host.IsConnected())
    {
        const bool resetPending = host.IsLocalSessionResetPending();
        const bool activated = !resetPending && host.ActivateFocusSession();
        if (activated)
        {
            ResumeServerSession(host, delays);
            return;
        }
        host.SetRetryDelayMs(delays.baseMs);
        host.ArmRetryTimer();
    }
}

template <typename Host> void HandleRetryTimer(Host &host, const RetryDelays &delays)
{
    // A document can retain focus after its thread moves to the
    // background. A timer must recheck actual focus when it runs.
    if (!host.IsConnected() || !host.IsThreadFocused())
    {
        host.StopRetryTimer();
        host.ForgetFailures();
        return;
    }

    if (host.IsLocalSessionResetPending())
    {
        const auto resetToken = host.LocalSessionResetToken();
        host.RequestLocalSessionReset(resetToken);
        if (host.IsLocalSessionResetPending())
        {
            BackOffAndRetry(host, delays);
            return;
        }
    }

    if (host.ActivateFocusSession())
    {
        ResumeServerSession(host, delays);
        return;
    }
    // Keep retrying while this TSF thread owns UI focus. The server
    // can be restarted independently of the host application.
    BackOffAndRetry(host, delays);
}

template <typename Host> void HandleThreadFocusReturn(Host &host)
{
    // Some Chromium/Electron window switches surface only as thread-focus
    // changes. Refresh this thread's cached TSF language-bar item even when
    // there was no document-focus transition.
    host.RefreshLanguageBarThemeIcons();
    if (!host.IsFocusStateOwner() || !host.IsThreadFocused())
    {
        return;
    }
    if (host.HasFocusedDocument())
    {
        // A background document notification may precede thread focus,
        // and no second document notification is guaranteed on return.
        if (!host.IsConnected() || host.WasFocusLostToTextInputHost())
        {
            host.ClearSmartPunctuationAction();
            host.MarkConnected();
            host.RequireFocusActivation();
            host.ForgetTextInputHostFocusLoss();
        }
        host.PostReconnect();
    }
    host.SendStatusSnapshot();
}

struct FallbackFacts
{
    bool active = false;
    bool composing = false;
    bool acknowledged = false;
};

inline bool CanLeaveServerUnavailableFallback(const FallbackFacts &facts)
{
    return facts.active && !facts.composing && facts.acknowledged;
}
} // namespace FanyImeFocusRecovery
