#include "IPC/FocusActivation.h"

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
using Log = std::vector<std::string>;

struct Session
{
    bool localResetPending = false;
    bool focusResetPending = false;
    bool activationRequired = true;
    bool acknowledged = false;
    bool hasAcknowledgementChannel = true;
    std::uint64_t expectedToken = 42;
    std::uint64_t nowMs = 1000;

    bool transportReady = true;
    bool resetWritable = true;
    bool activationWritable = true;
    bool threadFocused = true;
    bool echoes = true;
    bool loseFocusWhileConnecting = false;
    int rotationsDuringSend = 0;
    std::uint64_t echoAfterMs = 0;
    std::uint64_t echoAt = UINT64_MAX;
    std::string resetsDuring;

    std::uint64_t sentToken = 0;
    int sends = 0;
    Log log;

    bool Activate()
    {
        log.clear();
        return FanyImeFocusActivation::ActivateFocusSession(*this);
    }

    int Count(const std::string &call) const
    {
        int count = 0;
        for (const std::string &seen : log)
            count += seen.rfind(call, 0) == 0 ? 1 : 0;
        return count;
    }

    void Record(const std::string &call)
    {
        log.push_back(call);
        if (!resetsDuring.empty() && call.rfind(resetsDuring, 0) == 0)
            localResetPending = true;
    }

    bool IsLocalSessionResetPending()
    {
        return localResetPending;
    }
    bool ConnectAllPipes()
    {
        Record("connect");
        if (loseFocusWhileConnecting)
            threadFocused = false;
        return transportReady;
    }
    bool FlushFocusReset()
    {
        Record("flushReset");
        if (resetWritable)
            focusResetPending = false;
        return resetWritable;
    }
    bool IsFocusResetPending()
    {
        return focusResetPending;
    }
    bool IsActivationRequired()
    {
        return activationRequired;
    }
    void ClearActivationRequired()
    {
        Record("clearRequired");
        activationRequired = false;
    }
    bool IsThreadFocused()
    {
        Record("focus?");
        return threadFocused;
    }
    void ReportFocusGate(bool allowed)
    {
        Record(allowed ? "gate(1)" : "gate(0)");
    }
    std::uint64_t ExpectedFocusToken()
    {
        return expectedToken;
    }
    bool SendActivation(std::uint64_t token)
    {
        Record("send(" + std::to_string(token) + ")");
        if (!activationWritable)
            return false;
        ++sends;
        sentToken = token;
        if (rotationsDuringSend > 0)
        {
            --rotationsDuringSend;
            ++expectedToken;
        }
        else if (echoes)
        {
            echoAt = nowMs + echoAfterMs;
            acknowledged = echoAfterMs == 0;
        }
        return true;
    }
    void ForgetPublishedFocusField()
    {
        Record("forgetField");
    }
    void FlushFocusField()
    {
        Record("flushField");
    }
    bool IsWorkerFocusAcknowledged()
    {
        return !hasAcknowledgementChannel || acknowledged;
    }
    bool HasAcknowledgementChannel()
    {
        return hasAcknowledgementChannel;
    }
    std::uint64_t NowMs()
    {
        return nowMs;
    }
    bool TryBlockOnAcknowledgementEvent(std::uint32_t timeoutMs)
    {
        Record("wait(" + std::to_string(timeoutMs) + ")");
        if (!eventUsable)
            return false;
        if (echoes && echoAt <= nowMs + timeoutMs)
        {
            nowMs = echoAt;
            acknowledged = true;
        }
        else
        {
            nowMs += timeoutMs;
        }
        return true;
    }
    void SleepOneTick()
    {
        Record("sleep");
        nowMs += 100;
    }
    void MarkSessionDirty()
    {
        Record("dirty");
    }

    bool eventUsable = true;
};

struct ThreadManager
{
    bool focused = false;
    bool querySucceeds = true;
    long IsThreadFocus(int *value)
    {
        *value = focused;
        return querySucceeds ? 0 : -1;
    }
};
} // namespace

