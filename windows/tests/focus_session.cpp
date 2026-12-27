#include "IPC/FocusSession.h"

#include <cstdio>

using FanyImeFocusRecovery::CanLeaveServerUnavailableFallback;

namespace
{
int failures = 0;

#define CHECK(condition)                                                                                               \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(condition))                                                                                              \
        {                                                                                                              \
            std::printf("line %d: %s\n", __LINE__, #condition);                                                        \
            ++failures;                                                                                                \
        }                                                                                                              \
    } while (0)

struct Event
{
    HANDLE handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ~Event()
    {
        CloseHandle(handle);
    }
    bool Signalled() const
    {
        return WaitForSingleObject(handle, 0) == WAIT_OBJECT_0;
    }
};

bool CanLeaveFallback(const FocusSession &session)
{
    return CanLeaveServerUnavailableFallback(session.FallbackFacts(true, false));
}

void AnActivationIsOpenOnlyOnceItsOwnTokenComesBack()
{
    Event event;
    FocusSession session;
    session.UseAcknowledgementEvent(event.handle);
    CHECK(!session.IsAcknowledged() && !session.IsOpenFor(0));
    session.AcknowledgeFocus(0);
    CHECK(!session.AcceptsDeliveries() && !event.Signalled());

    session.RequireActivation(7);
    CHECK(session.IsActivationRequired() && session.ExpectedToken() == 7);
    CHECK(!session.IsAcknowledged() && !CanLeaveFallback(session));
    session.AcknowledgeFocus(6);
    CHECK(!session.AcceptsDeliveries() && !event.Signalled());
    session.AcknowledgeFocus(7);
    CHECK(event.Signalled());
    CHECK(session.IsAcknowledged() && session.IsOpenFor(7) && !session.IsOpenFor(8) && session.AcceptsDeliveries());
    CHECK(CanLeaveFallback(session));
    CHECK(!CanLeaveServerUnavailableFallback(session.FallbackFacts(true, true)));
    CHECK(!CanLeaveServerUnavailableFallback(session.FallbackFacts(false, false)));
}

void AnAcknowledgementDoesNotOutliveTheTokenItAnswered()
{
    FocusSession session;
    session.RequireActivation(7);
    session.AcknowledgeFocus(7);

    session.RequireActivation(8);
    CHECK(!session.AcceptsDeliveries() && !session.IsAcknowledged() && !session.IsOpenFor(7) && !session.IsOpenFor(8));
    CHECK(!session.AcceptsDeliveries() && !CanLeaveFallback(session));
    session.AcknowledgeFocus(7);
    CHECK(!session.AcceptsDeliveries() && !session.IsOpenFor(7));

    session.AcknowledgeFocus(8);
    session.ForgetAcknowledgement();
    CHECK(!session.AcceptsDeliveries() && !CanLeaveFallback(session) && session.ExpectedToken() == 8);
    CHECK(!session.IsAcknowledged() && !session.IsOpenFor(8));
}

void FocusLossOwesASuspendAndForgetsTheToken()
{
    FocusSession session;
    session.RequireActivation(7);
    session.AcknowledgeFocus(7);
    session.LoseFocus();
    CHECK(session.IsFocusResetPending() && !session.IsActivationRequired() && session.ExpectedToken() == 0);
    CHECK(!session.IsAcknowledged() && !session.AcceptsDeliveries() && !CanLeaveFallback(session));
    session.AcknowledgeFocus(7);
    CHECK(!session.AcceptsDeliveries());

    session.RequireActivation(8);
    CHECK(session.IsFocusResetPending());
    session.SettleFocusReset();
    session.SettleActivation();
    CHECK(!session.IsFocusResetPending() && !session.IsActivationRequired() && session.ExpectedToken() == 8);
}

void ALocalResetIsReleasedOnlyByItsOwnToken()
{
    FocusSession session;
    session.RequireActivation(7);
    session.AcknowledgeFocus(7);
    CHECK(!session.IsLocalResetPending() && !session.IsLocalResetOpen(0));
    session.OpenLocalReset(3, LocalResetText::Keep);
    CHECK(session.LocalResetKeepsTypedText());
    session.DiscardTypedTextOnLocalReset();
    CHECK(!session.LocalResetKeepsTypedText());
    CHECK(session.IsLocalResetOpen(3) && session.LocalResetToken() == 3);
    CHECK(!session.IsOpenFor(7) && !session.AcceptsDeliveries() && session.IsAcknowledged());
    session.OpenLocalReset(4, LocalResetText::Discard);
    CHECK(!session.CompleteLocalReset(3));
    CHECK(session.IsLocalResetOpen(4) && !session.IsLocalResetOpen(3));
    CHECK(session.CompleteLocalReset(4));
    CHECK(!session.IsLocalResetPending() && !session.IsLocalResetOpen(4) && session.IsOpenFor(7));

    // Sessions already asked for when the caret left the composition still run; nothing else gets through.
    session.OpenLocalReset(5, LocalResetText::KeepBehindQueuedSessions);
    CHECK(session.IsOpenFor(7) && !session.AcceptsDeliveries() && session.LocalResetKeepsTypedText());
    session.OpenLocalReset(5, LocalResetText::Keep);
    CHECK(!session.IsOpenFor(7));

    session.OpenLocalReset(5, LocalResetText::Discard);
    session.AbandonLocalReset();
    CHECK(!session.IsLocalResetPending());
    session.OpenLocalReset(6, LocalResetText::KeepBehindQueuedSessions);
    CHECK(session.CompleteLocalReset(6) && !session.LocalResetWaitsForQueuedSessions());
}
} // namespace

int main()
{
    AnActivationIsOpenOnlyOnceItsOwnTokenComesBack();
    AnAcknowledgementDoesNotOutliveTheTokenItAnswered();
    FocusLossOwesASuspendAndForgetsTheToken();
    ALocalResetIsReleasedOnlyByItsOwnToken();
    return failures == 0 ? 0 : 1;
}
