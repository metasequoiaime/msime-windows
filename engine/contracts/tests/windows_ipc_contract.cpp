#include "../candidate_select_keys.h"
#include "../character_width.h"
#include "../chinese_ascii_spacing.h"
#include "../date_time_input.h"
#include "../direct_helpcode.h"
#include "../enumeration_comma.h"
#include "../ipc_negotiation.h"
#include "../japanese_bracket_candidates.h"
#include "../long_commit_text.h"
#include "../mid_sentence_helpcode.h"
#include "../paging_helpcode.h"
#include "../multilingual_input.h"
#include "../numpad_digit_input.h"
#include "../temporary_japanese_input.h"
#include "../uiless_page.h"
#include "../v_mode_input.h"
#include "../voice_composition_pipe.h"
#include "../voice_insert_receipt.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>

#define CHECK(expression)                                                                                              \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expression))                                                                                             \
        {                                                                                                              \
            std::cerr << #expression << " at " << __LINE__ << '\n';                                                    \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (false)

int main()
{
    // Wire bytes, not just matching C++ declarations: existing v1 DLLs write
    // these offsets on both x86 and x64. Changes must not move UTF-16 data.
    std::array<unsigned char, 304> bytes{};
    bytes[0] = 10; // ClientHello
    bytes[8] = 7;  // client id
    FanyImeNamedpipeData legacy{};
    std::memcpy(&legacy, bytes.data(), bytes.size());
    CHECK(legacy.client_id == 7);
    CHECK(FanyImePipeEventType::InputStateAction == 17);
    CHECK(FanyImePipeEventType::VoiceInsertReceipt == 19);
    CHECK(FanyImePipeEventType::FullwidthPreferenceChanged == 20);
    CHECK(FanyImeProtocol::InputStateShortcuts == (1u << 7));
    CHECK(FanyImeProtocol::TemporaryJapaneseLongVowel == (1u << 8));
    const auto receiptCaps = FanyImeProtocol::Capabilities | FanyImeProtocol::VoiceInsertReceipt;
    const auto receiptHello = FanyImeProtocol::Hello(7, 123, receiptCaps);
    CHECK((FanyImeProtocol::Negotiate(receiptHello).capabilities & FanyImeProtocol::VoiceInsertReceipt) == 0);
    CHECK((FanyImeProtocol::Negotiate(receiptHello, receiptCaps).capabilities & FanyImeProtocol::VoiceInsertReceipt) !=
          0);
    const auto payload = FanyImeVoiceInsert::Encode((std::numeric_limits<std::uint64_t>::max)() - 1, 25, L"a\tb");
    const auto insert = FanyImeVoiceInsert::Decode(payload);
    CHECK(insert.receipt == (std::numeric_limits<std::uint64_t>::max)() - 1 && insert.focus == 25 &&
          insert.text == L"a\tb");
    CHECK(FanyImeVoiceInsert::Decode(L"18446744073709551616\t25\ta").receipt == 0);
    CHECK(FanyImeVoiceInsert::Decode(L"7\t0\ta").receipt == 0);
    CHECK(FanyImeVoiceInsert::Decode(L"7\t25\t").receipt == 0);
    const auto rCapabilities = FanyImeProtocol::Capabilities | FanyImeProtocol::TemporaryJapaneseLongVowel;
    const auto rHello = FanyImeProtocol::Hello(7, 123, rCapabilities);
    CHECK((FanyImeProtocol::Negotiate(rHello).capabilities & FanyImeProtocol::TemporaryJapaneseLongVowel) == 0);
    CHECK((FanyImeProtocol::Negotiate(rHello, rCapabilities).capabilities &
           FanyImeProtocol::TemporaryJapaneseLongVowel) != 0);
    CHECK((FanyImeProtocol::Negotiate(FanyImeProtocol::Hello(7, 124), rCapabilities).capabilities &
           FanyImeProtocol::TemporaryJapaneseLongVowel) == 0);
    CHECK(FanyImeWorkerReplyType::TemporaryJapanesePolicyChanged == 36);
    CHECK(FanyImeCharacterWidth::ToFullWidth(L"") == L"");
    CHECK(FanyImeCharacterWidth::ToFullWidth(L"aZ0 !~") == L"ａＺ０　！～");
    CHECK(FanyImeCharacterWidth::FullWidth(L' ') == L'　');
    CHECK(FanyImeCharacterWidth::ToFullWidth(L"か「」〜") == L"か「」〜");
    CHECK(FanyImeTemporaryJapanese::JapaneseMark(L'~') == L'〜');
    CHECK(FanyImeTemporaryJapanese::CandidatePunctuation(0, L'~') == L'〜');
    CHECK(FanyImeTemporaryJapanese::JapaneseMark(L'〜') == L'〜');
    CHECK(FanyImeWorkerReplyType::UpdateInstallerReady == 40);
    CHECK(FanyImeWorkerReplyType::InsertVoiceText == 43);
    CHECK(FanyImeWorkerReplyType::PagingHelpcodeKeysChanged == 44);
    CHECK(FanyImeWorkerReplyType::ZhuyinSchemeChanged == 46);
    CHECK(FanyImeWorkerReplyType::ZhuyinCandidateListOpenChanged == 47);
    CHECK(FanyImeWorkerReplyType::DateTimeModeChanged == 48);
    CHECK(FanyImeWorkerReplyType::DiscardSpellingOnBlurChanged == 49);
    CHECK(FanyImeWorkerReplyType::ChineseAsciiSpacingChanged == 50);
    CHECK(FanyImeWorkerReplyType::CandidateSelectKeysChanged == 51);
    CHECK(FanyImeWorkerReplyType::LanguageSwitchTargetChanged == 52);
    CHECK(FanyImeWorkerReplyType::FullwidthFollowsLanguageChanged == 53);
    CHECK(FanyImeWorkerReplyType::ManualPunctuationChanged == 54);
    CHECK(FanyImeWorkerReplyType::MaxKnown == FanyImeWorkerReplyType::SwitchLanguageByHotkey);
    // ServerCompositionCancel is optional: an unversioned hello or a client without the bit never gets it.
    CHECK(FanyImeProtocol::ServerCompositionCancel == (1u << 9));
    // Ctrl+Alt+Space caught by the Server: only a client that advertised the bit is sent the opcode.
    CHECK(FanyImeWorkerReplyType::SwitchLanguageByHotkey == 56);
    CHECK(FanyImeProtocol::ServerLanguageSwitchHotkey == (1u << 25));
    CHECK((FanyImeProtocol::ServerLanguageSwitchHotkey & FanyImeProtocol::RequiredCapabilities) == 0);
    CHECK((FanyImeProtocol::ServerCompositionCancel & FanyImeProtocol::RequiredCapabilities) == 0);
    {
        const auto cancelCapabilities = FanyImeProtocol::Capabilities | FanyImeProtocol::ServerCompositionCancel;
        const auto cancelHello = FanyImeProtocol::Hello(7, 125, cancelCapabilities);
        CHECK((FanyImeProtocol::Negotiate(cancelHello).capabilities & FanyImeProtocol::ServerCompositionCancel) == 0);
        CHECK((FanyImeProtocol::Negotiate(cancelHello, cancelCapabilities).capabilities &
               FanyImeProtocol::ServerCompositionCancel) != 0);
        CHECK((FanyImeProtocol::Negotiate(FanyImeProtocol::Hello(7, 126), cancelCapabilities).capabilities &
               FanyImeProtocol::ServerCompositionCancel) == 0);
    }
    for (const wchar_t payload : FanyImeTemporaryJapanese::PayloadAlphabet)
    {
        CHECK(FanyImeTemporaryJapanese::IsValidPayload(payload));
        CHECK(FanyImeTemporaryJapanese::ToPayload(FanyImeTemporaryJapanese::FromPayload(payload)) == payload);
    }
    const auto unitCaps = FanyImeProtocol::Capabilities | FanyImeProtocol::JapaneseUnitEditing;
    const auto unitHello = FanyImeProtocol::Hello(7, 128, unitCaps);
    CHECK((FanyImeProtocol::Negotiate(unitHello, unitCaps).capabilities & FanyImeProtocol::JapaneseUnitEditing) != 0);
    CHECK((FanyImeProtocol::Negotiate(unitHello).capabilities & FanyImeProtocol::JapaneseUnitEditing) == 0);
    const auto layout = FanyImeProtocol::JapaneseKanaLayout;
    const auto layoutCaps = FanyImeProtocol::Capabilities | layout;
    const auto layoutHello = FanyImeProtocol::Hello(7, 127, layoutCaps);
    CHECK((FanyImeProtocol::Negotiate(layoutHello, layoutCaps).capabilities & layout) != 0);
    CHECK((FanyImeProtocol::Negotiate(layoutHello).capabilities & layout) == 0);
    CHECK(!FanyImeTemporaryJapanese::IsValidPayload(L'O'));
    CHECK(!FanyImeTemporaryJapanese::IsValidPayload(L'/'));
    CHECK(FanyImePipeEventType::HideCaretState == 16);
    CHECK(FanyImePipeEventType::HideCaretState != FanyImePipeEventType::HideCandidateWnd);
    CHECK(!FanyImePipeEventType::IsRouteDeactivation(FanyImePipeEventType::HideCaretState));
    CHECK(FanyImeProtocol::CaretStateIndicator == (1u << 5));
    CHECK((FanyImeProtocol::CaretStateIndicator & FanyImeProtocol::RequiredCapabilities) == 0);
    // CapsLockEdge keeps the VK_CAPITAL value the first Servers matched on.
    CHECK(FanyImeCaretStateTrigger::UserToggle == 0);
    CHECK(FanyImeCaretStateTrigger::CapsLockEdge == 0x14);
    CHECK(FanyImeCaretStateTrigger::FocusEntered != FanyImeCaretStateTrigger::UserToggle);
    CHECK(FanyImeCaretStateTrigger::FocusEntered != FanyImeCaretStateTrigger::CapsLockEdge);
    CHECK(FanyImeProtocol::Negotiate(legacy).legacy);
    CHECK(FanyImeProtocol::Negotiate(legacy).accepted);

    const auto capsOffSnapshot = FanyImePipeFlags::EncodeImeSwitchCapsLockSnapshot(false);
    const auto capsOnSnapshot = FanyImePipeFlags::EncodeImeSwitchCapsLockSnapshot(true);
    CHECK((FanyImePipeFlags::ImeSwitchCapsSnapshotPresent & FanyImePipeFlags::UiLess) == 0);
    CHECK((FanyImePipeFlags::ImeSwitchCapsSnapshotEnabled & FanyImePipeFlags::UiLess) == 0);
    CHECK((FanyImePipeFlags::ImeSwitchCapsSnapshotPresent & 0xffu) == 0);
    CHECK((FanyImePipeFlags::ImeSwitchCapsSnapshotEnabled & 0xffu) == 0);
    CHECK(FanyImePipeFlags::HasImeSwitchCapsLockSnapshot(capsOffSnapshot));
    CHECK(!FanyImePipeFlags::ImeSwitchCapsLockSnapshotEnabled(capsOffSnapshot));
    CHECK(FanyImePipeFlags::HasImeSwitchCapsLockSnapshot(capsOnSnapshot));
    CHECK(FanyImePipeFlags::ImeSwitchCapsLockSnapshotEnabled(capsOnSnapshot));
    CHECK(!FanyImePipeFlags::HasImeSwitchCapsLockSnapshot(0)); // old DLL packet
    CHECK(!FanyImePipeFlags::ImeSwitchCapsLockSnapshotEnabled(FanyImePipeFlags::ImeSwitchCapsSnapshotEnabled));
    CHECK(FanyImePipeFlags::DecodeImeSwitchCapsLockSnapshot(capsOffSnapshot).has_value());
    CHECK(!*FanyImePipeFlags::DecodeImeSwitchCapsLockSnapshot(capsOffSnapshot));
    CHECK(*FanyImePipeFlags::DecodeImeSwitchCapsLockSnapshot(capsOnSnapshot));
    CHECK(!FanyImePipeFlags::DecodeImeSwitchCapsLockSnapshot(0).has_value());
    CHECK(
        !FanyImePipeFlags::DecodeImeSwitchCapsLockSnapshot(FanyImePipeFlags::ImeSwitchCapsSnapshotEnabled).has_value());

    auto hello = FanyImeProtocol::Hello(7, 19);
    auto result = FanyImeProtocol::Negotiate(hello);
    CHECK(result.accepted && !result.legacy);
    auto reply = FanyImeProtocol::Reply(hello, result);
    CHECK(FanyImeProtocol::AcceptReply(reply, 19));
    CHECK(!FanyImeProtocol::AcceptReply(reply, 18)); // stale reconnect ACK
    CHECK(!FanyImeProtocol::AcceptReply(reply, 0));

    const auto shortcutCapabilities = FanyImeProtocol::Capabilities | FanyImeProtocol::CharacterSetShortcut;
    const auto shortcutHello = FanyImeProtocol::Hello(7, 20, shortcutCapabilities);
    const auto oldServer = FanyImeProtocol::Negotiate(shortcutHello);
    CHECK(oldServer.accepted);
    CHECK((oldServer.capabilities & FanyImeProtocol::CharacterSetShortcut) == 0);
    const auto newServer = FanyImeProtocol::Negotiate(shortcutHello, shortcutCapabilities);
    CHECK(newServer.accepted);
    CHECK((newServer.capabilities & FanyImeProtocol::CharacterSetShortcut) != 0);
    const auto shortcutReply = FanyImeProtocol::Reply(shortcutHello, newServer);
    CHECK(FanyImeProtocol::AcceptReply(shortcutReply, 20));
    CHECK(FanyImeProtocol::ReplyCapabilities(shortcutReply) == shortcutCapabilities);
    CHECK((FanyImeProtocol::Negotiate(hello, shortcutCapabilities).capabilities &
           FanyImeProtocol::CharacterSetShortcut) == 0); // old client/new server
    CHECK(FanyImeProtocol::IsCharacterSetShortcut('F', 3));
    CHECK(FanyImeProtocol::IsCharacterSetShortcut('F', 0x80000003u));
    for (unsigned modifiers = 0; modifiers < 8; ++modifiers)
        CHECK(FanyImeProtocol::IsCharacterSetShortcut('F', modifiers) == (modifiers == 3));
    CHECK(!FanyImeProtocol::IsCharacterSetShortcut('E', 3));

    // Backspace retraction is negotiated separately: an old Server must keep
    // its current behavior, and an old DLL must never receive CompositionRestored.
    const auto restoreCapabilities = FanyImeProtocol::Capabilities | FanyImeProtocol::CompositionRestore;
    const auto restoreHello = FanyImeProtocol::Hello(7, 21, restoreCapabilities);
    const auto oldServerForRestore = FanyImeProtocol::Negotiate(restoreHello);
    CHECK(oldServerForRestore.accepted);
    CHECK((oldServerForRestore.capabilities & FanyImeProtocol::CompositionRestore) == 0);
    const auto newServerForRestore = FanyImeProtocol::Negotiate(restoreHello, restoreCapabilities);
    CHECK(newServerForRestore.accepted);
    CHECK((newServerForRestore.capabilities & FanyImeProtocol::CompositionRestore) != 0);
    CHECK(FanyImeProtocol::AcceptReply(FanyImeProtocol::Reply(restoreHello, newServerForRestore), 21));
    CHECK(FanyImeProtocol::ReplyCapabilities(FanyImeProtocol::Reply(restoreHello, newServerForRestore)) ==
          restoreCapabilities);
    CHECK((FanyImeProtocol::Negotiate(hello, restoreCapabilities).capabilities & FanyImeProtocol::CompositionRestore) ==
          0); // old client/new server
    CHECK(FanyImeReplyType::CompositionRestored == 14);
    CHECK(FanyImeReplyType::LanguageSwitchDestination == 15);
    CHECK(FanyImeReplyType::CommitLongText == 16);
    CHECK(FanyImeReplyType::NormalVerbatim == 17);
    CHECK(FanyImeReplyType::MaxKnown == FanyImeReplyType::NormalVerbatim);
    CHECK(FanyImeProtocol::LongCommitText == (1u << 20));
    CHECK(FanyImeProtocol::VerbatimCandidate == (1u << 21));
    CHECK(FanyImeProtocol::JapaneseBracketCandidates == (1u << 22));
    CHECK((FanyImeProtocol::JapaneseBracketCandidates & FanyImeProtocol::RequiredCapabilities) == 0);
    CHECK(FanyImeLongCommitText::kBaseNormal == FanyImeReplyType::Normal);
    CHECK(FanyImeLongCommitText::kBaseCommitExactText == FanyImeReplyType::CommitExactText);
    CHECK(FanyImeLongCommitText::kBaseNormalVerbatim == FanyImeReplyType::NormalVerbatim);
    CHECK(FanyImeReplyType::TransportUnavailable > FanyImeReplyType::MaxKnown);

    const auto switchRequestCapabilities = FanyImeProtocol::Capabilities | FanyImeProtocol::LanguageSwitchRequest;
    const auto switchRequestHello = FanyImeProtocol::Hello(7, 22, switchRequestCapabilities);
    const auto oldServerForSwitchRequest = FanyImeProtocol::Negotiate(switchRequestHello);
    CHECK(oldServerForSwitchRequest.accepted);
    CHECK((oldServerForSwitchRequest.capabilities & FanyImeProtocol::LanguageSwitchRequest) == 0);
    const auto newServerForSwitchRequest = FanyImeProtocol::Negotiate(switchRequestHello, switchRequestCapabilities);
    CHECK(newServerForSwitchRequest.accepted && !newServerForSwitchRequest.legacy);
    CHECK((newServerForSwitchRequest.capabilities & FanyImeProtocol::LanguageSwitchRequest) != 0);
    CHECK(FanyImeProtocol::AcceptReply(FanyImeProtocol::Reply(switchRequestHello, newServerForSwitchRequest), 22));
    CHECK((FanyImeProtocol::Negotiate(hello, switchRequestCapabilities).capabilities &
           FanyImeProtocol::LanguageSwitchRequest) == 0);
    CHECK((FanyImeProtocol::LanguageSwitchRequest & FanyImeProtocol::RequiredCapabilities) == 0);
    CHECK(FanyImeProtocol::LanguageSwitchTarget == (1u << 23));
    const auto targetCapabilities = FanyImeProtocol::Capabilities | FanyImeProtocol::LanguageSwitchTarget;
    const auto targetHello = FanyImeProtocol::Hello(7, 23, targetCapabilities);
    CHECK((FanyImeProtocol::Negotiate(targetHello).capabilities & FanyImeProtocol::LanguageSwitchTarget) == 0);
    CHECK((FanyImeProtocol::Negotiate(targetHello, targetCapabilities).capabilities &
           FanyImeProtocol::LanguageSwitchTarget) != 0);
    {
        using Target = FanyImeMultilingualInput::Target;
        const Target targets[] = {Target::Follow, Target::ChineseJapanese};
        for (const Target target : targets)
        {
            Target parsed = Target::Follow;
            const wchar_t payload = FanyImeMultilingualInput::EncodeTargetPayload(target);
            CHECK(payload == static_cast<wchar_t>(L'0' + static_cast<int>(target)));
            CHECK(FanyImeMultilingualInput::DecodeTargetPayload(payload, parsed) && parsed == target);
        }
        Target parsed = Target::Follow;
        CHECK(!FanyImeMultilingualInput::DecodeTargetPayload(L'2', parsed));
        CHECK(!FanyImeMultilingualInput::DecodeTargetPayload(L'x', parsed));
    }

    {
        using namespace FanyImeJapaneseBrackets;
        CHECK(IsCandidateKey('[') && IsCandidateKey('{') && IsCandidateKey(']') && IsCandidateKey('}'));
        CHECK(!IsCandidateKey('(') && !IsCandidateKey('"'));
        CHECK(IsOpeningKey('[') && IsOpeningKey('{'));
        CHECK(IsClosingKey(']') && IsClosingKey('}'));
        CHECK(CandidatesFor('[').front() == "「");
        CHECK(CandidatesFor('{').front() == "『");
        CHECK(CandidatesFor(']').front() == "」");
        CHECK(CandidatesFor('}').front() == "』");
        CHECK(CandidatesFor('[').size() == 10);
        CHECK(ShouldStartCandidates(true, true, false, '['));
        CHECK(!ShouldStartCandidates(false, true, false, '['));
        CHECK(!ShouldStartCandidates(true, false, false, '['));
        CHECK(!ShouldStartCandidates(true, true, true, '['));
        CHECK(!ShouldStartCandidates(true, true, false, '('));

        const auto bracketsCapabilities = FanyImeProtocol::Capabilities | FanyImeProtocol::JapaneseBracketCandidates;
        const auto bracketsHello = FanyImeProtocol::Hello(7, 24, bracketsCapabilities);
        const auto oldServerForBrackets = FanyImeProtocol::Negotiate(bracketsHello);
        CHECK(oldServerForBrackets.accepted);
        CHECK((oldServerForBrackets.capabilities & FanyImeProtocol::JapaneseBracketCandidates) == 0);
        const auto newServerForBrackets = FanyImeProtocol::Negotiate(bracketsHello, bracketsCapabilities);
        CHECK(newServerForBrackets.accepted && !newServerForBrackets.legacy);
        CHECK((newServerForBrackets.capabilities & FanyImeProtocol::JapaneseBracketCandidates) != 0);
    }

    {
        using FanyImeMultilingualInput::Mode;
        // A plain VK_SHIFT is the binary toggle; only the explicit request decides the target destination.
        CHECK(!FanyImeMultilingualInput::IsLanguageSwitchRequest(0x10, 0));
        CHECK(!FanyImeMultilingualInput::IsLanguageSwitchRequest(0x10, FanyImePipeFlags::UiLess));
        for (unsigned modifiers = 0; modifiers < 8; ++modifiers)
        {
            const auto request = FanyImeMultilingualInput::EncodeLanguageSwitchRequest(true, false) | modifiers;
            CHECK(FanyImeMultilingualInput::IsLanguageSwitchRequest(0x10, request) == (modifiers == 0));
            CHECK(!FanyImeMultilingualInput::IsLanguageSwitchRequest(0x09, request));
        }
        CHECK(FanyImeMultilingualInput::IsLanguageSwitchRequest(
            0x10, FanyImeMultilingualInput::EncodeLanguageSwitchRequest(false, true) | FanyImePipeFlags::UiLess));
        CHECK(!FanyImeMultilingualInput::IsLanguageSwitchRequest(
            0x20, FanyImeMultilingualInput::EncodeLanguageSwitchRequest(true, true)));
        // The request bits stay clear of the Shift/Ctrl/Alt bits and every pipe flag.
        CHECK((FanyImeMultilingualInput::LanguageSwitchRequestMask & 7u) == 0);
        CHECK((FanyImeMultilingualInput::LanguageSwitchRequestMask &
               (FanyImePipeFlags::UiLess | FanyImePipeFlags::ImeSwitchCapsSnapshotPresent |
                FanyImePipeFlags::ImeSwitchCapsSnapshotEnabled)) == 0);
        for (const bool ime : {false, true})
        {
            for (const bool japanese : {false, true})
            {
                const auto request = FanyImeMultilingualInput::EncodeLanguageSwitchRequest(ime, japanese);
                CHECK(FanyImeMultilingualInput::LanguageSwitchRequestImeEnabled(request) == ime);
                CHECK(FanyImeMultilingualInput::LanguageSwitchRequestJapanese(request) == japanese);
            }
        }
        using Target = FanyImeMultilingualInput::Target;
        CHECK(std::string_view(FanyImeMultilingualInput::TargetConfigName(Target::Follow)) == "follow");
        CHECK(std::string_view(FanyImeMultilingualInput::TargetConfigName(Target::ChineseJapanese)) ==
              "chinese_japanese");
        CHECK(FanyImeMultilingualInput::TargetFromConfigName("chinese_japanese") == Target::ChineseJapanese);
        CHECK(FanyImeMultilingualInput::TargetFromConfigName("cycle") == Target::Follow);
        CHECK(FanyImeMultilingualInput::TargetFromConfigName("unknown") == Target::Follow);
        CHECK(FanyImeMultilingualInput::DestinationForTarget(true, false, Target::ChineseJapanese, false) ==
              Mode::Japanese);
        CHECK(FanyImeMultilingualInput::DestinationForTarget(true, true, Target::ChineseJapanese, false) ==
              Mode::Chinese);
        CHECK(FanyImeMultilingualInput::DestinationForTarget(false, false, Target::ChineseJapanese, false) ==
              Mode::Chinese);
        CHECK(FanyImeMultilingualInput::DestinationForTarget(true, false, Target::Follow, true) == Mode::English);
        CHECK(FanyImeMultilingualInput::DestinationForTarget(true, true, Target::Follow, false) == Mode::English);
        CHECK(FanyImeMultilingualInput::DestinationForTarget(false, false, Target::Follow, true) == Mode::Japanese);
        CHECK(FanyImeMultilingualInput::DestinationForTarget(false, true, Target::Follow, false) == Mode::Chinese);
        Mode destination = Mode::Chinese;
        std::wstring text;
        CHECK(FanyImeMultilingualInput::ParsePayload(FanyImeMultilingualInput::BuildPayload(Mode::Japanese, L"你好"),
                                                     destination, text));
        CHECK(destination == Mode::Japanese && text == L"你好");
        CHECK(FanyImeMultilingualInput::ParsePayload(L"2\t", destination, text));
        CHECK(destination == Mode::English && text.empty());
        CHECK(FanyImeMultilingualInput::ParsePayload(L"0\tかな\tword", destination, text));
        CHECK(destination == Mode::Chinese && text == L"かな\tword");
        for (const auto *invalid : {L"", L"0", L"3\ttext", L"00\ttext", L"1|text", L"\ttext"})
        {
            CHECK(!FanyImeMultilingualInput::ParsePayload(invalid, destination, text));
        }
        const std::wstring embeddedNull(L"1\ttext\0tail", 11);
        CHECK(!FanyImeMultilingualInput::ParsePayload(embeddedNull, destination, text));
    }

    hello.wch += 1;
    result = FanyImeProtocol::Negotiate(hello);
    CHECK(!result.accepted);
    CHECK(!FanyImeProtocol::AcceptReply(FanyImeProtocol::Reply(hello, result), 19));
    hello = FanyImeProtocol::Hello(7, 19);
    hello.point[1] |= 1u << 20; // client requires an unknown capability
    CHECK(!FanyImeProtocol::Negotiate(hello).accepted);
    hello = FanyImeProtocol::Hello(7, 19);
    hello.modifiers_down |= 1u << 20; // unknown optional capabilities are ignored
    CHECK(FanyImeProtocol::Negotiate(hello).accepted);
    hello.modifiers_down &= ~FanyImeProtocol::FocusEpochs;
    CHECK(!FanyImeProtocol::Negotiate(hello).accepted);
    hello = FanyImeProtocol::Hello(7, 19);
    hello.keycode ^= 1;
    CHECK(!FanyImeProtocol::Negotiate(hello).accepted);
    hello = FanyImeProtocol::Hello(7, 0);
    CHECK(!FanyImeProtocol::Negotiate(hello).accepted);

    FanyImeNamedpipeDataToTsf old_server{};
    old_server.msg_type = FanyImeReplyType::PipeReady;
    old_server.request_id = 19;
    CHECK(!FanyImeProtocol::AcceptReply(old_server, 19));
    // Corrupt/missing negotiated capabilities cannot authorize the new DLL.
    reply.candidate_string[2] = 0;
    CHECK(!FanyImeProtocol::AcceptReply(reply, 19));

    CHECK(FanyImeWorkerReplyType::SwitchToEn == FanyImeWorkerReplyType::SwitchToEnglish);
    CHECK(FanyImeWorkerReplyType::CommitCandidate == FanyImeWorkerReplyType::CommitCurCandidate);
    CHECK(FanyImeWorkerReplyType::CommitCandidateAndContinue == 27);
    CHECK(FanyImeWorkerReplyType::MidSentenceHelpcodeChanged == 28);
    CHECK(FanyImeWorkerReplyType::MidSentenceHelpcodeSemicolonChanged == 29);
    CHECK(FanyImeWorkerReplyType::DirectHelpcodeChanged == 30);
    CHECK(FanyImeWorkerReplyType::MidSentenceHelpcodeUppercaseChanged == 31);
    CHECK(FanyImeWorkerReplyType::VModeChanged == 32);
    CHECK(FanyImeWorkerReplyType::LegacyLanguageCycleChanged == 33);
    CHECK(FanyImeWorkerReplyType::AiContextUploadChanged == 34);
    CHECK(FanyImeWorkerReplyType::UiLessCandidatesChanged == 35);
    CHECK(FanyImeWorkerReplyType::TemporaryJapanesePolicyChanged == 36);
    CHECK(FanyImeWorkerReplyType::EndHelpcodeTriggersChanged == 37);
    CHECK(FanyImeWorkerReplyType::EnumerationCommaKeysChanged == 38);
    CHECK(FanyImeWorkerReplyType::HorizontalArrowSelectionChanged == 39);
    CHECK(FanyImeWorkerReplyType::UpdateInstallerReady == 40);
    CHECK(FanyImeWorkerReplyType::DirectHelpcodeEndTriggerChanged == 41);
    CHECK(FanyImeWorkerReplyType::CancelComposition == 42);
    CHECK(FanyImeWorkerReplyType::InsertVoiceText == 43);
    CHECK(FanyImeWorkerReplyType::PagingHelpcodeKeysChanged == 44);
    CHECK(FanyImeWorkerReplyType::ZhuyinSchemeChanged == 46);
    CHECK(FanyImeWorkerReplyType::ZhuyinCandidateListOpenChanged == 47);
    // 45 是已撤掉的 UiLanguageChanged，不复用；日期时间模式的同步排在注音之后。
    CHECK(FanyImeWorkerReplyType::DateTimeModeChanged == 48);
    // 49 是离开时清除未选词拼音的开关；中英文间加空格的同步是 50。
    CHECK(FanyImeWorkerReplyType::DiscardSpellingOnBlurChanged == 49);
    CHECK(FanyImeWorkerReplyType::ChineseAsciiSpacingChanged == 50);
    // 二三候选键的同步是 51。
    CHECK(FanyImeWorkerReplyType::CandidateSelectKeysChanged == 51);
    CHECK(FanyImeWorkerReplyType::LanguageSwitchTargetChanged == 52);
    CHECK(FanyImeWorkerReplyType::FullwidthFollowsLanguageChanged == 53);
    CHECK(FanyImeWorkerReplyType::ManualPunctuationChanged == 54);
    CHECK(FanyImeWorkerReplyType::MaxKnown == FanyImeWorkerReplyType::SwitchLanguageByHotkey);
    {
        // 二三候选键：设置值 → 生效的键 → 载荷，两侧对同一颗键算出同一个序号。
        namespace Keys = FanyImeCandidateSelectKeys;
        using Keys::Selection;
        CHECK(Keys::FlagsFor(Selection{}, true) == 0u);
        CHECK(Keys::FlagsFor(Selection{true, false, false}, true) == (Keys::kSemicolon | Keys::kQuote));
        // 全拼没另开单引号时只留分号：单引号仍是隔音符。
        CHECK(Keys::FlagsFor(Selection{true, false, false}, false) == Keys::kSemicolon);
        CHECK(Keys::FlagsFor(Selection{false, true, false}, false) == Keys::kShift &&
              Keys::FlagsFor(Selection{false, false, true}, true) == Keys::kControl);
        // 三组可以同时开。
        CHECK(Keys::FlagsFor(Selection{true, true, true}, true) == Keys::kAll);
        CHECK(Keys::FlagsFor(Selection{true, false, true}, false) == (Keys::kSemicolon | Keys::kControl));
        CHECK(Keys::ModifierReleaseKey(Keys::kShift | Keys::kControl, true, false) == Keys::kVkLShift &&
              Keys::ModifierReleaseKey(Keys::kShift | Keys::kControl, false, true) == Keys::kVkRControl);
        CHECK(Keys::PayloadFor<wchar_t>(0) == L'0' && Keys::PayloadFor<wchar_t>(Keys::kAll) == L'?');
        for (unsigned flags = 0; flags <= Keys::kAll; ++flags)
        {
            CHECK(Keys::IsValidPayload(Keys::PayloadFor<wchar_t>(flags)));
            CHECK(Keys::FlagsFromPayload(Keys::PayloadFor<wchar_t>(flags)) == flags);
            CHECK(Keys::FlagsFromPayload(Keys::PayloadFor<char>(flags)) == flags);
        }
        // 不认识的载荷当成全关：TSF 不会因为一帧坏数据开始吃键。
        CHECK(!Keys::IsValidPayload(L'@') && Keys::FlagsFromPayload(L'@') == 0u && Keys::FlagsFromPayload(L'/') == 0u);
        // 键位与字符都要对上：Shift+; 打出 ':'，Shift+' 打出 '"'，都不是选词键。
        CHECK(Keys::SlotForKey(0xBAu, ';') == 1 && Keys::SlotForKey(0xDEu, '\'') == 2);
        CHECK(Keys::SlotForKey(0xBAu, ':') == -1 && Keys::SlotForKey(0xDEu, '"') == -1);
        CHECK(Keys::SlotForKey('2', '2') == -1 && Keys::SlotForKey(0x10u, 0) == -1);
        CHECK(Keys::SlotForKey(0xA0u, 0) == 1 && Keys::SlotForKey(0xA1u, 0) == 2);
        CHECK(Keys::SlotForKey(0xA2u, 0) == 1 && Keys::SlotForKey(0xA3u, 0) == 2);
        CHECK(Keys::DigitForKey(0xBAu, ';') == '2' && Keys::DigitForKey(0xDEu, '\'') == '3');
        CHECK(Keys::DigitForKey(0xA1u, 0) == '3' && Keys::DigitForKey(0xBAu, ':') == 0u);
        CHECK(Keys::IsEnabledCharacterKey(Keys::kSemicolon, 0xBAu, ';') &&
              !Keys::IsEnabledCharacterKey(Keys::kSemicolon, 0xDEu, '\'') &&
              Keys::IsEnabledCharacterKey(Keys::kSemicolon | Keys::kQuote, 0xDEu, '\''));
        CHECK(!Keys::IsEnabledCharacterKey(Keys::kShift, 0xBAu, ';') &&
              !Keys::IsEnabledCharacterKey(Keys::kAll, 0xA0u, 0));
        CHECK(Keys::ModifierReleaseKey(Keys::kShift, true, false) == 0xA0u &&
              Keys::ModifierReleaseKey(Keys::kShift, true, true) == 0xA1u &&
              Keys::ModifierReleaseKey(Keys::kShift, false, true) == 0u);
        CHECK(Keys::ModifierReleaseKey(Keys::kControl, false, false) == 0xA2u &&
              Keys::ModifierReleaseKey(Keys::kControl, false, true) == 0xA3u &&
              Keys::ModifierReleaseKey(Keys::kSemicolon | Keys::kQuote, true, false) == 0u);
    }
    {
        // 中英文间加空格：TSF 处理上屏文字与文档的交界，Server 处理同一次上屏内部。
        namespace Spacing = FanyImeChineseAsciiSpacing;
        using Spacing::CharClass;
        CHECK(Spacing::Classify(U'中') == CharClass::Han && Spacing::Classify(U'〇') == CharClass::Han &&
              Spacing::Classify(0x20BB7) == CharClass::Han && Spacing::Classify(U'a') == CharClass::AsciiAlnum &&
              Spacing::Classify(U'Z') == CharClass::AsciiAlnum && Spacing::Classify(U'7') == CharClass::AsciiAlnum);
        // 全角字母数字、标点、空格、假名都是 Other：挨着它们不补。
        CHECK(Spacing::Classify(U'Ａ') == CharClass::Other && Spacing::Classify(U'３') == CharClass::Other &&
              Spacing::Classify(U'，') == CharClass::Other && Spacing::Classify(U' ') == CharClass::Other &&
              Spacing::Classify(U'か') == CharClass::Other && Spacing::Classify(U'_') == CharClass::Other);
        CHECK(Spacing::NeedsSpace(CharClass::Han, CharClass::AsciiAlnum) &&
              Spacing::NeedsSpace(CharClass::AsciiAlnum, CharClass::Han) &&
              !Spacing::NeedsSpace(CharClass::Han, CharClass::Han) &&
              !Spacing::NeedsSpace(CharClass::AsciiAlnum, CharClass::AsciiAlnum) &&
              !Spacing::NeedsSpace(CharClass::Other, CharClass::Han));
        // 宽字符的首尾类别：代理对（扩展 B 的 𠮷）算一个汉字，落单的代理项是 Other。
        const std::u16string surrogate = u"\U00020BB7";
        CHECK(Spacing::FirstClass(surrogate.data(), surrogate.size()) == CharClass::Han &&
              Spacing::LastClass(surrogate.data(), surrogate.size()) == CharClass::Han);
        CHECK(Spacing::FirstClass(surrogate.data(), 1) == CharClass::Other &&
              Spacing::LastClass(surrogate.data() + 1, 1) == CharClass::Other);
        const std::wstring python = L"Python";
        CHECK(Spacing::FirstClass(python.data(), python.size()) == CharClass::AsciiAlnum &&
              Spacing::FirstClass(python.data(), 0) == CharClass::Other);
        // 左边：文档读得到就用文档；文档到头不补；读不到才用 TSF 自己记的上一次写入，作废了就不补。
        const Spacing::Neighbor known{Spacing::NeighborRead::Known, CharClass::Han};
        const Spacing::Neighbor edge{Spacing::NeighborRead::DocumentEdge, CharClass::Other};
        const Spacing::Neighbor unavailable{Spacing::NeighborRead::Unavailable, CharClass::Other};
        CHECK(Spacing::ResolveLeft(known, true, CharClass::AsciiAlnum) == CharClass::Han);
        CHECK(Spacing::ResolveLeft(edge, true, CharClass::Han) == CharClass::Other);
        CHECK(Spacing::ResolveLeft(unavailable, true, CharClass::Han) == CharClass::Han &&
              Spacing::ResolveLeft(unavailable, false, CharClass::Han) == CharClass::Other);
        CHECK(Spacing::ResolveRight(known) == CharClass::Han && Spacing::ResolveRight(unavailable) == CharClass::Other);
        // 「我用|写」中间上屏 Python：两边都补；已有空格或标点的一边不补；空文字（取消）什么都不补。
        auto padding = Spacing::DecidePadding(CharClass::Han, python.data(), python.size(), CharClass::Han);
        CHECK(padding.before && padding.after);
        padding = Spacing::DecidePadding(CharClass::Other, python.data(), python.size(), CharClass::Han);
        CHECK(!padding.before && padding.after);
        const std::wstring chinese = L"写了";
        padding = Spacing::DecidePadding(CharClass::AsciiAlnum, chinese.data(), chinese.size(), CharClass::Other);
        CHECK(padding.before && !padding.after);
        padding = Spacing::DecidePadding(CharClass::Han, chinese.data(), 0, CharClass::AsciiAlnum);
        CHECK(!padding.before && !padding.after);
        // 已经带着空格的上屏文字（英文模式补的尾随空格）不再补。
        const std::wstring spaced = L"Python ";
        padding = Spacing::DecidePadding(CharClass::Han, spaced.data(), spaced.size(), CharClass::Han);
        CHECK(padding.before && !padding.after);
        // Server：一条候选内部和造词前缀的交界。
        CHECK(Spacing::SpaceWithinUtf8("卡拉OK") == "卡拉 OK" && Spacing::SpaceWithinUtf8("3D打印") == "3D 打印" &&
              Spacing::SpaceWithinUtf8("A股T恤") == "A 股 T 恤" && Spacing::SpaceWithinUtf8("Python") == "Python" &&
              Spacing::SpaceWithinUtf8("我用 Python") == "我用 Python" && Spacing::SpaceWithinUtf8("") == "");
        CHECK(Spacing::SpaceWithinUtf8("\xE6\x88\x91\xFF"
                                       "A") == "\xE6\x88\x91\xFF"
                                               "A");
        CHECK(Spacing::JoinUtf8("我用", "Python") == "我用 Python" &&
              Spacing::JoinUtf8("我用，", "Python") == "我用，Python" && Spacing::JoinUtf8("T恤", "衫") == "T恤衫" &&
              Spacing::JoinUtf8("", "Python") == "Python");
        CHECK(Spacing::FirstClassUtf8("𠮷a") == CharClass::Han && Spacing::LastClassUtf8("a𠮷") == CharClass::Han &&
              Spacing::LastClassUtf8("我a") == CharClass::AsciiAlnum &&
              Spacing::LastClassUtf8("\xE6\x88") == CharClass::Other);
    }
    // PagingHelpcodeKeysChanged 的载荷：五组翻页键各一位，一个字符 '0'..'O'。
    CHECK(FanyImePagingHelpcode::PayloadFor<wchar_t>(0) == L'0' &&
          FanyImePagingHelpcode::PayloadFor<wchar_t>(FanyImePagingHelpcode::kAllGroups) == L'O');
    CHECK(FanyImePagingHelpcode::GroupsFromPayload(L'5') ==
              (FanyImePagingHelpcode::kMinusEqual | FanyImePagingHelpcode::kBrackets) &&
          !FanyImePagingHelpcode::IsValidPayload(L'P') && !FanyImePagingHelpcode::IsValidPayload(L'/') &&
          FanyImePagingHelpcode::GroupsFromPayload(L'x') == 0u);
    CHECK(FanyImePagingHelpcode::GroupForKey(0xBD) == FanyImePagingHelpcode::kMinusEqual &&
          FanyImePagingHelpcode::GroupForKey(0xBE) == FanyImePagingHelpcode::kCommaPeriod &&
          FanyImePagingHelpcode::GroupForKey(0xDB) == FanyImePagingHelpcode::kBrackets &&
          FanyImePagingHelpcode::GroupForKey(0x09) == FanyImePagingHelpcode::kTab &&
          FanyImePagingHelpcode::GroupForKey(0x22) == FanyImePagingHelpcode::kPageUpDown &&
          FanyImePagingHelpcode::GroupForKey('A') == 0u);
    {
        const auto letter_at = [](const std::wstring &text, std::size_t caret) {
            return FanyImePagingHelpcode::AcceptsLetterAt(text.data(), text.size(), caret);
        };
        const auto backspace_at = [](const std::wstring &text) {
            return FanyImePagingHelpcode::IsHelpcodeBackspaceAt(text.data(), text.size(), text.size());
        };
        CHECK(letter_at(L"ulpb", 4) && !letter_at(L"ulpb", 2) && !letter_at(L"", 0) && !letter_at(L"Uab", 3));
        CHECK(backspace_at(L"ulpb|x") && backspace_at(L"ulpb|xy") && backspace_at(L"nihao|X"));
        CHECK(!backspace_at(L"ulpb|") && !backspace_at(L"ulpb|xyz") && !backspace_at(L"ulpbxy") &&
              !FanyImePagingHelpcode::IsHelpcodeBackspaceAt(L"ulpb|x", 6, 5));
    }
    // EnumerationCommaKeysChanged 的载荷：\ 和 / 各一位，两个都没勾按只有 \ 发。
    CHECK(FanyImeEnumerationComma::PayloadFor(true, false) == L'1' &&
          FanyImeEnumerationComma::PayloadFor(false, true) == L'2' &&
          FanyImeEnumerationComma::PayloadFor(true, true) == L'3' &&
          FanyImeEnumerationComma::PayloadFor(false, false) == L'1');
    CHECK(FanyImeEnumerationComma::KeysFromPayload(L'3') ==
              (FanyImeEnumerationComma::kBackslash | FanyImeEnumerationComma::kSlash) &&
          !FanyImeEnumerationComma::IsValidPayload(L'0') && !FanyImeEnumerationComma::IsValidPayload(L'4') &&
          FanyImeEnumerationComma::KeysFromPayload(L'x') == FanyImeEnumerationComma::kBackslash);
    {
        const auto full = FanyImeUiLessPage::Parse(FanyImeUiLessPage::Format(L"ni hao", L"你好,拟好", 1, 42));
        CHECK(full.preedit == L"ni hao" && full.page == L"你好,拟好" && full.selection == 1 && full.generation == 42);
        // A Server predating the generation field.
        CHECK(full.hasPage && !FanyImeUiLessPage::Parse(L"ni hao").hasPage);
        const auto legacy = FanyImeUiLessPage::Parse(L"\t你好,拟好\t1");
        CHECK(legacy.page == L"你好,拟好" && legacy.selection == 1 && legacy.generation == 0);
        // A DLL predating the field reads selection with _wtoi, which must stop at the third tab.
        const std::wstring formatted = FanyImeUiLessPage::Format(L"", L"你好", 3, 7);
        CHECK(std::wcstol(formatted.c_str() + formatted.find(L'\t', 1) + 1, nullptr, 10) == 3);
        CHECK(FanyImeUiLessPage::IsCurrent(0, 9) && FanyImeUiLessPage::IsCurrent(9, 9));
        CHECK(FanyImeUiLessPage::IsCurrent(10, 9) && !FanyImeUiLessPage::IsCurrent(8, 9));
    }
    // The sensitive-field flag stays clear of Shift/Ctrl/Alt, every pipe flag and the language-switch request bits.
    CHECK((FanyImePipeFlags::SensitiveField & 7u) == 0);
    CHECK((FanyImePipeFlags::SensitiveField &
           (FanyImePipeFlags::UiLess | FanyImePipeFlags::ImeSwitchCapsSnapshotPresent |
            FanyImePipeFlags::ImeSwitchCapsSnapshotEnabled | FanyImeMultilingualInput::LanguageSwitchRequestMask)) ==
          0);
    // The direct helpcode end trigger flag stays clear of every other flag bit.
    CHECK((FanyImePipeFlags::DirectHelpcodeEndTriggerRewrite & 7u) == 0);
    CHECK((FanyImePipeFlags::DirectHelpcodeEndTriggerRewrite &
           (FanyImePipeFlags::UiLess | FanyImePipeFlags::ImeSwitchCapsSnapshotPresent |
            FanyImePipeFlags::ImeSwitchCapsSnapshotEnabled | FanyImeMultilingualInput::LanguageSwitchRequestMask |
            FanyImePipeFlags::SensitiveField | FanyImePipeFlags::HorizontalArrowSelection)) == 0);
    // The paging helpcode flag stays clear of every other flag bit.
    CHECK((FanyImePipeFlags::PagingHelpcodeRewrite & 7u) == 0);
    CHECK((FanyImePipeFlags::PagingHelpcodeRewrite &
           (FanyImePipeFlags::UiLess | FanyImePipeFlags::ImeSwitchCapsSnapshotPresent |
            FanyImePipeFlags::ImeSwitchCapsSnapshotEnabled | FanyImeMultilingualInput::LanguageSwitchRequestMask |
            FanyImePipeFlags::SensitiveField | FanyImePipeFlags::HorizontalArrowSelection |
            FanyImePipeFlags::DirectHelpcodeEndTriggerRewrite)) == 0);
    // The second/third candidate flag stays clear of every other flag bit.
    CHECK((FanyImePipeFlags::CandidateSlotSelect & 7u) == 0);
    CHECK((FanyImePipeFlags::CandidateSlotSelect &
           (FanyImePipeFlags::UiLess | FanyImePipeFlags::ImeSwitchCapsSnapshotPresent |
            FanyImePipeFlags::ImeSwitchCapsSnapshotEnabled | FanyImeMultilingualInput::LanguageSwitchRequestMask |
            FanyImePipeFlags::SensitiveField | FanyImePipeFlags::HorizontalArrowSelection |
            FanyImePipeFlags::DirectHelpcodeEndTriggerRewrite | FanyImePipeFlags::PagingHelpcodeRewrite |
            FanyImePipeFlags::JapaneseUnitEditKey | FanyImePipeFlags::JapaneseKanaKey |
            FanyImePipeFlags::JapaneseMarkRequest)) == 0);
    // The numpad digit flag stays clear of every other flag bit.
    CHECK((FanyImePipeFlags::NumpadDigitInput & 7u) == 0);
    CHECK((FanyImePipeFlags::NumpadDigitInput &
           (FanyImePipeFlags::UiLess | FanyImePipeFlags::ImeSwitchCapsSnapshotPresent |
            FanyImePipeFlags::ImeSwitchCapsSnapshotEnabled | FanyImeMultilingualInput::LanguageSwitchRequestMask |
            FanyImePipeFlags::SensitiveField | FanyImePipeFlags::HorizontalArrowSelection |
            FanyImePipeFlags::DirectHelpcodeEndTriggerRewrite | FanyImePipeFlags::PagingHelpcodeRewrite |
            FanyImePipeFlags::CandidateSlotSelect | FanyImePipeFlags::JapaneseUnitEditKey |
            FanyImePipeFlags::JapaneseKanaKey | FanyImePipeFlags::JapaneseMarkRequest)) == 0);
    // Numpad digits are input only while the switch is on and a non-Japanese composition holds something.
    {
        using FanyImeNumpadDigitInput::Accepts;
        CHECK(Accepts(true, 0x60, '0', 0, 1, false) && Accepts(true, 0x69, '9', 0, 3, false));
        CHECK(!Accepts(false, 0x61, '1', 0, 3, false));
        CHECK(!Accepts(true, '1', '1', 0, 3, false));
        CHECK(!Accepts(true, 0x6A, '*', 0, 3, false));
        CHECK(!Accepts(true, 0x61, 0, 0, 3, false));
        CHECK(!Accepts(true, 0x61, '1', 2, 3, false));
        CHECK(!Accepts(true, 0x61, '1', 0, 0, false));
        CHECK(!Accepts(true, 0x61, '1', 0, 3, true));
    }
    // Same for the horizontal arrow selection flag, which also stays clear of the sensitive-field bit.
    CHECK((FanyImePipeFlags::HorizontalArrowSelection & 7u) == 0);
    CHECK((FanyImePipeFlags::HorizontalArrowSelection &
           (FanyImePipeFlags::UiLess | FanyImePipeFlags::ImeSwitchCapsSnapshotPresent |
            FanyImePipeFlags::ImeSwitchCapsSnapshotEnabled | FanyImeMultilingualInput::LanguageSwitchRequestMask |
            FanyImePipeFlags::SensitiveField)) == 0);
    // V 模式的形状规则，TSF（WCHAR）与 Server（char）共用。
    {
        using FanyImeVModeInput::Trigger;
        const auto v_at = [](const std::wstring &text, std::size_t caret, wchar_t ch, Trigger trigger) {
            return FanyImeVModeInput::AcceptsAt(text.data(), text.size(), caret, ch, trigger);
        };
        const auto v_end = [&](const std::wstring &text, wchar_t ch, Trigger trigger) {
            return v_at(text, text.size(), ch, trigger);
        };
        CHECK(v_end(L"V", L'1', Trigger::UppercaseOnly) && v_end(L"V", L'(', Trigger::UppercaseOnly));
        CHECK(!v_end(L"V", L'+', Trigger::UppercaseOnly) && !v_end(L"V", L'.', Trigger::AnyCase));
        CHECK(v_end(L"V1", L'+', Trigger::UppercaseOnly) && v_end(L"V1+2", L'*', Trigger::AnyCase));
        CHECK(v_end(L"V12", L'.', Trigger::AnyCase) && v_end(L"V(1", L')', Trigger::AnyCase));
        CHECK(!v_end(L"v", L'1', Trigger::UppercaseOnly) && v_end(L"v", L'1', Trigger::AnyCase));
        CHECK(!v_end(L"V", L'1', Trigger::Off) && !v_end(L"vi", L'1', Trigger::AnyCase));
        CHECK(!v_end(L"V1", L'a', Trigger::AnyCase) && !v_end(L"T1", L'1', Trigger::AnyCase));
        // 光标在中间：不能把运算符插到 V 和第一个数字之间。
        CHECK(!v_at(L"V12", 1, L'+', Trigger::AnyCase) && v_at(L"V12", 1, L'3', Trigger::AnyCase) &&
              v_at(L"V12", 2, L'+', Trigger::AnyCase) && !v_at(L"V12", 0, L'3', Trigger::AnyCase));
        CHECK(!FanyImeVModeInput::IsComposition(L"V", 1, Trigger::UppercaseOnly) &&
              !FanyImeVModeInput::IsComposition(L"v", 1, Trigger::AnyCase) &&
              FanyImeVModeInput::IsComposition(L"v1", 2, Trigger::AnyCase) &&
              !FanyImeVModeInput::IsComposition(L"v1", 2, Trigger::UppercaseOnly) &&
              FanyImeVModeInput::IsComposition("V1a", 3, Trigger::UppercaseOnly) &&
              !FanyImeVModeInput::IsComposition("vip", 3, Trigger::AnyCase));
        CHECK(FanyImeVModeInput::TriggerFromPayload(L'2') == Trigger::AnyCase &&
              FanyImeVModeInput::TriggerFromPayload(L'1') == Trigger::UppercaseOnly &&
              FanyImeVModeInput::TriggerFromPayload(L'x') == Trigger::Off &&
              FanyImeVModeInput::PayloadFromTrigger(Trigger::UppercaseOnly) == L'1');
    }
    // 直接辅助码的 / 与 ; 形状规则，TSF（WCHAR）与引擎（char）共用。
    const auto slash_at = [](const std::wstring &text, std::size_t caret) {
        return FanyImeDirectHelpcode::AcceptsSlashAt(text.data(), text.size(), caret);
    };
    CHECK(slash_at(L"uiab", 4) && slash_at(L"x;ab", 4) && !slash_at(L"uia", 3) && !slash_at(L"ui'b", 4));
    CHECK(!slash_at(L"uiab/", 4) && slash_at(L"uiabui", 4) && !slash_at(L"uiab", 5));
    CHECK(FanyImeDirectHelpcode::AcceptsSemicolonFinalAt("uiax", 4, 4) &&
          !FanyImeDirectHelpcode::AcceptsSemicolonFinalAt("uix;", 4, 4) &&
          !FanyImeDirectHelpcode::AcceptsSemicolonFinalAt("", 0, 0));
    // DirectHelpcodeChanged 的载荷：开关和 / 勾没勾。旧 DLL 认的 "0"/"1" 意思不变。
    CHECK(FanyImeDirectHelpcode::PayloadFor(false, true) == L'0' &&
          FanyImeDirectHelpcode::PayloadFor(true, true) == L'1' &&
          FanyImeDirectHelpcode::PayloadFor(true, false) == L'2');
    CHECK(FanyImeDirectHelpcode::EnabledFromPayload(L'2') && !FanyImeDirectHelpcode::SlashFromPayload(L'2') &&
          FanyImeDirectHelpcode::SlashFromPayload(L'1') && !FanyImeDirectHelpcode::EnabledFromPayload(L'0') &&
          !FanyImeDirectHelpcode::IsValidPayload(L'3'));
    // 直接辅助码下用 ; 进入末尾辅助码的形状规则，TSF（WCHAR）与 Server（char）共用。
    const auto end_trigger_at = [](const std::wstring &text, std::size_t caret) {
        return FanyImeDirectHelpcode::AcceptsEndTriggerAt(text.data(), text.size(), caret);
    };
    CHECK(end_trigger_at(L"uixulpb", 7) && end_trigger_at(L"ui", 2) && end_trigger_at(L"uiab/ulpb", 9));
    CHECK(end_trigger_at(L"uiaBul", 6) && end_trigger_at(L"ui'ulpb", 7) && end_trigger_at(L"uix'ul", 6));
    // 光标不在末尾、一节只有一键、开头是大写（特殊模式）、已有末尾段或带别的字符时都不收。
    CHECK(!end_trigger_at(L"uixulpb", 3) && !end_trigger_at(L"u", 1) && !end_trigger_at(L"", 0));
    CHECK(!end_trigger_at(L"ui'u", 4) && !end_trigger_at(L"ui'", 3) && !end_trigger_at(L"'ui", 3));
    CHECK(!end_trigger_at(L"Uabc", 4) && !end_trigger_at(L"Tui", 3) && !end_trigger_at(L"uiul|", 5));
    CHECK(!end_trigger_at(L"uiul`x", 6) && !end_trigger_at(L"ui;ul", 5) && !end_trigger_at(L"ui12", 4));
    CHECK(FanyImeDirectHelpcode::AcceptsEndTriggerAt("uixulpb", 7, 7));
    const auto end_backspace_at = [](const std::wstring &text, std::size_t caret) {
        return FanyImeDirectHelpcode::IsEndTriggerBackspaceAt(text.data(), text.size(), caret);
    };
    CHECK(end_backspace_at(L"uiulpb|", 7) && end_backspace_at(L"|", 1));
    CHECK(!end_backspace_at(L"uiulpb|f", 8) && !end_backspace_at(L"uiulpb|", 6) && !end_backspace_at(L"", 0));
    // TSF（WCHAR）与引擎（char）共用同一条句中辅助码形状规则。
    const auto accepts = [](const std::wstring &text) {
        return FanyImeMidSentenceHelpcode::AcceptsMarker(text.data(), text.size());
    };
    CHECK(accepts(L"ulpb") && !accepts(L"ulp") && !accepts(L"") && !accepts(L"ulpb'"));
    CHECK(!accepts(L"ulpb`") && !accepts(L"ulpb`x") && !accepts(L"ulpb`xY") && !accepts(L"ulpb`xi"));
    CHECK(accepts(L"ulpb`xih") && !accepts(L"ulpb`xihf") && accepts(L"ulpb`xYih") && accepts(L"ulpb`xihfa"));
    CHECK(FanyImeMidSentenceHelpcode::AcceptsMarker("ni'hc", 5) &&
          !FanyImeMidSentenceHelpcode::AcceptsMarker("ni'h", 4));
    // 光标移回句中：只看光标前的部分，光标后已是这个音节的段时不收。
    const auto accepts_at = [](const std::wstring &text, std::size_t caret) {
        return FanyImeMidSentenceHelpcode::AcceptsMarkerAt(text.data(), text.size(), caret);
    };
    CHECK(accepts_at(L"ulpbih", 2) && accepts_at(L"ulpbih", 4) && accepts_at(L"ulpbih", 6));
    CHECK(!accepts_at(L"ulpbih", 0) && !accepts_at(L"ulpbih", 3) && !accepts_at(L"ulpbih", 7));
    CHECK(!accepts_at(L"ul`xpb", 2) && accepts_at(L"ul`xpb", 6) && !accepts_at(L"ul`xpb", 3));
    // 大写触发：完整音节后的大写字母自己开一段（≡ 反引号 + 这个字母），紧跟的大写字母是第二码。
    const auto upper_marker = [](const std::wstring &text) {
        return FanyImeMidSentenceHelpcode::AcceptsMarker(text.data(), text.size(), true);
    };
    CHECK(!upper_marker(L"ulX") && upper_marker(L"ulXpb") && !upper_marker(L"ulXp") && upper_marker(L"ulXYpb"));
    // 关着时大写字母只是普通的一个键：ulXpb 是 5 键（奇数），ulXpbi 是 6 键。
    CHECK(!accepts(L"ulXpb") && accepts(L"ulXpbi"));
    const auto upper_at = [](const std::wstring &text, std::size_t caret) {
        return FanyImeMidSentenceHelpcode::AcceptsMarkerAt(text.data(), text.size(), caret, true);
    };
    CHECK(!upper_at(L"ulXpb", 2) && upper_at(L"ulXpb", 5) && upper_at(L"ulpb", 2));
    const auto second_at = [](const std::wstring &text, std::size_t caret, bool upper) {
        return FanyImeMidSentenceHelpcode::AcceptsSecondCodeAt(text.data(), text.size(), caret, upper);
    };
    CHECK(second_at(L"ulX", 3, true) && !second_at(L"ulXY", 4, true) && !second_at(L"ulX", 3, false));
    CHECK(second_at(L"ul`x", 4, false) && !second_at(L"ul`xY", 5, false) && !second_at(L"ul", 2, true));
    const auto semicolon_at = [](const std::wstring &text, bool upper) {
        return FanyImeMidSentenceHelpcode::AcceptsSemicolonFinalAt(text.data(), text.size(), text.size(), upper);
    };
    // 关着时与原来的规则一致（只看最后一个 '）；开着时大写段不算键：nihkXb 里 b 后面接 ; 是 b; 音节。
    CHECK(semicolon_at(L"nihkb", false) && !semicolon_at(L"nihkXb", false) && semicolon_at(L"nihkXb", true));
    CHECK(semicolon_at(L"ni'b", false) && !semicolon_at(L"nihk", true));
    // U 模式开头的 U 是唤醒键，不算进第一节：Ud; 是 d; 音节，Udk 后面不收，紧跟 U 也不收。
    CHECK(semicolon_at(L"Ud", false) && semicolon_at(L"Ud", true) && semicolon_at(L"Ud;kbd", false));
    CHECK(!semicolon_at(L"U", false) && !semicolon_at(L"Udk", false) && !semicolon_at(L"Udk", true));
    CHECK(FanyImeDirectHelpcode::AcceptsSemicolonFinalAt("Ud", 2, 2) &&
          !FanyImeDirectHelpcode::AcceptsSemicolonFinalAt("U", 1, 1));
    // S 符号、T 日期时间同理（Tx;qi 是 xingqi）；只收字母的 K、J 等模式不在内，仍按原来的奇偶。
    CHECK(semicolon_at(L"Tx", false) && semicolon_at(L"Sl", false) && !semicolon_at(L"Txi", false));
    CHECK(!semicolon_at(L"T", false) && !semicolon_at(L"S", false) && !semicolon_at(L"Kd", false));
    CHECK(!FanyImeDirectHelpcode::AcceptsSemicolonFinalAt("T", 1, 1) &&
          !FanyImeDirectHelpcode::AcceptsSemicolonFinalAt("S", 1, 1) &&
          FanyImeDirectHelpcode::AcceptsSemicolonFinalAt("K", 1, 1));
    // 末尾辅助码（间接）：触发键记成 |，后面至多两码、大小写都算；只在输入串末尾、完整音节之后能开段。
    using FanyImeMidSentenceHelpcode::UppercaseTriggers;
    const auto end_at = [](const std::wstring &text, std::size_t caret, UppercaseTriggers triggers) {
        return FanyImeMidSentenceHelpcode::AcceptsEndMarkerAt(text.data(), text.size(), caret, triggers);
    };
    CHECK(end_at(L"ulpb", 4, {}) && !end_at(L"ulp", 3, {}) && !end_at(L"ulpb", 2, {}) && !end_at(L"", 0, {}));
    CHECK(!end_at(L"ulpb|", 5, {}) && !end_at(L"ulpb|xy", 7, {}) && end_at(L"ul`xpb", 6, {}));
    // 末尾段之后这一节从零数起：再敲两个键才又是完整音节。
    CHECK(!accepts(L"ulpb|xy") && !accepts(L"ulpb|xyi") && accepts(L"ulpb|xyih"));
    // 末尾大写触发：段首大写，第二码大小写都算；与句中大写触发互斥，都给时按句中。
    const UppercaseTriggers end_upper(false, true);
    CHECK(!FanyImeMidSentenceHelpcode::AcceptsMarker(L"ulpbXy", 6, end_upper) &&
          FanyImeMidSentenceHelpcode::AcceptsMarker(L"ulpbXyih", 8, end_upper) &&
          FanyImeMidSentenceHelpcode::AcceptsMarker(L"ulpbXy", 6, false));
    CHECK(!UppercaseTriggers(true, true).end && UppercaseTriggers(true, true).mid);
    const auto end_blocks = [](const std::wstring &text, UppercaseTriggers triggers) {
        std::wstring kinds;
        FanyImeMidSentenceHelpcode::ScanBlocks(
            text.data(), text.size(), triggers,
            [&](std::size_t begin, std::size_t end, std::size_t, FanyImeMidSentenceHelpcode::BlockKind kind) {
                kinds += kind == FanyImeMidSentenceHelpcode::BlockKind::End ? L'E' : L'M';
                kinds += std::to_wstring(begin) + L"-" + std::to_wstring(end) + L";";
            });
        return kinds;
    };
    CHECK(end_blocks(L"ulpb|xy", {}) == L"E4-7;" && end_blocks(L"ulpb|x", {}) == L"E4-6;");
    CHECK(end_blocks(L"ul`xpb|XY", {}) == L"M2-4;E6-9;" && end_blocks(L"ulpbXy", end_upper) == L"E4-6;");
    CHECK(end_blocks(L"ulpbXY", true) == L"M4-6;" && end_blocks(L"ulpbXy", {}) == L"");
    // 句中段的第二码只认句中段。
    CHECK(!FanyImeMidSentenceHelpcode::AcceptsSecondCodeAt(L"ulpb|x", 6, 6, {}) &&
          !FanyImeMidSentenceHelpcode::AcceptsSecondCodeAt(L"ulpbX", 5, 5, end_upper));
    // 末尾段后面的 ; 不是韵母；末尾段之后另起的一节照常数奇偶。
    CHECK(!semicolon_at(L"ulpb|xy", false) && !semicolon_at(L"ulpb|x", false) && semicolon_at(L"ulpb|xyi", false));
    CHECK(!FanyImeMidSentenceHelpcode::AcceptsSemicolonFinalAt(L"ulpbXy", 6, 6, end_upper) &&
          FanyImeMidSentenceHelpcode::AcceptsSemicolonFinalAt(L"ulpbXyi", 7, 7, end_upper));
    // EndHelpcodeTriggersChanged 的载荷。
    CHECK(FanyImeEndHelpcode::PayloadFor<wchar_t>(false, false, false) == L'0' &&
          FanyImeEndHelpcode::PayloadFor<wchar_t>(true, true, true) == L'7' &&
          FanyImeEndHelpcode::PayloadFor<wchar_t>(false, true, false) == L'2');
    CHECK(FanyImeEndHelpcode::FlagsFromPayload(L'5') ==
              (FanyImeEndHelpcode::kBacktick | FanyImeEndHelpcode::kUppercase) &&
          !FanyImeEndHelpcode::IsValidPayload(L'8') && FanyImeEndHelpcode::FlagsFromPayload(L'x') == 0);
    // Shift+T 指定日期时间的形状规则，TSF（WCHAR）、Server 与引擎（char）共用。
    const auto date_time_at = [](const std::wstring &text, std::size_t caret, wchar_t ch) {
        return FanyImeDateTimeInput::AcceptsAt(text.data(), text.size(), caret, ch, true);
    };
    const auto date_time_end = [&](const std::wstring &text, wchar_t ch) {
        return date_time_at(text, text.size(), ch);
    };
    CHECK(date_time_end(L"T", L'2') && date_time_end(L"T2024122", L'5') && date_time_end(L"T20241225", L'1'));
    CHECK(date_time_end(L"T2024122514", L':') && date_time_end(L"T2024122514:30", L':'));
    CHECK(!date_time_end(L"T2024122514:30:00", L'1') && !date_time_end(L"T20241225", L':'));
    CHECK(date_time_end(L"T2024", L'/') && date_time_end(L"T2024/1", L'2') && date_time_end(L"T2024/12", L'/'));
    CHECK(!date_time_end(L"T2024/12/25", L'1') && !date_time_end(L"T2024/12/25", L'/'));
    CHECK(date_time_end(L"T12", L'/') && date_time_end(L"T9", L':') && date_time_end(L"T9:0", L'5'));
    CHECK(!date_time_end(L"T123", L'/') && !date_time_end(L"T123", L':') && !date_time_end(L"T12/25", L':'));
    CHECK(date_time_end(L"T", L'/') && date_time_end(L"T", L':') && !date_time_end(L"Trq", L'1'));
    CHECK(!FanyImeDateTimeInput::AcceptsAt(L"T", 1, 1, L'/', false) &&
          !FanyImeDateTimeInput::AcceptsAt(L"T", 1, 1, L':', false));
    CHECK(!FanyImeDateTimeInput::AcceptsAt(L"T12/25", 6, 1, L'/', false) &&
          !FanyImeDateTimeInput::AcceptsAt(L"T14:", 4, 1, L':', false));
    CHECK(FanyImeDateTimeInput::AcceptsAt(L"T14:", 4, 1, L':', true) &&
          FanyImeDateTimeInput::AcceptsAt(L"T", 1, 1, L'2', false) &&
          FanyImeDateTimeInput::AcceptsAt(L"T2024", 5, 5, L'/', false));
    // 关着时中间留空的段也不收，和没有省略写法时一样；开着时收。数字与非空的段不受开关影响。
    CHECK(!FanyImeDateTimeInput::AcceptsAt(L"T14:", 4, 4, L':', false) &&
          !FanyImeDateTimeInput::AcceptsAt(L"T2024/", 6, 6, L'/', false) &&
          !FanyImeDateTimeInput::AcceptsAt(L"T2024122514:", 12, 12, L':', false));
    CHECK(FanyImeDateTimeInput::AcceptsAt(L"T14:", 4, 4, L':', true) &&
          FanyImeDateTimeInput::AcceptsAt(L"T2024/", 6, 6, L'/', true) &&
          FanyImeDateTimeInput::AcceptsAt(L"T2024122514:", 12, 12, L':', true));
    CHECK(FanyImeDateTimeInput::AcceptsAt(L"T2024/", 6, 6, L'1', false) &&
          FanyImeDateTimeInput::AcceptsAt(L"T14:", 4, 4, L'3', false));
    CHECK(!date_time_end(L"U12", L'3') && !date_time_end(L"T2024", L'a') && !date_time_end(L"T", L'!'));
    // 光标在中间：插入后的整串仍要能接成某种形状；光标不能停在开头的 T 前面。
    CHECK(!date_time_at(L"T2024/12", 1, L'1') && date_time_at(L"T202412", 5, L'1') && !date_time_at(L"T2", 0, L'1'));
    CHECK(FanyImeDateTimeInput::MatchComplete("20241225", 8).shape == FanyImeDateTimeInput::Shape::Date);
    CHECK(FanyImeDateTimeInput::MatchComplete("2024122514", 10).shape == FanyImeDateTimeInput::Shape::DateTime);
    CHECK(FanyImeDateTimeInput::MatchComplete("2024122514:30:05", 16).group_count == 3);
    CHECK(FanyImeDateTimeInput::MatchComplete("2024/1/5", 8).shape == FanyImeDateTimeInput::Shape::YearMonthDay);
    CHECK(FanyImeDateTimeInput::MatchComplete("2024/12", 7).shape == FanyImeDateTimeInput::Shape::YearMonth);
    CHECK(FanyImeDateTimeInput::MatchComplete("12/25", 5).shape == FanyImeDateTimeInput::Shape::MonthDay);
    CHECK(FanyImeDateTimeInput::MatchComplete("9:05", 4).shape == FanyImeDateTimeInput::Shape::Time);
    CHECK(FanyImeDateTimeInput::MatchComplete("1430", 4).shape == FanyImeDateTimeInput::Shape::None);
    CHECK(FanyImeDateTimeInput::MatchComplete("12/", 3).shape == FanyImeDateTimeInput::Shape::None);
    CHECK(FanyImeDateTimeInput::MatchComplete("9:5", 3).shape == FanyImeDateTimeInput::Shape::None);
    static_assert(FanyImeDateTimeInput::AcceptsAt("T2024", 5, 5, '/', true),
                  "the date shape must be usable at compile time");
    const std::wstring voice(1000, L'x');
    const auto frames = FanyImeVoiceCompositionPipe::EncodeSnapshot(voice, 7);
    CHECK(FanyImeVoiceCompositionPipe::AssembleFrames(frames) == voice);
    auto incomplete = frames;
    incomplete.erase(incomplete.begin());
    CHECK(FanyImeVoiceCompositionPipe::AssembleFrames(incomplete).empty());
    // A middle frame legally carries flags 0, so an unterminated packet must be rejected on the chunk, not accepted
    // because data[0] happens to be a NUL.
    std::array<wchar_t, FanyImeVoiceCompositionPipe::kPacketChars> packet{};
    packet.fill(L'x');
    packet[0] = 0; // middle frame
    packet[1] = 7; // generation
    CHECK(!FanyImeVoiceCompositionPipe::ParseFrame(packet.data()).valid);
    packet[FanyImeVoiceCompositionPipe::kPacketChars - 1] = 0;
    const auto middle = FanyImeVoiceCompositionPipe::ParseFrame(packet.data());
    CHECK(middle.valid && !middle.first && !middle.last && middle.generation == 7);
    CHECK(middle.chunk == std::wstring(FanyImeVoiceCompositionPipe::kMaxChunkChars, L'x'));
    const auto blank = FanyImeVoiceCompositionPipe::EncodeSnapshot(std::wstring(), 7);
    CHECK(blank.size() == 1);
    std::array<wchar_t, FanyImeVoiceCompositionPipe::kPacketChars> header{};
    std::copy(blank[0].begin(), blank[0].end(), header.begin());
    const auto empty = FanyImeVoiceCompositionPipe::ParseFrame(header.data());
    CHECK(empty.valid && empty.first && empty.last && empty.chunk.empty());

    // Long commit text: a whole quick phrase at the cap, plus room for a prefix.
    {
        namespace Long = FanyImeLongCommitText;
        CHECK(!Long::NeedsLongCommit(std::wstring(FanyImePipeLimits::CandidateTextMaxLength, L'a')));
        CHECK(Long::NeedsLongCommit(std::wstring(FanyImePipeLimits::CandidateTextMaxLength + 1, L'a')));
        // The whole burst must fit the ToTsf pipe buffer (64 frames) with room to spare.
        CHECK(Long::kMaxFrames <= 32);

        std::wstring text;
        for (std::size_t i = 0; i < Long::kMaxTextChars; ++i)
            text.push_back(static_cast<wchar_t>(L'a' + i % 26));
        // A surrogate pair straddling a frame boundary must come back intact.
        text[Long::kMaxChunkChars - 1] = 0xD83D;
        text[Long::kMaxChunkChars] = 0xDE00;
        text[1] = L'\n';
        const auto payloads = Long::Encode(text, 9, Long::kBaseNormal);
        CHECK(payloads.size() == Long::kMaxFrames);
        Long::Assembler assembler;
        std::wstring assembled;
        for (std::size_t i = 0; i < payloads.size(); ++i)
        {
            CHECK(payloads[i].size() < Long::kPacketChars);
            std::array<wchar_t, Long::kPacketChars> packet{};
            std::copy(payloads[i].begin(), payloads[i].end(), packet.begin());
            const auto frame = Long::ParseFrame(packet.data());
            CHECK(frame.valid && frame.generation == 9 && frame.baseType == Long::kBaseNormal);
            CHECK(frame.first == (i == 0) && frame.last == (i + 1 == payloads.size()));
            const auto result = assembler.Push(42, frame);
            CHECK(result == (frame.last ? Long::Assembler::Result::Complete : Long::Assembler::Result::More));
        }
        CHECK(assembler.RequestId() == 42 && assembler.BaseType() == Long::kBaseNormal);
        CHECK(assembler.Take() == text);
        CHECK(!assembler.InProgress());

        CHECK(Long::Encode(text + L"x", 9, Long::kBaseNormal).empty());
        CHECK(Long::Encode(L"abc", 0, Long::kBaseNormal).empty());
        CHECK(Long::Encode(L"abc", 9, 3).empty());
        CHECK(Long::Encode(std::wstring(), 9, Long::kBaseNormal).empty());
        CHECK(Long::Encode(std::wstring(L"a\0b", 3), 9, Long::kBaseNormal).empty());
        const auto exact = Long::Encode(L"abc", 5, Long::kBaseCommitExactText);
        CHECK(exact.size() == 1);
        std::array<wchar_t, Long::kPacketChars> single{};
        std::copy(exact[0].begin(), exact[0].end(), single.begin());
        const auto only = Long::ParseFrame(single.data());
        CHECK(only.valid && only.first && only.last && only.chunk == L"abc");
        CHECK(only.baseType == Long::kBaseCommitExactText);
        const auto verbatim = Long::Encode(L"abc", 6, Long::kBaseNormalVerbatim);
        CHECK(verbatim.size() == 1);
        std::array<wchar_t, Long::kPacketChars> verbatimSingle{};
        std::copy(verbatim[0].begin(), verbatim[0].end(), verbatimSingle.begin());
        const auto verbatimOnly = Long::ParseFrame(verbatimSingle.data());
        CHECK(verbatimOnly.valid && verbatimOnly.first && verbatimOnly.last && verbatimOnly.chunk == L"abc");
        CHECK(verbatimOnly.baseType == Long::kBaseNormalVerbatim);

        // Frames out of order, from another request or another text are protocol errors.
        auto frameAt = [&](std::size_t index) {
            std::array<wchar_t, Long::kPacketChars> packet{};
            std::copy(payloads[index].begin(), payloads[index].end(), packet.begin());
            return Long::ParseFrame(packet.data());
        };
        Long::Assembler strict;
        CHECK(strict.Push(42, frameAt(1)) == Long::Assembler::Result::Invalid);
        CHECK(strict.Push(42, frameAt(0)) == Long::Assembler::Result::More);
        CHECK(strict.Push(43, frameAt(1)) == Long::Assembler::Result::Invalid);
        CHECK(!strict.InProgress());
        CHECK(strict.Push(42, frameAt(0)) == Long::Assembler::Result::More);
        CHECK(strict.Push(42, frameAt(0)) == Long::Assembler::Result::Invalid);
        const auto other = Long::Encode(text, 10, Long::kBaseNormal);
        CHECK(strict.Push(42, frameAt(0)) == Long::Assembler::Result::More);
        std::array<wchar_t, Long::kPacketChars> foreign{};
        std::copy(other[1].begin(), other[1].end(), foreign.begin());
        CHECK(strict.Push(42, Long::ParseFrame(foreign.data())) == Long::Assembler::Result::Invalid);

        // An unterminated packet, an empty chunk and unknown flags or base types are rejected.
        std::array<wchar_t, Long::kPacketChars> bad{};
        bad.fill(L'x');
        bad[0] = 0;
        bad[1] = 9;
        bad[2] = 0;
        CHECK(!Long::ParseFrame(bad.data()).valid);
        bad[Long::kPacketChars - 1] = 0;
        CHECK(Long::ParseFrame(bad.data()).valid);
        bad[0] = 4;
        CHECK(!Long::ParseFrame(bad.data()).valid);
        bad[0] = 0;
        bad[2] = 3;
        CHECK(!Long::ParseFrame(bad.data()).valid);
        bad[2] = 0;
        bad[Long::kHeaderChars] = 0;
        CHECK(!Long::ParseFrame(bad.data()).valid);
    }

    // Statistics frames: fixed 28-byte header plus 24-byte events; the Go stats
    // tool mirrors these numbers in internal/frames, so both sides must change
    // together.
    CHECK(FANY_IME_STATS_MAGIC == 0x54415453);
    CHECK(FANY_IME_STATS_VERSION == 1);
    CHECK(sizeof(FanyImeStatsBatchHeader) == 28);
    CHECK(sizeof(FanyImeStatsEvent) == 24);
    CHECK(offsetof(FanyImeStatsEvent, timestamp_utc_ft) == 0);
    CHECK(offsetof(FanyImeStatsEvent, cjk) == 8);
    CHECK(sizeof(FanyImeStatsBatchHeader) + 256 * sizeof(FanyImeStatsEvent) <= FANY_IME_STATS_MAX_FRAME_BYTES);
    CHECK(FanyImeBuildSessionPipeName(FANY_IME_NAMED_PIPE, 1) == L"\\\\.\\pipe\\FanyImeNamedPipe-1");
    CHECK(FanyImeBuildSessionPipeName(FANY_IME_AUX_NAMED_PIPE, 42) == L"\\\\.\\pipe\\FanyImeAuxNamedPipe-42");
    CHECK(FanyImeBuildSessionPipeName(nullptr, 1).empty());

    std::cout << "Windows IPC layout, negotiation, upgrade, voice and stats contracts passed\n";
}
