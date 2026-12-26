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

    const std::uint32_t navigationKeys[] = {
        0x09, // VK_TAB
        0x21, // VK_PRIOR
        0x22, // VK_NEXT
        0x23, // VK_END
        0x24, // VK_HOME
        0x25, // VK_LEFT
        0x26, // VK_UP
        0x27, // VK_RIGHT
        0x28, // VK_DOWN
    };
    for (const std::uint32_t key : navigationKeys)
    {
        if (const int code = expect(KeepsPairStackInCandidateSession(key, true), 13))
            return code;
        if (const int code = expect(!KeepsPairStackInCandidateSession(key, false), 14))
            return code;
    }
    if (const int code = expect(!KeepsPairStackInCandidateSession(0x08, true), 15)) // VK_BACK
        return code;
    if (const int code = expect(!KeepsPairStackInCandidateSession(0x0D, true), 16)) // VK_RETURN
        return code;
    if (const int code = expect(!KeepsPairStackInCandidateSession(0x1B, true), 17)) // VK_ESCAPE
        return code;

    // 列表打开时直接输入字母或标点：左括号补右半边，右括号只在光标右边确实是已补的那一个时跳过。
    if (const int code = expect(DecideBracketTextAction(L'「', 0, 0) == BracketTextAction::OpenPair, 18))
        return code;
    if (const int code = expect(DecideBracketTextAction(L'『', L'」', L'」') == BracketTextAction::OpenPair, 19))
        return code;
    if (const int code = expect(DecideBracketTextAction(L'」', L'」', L'」') == BracketTextAction::StepOver, 20))
        return code;
    if (const int code = expect(DecideBracketTextAction(L'」', L'」', 0) == BracketTextAction::Write, 21))
        return code;
    if (const int code = expect(DecideBracketTextAction(L'」', L'』', L'」') == BracketTextAction::Write, 22))
        return code;
    if (const int code = expect(DecideBracketTextAction(L'」', 0, L'」') == BracketTextAction::Write, 23))
        return code;
    if (const int code = expect(DecideBracketTextAction(L'。', L'」', L'」') == BracketTextAction::Write, 24))
        return code;
    if (const int code = expect(DecideBracketTextAction(L'[', 0, 0) == BracketTextAction::Write, 25))
        return code;

    if (const int code = expect(CanStepOver(L'」', L'」', false) && CanStepOver(L'」', L'」', true), 26))
        return code;
    if (const int code = expect(CanStepOver(L'」', 0, false) && !CanStepOver(L'」', 0, true), 27))
        return code;
    if (const int code = expect(!CanStepOver(L'」', L'あ', false), 28))
        return code;

    // 改拼音的退格、回车、Esc 保留配对；交给应用的会改文档，不保留。
    for (const std::uint32_t key : {0x08u, 0x0Du, 0x1Bu, 0x2Eu})
    {
        if (const int code = expect(KeepsPairStackWhenEaten(key, true) && !KeepsPairStackWhenEaten(key, false), 29))
            return code;
    }
    if (const int code = expect(!KeepsPairStackWhenEaten(0x2D, true), 30)) // VK_INSERT
        return code;

    if (const int code = expect(IsJumpOutKey(0x09, 0) && !IsJumpOutKey(0x20, 0), 31))
        return code;
    for (const std::uint32_t modifier : {1u, 2u, 4u})
    {
        if (const int code = expect(!IsJumpOutKey(0x09, modifier), 32))
            return code;
    }
    if (const int code = expect(CanJumpOut(L'”', L'”', false) && !CanJumpOut(L'”', L'’', false), 33))
        return code;
    if (const int code = expect(!CanJumpOut(L'”', 0, false) && !CanJumpOut(0, 0, false), 34))
        return code;
    // 终端读不到文字，信任配对记录；读到了别的字符，或没有记录，仍然不跳。
    if (const int code =
            expect(CanJumpOut(L'”', 0, true) && !CanJumpOut(L'”', L'a', true) && !CanJumpOut(0, 0, true), 35))
        return code;
    // 终端里交给 shell 的 Ctrl、Alt 组合键和功能键会清空或移动整行；普通文字和输入法吃掉的键不会。
    if (const int code = expect(BreaksPairInTerminal('C', 2, false) && BreaksPairInTerminal('B', 4, false) &&
                                    BreaksPairInTerminal(0x77, 0, false),
                                36))
        return code;
    if (const int code = expect(!BreaksPairInTerminal('A', 0, false) && !BreaksPairInTerminal('A', 1, false) &&
                                    !BreaksPairInTerminal('C', 2, true),
                                37))
        return code;
    return 0;
}
