#pragma once

#include <cstdint>

namespace FanyImeDiagnosticKey
{
constexpr const wchar_t *NamedKey(std::uint32_t keycode)
{
    switch (keycode)
    {
    case 0x08:
        return L"backspace";
    case 0x09:
        return L"tab";
    case 0x0D:
        return L"enter";
    case 0x10:
    case 0xA0:
    case 0xA1:
        return L"shift";
    case 0x11:
    case 0xA2:
    case 0xA3:
        return L"ctrl";
    case 0x12:
    case 0xA4:
    case 0xA5:
        return L"alt";
    case 0x14:
        return L"capslock";
    case 0x1B:
        return L"escape";
    case 0x20:
        return L"space";
    case 0x21:
        return L"page_up";
    case 0x22:
        return L"page_down";
    case 0x23:
        return L"end";
    case 0x24:
        return L"home";
    case 0x25:
        return L"left";
    case 0x26:
        return L"up";
    case 0x27:
        return L"right";
    case 0x28:
        return L"down";
    case 0x2D:
        return L"insert";
    case 0x2E:
        return L"delete";
    case 0x5B:
    case 0x5C:
        return L"win";
    default:
        return nullptr;
    }
}

constexpr const wchar_t *Label(std::uint32_t keycode, wchar_t wch)
{
    if (const wchar_t *name = NamedKey(keycode))
    {
        return name;
    }
    if (wch == L' ')
    {
        return L"space";
    }
    if ((wch >= L'a' && wch <= L'z') || (wch >= L'A' && wch <= L'Z'))
    {
        return L"letter";
    }
    if (wch >= L'0' && wch <= L'9')
    {
        return L"digit";
    }
    if (wch > L' ' && wch < 0x7F)
    {
        return L"punct";
    }
    if (wch >= 0x80)
    {
        return L"nonascii";
    }
    if (keycode >= 'A' && keycode <= 'Z')
    {
        return L"letter";
    }
    if ((keycode >= '0' && keycode <= '9') || (keycode >= 0x60 && keycode <= 0x69))
    {
        return L"digit";
    }
    if ((keycode >= 0x6A && keycode <= 0x6F) || (keycode >= 0xBA && keycode <= 0xC0) ||
        (keycode >= 0xDB && keycode <= 0xDF) || keycode == 0xE2)
    {
        return L"punct";
    }
    return keycode == 0 ? L"none" : L"other";
}
} // namespace FanyImeDiagnosticKey
