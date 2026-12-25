#include "tests/includes/test_framework.h"
#include "window/candidate_present.h"

#include <string>
#include <vector>

namespace
{
using FanyImeUi::CandidatePresentFailure;
using FanyImeUi::CandidatePresentRecovery;
using FanyImeUi::DrawCandidateFrame;

struct FakeDevice
{
    std::string failAt;
    std::string calls;

    void Note(const char *call)
    {
        calls += call;
        calls += ' ';
    }
    bool EnsureForComposition(HWND)
    {
        Note("ensure");
        return failAt != "ensure" && failAt != "ensure-resize";
    }
    bool Resize(UINT, UINT)
    {
        Note("resize");
        return failAt != "resize";
    }
    void BeginFrame()
    {
        Note("frame");
    }
    bool BeginDraw()
    {
        Note("begin");
        return failAt != "begin-draw";
    }
    HRESULT EndDraw()
    {
        Note("end");
        if (failAt == "device-lost")
            return D2DERR_RECREATE_TARGET;
        return failAt == "end-draw" ? D2DERR_WRONG_STATE : S_OK;
    }
    HRESULT Present()
    {
        Note("present");
        return failAt == "present" ? DXGI_ERROR_DEVICE_REMOVED : S_OK;
    }
    bool LastFailureWasResize() const
    {
        return failAt == "ensure-resize";
    }
    HRESULT LastError() const
    {
        return E_OUTOFMEMORY;
    }
    void DiscardTarget()
    {
        Note("discard");
    }
};

struct FakeHost : CandidatePresentRecovery::Host
{
    bool visible = false;
    int withdrawals = 0;
    int cancels = 0;
    int requests = 0;
    std::vector<UINT> delays;

