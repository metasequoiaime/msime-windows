#include "../../engine/contracts/preedit_caret_map.h"
#include "../../engine/contracts/zhuyin_key_policy.h"
#include "Key/CapsLockInputPolicy.h"

#include <iostream>
#include <string>
#include <vector>

#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expr))                                                                                                   \
        {                                                                                                              \
            std::cerr << "CHECK failed at line " << __LINE__ << ": " << #expr << '\n';                                 \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (false)

int main()
{
    using namespace FanyImeZhuyin;

    // 1. Idle state: IDLE_SYMBOLS + lowercase a-z start composition; tone digits 3/4/6/7 and Space pass through.
    const KeyContext idle{/*zhuyin_active=*/true, /*composing=*/false, /*list_open=*/false, /*caps_lock_on=*/false, 0};
    for (const char ch : kIdleSymbols)
    {
        const uint32_t vk = static_cast<uint32_t>(static_cast<unsigned char>(ch));
        CHECK(ClassifyKey(vk, vk, idle) == KeyAction::Input);
    }
    CHECK(ClassifyKey('S', 's', idle) == KeyAction::Input);
    CHECK(ClassifyKey('U', 'u', idle) == KeyAction::Input);
    for (const char ch : std::string("3467 "))
    {
        const uint32_t vk = static_cast<uint32_t>(static_cast<unsigned char>(ch));
        CHECK(ClassifyKey(vk, vk, idle) == KeyAction::PassThrough);
    }

    // 2. Composing with list closed: Space & 3/4/6/7 are ToneOrSpace (NOT selection/finalize); Enter is CommitEnter.
    const KeyContext composing{true, true, false, false, 0};
    CHECK(ClassifyKey(kVkSpace, ' ', composing) == KeyAction::ToneOrSpace);
    CHECK(ClassifyKey('3', '3', composing) == KeyAction::ToneOrSpace);
    CHECK(ClassifyKey('4', '4', composing) == KeyAction::ToneOrSpace);
    CHECK(ClassifyKey('6', '6', composing) == KeyAction::ToneOrSpace);
    CHECK(ClassifyKey('7', '7', composing) == KeyAction::ToneOrSpace);
    CHECK(ClassifyKey('1', '1', composing) == KeyAction::Input);
    CHECK(ClassifyKey('0', '0', composing) == KeyAction::Input);
    CHECK(ClassifyKey(0xBC, ',', composing) == KeyAction::Input);
    CHECK(ClassifyKey(0xBE, '.', composing) == KeyAction::Input);
    CHECK(ClassifyKey(0xBA, ';', composing) == KeyAction::Input);
    CHECK(ClassifyKey(0xBF, '/', composing) == KeyAction::Input);
    CHECK(ClassifyKey(0xBD, '-', composing) == KeyAction::Input);
    CHECK(ClassifyKey(kVkReturn, '\r', composing) == KeyAction::CommitEnter);
    CHECK(ClassifyKey(kVkDown, 0, composing) == KeyAction::OpenList);
    CHECK(ClassifyKey(kVkBackspace, '\b', composing) == KeyAction::Backspace);
    CHECK(ClassifyKey(kVkEscape, 0x1B, composing) == KeyAction::Escape);

    // 3. Composing with list open: 1-9 & Space select; 0,./;- & a-z continue input.
    const KeyContext list_open{true, true, true, false, 0};
    CHECK(ClassifyKey(kVkSpace, ' ', list_open) == KeyAction::SelectByNumber);
    for (uint32_t d = '1'; d <= '9'; ++d)
        CHECK(ClassifyKey(d, d, list_open) == KeyAction::SelectByNumber);
    for (uint32_t np = kVkNumpad0 + 1; np <= kVkNumpad9; ++np)
        CHECK(ClassifyKey(np, 0, list_open) == KeyAction::SelectByNumber);
    CHECK(ClassifyKey('0', '0', list_open) == KeyAction::Input);
    CHECK(ClassifyKey(0xBC, ',', list_open) == KeyAction::Input);
    CHECK(ClassifyKey(0xBE, '.', list_open) == KeyAction::Input);
    CHECK(ClassifyKey(0xBF, '/', list_open) == KeyAction::Input);
    CHECK(ClassifyKey(0xBA, ';', list_open) == KeyAction::Input);
    CHECK(ClassifyKey(0xBD, '-', list_open) == KeyAction::Input);
    CHECK(ClassifyKey('S', 's', list_open) == KeyAction::Input);

    // 4. Main keyboard vs numpad distinction: numpad NEVER starts or inputs Dachen syllables.
    CHECK(ClassifyKey(kVkNumpad0 + 1, '1', idle) == KeyAction::PassThrough);
    CHECK(ClassifyKey(kVkNumpad0 + 5, '5', composing) == KeyAction::Hold);
    CHECK(ClassifyKey(kVkDivide, '/', idle) == KeyAction::PassThrough);
    CHECK(ClassifyKey(kVkDivide, '/', composing) == KeyAction::Hold);

    // 5. CapsLock passes ALL idle Dachen keys (both letters and IDLE_SYMBOLS 125890,./;-).
    const KeyContext caps_idle{true, false, false, true, 0};
    CHECK(ClassifyKey('1', '1', caps_idle) == KeyAction::PassThrough);
    CHECK(ClassifyKey(0xBD, '-', caps_idle) == KeyAction::PassThrough);
    CHECK(ClassifyKey('S', 'S', caps_idle) == KeyAction::PassThrough);
    CHECK(ShouldPassCapsLockAlphabet(true, false, '1', L'1', /*zhuyinActive=*/true));
    CHECK(ShouldPassCapsLockAlphabet(true, false, 0xBD, L'-', /*zhuyinActive=*/true));
    CHECK(ShouldPassCapsLockAlphabet(true, false, 'S', L'S', /*zhuyinActive=*/true));
    CHECK(!ShouldPassCapsLockAlphabet(true, true, '1', L'1', /*zhuyinActive=*/true));

    // 6. Taiwan Shift punctuation mappings (< > ? : [ ] { } -> ，。？：「」『』).
    const KeyContext shift_idle{true, false, false, false, kModShift};
    const KeyContext shift_composing{true, true, false, false, kModShift};
    CHECK(ClassifyKey(0xBC, '<', shift_idle) == KeyAction::ShiftPunctuation);
    CHECK(ClassifyKey(0xDB, '[', shift_composing) == KeyAction::ShiftPunctuation);
    CHECK(LookupShiftPunctuationWide(L'<') == L'\uFF0C'); // ，
    CHECK(LookupShiftPunctuationWide(L'>') == L'\u3002'); // 。
    CHECK(LookupShiftPunctuationWide(L'?') == L'\uFF1F'); // ？
    CHECK(LookupShiftPunctuationWide(L':') == L'\uFF1A'); // ：
    CHECK(LookupShiftPunctuationWide(L'[') == L'\u300C'); // 「
    CHECK(LookupShiftPunctuationWide(L']') == L'\u300D'); // 」
    CHECK(LookupShiftPunctuationWide(L'{') == L'\u300E'); // 『
    CHECK(LookupShiftPunctuationWide(L'}') == L'\u300F'); // 』

    // 7. Idle Shift+letters and Ctrl/Alt shortcuts pass through. While composing, Shift+letter and other
    //    keys without a Zhuyin meaning are held so they never reach the document beside the composition.
    CHECK(ClassifyKey('U', 'U', shift_idle) == KeyAction::PassThrough);
    CHECK(ClassifyKey('U', 'U', shift_composing) == KeyAction::Hold);
    const KeyContext ctrl_composing{true, true, false, false, kModControl};
    CHECK(ClassifyKey('C', 'c', ctrl_composing) == KeyAction::PassThrough);
    for (const uint32_t vk : {0x25u, 0x27u, 0x24u, 0x23u, 0x2Eu, 0x2Du, kVkUp, kVkPrior, kVkNext, kVkTab})
    {
        CHECK(ClassifyKey(vk, 0, composing) == KeyAction::Hold);
        CHECK(ClassifyKey(vk, 0, idle) == KeyAction::PassThrough);
    }
    CHECK(ClassifyKey(0x25u, 0, list_open) == KeyAction::Hold);                    // Left
    CHECK(ClassifyKey(0x2Eu, 0, list_open) == KeyAction::Hold);                    // Delete
    CHECK(ClassifyKey('S', 'S', {true, true, false, true, 0}) == KeyAction::Hold); // CapsLock letter mid-composition
    CHECK(ClassifyKey(0x74u, 0, composing) == KeyAction::PassThrough); // F5 still belongs to the application

    // 8. List-open navigation keys (Up/Down/PageUp/PageDown/Tab/Shift+Tab) classify as NavigateList.
    CHECK(ClassifyKey(kVkUp, 0, list_open) == KeyAction::NavigateList);
    CHECK(ClassifyKey(kVkDown, 0, list_open) == KeyAction::NavigateList);
    CHECK(ClassifyKey(kVkPrior, 0, list_open) == KeyAction::NavigateList);
    CHECK(ClassifyKey(kVkNext, 0, list_open) == KeyAction::NavigateList);
    CHECK(ClassifyKey(kVkTab, '\t', list_open) == KeyAction::NavigateList);
    const KeyContext shift_list_open{true, true, true, false, kModShift};
    CHECK(ClassifyKey(kVkTab, '\t', shift_list_open) == KeyAction::NavigateList);
    // Composing Esc/Backspace remain Escape/Backspace both when list is closed and open.
    CHECK(ClassifyKey(kVkEscape, 0x1B, list_open) == KeyAction::Escape);
    CHECK(ClassifyKey(kVkBackspace, '\b', list_open) == KeyAction::Backspace);
    CHECK(ClassifyKey(kVkReturn, '\r', list_open) == KeyAction::CommitEnter);
    CHECK(ClassifyKey(0xDB, '[', list_open) == KeyAction::ShiftPunctuation);

    // 9. Synchronous preedit list-open trailer roundtrip & composition with FanyImePreeditCaretMap.
    {
        std::wstring open_payload = EncodePreeditListOpen(L"你好", true);
        const auto decoded_open = DecodePreeditListOpen(open_payload);
        CHECK(decoded_open.has_value() && *decoded_open == true);
        CHECK(open_payload == L"你好");

        std::wstring closed_payload = EncodePreeditListOpen(L"ㄋㄧ", false);
        const auto decoded_closed = DecodePreeditListOpen(closed_payload);
        CHECK(decoded_closed.has_value() && *decoded_closed == false);
        CHECK(closed_payload == L"ㄋㄧ");

        std::wstring plain = L"你好";
        CHECK(!DecodePreeditListOpen(plain).has_value());
        CHECK(plain == L"你好");

        // Invalid marker value is ignored without stripping text.
        std::wstring bogus = std::wstring(L"你好") + kPreeditListStateMarker + L'2';
        CHECK(!DecodePreeditListOpen(bogus).has_value());
        CHECK(bogus.size() == 4);

        // Chaining: FanyImePreeditCaretMap first, then EncodePreeditListOpen at the tail;
        // TSF decodes list-open first, then caret map.
        std::wstring chained = EncodePreeditListOpen(FanyImePreeditCaretMap::Encode(L"你好", {0, 1, 2}), true);
        const auto list_state = DecodePreeditListOpen(chained);
        CHECK(list_state.has_value() && *list_state == true);
        std::vector<std::size_t> caret_map;
        FanyImePreeditCaretMap::Decode(chained, caret_map);
        CHECK(chained == L"你好");
        CHECK(caret_map.size() == 3 && caret_map[0] == 0 && caret_map[1] == 1 && caret_map[2] == 2);
    }

    return 0;
}
