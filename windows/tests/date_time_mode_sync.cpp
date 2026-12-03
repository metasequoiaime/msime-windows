// The two TSF halves of Shift+T date-time mode: the synchronous key classifier that decides whether a
// '/' or ':' is an input key, and the worker handler that stores the switch Server sends with
// DateTimeModeChanged. Both are compiled from the production sources (see
// generate_date_time_mode_fixture.py); only the Win32 key codes, WCHAR, DWORD_PTR, min() and the
// worker message buffer are doubles here.

#include "../../engine/contracts/date_time_input.h"
#include "../../engine/contracts/windows_ipc.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>

using UINT = unsigned int;
using WCHAR = wchar_t;
using DWORD_PTR = std::size_t;

constexpr UINT VK_NUMPAD0 = 0x60;
constexpr UINT VK_NUMPAD9 = 0x69;
constexpr UINT VK_OEM_1 = 0xBA;
constexpr UINT VK_OEM_2 = 0xBF;

template <typename Value> constexpr Value min(Value left, Value right)
{
    return right < left ? right : left;
}

struct Buf
{
    std::uint32_t msg_type;
    wchar_t data[2];
};

#include "date_time_mode_source.h"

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
bool KeyAccepted(UINT code, WCHAR ch, const std::wstring &text, std::size_t caret)
{
    return IsDateTimeInputKey(code, ch, text.data(), text.size(), caret);
}
} // namespace

int main()
{
    CHECK(!Global::DateTimeModeEnabled.load());

    Buf message = {Global::DataToTsfWorkerThreadMsgType::DateTimeModeChanged, {L'1', L'\0'}};
    HandleDateTimeModeChanged(message);
    CHECK(Global::DateTimeModeEnabled.load());
    message.data[0] = L'0';
    HandleDateTimeModeChanged(message);
    CHECK(!Global::DateTimeModeEnabled.load());

    CHECK(!KeyAccepted(VK_OEM_2, L'/', L"T", 1));
    CHECK(!KeyAccepted(VK_OEM_1, L':', L"T", 1));
    CHECK(!KeyAccepted(VK_OEM_1, L':', L"T14:", 4));
    CHECK(!KeyAccepted(VK_OEM_2, L'/', L"T2024/", 6));
    CHECK(KeyAccepted(VK_OEM_2, L'/', L"T2024", 5));
    CHECK(KeyAccepted(VK_OEM_2, L'/', L"T12", 3));

    message.data[0] = L'1';
    HandleDateTimeModeChanged(message);
    CHECK(KeyAccepted(VK_OEM_2, L'/', L"T", 1));
    CHECK(KeyAccepted(VK_OEM_1, L':', L"T", 1));
    CHECK(KeyAccepted(VK_OEM_1, L':', L"T14:", 4));
    CHECK(KeyAccepted(VK_OEM_2, L'/', L"T2024/", 6));
    CHECK(KeyAccepted(VK_OEM_2, L'/', L"T2024", 5));

    std::cout << "Shift+T sync: switch storage and key classification from production sources passed\n";
    return 0;
}
