#pragma once

#include "FocusRecovery.h"
#include "LocalResetText.h"

#include <Windows.h>

#include <atomic>
#include <cstdint>

// Belongs to one service instance.
//
// Threads: the focus reset and activation debts are plain fields of the TSF thread. The IPC worker reads the tokens and
// the local reset gate, so those are atomic, published with release and read with acquire; the worker itself writes
// only through AcknowledgeFocus and ForgetAcknowledgement.
class FocusSession
{
  public:
    void BeginTipActivation()
    {
        focusResetPending_ = false;
        activationRequired_ = false;
        ForgetAcknowledgement();
        localResetPending_.store(false, std::memory_order_release);
    }

    void RequireActivation(std::uint64_t token)
    {
        activationRequired_ = true;
        expectedToken_.store(token, std::memory_order_release);
        ForgetAcknowledgement();
    }

    void LoseFocus()
    {
        focusResetPending_ = true;
        activationRequired_ = false;
        expectedToken_.store(0, std::memory_order_release);
        ForgetAcknowledgement();
    }

    void ForgetFocusDebts()
    {
        focusResetPending_ = false;
        activationRequired_ = false;
    }

    bool IsFocusResetPending() const
    {
        return focusResetPending_;
    }

    void SettleFocusReset()
    {
        focusResetPending_ = false;
    }

    bool IsActivationRequired() const
    {
        return activationRequired_;
    }

    void SettleActivation()
    {
        activationRequired_ = false;
    }

    // Set by the TSF thread before the worker starts and cleared after it has joined. Null falls back to polling.
    void UseAcknowledgementEvent(HANDLE event)
    {
        acknowledgementEvent_ = event;
    }

    void AcknowledgeFocus(std::uint64_t token)
    {
        const std::uint64_t expected = expectedToken_.load(std::memory_order_acquire);
        if (expected == 0 || token != expected)
        {
            return;
        }
        acknowledgedToken_.store(token, std::memory_order_release);
        if (acknowledgementEvent_)
        {
            SetEvent(acknowledgementEvent_);
        }
    }

    bool TryBlockOnAcknowledgement(DWORD timeoutMs) const
    {
        return acknowledgementEvent_ && WaitForSingleObject(acknowledgementEvent_, timeoutMs) != WAIT_FAILED;
    }

    void ForgetAcknowledgement()
    {
        acknowledgedToken_.store(0, std::memory_order_release);
    }

    std::uint64_t ExpectedToken() const
    {
        return expectedToken_.load(std::memory_order_acquire);
    }

    bool IsAcknowledged() const
    {
        const std::uint64_t expected = ExpectedToken();
        return expected != 0 && AcknowledgedToken() == expected;
    }

    bool AcceptsDeliveries() const
    {
        return AcknowledgedToken() != 0 && !IsLocalResetPending();
    }

    bool IsOpenFor(std::uint64_t token) const
    {
        return token != 0 && AcknowledgedToken() == token &&
               (!IsLocalResetPending() || LocalResetWaitsForQueuedSessions()) && ExpectedToken() == token;
    }

    FanyImeFocusRecovery::FallbackFacts FallbackFacts(bool fallbackActive, bool composing) const
    {
        FanyImeFocusRecovery::FallbackFacts facts;
        facts.active = fallbackActive;
        facts.composing = composing;
        facts.acknowledged = IsAcknowledged();
        return facts;
    }

    bool IsLocalResetPending() const
    {
        return localResetPending_.load(std::memory_order_acquire);
    }

    UINT LocalResetToken() const
    {
        return localResetToken_.load(std::memory_order_acquire);
    }

    bool IsLocalResetOpen(UINT token) const
    {
        return IsLocalResetPending() && LocalResetToken() == token;
    }

    bool LocalResetKeepsTypedText() const
    {
        return localResetText_.load(std::memory_order_acquire) != LocalResetText::Discard;
    }

    bool LocalResetWaitsForQueuedSessions() const
    {
        return IsLocalResetPending() &&
               localResetText_.load(std::memory_order_acquire) == LocalResetText::KeepBehindQueuedSessions;
    }

    void DiscardTypedTextOnLocalReset()
    {
        localResetText_.store(LocalResetText::Discard, std::memory_order_release);
    }

    void OpenLocalReset(UINT token, LocalResetText text)
    {
        localResetText_.store(text, std::memory_order_release);
        localResetToken_.store(token, std::memory_order_release);
        localResetPending_.store(true, std::memory_order_release);
    }

    bool CompleteLocalReset(UINT token)
    {
        if (LocalResetToken() != token)
        {
            return false;
        }
        localResetPending_.store(false, std::memory_order_release);
        return true;
    }

    void AbandonLocalReset()
    {
        localResetPending_.store(false, std::memory_order_release);
    }

  private:
    std::uint64_t AcknowledgedToken() const
    {
        return acknowledgedToken_.load(std::memory_order_acquire);
    }

    std::atomic<std::uint64_t> expectedToken_{0};
    std::atomic<std::uint64_t> acknowledgedToken_{0};
    std::atomic<bool> localResetPending_{false};
    std::atomic<UINT> localResetToken_{0};
    std::atomic<LocalResetText> localResetText_{LocalResetText::Discard};
    bool focusResetPending_ = false;
    bool activationRequired_ = false;
    HANDLE acknowledgementEvent_ = nullptr;
};
