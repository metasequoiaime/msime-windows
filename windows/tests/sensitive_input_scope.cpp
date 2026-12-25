#include <initguid.h>

#include "Key/SensitiveInputScope.h"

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

template <class Interface> struct Unowned : Interface
{
    STDMETHODIMP QueryInterface(REFIID, void **object) override
    {
        *object = this;
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override
    {
        return 1;
    }
    STDMETHODIMP_(ULONG) Release() override
    {
        return 1;
    }
};

struct Scope final : Unowned<ITfInputScope>
{
    InputScope declared = IS_DEFAULT;

    STDMETHODIMP GetInputScopes(InputScope **scopes, UINT *count) override
    {
        *scopes = static_cast<InputScope *>(CoTaskMemAlloc(sizeof(InputScope)));
        (*scopes)[0] = declared;
        *count = 1;
        return S_OK;
    }
    STDMETHODIMP GetPhrase(BSTR **, UINT *) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP GetRegularExpression(BSTR *) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP GetSRGS(BSTR *) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP GetXML(BSTR *) override
    {
        return E_NOTIMPL;
    }
};

struct Property final : Unowned<ITfReadOnlyProperty>
{
    Scope scope;

    STDMETHODIMP GetType(GUID *) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP EnumRanges(TfEditCookie, IEnumTfRanges **, ITfRange *) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP GetValue(TfEditCookie, ITfRange *, VARIANT *value) override
    {
        value->vt = VT_UNKNOWN;
        value->punkVal = &scope;
        return S_OK;
    }
    STDMETHODIMP GetContext(ITfContext **) override
    {
        return E_NOTIMPL;
    }
};

struct Context final : Unowned<ITfContext>
{
    Property input_scope;
    Unowned<IUnknown> range;

    STDMETHODIMP GetAppProperty(REFGUID guid, ITfReadOnlyProperty **property) override
    {
        if (guid != kGuidPropInputScope)
            return E_FAIL;
        *property = &input_scope;
        return S_OK;
    }
    STDMETHODIMP GetProperty(REFGUID, ITfProperty **) override
    {
        return E_FAIL;
    }
    STDMETHODIMP GetSelection(TfEditCookie, ULONG, ULONG, TF_SELECTION *selection, ULONG *fetched) override
    {
        selection->range = reinterpret_cast<ITfRange *>(&range);
        *fetched = 1;
        return S_OK;
    }
    STDMETHODIMP RequestEditSession(TfClientId, ITfEditSession *, DWORD, HRESULT *) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP InWriteSession(TfClientId, BOOL *) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP SetSelection(TfEditCookie, ULONG, const TF_SELECTION *) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP GetStart(TfEditCookie, ITfRange **) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP GetEnd(TfEditCookie, ITfRange **) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP GetActiveView(ITfContextView **) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP EnumViews(IEnumTfContextViews **) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP GetStatus(TF_STATUS *) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP TrackProperties(const GUID **, ULONG, const GUID **, ULONG, ITfReadOnlyProperty **) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP EnumProperties(IEnumTfProperties **) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP GetDocumentMgr(ITfDocumentMgr **) override
    {
        return E_NOTIMPL;
    }
    STDMETHODIMP CreateRangeBackup(TfEditCookie, ITfRange *, ITfRangeBackup **) override
    {
        return E_NOTIMPL;
    }
};

bool Reads(InputScope declared)
{
    Context context;
    context.input_scope.scope.declared = declared;
    return SelectionHasSensitiveInputScope(&context, 0);
}
} // namespace

int main()
{
    CHECK(Reads(IS_PASSWORD));
    CHECK(Reads(IS_NUMERIC_PASSWORD));
    CHECK(Reads(IS_NUMERIC_PIN));
    CHECK(Reads(IS_ALPHANUMERIC_PIN));
    CHECK(Reads(IS_ALPHANUMERIC_PIN_SET));
    CHECK(!Reads(IS_DEFAULT));
    CHECK(!Reads(IS_URL));
    CHECK(ShouldMarkSensitiveField(FanyImePipeEventType::KeyEvent, true, true));
    CHECK(ShouldMarkSensitiveField(FanyImePipeEventType::InputStateAction, true, true));
    CHECK(!ShouldMarkSensitiveField(FanyImePipeEventType::KeyEvent, false, true));
    CHECK(!ShouldMarkSensitiveField(FanyImePipeEventType::KeyEvent, true, false));
    CHECK(!ShouldMarkSensitiveField(FanyImePipeEventType::FocusRestored, true, true));
    CHECK(!ShouldMarkSensitiveField(FanyImePipeEventType::ClientHello, true, true));
    return failures;
}
