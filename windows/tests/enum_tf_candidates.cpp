#include "Private.h"
#include "EnumTfCandidates.h"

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

struct Candidate final : ITfCandidateString
{
    ULONG references = 1;

    STDMETHODIMP QueryInterface(REFIID, void **object) override
    {
        *object = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override
    {
        return ++references;
    }
    STDMETHODIMP_(ULONG) Release() override
    {
        return --references;
    }
    STDMETHODIMP GetString(BSTR *) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP GetIndex(ULONG *) override
    {
        return E_NOTIMPL;
    }
};
} // namespace

int main()
{
    Candidate candidates[3];
    CMetasequoiaImeArray<ITfCandidateString *> items;
    for (Candidate &candidate : candidates)
        *items.Append() = &candidate;

    IEnumTfCandidates *enumerator = nullptr;
    CHECK(CEnumTfCandidates::CreateInstance(&enumerator, items) == S_OK);

    ITfCandidateString *fetched[4] = {};
    ULONG count = 0;
    CHECK(enumerator->Next(4, fetched, &count) == S_FALSE);
    CHECK(count == 3);
    for (int index = 0; index < 3; ++index)
    {
        CHECK(fetched[index] == &candidates[index]);
        CHECK(candidates[index].references == 2);
    }
    CHECK(fetched[3] == nullptr);

    enumerator->Release();
    return failures == 0 ? 0 : 1;
}
