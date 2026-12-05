#include "TsfTextServices.h"

#include "DisplayAttribute.h"

HINSTANCE g_hInst = NULL;
ITfThreadMgr *g_pThreadMgr = NULL;
TfClientId g_TfClientId = TF_CLIENTID_NULL;

static SRWLOCK g_srwLock = SRWLOCK_INIT;

namespace
{
LONG g_serviceRefCount = 0;
}

BOOL InitializeTsfTextServices(HINSTANCE hInstance)
{
    if (InterlockedIncrement(&g_serviceRefCount) > 1)
    {
        AcquireSRWLockExclusive(&g_srwLock);
        g_hInst = hInstance;
        ReleaseSRWLockExclusive(&g_srwLock);
        return TRUE;
    }

    AcquireSRWLockExclusive(&g_srwLock);
    g_hInst = hInstance;

    HRESULT hr = CoCreateInstance(CLSID_TF_ThreadMgr, NULL, CLSCTX_INPROC_SERVER, IID_ITfThreadMgr,
                                  reinterpret_cast<void **>(&g_pThreadMgr));
    if (FAILED(hr))
    {
        ReleaseSRWLockExclusive(&g_srwLock);
        InterlockedDecrement(&g_serviceRefCount);
        return FALSE;
    }

    hr = g_pThreadMgr->Activate(&g_TfClientId);
    if (FAILED(hr))
    {
        g_pThreadMgr->Release();
        g_pThreadMgr = NULL;
        g_TfClientId = TF_CLIENTID_NULL;
        ReleaseSRWLockExclusive(&g_srwLock);
        InterlockedDecrement(&g_serviceRefCount);
        return FALSE;
    }

    HRESULT hrInitAttr = InitDisplayAttrbute();
    if (FAILED(hrInitAttr))
    {
        g_pThreadMgr->Deactivate();
        g_pThreadMgr->Release();
        g_pThreadMgr = NULL;
        g_TfClientId = TF_CLIENTID_NULL;
        ReleaseSRWLockExclusive(&g_srwLock);
        InterlockedDecrement(&g_serviceRefCount);
        return FALSE;
    }

    ReleaseSRWLockExclusive(&g_srwLock);
    return TRUE;
}

void UninitializeTsfTextServices()
{
    LONG refCount = InterlockedDecrement(&g_serviceRefCount);
    if (refCount > 0)
    {
        return;
    }

    if (refCount < 0)
    {
        g_serviceRefCount = 0;
        return;
    }

    AcquireSRWLockExclusive(&g_srwLock);
    UninitDisplayAttrbute();

    if (g_pThreadMgr)
    {
        g_pThreadMgr->Deactivate();
        g_pThreadMgr->Release();
        g_pThreadMgr = NULL;
    }

    g_TfClientId = TF_CLIENTID_NULL;
    g_hInst = NULL;
    ReleaseSRWLockExclusive(&g_srwLock);
}
