// Exercise the production TSF key result and shared editing rules without a TIP or host doubles.
#define NOMINMAX
#include "../src/Key/TemporaryJapaneseKeyPolicy.h"
#include "../src/Key/JisKanaKey.h"
#include <iostream>
#include <stdexcept>
#include <string>
#include <tuple>

#define CHECK(x)                                                                                                       \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(x))                                                                                                      \
            throw std::runtime_error(#x);                                                                              \
    } while (false)

namespace
{
using namespace FanyImeTemporaryJapanese;

_KEYSTROKE_STATE Classify(const std::wstring &raw, WCHAR ch, bool full = false, Policy policy = Allowed,
                          UINT modifiers = 0)
{
    const UINT key = ch == L'-' || ch == L'_' ? VK_OEM_MINUS : VK_OEM_PLUS;
    return ClassifyJapaneseKey(key, ch, modifiers, full, policy, raw.data(), raw.size(), !raw.empty());
}

void Classification()
{
    for (Policy policy : {Policy(0), Policy(1), Policy(2), Policy(3)})
        for (bool full : {false, true})
            for (const std::wstring raw : {L"", L"R", L"Rko", L"rko", L"ni"})
            {
                const bool expected = full || (policy == Allowed && !raw.empty() && raw.front() == L'R');
                const auto state = Classify(raw, L'-', full, policy);
                CHECK((state.Function == FUNCTION_INPUT) == expected);
                CHECK(state.Category == (expected ? CATEGORY_COMPOSING : CATEGORY_NONE));
                // Repeated key tests must leave the buffer and policy untouched.
                CHECK(Classify(raw, L'-', full, policy).Function == state.Function);
                for (WCHAR punctuation : {L'_', L'=', L'+'})
                {
                    const auto symbol = Classify(raw, punctuation, full, policy);
                    CHECK((symbol.Function == FUNCTION_PUNCTUATION) == (expected && !raw.empty()));
                }
                for (UINT modifiers : {2u, 4u, 6u})
                    CHECK(Classify(raw, L'-', full, policy, modifiers).Function == FUNCTION_NONE);
            }
    for (bool japanese : {false, true})
    {
        auto raw = japanese ? std::wstring(L"ka") : std::wstring(L"Rka");
        for (auto key : {VK_OEM_MINUS, VK_OEM_PLUS})
        {
            const auto ch = key == VK_OEM_MINUS ? L'-' : L'=';
            const bool routed = RouteCandidateKey(true, japanese, Allowed, raw.data(), raw.size(), key, ch, 0);
            CHECK(routed);
            CHECK(!RouteCandidateKey(false, japanese, Allowed, raw.data(), raw.size(), key, ch, 0));
            CHECK(!RouteCandidateKey(true, japanese, Allowed, raw.data(), raw.size(), key, ch, 2));
            CHECK(CandidateKeyTurnsPage(routed, true, key, ch, 0) == (ch == L'='));
            CHECK(CandidateKeyTurnsPage(routed, true, key, ch, 1));
            CHECK(!CandidateKeyTurnsPage(routed, false, key, ch, 1));
        }
    }
    CHECK(!RouteCandidateKey(true, false, Allowed, L"R", 1, VK_OEM_MINUS, '-', 0));
    for (bool japanese : {false, true})
    {
        const std::wstring raw = japanese ? L"itosi" : L"Ritosi";
        for (const auto &[key, ch, mark] : {std::tuple<UINT, wchar_t, wchar_t>{VK_OEM_COMMA, L',', L'、'},
                                            {VK_OEM_PERIOD, L'.', L'。'},
                                            {VK_OEM_2, L'?', L'？'},
                                            {'1', L'!', L'！'},
                                            {VK_OEM_4, L'[', L'「'},
                                            {VK_DECIMAL, L'.', L'.'},
                                            {VK_OEM_PLUS, L'+', L'+'}})
        {
            const UINT modifiers = ch == L'?' || ch == L'!' || ch == L'+' ? 1 : 0;
            CHECK(RouteCandidateKey(true, japanese, Allowed, raw.data(), raw.size(), key, ch, modifiers));
            CHECK(CandidateKeyTurnsPage(true, true, key, ch, 1) == (ch == L'+'));
            CHECK(CandidatePunctuation(key, ch) == mark);
            CHECK(!RouteCandidateKey(true, japanese, Allowed, raw.data(), raw.size(), key, ch, 2));
            CHECK(!RouteCandidateKey(true, false, Allowed, L"shi", 3, key, ch, modifiers));
        }
        CHECK(!RouteCandidateKey(true, japanese, Allowed, raw.data(), raw.size(), VK_OEM_7, 0x27, 0));
    }
    for (wchar_t ch : std::wstring(L",.!?[]{}();:/"))
    {
        CHECK(RouteStandaloneMark(true, Allowed, L"", 0, VK_PACKET, ch, 0));
        CHECK(RouteStandaloneMark(false, Allowed, L"R", 1, VK_PACKET, ch, 1));
        CHECK(!RouteStandaloneMark(true, Allowed | Reverse, L"R", 1, VK_PACKET, ch, 0));
        CHECK(!RouteStandaloneMark(false, Allowed, L"", 0, VK_PACKET, ch, 0));
        CHECK(!RouteStandaloneMark(true, EnglishCandidates, L"", 0, VK_PACKET, ch, 0));
        CHECK(!RouteStandaloneMark(true, Allowed, L"", 0, VK_PACKET, ch, 2));
    }
    CHECK(!RouteStandaloneMark(true, Allowed, L"", 0, VK_DECIMAL, L'.', 0));
    CHECK(!RouteStandaloneMark(true, Allowed, L"", 0, VK_DIVIDE, L'/', 0));
    CHECK(IsSmartPunctuationAsciiKey(',') && IsSmartPunctuationAsciiKey('.') && IsSmartPunctuationAsciiKey(':'));
    CHECK(!IsSmartPunctuationAsciiKey(';') && !IsSmartPunctuationAsciiKey(0));
    CHECK(ShouldHandleJapaneseSmartPunctuationLocally(true, true, false, false, true, true, false, L'.'));
    CHECK(ShouldHandleJapaneseSmartPunctuationLocally(true, true, false, false, false, false, true, ','));
    CHECK(!ShouldHandleJapaneseSmartPunctuationLocally(true, true, false, false, true, false, false, L'.'));
    CHECK(!ShouldHandleJapaneseSmartPunctuationLocally(true, true, false, false, false, true, false, L'.'));
    CHECK(!ShouldHandleJapaneseSmartPunctuationLocally(false, true, false, false, true, true, true, L'.'));
    CHECK(!ShouldHandleJapaneseSmartPunctuationLocally(true, false, false, false, true, true, true, L'.'));
    CHECK(!ShouldHandleJapaneseSmartPunctuationLocally(true, true, true, false, true, true, true, L'.'));
    CHECK(!ShouldHandleJapaneseSmartPunctuationLocally(true, true, false, true, true, true, true, L'.'));
    // Direct output is limited to , . : but every converted mark can be reverted.
    for (wchar_t ch : std::wstring(L"!?;()"))
    {
        CHECK(ShouldHandleJapaneseSmartPunctuationLocally(true, true, false, false, true, false, true, ch));
        CHECK(!ShouldHandleJapaneseSmartPunctuationLocally(true, true, false, false, true, true, false, ch));
    }
    CHECK(ResolvesJapaneseMarks(true, Allowed, L"", 0));
    CHECK(ResolvesJapaneseMarks(true, Allowed, L"Rka", 3));
    CHECK(!ResolvesJapaneseMarks(true, Allowed | Reverse, L"Rni", 3));
    CHECK(!ResolvesJapaneseMarks(true, Allowed | EnglishCandidates, L"", 0));
    CHECK(!ResolvesJapaneseMarks(false, Allowed, L"", 0));
    CHECK(EnumerationMarkAscii(',') == L',' && EnumerationMarkAscii(L'，') == L',');
    CHECK(EnumerationMarkAscii('\\') == L'\\' && EnumerationMarkAscii('/') == L'/');
    CHECK(JapaneseMark(',') == L'、' && JapaneseMark('.') == L'。' && JapaneseMark(':') == L'：');
    for (bool japanese : {false, true})
    {
        const auto raw = japanese ? L"ka" : L"Rka";
        const auto length = japanese ? 2u : 3u;
        CHECK(KanaEnterCommit(japanese, Policy(Allowed | InlineStyleBits(japanese::PreeditStyle::Kana)), raw, length));
        CHECK(KanaEnterCommit(japanese, Policy(Allowed | JisKana | InlineStyleBits(japanese::PreeditStyle::Raw)), raw,
                              length));
        CHECK(!KanaEnterCommit(japanese, Policy(Allowed | InlineStyleBits(japanese::PreeditStyle::Raw)), raw, length));
        CHECK(!KanaEnterCommit(japanese, Policy(Allowed | InlineStyleBits(japanese::PreeditStyle::Segmented)), raw,
                               length));
    }
    CHECK(!KanaEnterCommit(true, Policy(Allowed | Reverse | InlineStyleBits(japanese::PreeditStyle::Kana)), L"Rka", 3));
    CHECK(!KanaEnterCommit(false, Policy(Allowed | InlineStyleBits(japanese::PreeditStyle::Kana)), L"ka", 2));
    // Enabled bracket paging keys must win over Japanese punctuation commits;
    // a disabled bracket switch keeps the punctuation path.
    for (UINT key : {VK_OEM_4, VK_OEM_6})
    {
        CHECK(CandidateKeyTurnsPage(true, false, key, 0, 0, true));
        CHECK(!CandidateKeyTurnsPage(true, false, key, 0, 0, false));
        CHECK(!CandidateKeyTurnsPage(false, true, key, 0, 0, true));
    }
    CHECK(!CandidateKeyTurnsPage(true, true, VK_OEM_MINUS, L'-', 0));
    CHECK(CandidateKeyTurnsPage(true, true, VK_OEM_MINUS, L'-', 1));
    CHECK(CandidateKeyTurnsPage(true, true, VK_OEM_PLUS, L'=', 0));
    // Fresh compositions intentionally ignore the previous session's R prefix.
    CHECK(Classify(L"", L'-').Function == FUNCTION_NONE);
    CHECK(Classify(L"", L'-', true).Function == FUNCTION_INPUT);
    CHECK(Classify(L"Rko-hi--", L'-').Function == FUNCTION_INPUT);
    CHECK(ClassifyJapaneseKey(VK_SUBTRACT, L'-', 0, false, Allowed, L"Rko", 3, true).Function == FUNCTION_NONE);
    CHECK(ClassifyJapaneseKey(VK_NEXT, 0, 0, false, Allowed, L"Rko", 3, true).Function == FUNCTION_NONE);
    CHECK(ClassifyJapaneseKey(VK_OEM_4, L'[', 0, false, Allowed, L"Rko", 3, true).Function == FUNCTION_NONE);
}

void Editing()
{
    std::wstring raw;
    std::size_t caret = 0;
    // Supply each queued buffer to the same classifier as the real TSF buffer.
    for (WCHAR ch : std::wstring(L"Rko-hi-"))
    {
        if (ch == L'-')
            CHECK(Classify(raw, ch).Function == FUNCTION_INPUT);
        caret = ClampCaret(false, Allowed, raw.data(), raw.size(), caret);
        raw.insert(caret++, 1, ch);
    }
    CHECK(raw == L"Rko-hi-");
    CHECK(CanBackspace(false, Allowed, raw.data(), raw.size(), caret));
    raw.erase(--caret, 1);
    CHECK(raw == L"Rko-hi");
    --caret;
    CHECK(Classify(raw, L'-').Function == FUNCTION_INPUT);
    caret = ClampCaret(false, Allowed, raw.data(), raw.size(), caret);
    raw.insert(caret++, 1, L'-');
    CHECK(raw == L"Rko-h-i");
    CHECK(ClampCaret(false, Allowed, raw.data(), raw.size(), 0) == 1);
    CHECK(!CanMoveCaret(false, Allowed, raw.data(), raw.size(), 0));
    CHECK(CanMoveCaret(false, Allowed, raw.data(), raw.size(), 1));
    CHECK(!CanMoveCaret(false, Allowed, raw.data(), raw.size(), -1));
    CHECK(!CanMoveCaret(false, Allowed, raw.data(), raw.size(), raw.size() + 1));
    CHECK(!CanBackspace(false, Allowed, raw.data(), raw.size(), 1));
    CHECK(CanBackspace(false, Allowed, L"R", 1, 1));
    CHECK(!CanBackspace(false, Allowed, L"R", 1, 0));
    CHECK(ClampCaret(false, Allowed, L"", 0, 10) == 0);
    CHECK(ClampCaret(false, Allowed, L"Rko", 3, 10) == 3);
    CHECK(CanMoveCaret(true, Allowed, L"ko", 2, 0));
    CHECK(CanBackspace(true, Allowed, L"ko", 2, 1));
    CHECK(CanMoveCaret(false, 0, L"Rko", 3, 0));
}

void PolicyChanges()
{
    for (UINT key = VK_F6; key <= VK_F9; ++key)
    {
        CHECK(RouteScriptKey(true, true, 0, L"ki", 2, key, 0));
        CHECK(RouteScriptKey(true, false, Allowed, L"Rki", 3, key, 0));
        CHECK(!RouteScriptKey(false, true, 0, L"ki", 2, key, 0));
        CHECK(!RouteScriptKey(true, true, 0, L"", 0, key, 0));
        CHECK(RouteScriptKey(true, true, 0, L"", 0, key, 0, /*has_selected_prefix=*/true));
        CHECK(!RouteScriptKey(true, false, Allowed, L"", 0, key, 0, /*has_selected_prefix=*/true));
        CHECK(!RouteScriptKey(true, false, Allowed, L"R", 1, key, 0));
        CHECK(!RouteScriptKey(true, false, Allowed, L"ki", 2, key, 0));
        for (UINT modifier : {1u, 2u, 4u})
            CHECK(!RouteScriptKey(true, true, 0, L"ki", 2, key, modifier));
    }
    for (auto style : {japanese::PreeditStyle::Segmented, japanese::PreeditStyle::Raw, japanese::PreeditStyle::Kana})
        for (Policy layout : {Policy(0), JisKana})
        {
            const auto flags = Policy(layout | Allowed | InlineStyleBits(style));
            CHECK(FromPayload(ToPayload(flags | Reverse)) == flags);
            CHECK(InlineStyle(FromPayload(ToPayload(flags))) == style);
        }
    WCHAR physical = 0;
    const auto jis = Policy(JisKana | Allowed | Reverse);
    CHECK(ClassifyJisKana('A', 0x1e0000, 0, false, jis, L"R", 1, physical) && physical == L'ち');
    CHECK(ClassifyJisKana('Q', 0x100000, 0, true, jis, L"", 0, physical) && physical == L'た');
    CHECK(ClassifyJisKana('3', 0x040000, 1, true, jis, L"", 0, physical) && physical == L'ぁ');
    CHECK(!ClassifyJisKana('R', 0x130000, 1, true, jis, L"", 0, physical));
    CHECK(!ClassifyJisKana('A', 0x1e0000, 2, true, jis, L"", 0, physical));
    CHECK(!ClassifyJisKana('A', 0x1e0000, 0, true, jis, L"R", 1, physical));
    CHECK(!ClassifyJisKana(VK_NUMPAD1, 0x4f0000, 0, true, jis, L"", 0, physical));
    Policy policy = Allowed;
    CHECK(Classify(L"Rko", L'-', false, policy).Function == FUNCTION_INPUT);
    policy = ToggleEnglish(policy);
    CHECK(Classify(L"Rko", L'-', false, policy).Function == FUNCTION_NONE);
    policy = ToggleEnglish(policy);
    CHECK(Classify(L"Rko", L'-', false, policy).Function == FUNCTION_INPUT);
    policy = LeaveEnglish(ToggleEnglish(policy));
    CHECK(policy == Allowed);
    policy = 0; // The IPC owner resets policy before reconnect negotiation.
    CHECK(Classify(L"Rko", L'-', false, policy).Function == FUNCTION_NONE);
    for (WCHAR ch : {L'0', L'1', L'2', L'3', L'4', L'7', L'8', L'A', L'N', L'O', L'/', L'\0'})
    {
        WCHAR frame[]{ch, L'\0'};
        CHECK(IsValidPolicyFrame(frame, 2) == ((ch >= L'0' && ch <= L'9') || (ch >= L'A' && ch <= L'N')));
        if (IsValidPolicyFrame(frame, 2))
            CHECK(ToPayload(FromPayload(ch)) == ch);
        frame[1] = L'x';
        CHECK(!IsValidPolicyFrame(frame, 2));
        CHECK(!IsValidPolicyFrame(frame, 1));
    }
    CHECK(!IsValidPolicyFrame(static_cast<const WCHAR *>(nullptr), 2));
    policy = FromPayload(L'1');
    CHECK(Classify(L"Rko", L'-', false, policy).Function == FUNCTION_INPUT);
}
} // namespace

int main()
{
    try
    {
        Classification();
        Editing();
        PolicyChanges();
        std::cout << "temporary Japanese key classification and editing passed\n";
    }
    catch (const std::exception &ex)
    {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