int main()
{
    {
        int asked = 0;
        bool foreground = false;
        const auto win32 = [&] {
            ++asked;
            return foreground;
        };
        using FanyImeFocusActivation::QueryThreadFocus;
        CHECK(!QueryThreadFocus(static_cast<ThreadManager *>(nullptr), win32));
        ThreadManager manager;
        foreground = true;
        CHECK(!QueryThreadFocus(&manager, win32));
        manager.focused = true;
        foreground = false;
        CHECK(QueryThreadFocus(&manager, win32));
        CHECK(asked == 0);
        manager.querySucceeds = false;
        CHECK(!QueryThreadFocus(&manager, win32));
        manager.focused = false;
        foreground = true;
        CHECK(QueryThreadFocus(&manager, win32));
        CHECK(asked == 2);
    }

    const Log activated = {"connect",  "flushReset",  "focus?",        "gate(1)",
                           "send(42)", "forgetField", "clearRequired", "flushField"};
    const Log cleanup = {"connect", "flushReset", "flushField"};
    const Log deferred = {"connect", "flushReset", "focus?", "gate(0)"};

    {
        Session s;
        s.threadFocused = false;
        CHECK(!s.Activate());
        CHECK(s.log == deferred);
        CHECK(s.activationRequired && s.expectedToken == 42 && s.sends == 0);

        s.threadFocused = true;
        s.loseFocusWhileConnecting = true;
        CHECK(!s.Activate());
        CHECK(s.log == deferred && s.sends == 0 && s.activationRequired);

        s.loseFocusWhileConnecting = false;
        s.threadFocused = true;
        CHECK(s.Activate());
        CHECK(s.log == activated);
        CHECK(s.sends == 1 && s.sentToken == 42 && !s.activationRequired && s.acknowledged);

        CHECK(s.Activate());
        CHECK(s.log == cleanup && s.sends == 1);

        s.threadFocused = false;
        CHECK(s.Activate());
        CHECK(s.log == cleanup);

        s.activationRequired = true;
        s.acknowledged = false;
        s.expectedToken = 43;
        CHECK(!s.Activate());
        CHECK(s.log == deferred && s.sends == 1 && s.activationRequired);

        s.threadFocused = true;
        s.localResetPending = true;
        CHECK(!s.Activate());
        CHECK(s.log.empty());
        s.localResetPending = false;
        s.transportReady = false;
        CHECK(!s.Activate());
        CHECK(s.log == Log{"connect"} && s.sends == 1 && s.activationRequired);
        s.transportReady = true;
        CHECK(s.Activate());
        CHECK(s.sends == 2 && s.sentToken == 43 && s.Count("dirty") == 0);
    }
    {
        Session s;
        s.focusResetPending = true;
        s.resetWritable = false;
        CHECK(!s.Activate());
        CHECK((s.log == Log{"connect", "flushReset"}) && s.focusResetPending);
        s.resetWritable = true;
        s.activationWritable = false;
        CHECK(!s.Activate());
        CHECK((s.log == Log{"connect", "flushReset", "focus?", "gate(1)", "send(42)"}));
        CHECK(s.activationRequired);
    }
    {
        Session s;
        s.rotationsDuringSend = 1;
        CHECK(s.Activate());
        CHECK((s.log == Log{"connect", "flushReset", "focus?", "gate(1)", "send(42)", "forgetField", "flushReset",
                            "focus?", "gate(1)", "send(43)", "forgetField", "clearRequired", "flushField"}));
    }
    {
        Session s;
        s.rotationsDuringSend = 9;
        CHECK(!s.Activate());
        CHECK(s.sends == 3 && s.sentToken == 44 && s.activationRequired);
        CHECK(s.Count("clearRequired") == 0 && s.Count("dirty") == 1 && s.log.back() == "dirty");
    }
    {
        Session s;
        s.echoAfterMs = 100;
        CHECK(s.Activate());
        CHECK((s.log == Log{"connect", "flushReset", "focus?", "gate(1)", "send(42)", "forgetField", "clearRequired",
                            "wait(150)", "flushField"}));
    }
    {
        Session s;
        s.echoes = false;
        CHECK(!s.Activate());
        CHECK((s.log == Log{"connect", "flushReset", "focus?", "gate(1)", "send(42)", "forgetField", "clearRequired",
                            "wait(150)", "dirty"}));
        CHECK(s.nowMs == 1150);
    }
    {
        Session s;
        s.echoes = false;
        s.eventUsable = false;
        CHECK(!s.Activate());
        CHECK((s.log == Log{"connect", "flushReset", "focus?", "gate(1)", "send(42)", "forgetField", "clearRequired",
                            "wait(150)", "sleep", "wait(50)", "sleep", "dirty"}));
    }
    {
        Session s;
        s.activationRequired = false;
        s.echoAt = 1040;
        CHECK(s.Activate());
        CHECK((s.log == Log{"connect", "flushReset", "wait(150)", "flushField"}));
        CHECK(s.sends == 0);
    }
    {
        Session s;
        s.echoes = false;
        s.hasAcknowledgementChannel = false;
        CHECK(s.Activate());
        CHECK(s.Count("wait") == 0 && s.Count("flushField") == 0 && s.Count("dirty") == 0);
    }
    {
        const struct
        {
            const char *call;
            Log log;
        } interruptions[] = {
            {"connect", {"connect"}},
            {"flushReset", {"connect", "flushReset"}},
            {"send", {"connect", "flushReset", "focus?", "gate(1)", "send(42)", "forgetField"}},
            {"wait",
             {"connect", "flushReset", "focus?", "gate(1)", "send(42)", "forgetField", "clearRequired", "wait(150)"}},
        };
        for (const auto &interruption : interruptions)
        {
            Session s;
            s.echoAfterMs = 100;
            s.resetsDuring = interruption.call;
            CHECK(!s.Activate());
            CHECK(s.log == interruption.log);
        }
    }

    std::cout << "Focus activation order and guards passed\n";
    return 0;
}
