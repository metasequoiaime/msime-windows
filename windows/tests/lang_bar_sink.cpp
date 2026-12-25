#include <initguid.h>

#include "LanguageBar/LangBarSinkSlot.h"

#include <cstdio>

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

struct Sink final : ITfLangBarItemSink
{
    ULONG references = 1;
    int updates = 0;

    STDMETHODIMP QueryInterface(REFIID, void **object) override
    {
        *object = this;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override
    {
        return ++references;
    }
    STDMETHODIMP_(ULONG) Release() override
    {
        return --references;
    }
    STDMETHODIMP OnUpdate(DWORD) override
    {
        ++updates;
        return S_OK;
    }
};
} // namespace

// The language bar manager never unadvises a sink it got cookie 0 for, so a button taken off cannot be put back.
int main()
{
    LangBarSinkSlot slot;
    Sink first;
    Sink second;
    DWORD cookie = 0;
    DWORD other = 0;
    CHECK(slot.Advise(IID_ITfLangBarItemSink, &first, &cookie) == S_OK);
    CHECK(cookie != 0);
    CHECK(slot.Advise(IID_ITfLangBarItemSink, &second, &other) == CONNECT_E_ADVISELIMIT);
    CHECK(slot.Unadvise(cookie + 1) == CONNECT_E_NOCONNECTION);

    CHECK(slot.Unadvise(cookie) == S_OK);
    CHECK(first.references == 1);
    slot.Update(TF_LBI_ICON);
    CHECK(first.updates == 0);
    CHECK(slot.Unadvise(cookie) == CONNECT_E_NOCONNECTION);

    CHECK(slot.Advise(IID_ITfLangBarItemSink, &second, &other) == S_OK);
    slot.Update(TF_LBI_ICON);
    CHECK(second.updates == 1 && first.updates == 0);
    return failures == 0 ? 0 : 1;
}
