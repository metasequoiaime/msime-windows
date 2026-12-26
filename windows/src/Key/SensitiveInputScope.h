#pragma once

#include "../../../engine/contracts/windows_ipc.h"

#include <windows.h>

#include <InputScope.h>
#include <msctf.h>

// GUID_PROP_INPUTSCOPE from InputScope.h, spelled out: the header only declares
// it, and nothing in this DLL defines INITGUID for it.
inline constexpr GUID kGuidPropInputScope = {
    0x1713dd5a, 0x68e7, 0x4a5b, {0x9a, 0xf6, 0x59, 0x2a, 0x59, 0x5c, 0x77, 0x8d}};

constexpr bool ShouldMarkSensitiveField(UINT eventType, bool fieldSensitive, bool serverStripsFlag)
{
    return fieldSensitive && serverStripsFlag &&
           (eventType == FanyImePipeEventType::KeyEvent || eventType == FanyImePipeEventType::InputStateAction);
}

inline bool IsSensitiveInputScope(InputScope scope)
{
    switch (scope)
    {
    case IS_PASSWORD:
    case IS_NUMERIC_PASSWORD:
    case IS_NUMERIC_PIN:
    case IS_ALPHANUMERIC_PIN:
    case IS_ALPHANUMERIC_PIN_SET:
        return true;
    default:
        return false;
    }
}

// Reads the input scope the host declared at the selection. Hosts that expose
// none (most Win32 controls) read as not sensitive.
inline bool SelectionHasSensitiveInputScope(_In_ ITfContext *context, TfEditCookie ec)
{
    ITfReadOnlyProperty *property = nullptr;
    if (FAILED(context->GetAppProperty(kGuidPropInputScope, &property)) || property == nullptr)
    {
        return false;
    }
    bool sensitive = false;
    TF_SELECTION selection{};
    ULONG fetched = 0;
    if (SUCCEEDED(context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched)) && fetched == 1 &&
        selection.range)
    {
        VARIANT value;
        VariantInit(&value);
        if (SUCCEEDED(property->GetValue(ec, selection.range, &value)) && value.vt == VT_UNKNOWN && value.punkVal)
        {
            ITfInputScope *inputScope = nullptr;
            if (SUCCEEDED(
                    value.punkVal->QueryInterface(__uuidof(ITfInputScope), reinterpret_cast<void **>(&inputScope))) &&
                inputScope)
            {
                InputScope *scopes = nullptr;
                UINT count = 0;
                if (SUCCEEDED(inputScope->GetInputScopes(&scopes, &count)) && scopes)
                {
                    for (UINT i = 0; i < count && !sensitive; ++i)
                    {
                        sensitive = IsSensitiveInputScope(scopes[i]);
                    }
                    CoTaskMemFree(scopes);
                }
                inputScope->Release();
            }
        }
        VariantClear(&value);
    }
    if (selection.range)
    {
        selection.range->Release();
    }
    property->Release();
    return sensitive;
}
