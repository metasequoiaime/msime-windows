#include "../../engine/contracts/diagnostic_key_label.h"

#include <cstdio>
#include <cwchar>
#include <initializer_list>

namespace
{
int failures = 0;

void Check(unsigned keycode, wchar_t wch, const wchar_t *expected)
{
    const wchar_t *actual = FanyImeDiagnosticKey::Label(keycode, wch);
    if (std::wcscmp(actual, expected) != 0)
    {
        std::fprintf(stderr, "FAIL vk=0x%02X wch=U+%04X: expected=%ls actual=%ls\n", keycode,
                     static_cast<unsigned>(wch), expected, actual);
        ++failures;
    }
}
} // namespace

int main()
{
    for (wchar_t letter = L'a'; letter <= L'z'; ++letter)
    {
        const unsigned keycode = static_cast<unsigned>(L'A' + (letter - L'a'));
        Check(keycode, letter, L"letter");
        Check(keycode, static_cast<wchar_t>(keycode), L"letter");
        Check(keycode, static_cast<wchar_t>(keycode - L'A' + 1), L"letter");
        Check(keycode, L'\0', L"letter");
        Check(0, letter, L"letter");
    }
    for (wchar_t digit = L'0'; digit <= L'9'; ++digit)
    {
        Check(digit, digit, L"digit");
        Check(digit, L'\0', L"digit");
        Check(0x60 + (digit - L'0'), digit, L"digit");
        Check(0x60 + (digit - L'0'), L'\0', L"digit");
        Check(0, digit, L"digit");
    }
    for (const wchar_t mark : {L'!', L';', L'\'', L',', L'.', L'/', L'@', L'[', L'`', L'{', L'~'})
    {
        Check(0, mark, L"punct");
        Check(0xBA, mark, L"punct");
    }
    Check('1', L'!', L"punct");
    for (const unsigned oem : {0x6Au, 0x6Bu, 0x6Du, 0x6Eu, 0x6Fu, 0xBAu, 0xC0u, 0xDBu, 0xDEu, 0xE2u})
    {
        Check(oem, L'\0', L"punct");
    }
    Check(0, L'\xFF0C', L"nonascii");
    Check(0xE7, L'\x4E2D', L"nonascii");

    Check(0x08, L'\b', L"backspace");
    Check(0x09, L'\t', L"tab");
    Check(0x0D, L'\r', L"enter");
    Check(0x10, L'\0', L"shift");
    Check(0xA1, L'\0', L"shift");
    Check(0x11, L'\0', L"ctrl");
    Check(0x12, L'\0', L"alt");
    Check(0x14, L'\0', L"capslock");
    Check(0x1B, L'\x1B', L"escape");
    Check(0x20, L' ', L"space");
    Check(0, L' ', L"space");
    Check(0x21, L'\0', L"page_up");
    Check(0x22, L'\0', L"page_down");
    Check(0x23, L'\0', L"end");
    Check(0x24, L'\0', L"home");
    Check(0x25, L'\0', L"left");
    Check(0x26, L'\0', L"up");
    Check(0x27, L'\0', L"right");
    Check(0x28, L'\0', L"down");
    Check(0x2D, L'\0', L"insert");
    Check(0x2E, L'\0', L"delete");
    Check(0x5B, L'\0', L"win");

    Check(0, L'\0', L"none");
    Check(0x70, L'\0', L"other");

    return failures == 0 ? 0 : 1;
}
