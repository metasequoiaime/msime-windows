#include "Key/OfflineCommitPolicy.h"

#include <cstdio>
#include <string>

namespace
{
constexpr unsigned kShift = 0b001;
constexpr unsigned kCtrl = 0b010;
constexpr unsigned kAlt = 0b100;
int failures = 0;

enum KEYSTROKE_FUNCTION
{
    FUNCTION_INPUT,
    FUNCTION_CANCEL,
    FUNCTION_FINALIZE_TEXTSTORE,
    FUNCTION_FINALIZE_CANDIDATELIST,
    FUNCTION_FINALIZE_CANDIDATELISTForVKReturn,
    FUNCTION_FINALIZE_CANDIDATELIST_AND_INPUT,
    FUNCTION_CONVERT,
    FUNCTION_SELECT_BY_NUMBER,
    FUNCTION_BACKSPACE,
    FUNCTION_DELETE,
    FUNCTION_MOVE_LEFT,
    FUNCTION_MOVE_PAGE_UP,
    FUNCTION_MOVE_PAGE_DOWN,
    FUNCTION_MOVE_PAGE_TOP,
    FUNCTION_MOVE_PAGE_BOTTOM,
    FUNCTION_PUNCTUATION,
    FUNCTION_SERVER_CANDIDATE_KEY,
    FUNCTION_TOGGLE_CHARACTER_SET,
    FUNCTION_TOGGLE_ENGLISH_CANDIDATES,
    FUNCTION_SERVER_COMPOSITION_REWRITE,
    FUNCTION_LANGUAGE_SWITCH_MODE,
    FUNCTION_OFFLINE_COMMIT
};

struct RouteCase
{
    KEYSTROKE_FUNCTION function;
    unsigned virtualKey;
    OfflineStep step;
    KEYSTROKE_FUNCTION expected;
};

constexpr OfflineStep kDispatch = OfflineStep::Dispatch;
constexpr OfflineStep kSwallow = OfflineStep::Swallow;
constexpr OfflineStep kFail = OfflineStep::Fail;

const RouteCase kRoutes[] = {
    {FUNCTION_CONVERT, 0x20, kDispatch, FUNCTION_OFFLINE_COMMIT},
    {FUNCTION_FINALIZE_CANDIDATELIST, 0x0D, kDispatch, FUNCTION_OFFLINE_COMMIT},
    {FUNCTION_FINALIZE_CANDIDATELISTForVKReturn, 0x0D, kDispatch, FUNCTION_OFFLINE_COMMIT},
    {FUNCTION_SELECT_BY_NUMBER, '1', kDispatch, FUNCTION_OFFLINE_COMMIT},
    {FUNCTION_PUNCTUATION, 0xBC, kDispatch, FUNCTION_OFFLINE_COMMIT},
    {FUNCTION_SERVER_CANDIDATE_KEY, 0x09, kDispatch, FUNCTION_OFFLINE_COMMIT},
    {FUNCTION_SERVER_CANDIDATE_KEY, 0x22, kDispatch, FUNCTION_OFFLINE_COMMIT},
    {FUNCTION_SERVER_CANDIDATE_KEY, 0xBD, kDispatch, FUNCTION_OFFLINE_COMMIT},
    {FUNCTION_SERVER_CANDIDATE_KEY, 0x08, kDispatch, FUNCTION_BACKSPACE},
    {FUNCTION_SERVER_CANDIDATE_KEY, 0x1B, kDispatch, FUNCTION_FINALIZE_TEXTSTORE},
    {FUNCTION_CANCEL, 0x08, kDispatch, FUNCTION_BACKSPACE},
    {FUNCTION_CANCEL, 0x1B, kDispatch, FUNCTION_CANCEL},
    {FUNCTION_SERVER_COMPOSITION_REWRITE, 0x08, kDispatch, FUNCTION_BACKSPACE},
    {FUNCTION_SERVER_COMPOSITION_REWRITE, 'A', kDispatch, FUNCTION_INPUT},
    {FUNCTION_SERVER_COMPOSITION_REWRITE, 'Z', kDispatch, FUNCTION_INPUT},
    {FUNCTION_SERVER_COMPOSITION_REWRITE, 0xBA, kDispatch, FUNCTION_OFFLINE_COMMIT},
    {FUNCTION_TOGGLE_ENGLISH_CANDIDATES, 'E', kDispatch, FUNCTION_CANCEL},
    {FUNCTION_LANGUAGE_SWITCH_MODE, 'R', kFail, FUNCTION_LANGUAGE_SWITCH_MODE},
    {FUNCTION_TOGGLE_CHARACTER_SET, 'F', kSwallow, FUNCTION_TOGGLE_CHARACTER_SET},
    {FUNCTION_MOVE_PAGE_UP, 0x21, kSwallow, FUNCTION_MOVE_PAGE_UP},
    {FUNCTION_MOVE_PAGE_DOWN, 0x22, kSwallow, FUNCTION_MOVE_PAGE_DOWN},
    {FUNCTION_MOVE_PAGE_TOP, 0x21, kSwallow, FUNCTION_MOVE_PAGE_TOP},
    {FUNCTION_MOVE_PAGE_BOTTOM, 0x22, kSwallow, FUNCTION_MOVE_PAGE_BOTTOM},
    {FUNCTION_INPUT, 'A', kDispatch, FUNCTION_INPUT},
    {FUNCTION_BACKSPACE, 0x08, kDispatch, FUNCTION_BACKSPACE},
    {FUNCTION_DELETE, 0x2E, kDispatch, FUNCTION_DELETE},
    {FUNCTION_MOVE_LEFT, 0x25, kDispatch, FUNCTION_MOVE_LEFT},
    {FUNCTION_FINALIZE_CANDIDATELIST_AND_INPUT, 'A', kDispatch, FUNCTION_FINALIZE_CANDIDATELIST_AND_INPUT},
};

void ExpectRoutes()
{
    for (const RouteCase &c : kRoutes)
    {
        const auto route = RouteOfflineKey(c.function, c.virtualKey);
        if (route.step != c.step || route.function != c.expected)
        {
            std::printf("case %d route function %d key 0x%02X\n", ++failures, static_cast<int>(c.function),
                        c.virtualKey);
        }
    }
}

void Expect(const std::wstring &prefix, const std::wstring &raw, wchar_t key, unsigned modifiers,
            const std::wstring &expected)
{
    if (BuildOfflineCommitText(prefix, raw, OfflineTypedChar(key, modifiers)) != expected)
    {
        std::printf("case %d key U+%04X modifiers %u\n", ++failures, static_cast<unsigned>(key), modifiers);
    }
}
} // namespace

int main()
{
    Expect(L"", L"wo", L' ', 0, L"wo ");
    Expect(L"", L"wo", L'1', 0, L"wo1");
    Expect(L"", L"wo", L'!', kShift, L"wo!");
    Expect(L"", L"wo", L'\r', 0, L"wo");
    Expect(L"", L"wo", L'\t', 0, L"wo");
    Expect(L"", L"wo", L'\0', 0, L"wo");
    Expect(L"", L"wo", L'\x7F', 0, L"wo");
    Expect(L"", L"wo", L'1', kCtrl, L"wo");
    Expect(L"", L"wo", L'a', kAlt, L"wo");
    Expect(L"\u4F60", L"hao", L' ', 0, L"\u4F60hao ");
    Expect(L"", L"", L'2', 0, L"2");
    ExpectRoutes();
    return failures;
}
