#include "Key/DateTimeKeyPolicy.h"
#include "Global/HostState.h"

#include <atomic>
#include <cstddef>
#include <iostream>
#include <string>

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
constexpr unsigned kOem1 = 0xBA;
constexpr unsigned kOem2 = 0xBF;

bool KeyAccepted(unsigned code, wchar_t ch, const std::wstring &text, std::size_t caret, bool dateTimeMode)
{
    return IsDateTimeKey(code, ch, text.data(), text.size(), caret, dateTimeMode);
}
} // namespace

int main()
{
    CHECK(!Global::hostState.DateTimeModeEnabled.load());

    std::atomic_bool modeSwitch{false};
    StoreDateTimeMode(modeSwitch, L'1');
    CHECK(modeSwitch.load());
    StoreDateTimeMode(modeSwitch, L'0');
    CHECK(!modeSwitch.load());

    CHECK(!KeyAccepted(kOem2, L'/', L"T", 1, false));
    CHECK(!KeyAccepted(kOem1, L':', L"T", 1, false));
    CHECK(!KeyAccepted(kOem1, L':', L"T14:", 4, false));
    CHECK(!KeyAccepted(kOem2, L'/', L"T2024/", 6, false));
    CHECK(KeyAccepted(kOem2, L'/', L"T2024", 5, false));
    CHECK(KeyAccepted(kOem2, L'/', L"T12", 3, false));

    CHECK(KeyAccepted(kOem2, L'/', L"T", 1, true));
    CHECK(KeyAccepted(kOem1, L':', L"T", 1, true));
    CHECK(KeyAccepted(kOem1, L':', L"T14:", 4, true));
    CHECK(KeyAccepted(kOem2, L'/', L"T2024/", 6, true));
    CHECK(KeyAccepted(kOem2, L'/', L"T2024", 5, true));

    std::cout << "Shift+T switch storage and key classification passed\n";
    return 0;
}
