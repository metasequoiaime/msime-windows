#include "../creating_word_payload.h"

#include <cstddef>
#include <iostream>
#include <optional>
#include <string>

#define CHECK(expression)                                                                                              \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expression))                                                                                             \
        {                                                                                                              \
            std::cerr << #expression << " at " << __LINE__ << '\n';                                                    \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (false)

using FanyImeCreatingWord::Format;
using FanyImeCreatingWord::Parse;
using FanyImeCreatingWord::Payload;

namespace
{
bool Same(const Payload &left, const Payload &right)
{
    return left.remaining_raw == right.remaining_raw && left.word == right.word &&
           left.display_preedit == right.display_preedit && left.caret == right.caret;
}

bool RoundTrips(const Payload &original)
{
    Payload parsed;
    return Parse(Format(original), parsed) && Same(parsed, original);
}

bool ParsesAs(const std::wstring &wire, const Payload &expected)
{
    Payload parsed{L"stale", L"stale", L"stale", std::size_t{7}};
    return Parse(wire, parsed) && Same(parsed, expected);
}

bool Rejects(const std::wstring &wire)
{
    Payload parsed;
    return !Parse(wire, parsed);
}
} // namespace

int main()
{
    CHECK(RoundTrips({L"hao", L"你", L"你hao", std::nullopt}));
    CHECK(RoundTrips({L"hao", L"你", L"你hao", 2}));
    CHECK(RoundTrips({L"", L"", L"", std::nullopt}));
    CHECK(RoundTrips({L"", L"", L"", 0}));
    CHECK(RoundTrips({L"R kana", L"", L"", 6}));
    CHECK(RoundTrips({L"", L"中文", L"中文", 0}));
    CHECK(RoundTrips({L"a b", L"", L"ㄅ ㄆ\uE0021", 999999999}));

    CHECK(Format({L"hao", L"你", L"你hao", std::nullopt}) == L"hao\t你\t你hao");
    CHECK(Format({L"hao", L"你", L"你hao", 2}) == L"hao\t你\t你hao\t2");
    CHECK(Format({L"raw", L"word", L"", std::nullopt}) == L"raw\tword\t");
    CHECK(Format({}) == L"\t\t");
    CHECK(Format({L"", L"", L"", 0}) == L"\t\t\t0");

    CHECK(ParsesAs(L"hao\t你", {L"hao", L"你", L"", std::nullopt}));
    CHECK(ParsesAs(L"hao\t", {L"hao", L"", L"", std::nullopt}));
    CHECK(ParsesAs(L"hao\t你\t你hao", {L"hao", L"你", L"你hao", std::nullopt}));
    CHECK(ParsesAs(L"hao\t你\t你hao\t", {L"hao", L"你", L"你hao", std::nullopt}));
    CHECK(ParsesAs(L"hao\t你\t你hao\t50", {L"hao", L"你", L"你hao", 50}));
    CHECK(ParsesAs(L"hao\t你\t你hao\t007", {L"hao", L"你", L"你hao", 7}));
    CHECK(ParsesAs(L"\t\t", {}));

    CHECK(Rejects(L""));
    CHECK(Rejects(L"hao"));
    CHECK(Rejects(L"a\tb\tc\tx"));
    CHECK(Rejects(L"a\tb\tc\t-1"));
    CHECK(Rejects(L"a\tb\tc\t1 "));
    CHECK(Rejects(L"a\tb\tc\t1\t2"));
    CHECK(Rejects(L"a\tb\tc\t1234567890"));
    return 0;
}
