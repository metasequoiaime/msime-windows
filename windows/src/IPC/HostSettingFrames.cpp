#include "HostSettingFrames.h"

#include "../Config/PunctuationLock.h"
#include "../Global/FanyDefines.h"
#include "../IME/MetasequoiaIME.h"
#include "../../../engine/contracts/direct_helpcode.h"
#include "../../../engine/contracts/mid_sentence_helpcode.h"

namespace HostSettingFrames
{
namespace
{
namespace Type = Global::DataToTsfWorkerThreadMsgType;
using Global::hostState;

bool HasTerminator(Data data)
{
    for (const wchar_t ch : data)
    {
        if (ch == L'\0')
            return true;
    }
    return false;
}

bool IsFlag(wchar_t ch)
{
    return ch == L'0' || ch == L'1';
}

bool Flag(Data data)
{
    return IsFlag(data[0]) && data[1] == L'\0';
}

bool ThreeChoices(Data data)
{
    return (data[0] == L'0' || data[0] == L'1' || data[0] == L'2') && data[1] == L'\0';
}

template <bool (*IsValidPayload)(wchar_t)> bool OneCharacter(Data data)
{
    return IsValidPayload(data[0]) && data[1] == L'\0';
}

template <std::atomic_bool Global::HostState::*Field> void StoreFlag(Data data, const Target &)
{
    (hostState.*Field).store(data[0] == L'1', std::memory_order_relaxed);
}

template <std::atomic<unsigned> Global::HostState::*Field, unsigned (*FromPayload)(wchar_t)>
void StoreBits(Data data, const Target &)
{
    (hostState.*Field).store(FromPayload(data[0]), std::memory_order_relaxed);
}

// Accepted forms: "0", "1", "0|raw", "1|pinyin", "0|empty". Legacy clients only inspected data[0].
bool PagingValid(Data data)
{
    if (!HasTerminator(data) || !IsFlag(data[0]))
        return false;
    if (data[1] == L'\0')
        return true;
    return data[1] == L'|' && GlobalSettings::isKnownTsfPreeditStyleWide(data + 2);
}

void ApplyPaging(Data data, const Target &)
{
    hostState.PagingCommaPeriodEnabled.store(data[0] == L'1', std::memory_order_relaxed);
    if (data[1] == L'|')
        GlobalSettings::setTsfPreeditStyleFromWide(data + 2);
}

void ApplyDirectHelpcode(Data data, const Target &)
{
    hostState.DirectHelpcodeSlashEnabled.store(FanyImeDirectHelpcode::SlashFromPayload(data[0]),
                                               std::memory_order_relaxed);
    hostState.DirectHelpcodeEnabled.store(FanyImeDirectHelpcode::EnabledFromPayload(data[0]),
                                          std::memory_order_relaxed);
}

void ApplyDirectHelpcodeEndTrigger(Data data, const Target &)
{
    // 大写字母在直接辅助码里本身是辅码，不当引导键，Server 也不会发这一位。
    hostState.DirectHelpcodeEndTriggerKeys.store(FanyImeEndHelpcode::FlagsFromPayload(data[0]) &
                                                     (FanyImeEndHelpcode::kBacktick | FanyImeEndHelpcode::kSemicolon),
                                                 std::memory_order_relaxed);
}

void ApplyVMode(Data data, const Target &)
{
    hostState.VModeTrigger.store(FanyImeVModeInput::TriggerFromPayload(data[0]), std::memory_order_relaxed);
}

void ApplyDateTimeMode(Data data, const Target &)
{
    StoreDateTimeMode(hostState.DateTimeModeEnabled, data[0]);
}

bool ManualPunctuationValid(Data data)
{
    return FanyImeManualPunctuation::DecodePayload(data) != FanyImeManualPunctuation::None;
}

void ApplyManualPunctuation(Data data, const Target &target)
{
    hostState.ManualPunctuation.Adopt(FanyImeManualPunctuation::DecodePayload(data) ==
                                      FanyImeManualPunctuation::Chinese);
    target.post(WM_ApplyManualPunctuation, 0);
}

void ApplyInputMode(Data data, const Target &target)
{
    hostState.JapaneseInputModeEnabled.store(data[0] == L'1', std::memory_order_relaxed);
    // Another TSF thread of this process may have stored the new language already, so the owner thread
    // compares with what it applied itself and ignores repeats.
    target.post(WM_ApplyManualPunctuation, TRUE);
    target.post(WM_RefreshLanguageBarTheme, 0);
    // CN↔JP keeps KEYBOARD_OPENCLOSE unchanged but is still a language switch for the width-follows-language
    // setting.
    target.post(WM_SyncCharacterWidthFollowsLanguage, 0);
}

void ApplyCapsLock(Data data, const Target &target)
{
    const bool capsLockEnabled = data[0] == L'1';
    hostState.CapsLockEnabled.store(capsLockEnabled, std::memory_order_relaxed);
    target.post(WM_RefreshLanguageBarTheme, 1);
    // Covers the threads whose key sink did not see the press.
    target.post(WM_SyncCapsLockPunctuation, capsLockEnabled ? 1 : 0);
}

void ApplyZhuyinScheme(Data data, const Target &)
{
    const bool enabled = data[0] == L'1';
    hostState.ZhuyinSchemeEnabled.store(enabled, std::memory_order_relaxed);
    if (!enabled)
        Global::ZhuyinCandidateListOpen.store(false, std::memory_order_relaxed);
}

void ApplyZhuyinCandidateListOpen(Data data, const Target &)
{
    Global::ZhuyinCandidateListOpen.store(data[0] == L'1', std::memory_order_relaxed);
}

bool LanguageSwitchTargetValid(Data data)
{
    FanyImeMultilingualInput::Target decoded = FanyImeMultilingualInput::Target::Follow;
    return data[1] == L'\0' && FanyImeMultilingualInput::DecodeTargetPayload(data[0], decoded);
}

void ApplyLanguageSwitchTarget(Data data, const Target &)
{
    FanyImeMultilingualInput::Target decoded = FanyImeMultilingualInput::Target::Follow;
    if (FanyImeMultilingualInput::DecodeTargetPayload(data[0], decoded))
        hostState.LanguageSwitchTarget.store(decoded, std::memory_order_relaxed);
}

void ApplyAiContextUpload(Data, const Target &target)
{
    target.serverStripsSensitiveFlag.store(true, std::memory_order_relaxed);
}

bool FullwidthValid(Data data)
{
    return HasTerminator(data) && data[3] == L'\0' && IsFlag(data[0]) && IsFlag(data[1]) && IsFlag(data[2]);
}

void ApplyFullwidth(Data data, const Target &target)
{
    hostState.FullwidthFollowsLanguageEnabled.store(data[0] == L'1', std::memory_order_relaxed);
    hostState.ChineseFullwidthEnabled.store(data[1] == L'1', std::memory_order_relaxed);
    hostState.JapaneseFullwidthEnabled.store(data[2] == L'1', std::memory_order_relaxed);
    target.post(WM_SyncCharacterWidthFollowsLanguage, 0);
}

void ApplyPunctuationLockMode(Data data, const Target &target)
{
    int lock = Global::PunctuationLock::Follow;
    if (data[0] == L'1')
        lock = Global::PunctuationLock::AlwaysChinese;
    else if (data[0] == L'2')
        lock = Global::PunctuationLock::AlwaysEnglish;
    HostSettings::PunctuationLock::Pushed(lock);
    target.post(WM_ApplyPunctuationLock, 0);
}

bool TemporaryJapaneseValid(Data data)
{
    return FanyImeTemporaryJapanese::IsValidPolicyFrame(data, kDataLength);
}

void ApplyTemporaryJapanese(Data data, const Target &target)
{
    const FanyImeTemporaryJapanese::Policy policy = FanyImeTemporaryJapanese::FromPayload(data[0]);
    target.temporaryJapanesePolicy.store(policy, std::memory_order_relaxed);
    // The mode is global and broadcast to every client, so each one keeps English punctuation while it is on,
    // whichever application toggled it. The owner thread ignores repeats.
    target.post(WM_SyncEnglishCandidatesPunctuation,
                (policy & FanyImeTemporaryJapanese::EnglishCandidates) != 0 ? 1 : 0);
}

using State = Global::HostState;

const Rule kRules[] = {
    {Type::PagingCommaPeriodChanged, PagingValid, ApplyPaging},
    {Type::SmartPunctuationChanged, Flag, StoreFlag<&State::SmartPunctuationEnabled>},
    {Type::SmartPunctuationRepeatToChineseChanged, Flag, StoreFlag<&State::SmartPunctuationRepeatToChineseEnabled>},
    {Type::SmartPunctuationSpaceConvertChanged, Flag, StoreFlag<&State::SmartPunctuationSpaceConvertEnabled>},
    {Type::SmartPunctuationDirectDigitChanged, Flag, StoreFlag<&State::SmartPunctuationDirectDigitEnabled>},
    {Type::SmartPunctuationDirectLetterChanged, Flag, StoreFlag<&State::SmartPunctuationDirectLetterEnabled>},
    {Type::PairedPunctuationChanged, Flag, StoreFlag<&State::PairedPunctuationEnabled>},
    {Type::HorizontalArrowSelectionChanged, Flag, StoreFlag<&State::HorizontalArrowSelectionEnabled>},
    {Type::MicrosoftShuangpinChanged, Flag, StoreFlag<&State::MicrosoftShuangpinEnabled>},
    {Type::MidSentenceHelpcodeChanged, Flag, StoreFlag<&State::MidSentenceHelpcodeEnabled>},
    {Type::MidSentenceHelpcodeSemicolonChanged, Flag, StoreFlag<&State::MidSentenceHelpcodeSemicolonEnabled>},
    {Type::MidSentenceHelpcodeUppercaseChanged, Flag, StoreFlag<&State::MidSentenceHelpcodeUppercaseEnabled>},
    {Type::DirectHelpcodeChanged, OneCharacter<FanyImeDirectHelpcode::IsValidPayload>, ApplyDirectHelpcode},
    {Type::DirectHelpcodeEndTriggerChanged, OneCharacter<FanyImeEndHelpcode::IsValidPayload<wchar_t>>,
     ApplyDirectHelpcodeEndTrigger},
    {Type::EndHelpcodeTriggersChanged, OneCharacter<FanyImeEndHelpcode::IsValidPayload<wchar_t>>,
     StoreBits<&State::EndHelpcodeTriggers, FanyImeEndHelpcode::FlagsFromPayload<wchar_t>>},
    {Type::PagingHelpcodeKeysChanged, OneCharacter<FanyImePagingHelpcode::IsValidPayload<wchar_t>>,
     StoreBits<&State::PagingHelpcodeKeys, FanyImePagingHelpcode::GroupsFromPayload<wchar_t>>},
    {Type::EnumerationCommaKeysChanged, OneCharacter<FanyImeEnumerationComma::IsValidPayload>,
     StoreBits<&State::EnumerationCommaKeys, FanyImeEnumerationComma::KeysFromPayload>},
    {Type::CandidateSelectKeysChanged, OneCharacter<FanyImeCandidateSelectKeys::IsValidPayload<wchar_t>>,
     StoreBits<&State::CandidateSelectKeys, FanyImeCandidateSelectKeys::FlagsFromPayload<wchar_t>>},
    {Type::VModeChanged, ThreeChoices, ApplyVMode},
    {Type::DateTimeModeChanged, Flag, ApplyDateTimeMode},
    {Type::DiscardSpellingOnBlurChanged, Flag, StoreFlag<&State::DiscardSpellingOnBlurEnabled>},
    {Type::ChineseAsciiSpacingChanged, Flag, StoreFlag<&State::ChineseAsciiSpacingEnabled>},
    {Type::TsfDiagnosticLogChanged, Flag, StoreFlag<&State::TsfDiagnosticLogEnabled>},
    {Type::StatisticsEnabledChanged, Flag, StoreFlag<&State::StatisticsEnabled>},
    {Type::AiContextUploadChanged, Flag, ApplyAiContextUpload},
    {Type::LegacyLanguageCycleChanged, Flag, nullptr},
    {Type::InputModeChanged, Flag, ApplyInputMode},
    {Type::CapsLockChanged, Flag, ApplyCapsLock},
    {Type::ZhuyinSchemeChanged, Flag, ApplyZhuyinScheme, true},
    {Type::ZhuyinCandidateListOpenChanged, Flag, ApplyZhuyinCandidateListOpen, true},
    {Type::PunctuationLockChanged, ThreeChoices, ApplyPunctuationLockMode},
    {Type::ManualPunctuationChanged, ManualPunctuationValid, ApplyManualPunctuation},
    {Type::FullwidthFollowsLanguageChanged, FullwidthValid, ApplyFullwidth},
    {Type::LanguageSwitchTargetChanged, LanguageSwitchTargetValid, ApplyLanguageSwitchTarget},
    {Type::TemporaryJapanesePolicyChanged, TemporaryJapaneseValid, ApplyTemporaryJapanese, false, true},
};
} // namespace

const Rule *Find(std::uint32_t type)
{
    for (const Rule &rule : kRules)
    {
        if (rule.type == type)
            return &rule;
    }
    return nullptr;
}
} // namespace HostSettingFrames
