#pragma once

#include <cstdint>

namespace FanyImeFocusActivation
{
inline constexpr std::uint64_t kAcknowledgementTimeoutMs = 150;
inline constexpr int kActivationAttempts = 3;

template <typename ThreadManager, typename ForegroundQuery>
bool QueryThreadFocus(ThreadManager *threadManager, ForegroundQuery &&isForegroundInput)
{
    if (!threadManager)
    {
        return false;
    }
    int focused = 0;
    if (threadManager->IsThreadFocus(&focused) >= 0)
    {
        return focused != 0;
    }
    return isForegroundInput();
}

template <typename Session> bool ActivateFocusSession(Session &session)
{
    if (session.IsLocalSessionResetPending())
    {
        return false;
    }
    // Connect reverse channels before Main, then establish lifecycle ordering.
    if (!session.ConnectAllPipes())
    {
        return false;
    }
    if (session.IsLocalSessionResetPending())
    {
        return false;
    }

    // A lifecycle write can itself discover a stale Main handle and mark the
    // session dirty. Iterate a small bounded number of times so the newly
    // generated token is the one ultimately acknowledged by the worker pipe.
    for (int attempt = 0; attempt < kActivationAttempts; ++attempt)
    {
        if (session.IsLocalSessionResetPending())
        {
            return false;
        }
        if (!session.FlushFocusReset())
        {
            return false;
        }
        if (session.IsLocalSessionResetPending())
        {
            return false;
        }
        if (!session.IsActivationRequired())
        {
            if (session.IsWorkerFocusAcknowledged())
            {
                session.FlushFocusField();
                return true;
            }
            break;
        }

        // Every activation path ends here, including a TIP that has just been
        // activated in a process started in the background (headless Chromium
        // under Playwright, WebView2 before its window shows) and ordinary
        // background packets. Only the TSF thread that currently owns input
        // focus may replace the Server's active client and composition. Keep
        // pending activation intact until thread focus returns; this is not a
        // failure of the transport. Already acknowledged sessions may still
        // clean up.
        const bool threadFocused = session.IsThreadFocused();
        session.ReportFocusGate(threadFocused);
        if (!threadFocused)
        {
            return false;
        }

        const std::uint64_t token = session.ExpectedFocusToken();
        if (!session.SendActivation(token))
        {
            return false;
        }
        // Every activation starts a fresh record on the Server; report the
        // focused field again once the worker acknowledged this token.
        session.ForgetPublishedFocusField();
        if (session.IsLocalSessionResetPending())
        {
            return false;
        }

        const bool tokenStillCurrent = session.ExpectedFocusToken() == token;
        if (tokenStillCurrent)
        {
            session.ClearActivationRequired();
        }
        if (!session.IsFocusResetPending() && !session.IsActivationRequired())
        {
            break;
        }
    }

    // ClientActivated is not complete until the worker channel echoes the
    // exact focus token. This closes the first-key window and rejects stale
    // markers that were buffered before OnKill.
    if (session.HasAcknowledgementChannel())
    {
        const std::uint64_t deadline = session.NowMs() + kAcknowledgementTimeoutMs;
        for (;;)
        {
            if (session.IsLocalSessionResetPending())
            {
                return false;
            }
            if (session.IsWorkerFocusAcknowledged())
            {
                session.FlushFocusField();
                return true;
            }
            const std::uint64_t now = session.NowMs();
            if (now >= deadline)
            {
                break;
            }
            // Block until the IPC worker records the acknowledgement. Sleep(1)
            // rounds up to a timer tick (~15.6 ms by default), so every focus
            // change paid a tick even though the echo arrives in well under a
            // millisecond. The check above runs after every wake-up and the
            // worker signals after its release stores, so a wake-up cannot be
            // lost; a stale signal only costs one more pass. Like Sleep, this
            // wait does not pump messages, so no TSF callback can re-enter here.
            if (!session.TryBlockOnAcknowledgementEvent(static_cast<std::uint32_t>(deadline - now)))
            {
                session.SleepOneTick();
            }
        }
        session.MarkSessionDirty();
    }
    return !session.HasAcknowledgementChannel();
}
} // namespace FanyImeFocusActivation
