#pragma once

#include <windows.h>
#include <ctfutb.h>
#include <olectl.h>

class LangBarSinkSlot
{
  public:
    HRESULT Advise(REFIID riid, IUnknown *punk, DWORD *cookie)
    {
        if (!IsEqualIID(IID_ITfLangBarItemSink, riid))
            return CONNECT_E_CANNOTCONNECT;
        if (sink_)
            return CONNECT_E_ADVISELIMIT;
        if (!punk)
            return E_INVALIDARG;
        if (punk->QueryInterface(IID_ITfLangBarItemSink, reinterpret_cast<void **>(&sink_)) != S_OK)
        {
            sink_ = nullptr;
            return E_NOINTERFACE;
        }
        *cookie = kCookie;
        return S_OK;
    }

    HRESULT Unadvise(DWORD cookie)
    {
        if (cookie != kCookie || !sink_)
            return CONNECT_E_NOCONNECTION;
        ITfLangBarItemSink *sink = sink_;
        sink_ = nullptr;
        sink->Release();
        return S_OK;
    }

    void Update(DWORD flags) const
    {
        if (sink_)
            sink_->OnUpdate(flags);
    }

  private:
    static constexpr DWORD kCookie = 1;

    ITfLangBarItemSink *sink_ = nullptr;
};
