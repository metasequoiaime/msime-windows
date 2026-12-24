#include "../src/Key/JapanesePairPunctuation.h"

#include <iostream>

int main()
{
    using namespace FanyPairedPunctuation;

    const auto expect = [](bool value, int code) {
        if (!value)
        {
            std::cerr << "Japanese pair punctuation check failed: " << code << '\n';
            return code;
        }
        return 0;
    };

    if (const int code = expect(ClosingFor(L'「') == L'」', 1))
        return code;
    if (const int code = expect(ClosingFor(L'『') == L'』', 2))
        return code;
    if (const int code = expect(ClosingFor(L'〔') == L'〕', 3))
        return code;
    if (const int code = expect(ClosingFor(L'［') == L'］', 4))
        return code;
    if (const int code = expect(ClosingFor(L'｛') == L'｝', 5))
        return code;
    if (const int code = expect(ClosingFor(L'（') == L'）', 6))
        return code;
    if (const int code = expect(ClosingFor(L'【') == L'】', 7))
        return code;
    if (const int code = expect(ClosingFor(L'{') == L'}', 8))
        return code;
    if (const int code = expect(ClosingFor(L'[') == 0, 9))
        return code;
    for (const wchar_t closing : {L'」', L'』', L'〕', L'］', L'｝', L'}', L'）'})
    {
        if (const int code = expect(IsClosing(closing), 10))
            return code;
    }
    if (const int code = expect(!IsClosing(L'「'), 11))
        return code;
    if (const int code = expect(!IsClosing(L'['), 12))
        return code;
    return 0;
}
