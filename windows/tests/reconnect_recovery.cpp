#include "IPC/FocusRecovery.h"

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#define CHECK(condition)                                                                                               \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(condition))                                                                                              \
        {                                                                                                              \
            std::cerr << "Failed at line " << __LINE__ << ": " << #condition << '\n';                                  \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (false)

namespace
{
using namespace FanyImeFocusRecovery;
using Log = std::vector<std::string>;

constexpr RetryDelays kDelays{50, 2000};

struct Host
{
    bool connected = true;
    bool threadFocused = true;
    bool localResetPending = false;
    bool resetClears = true;
    bool activates = true;
    bool focusStateOwner = true;
    bool documentFocused = true;
    bool lostToTextInputHost = false;
    std::uint32_t delayMs = 100;
    std::uint32_t delayAfterReset = 0;
    Log log;

    bool IsConnected()
    {
        return connected;
    }
    void MarkConnected()
    {
        log.push_back("markConnected");
        connected = true;
    }
    bool IsThreadFocused()
    {
        return threadFocused;
    }
    bool IsFocusStateOwner()
    {
        return focusStateOwner;
    }
    bool HasFocusedDocument()
    {
        log.push_back("queryDocument");
        return documentFocused;
    }
    bool WasFocusLostToTextInputHost()
    {
        return lostToTextInputHost;
    }
    void ForgetTextInputHostFocusLoss()
    {
        log.push_back("forgetHostLoss");
        lostToTextInputHost = false;
    }
    void RequireFocusActivation()
    {
        log.push_back("requireActivation");
    }
    bool ActivateFocusSession()
    {
        log.push_back("activate");
        return activates;
    }
    bool IsLocalSessionResetPending()
    {
        return localResetPending;
    }
    unsigned LocalSessionResetToken()
    {
        return 7;
    }
    void RequestLocalSessionReset(unsigned token)
    {
        log.push_back("reset(" + std::to_string(token) + ")");
        if (resetClears)
            localResetPending = false;
        if (delayAfterReset != 0)
            delayMs = delayAfterReset;
    }
    std::uint32_t RetryDelayMs()
    {
        return delayMs;
    }
    void SetRetryDelayMs(std::uint32_t value)
    {
        log.push_back("delay(" + std::to_string(value) + ")");
        delayMs = value;
    }
    void ArmRetryTimer()
    {
        log.push_back("arm(" + std::to_string(delayMs) + ")");
    }
    void StopRetryTimer()
    {
        log.push_back("stopTimer");
    }
    void ForgetFailures()
    {
        log.push_back("forgetFailures");
    }
    void LeaveServerUnavailableFallback()
    {
        log.push_back("leaveFallback");
    }
    void DrainDeferredKeys()
    {
        log.push_back("drain");
    }
    void SendStatusSnapshot()
    {
        log.push_back("snapshot");
    }
    void PostReconnect()
    {
        log.push_back("postReconnect");
    }
    void ClearSmartPunctuationAction()
    {
        log.push_back("clearPunctuation");
    }
    void RefreshLanguageBarThemeIcons()
    {
        log.push_back("theme");
    }
};

Log Message(Host host)
{
    HandleReconnectMessage(host, kDelays);
    return host.log;
}

Log Timer(Host host)
{
    HandleRetryTimer(host, kDelays);
    return host.log;
}

Log ThreadFocus(Host host)
{
    HandleThreadFocusReturn(host);
    return host.log;
}
} // namespace

int main()
{
    const Log resumed = {"activate", "stopTimer", "delay(50)", "forgetFailures", "leaveFallback", "snapshot", "drain"};
    Host offline;
    offline.activates = false;

    {
        CHECK((Message(offline) == Log{"activate", "delay(50)", "arm(50)"}));
        CHECK(Timer(Host{}) == resumed);
        CHECK(Message(Host{}) == resumed);
    }
    {
        CHECK((Timer(offline) == Log{"activate", "delay(200)", "arm(200)"}));
        Host slow = offline;
        slow.delayMs = 1600;
        CHECK((Timer(slow) == Log{"activate", "delay(2000)", "arm(2000)"}));
    }
    {
        Host resetting;
        resetting.localResetPending = true;
        CHECK((Message(resetting) == Log{"delay(50)", "arm(50)"}));

        Host held = resetting;
        held.resetClears = false;
        CHECK((Timer(held) == Log{"reset(7)", "delay(200)", "arm(200)"}));
        held.delayAfterReset = 50;
        CHECK((Timer(held) == Log{"reset(7)", "delay(100)", "arm(100)"}));

        Log released = {"reset(7)"};
        released.insert(released.end(), resumed.begin(), resumed.end());
        CHECK(Timer(resetting) == released);
    }
    {
        const Log abandoned = {"stopTimer", "forgetFailures"};
        Host disconnected;
        disconnected.connected = false;
        Host background;
        background.threadFocused = false;
        CHECK(Timer(disconnected) == abandoned);
        CHECK(Timer(background) == abandoned);
        disconnected.localResetPending = true;
        CHECK(Timer(disconnected) == abandoned);
        CHECK(Message(background) == Log{"stopTimer"});
        background.connected = false;
        CHECK(Message(background) == Log{"stopTimer"});
        disconnected.localResetPending = false;
        CHECK(Message(disconnected).empty());
    }
    {
        const Log reclaim = {"theme",         "queryDocument",     "clearPunctuation",
                             "markConnected", "requireActivation", "forgetHostLoss",
                             "postReconnect", "snapshot"};
        const Log resume = {"theme", "queryDocument", "postReconnect", "snapshot"};
        const Log noDocument = {"theme", "queryDocument", "snapshot"};

        Host background;
        background.connected = false;
        background.threadFocused = false;
        CHECK(ThreadFocus(background) == Log{"theme"});
        Host notOwner;
        notOwner.connected = false;
        notOwner.focusStateOwner = false;
        CHECK(ThreadFocus(notOwner) == Log{"theme"});
        Host firstReturn;
        firstReturn.connected = false;
        CHECK(ThreadFocus(firstReturn) == reclaim);
        CHECK(ThreadFocus(Host{}) == resume);
        Host fromHost;
        fromHost.lostToTextInputHost = true;
        CHECK(ThreadFocus(fromHost) == reclaim);
        firstReturn.documentFocused = false;
        CHECK(ThreadFocus(firstReturn) == noDocument);
        fromHost.documentFocused = false;
        CHECK(ThreadFocus(fromHost) == noDocument);
    }
    {
        CHECK(CanLeaveServerUnavailableFallback({true, false, true}));
        CHECK(!CanLeaveServerUnavailableFallback({false, false, true}));
        CHECK(!CanLeaveServerUnavailableFallback({true, true, true}));
        CHECK(!CanLeaveServerUnavailableFallback({true, false, false}));
    }

    std::cout << "Reconnect recovery order and offline-composition guards passed\n";
    return 0;
}