    bool shown() const override
    {
        return visible;
    }
    void withdraw() override
    {
        visible = false;
        ++withdrawals;
    }
    void schedule_retry(UINT delayMs) override
    {
        delays.push_back(delayMs);
    }
    void cancel_retry() override
    {
        ++cancels;
    }
    void request_show() override
    {
        ++requests;
    }
};

auto Draw(FakeDevice &device)
{
    return DrawCandidateFrame(device, nullptr, 10, 10, [&] { device.Note("paint"); });
}

const std::vector<UINT> kAllDelays{50, 200, 500, 1000, 2000};

TEST_CASE(CandidatePresentDrawsEachStepOnce)
{
    FakeDevice device;
    REQUIRE(!Draw(device).has_value());
    REQUIRE_EQ(device.calls, std::string("ensure resize frame begin paint end present "));
}

TEST_CASE(CandidatePresentReportsEveryFailingStepAndDropsTheTarget)
{
    const struct
    {
        const char *failAt;
        std::wstring step;
        HRESULT error;
        const char *calls;
    } cases[] = {
        {"ensure", L"ensure-device", E_OUTOFMEMORY, "ensure discard "},
        {"ensure-resize", L"resize", E_OUTOFMEMORY, "ensure discard "},
        {"resize", L"resize", E_OUTOFMEMORY, "ensure resize discard "},
        {"begin-draw", L"begin-draw", E_OUTOFMEMORY, "ensure resize frame begin discard "},
        {"end-draw", L"end-draw", D2DERR_WRONG_STATE, "ensure resize frame begin paint end discard "},
        {"present", L"present", DXGI_ERROR_DEVICE_REMOVED, "ensure resize frame begin paint end present discard "},
    };
    for (const auto &c : cases)
    {
        FakeDevice device{c.failAt};
        const auto failure = Draw(device);
        REQUIRE(failure.has_value());
        REQUIRE_EQ(std::wstring(failure->step), c.step);
        REQUIRE_EQ(failure->error, c.error);
        REQUIRE_EQ(device.calls, std::string(c.calls));
    }
}

TEST_CASE(CandidatePresentShowsAnIncompleteFrameOnlyWhenTheDeviceSurvived)
{
    FakeDevice device{"end-draw"};
    CandidatePresentFailure tolerated{};
    REQUIRE(!DrawCandidateFrame(device, nullptr, 10, 10, [] {}, &tolerated).has_value());
    REQUIRE_EQ(tolerated.error, D2DERR_WRONG_STATE);
    REQUIRE_EQ(device.calls, std::string("ensure resize frame begin end present "));

    FakeDevice lost{"device-lost"};
    const auto lostFrame = DrawCandidateFrame(lost, nullptr, 10, 10, [] {}, &tolerated);
    REQUIRE(lostFrame.has_value() && !lostFrame->drawError);

    FakeDevice strict{"end-draw"};
    REQUIRE(Draw(strict)->drawError);
}

TEST_CASE(CandidatePresentAllowsAnIncompleteFrameAfterTheRetriesFailToDraw)
{
    FakeHost host;
    CandidatePresentRecovery recovery(host);
    // 组字一次次结束又开始，画不全的次数照样累计。
    for (int attempt = 0; attempt < 5; ++attempt)
    {
        REQUIRE(!recovery.ShowIncomplete());
        recovery.Failed(true, true);
        recovery.Reset();
    }
    REQUIRE(recovery.ShowIncomplete());
    recovery.Succeeded(true, false);
    REQUIRE(recovery.ShowIncomplete());
    recovery.Succeeded(true);
    REQUIRE(!recovery.ShowIncomplete());
}

TEST_CASE(CandidatePresentFailedRevealWithdrawsAndRetries)
{
    FakeHost host;
    CandidatePresentRecovery recovery(host);
    recovery.Failed(true);
    REQUIRE_EQ(host.withdrawals, 1);
    REQUIRE_EQ(host.delays, std::vector<UINT>{50});
    REQUIRE_EQ(host.requests, 0);
    recovery.RetryDue();
    REQUIRE_EQ(host.requests, 1);
}

TEST_CASE(CandidatePresentFailedRepaintOfShownWindowWithdraws)
{
    FakeHost host;
    host.visible = true;
    CandidatePresentRecovery recovery(host);
    recovery.Failed(false);
    REQUIRE_EQ(host.withdrawals, 1);
    REQUIRE_EQ(host.delays, std::vector<UINT>{50});
}

TEST_CASE(CandidatePresentFailedPaintOfHiddenWindowDoesNothing)
{
    FakeHost host;
    CandidatePresentRecovery recovery(host);
    recovery.Failed(false);
    REQUIRE_EQ(host.withdrawals, 0);
    REQUIRE(host.delays.empty());
}

TEST_CASE(CandidatePresentRetriesBackOffThenGiveUp)
{
    FakeHost host;
    CandidatePresentRecovery recovery(host);
    for (int attempt = 0; attempt < 20; ++attempt)
    {
        recovery.Failed(true);
        recovery.RetryDue();
    }
    REQUIRE_EQ(host.delays, kAllDelays);
    REQUIRE_EQ(host.requests, 5);
    REQUIRE_EQ(host.withdrawals, 20);
}

TEST_CASE(CandidatePresentSuccessOrHideCancelsTheRetryAndRestoresTheBudget)
{
    for (const bool hidden : {false, true})
    {
        FakeHost host;
        CandidatePresentRecovery recovery(host);
        for (int attempt = 0; attempt < 3; ++attempt)
        {
            recovery.Failed(true);
            recovery.RetryDue();
        }
        recovery.Failed(true);
        hidden ? recovery.Reset() : recovery.Succeeded(true);
        REQUIRE_EQ(host.cancels, 1);
        recovery.RetryDue();
        REQUIRE_EQ(host.requests, 3);
        recovery.Failed(true);
        REQUIRE_EQ(host.delays.back(), 50u);
    }
}

TEST_CASE(CandidatePresentRepaintOfTheCloakedWindowKeepsTheRetry)
{
    FakeHost host;
    CandidatePresentRecovery recovery(host);
    recovery.Failed(true);
    recovery.Succeeded(false);
    REQUIRE_EQ(host.cancels, 0);
    recovery.RetryDue();
    REQUIRE_EQ(host.requests, 1);
}
} // namespace
