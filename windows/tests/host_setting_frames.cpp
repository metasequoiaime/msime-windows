#include "IME/MetasequoiaIME.h"
#include "Global/FanyDefines.h"
#include "IPC/HostSettingFrames.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace Type = Global::DataToTsfWorkerThreadMsgType;

namespace
{
int failures = 0;

void Check(bool ok, const std::string &what)
{
    if (!ok)
    {
        ++failures;
        std::fprintf(stderr, "FAIL %s\n", what.c_str());
    }
}

std::atomic_bool stripsSensitiveFlag{false};
std::atomic<FanyImeTemporaryJapanese::Policy> temporaryJapanese{0};
std::vector<std::pair<UINT, WPARAM>> posted;

using State = std::map<std::string, long>;

State Snapshot()
{
    const Global::HostState &host = Global::hostState;
    State state;
#define FIELD(name) state[#name] = static_cast<long>(host.name.load())
    FIELD(PunctuationLockMode);
    FIELD(PagingCommaPeriodEnabled);
    FIELD(SmartPunctuationEnabled);
    FIELD(SmartPunctuationRepeatToChineseEnabled);
    FIELD(SmartPunctuationSpaceConvertEnabled);
    FIELD(SmartPunctuationDirectDigitEnabled);
    FIELD(SmartPunctuationDirectLetterEnabled);
    FIELD(PairedPunctuationEnabled);
    FIELD(FullwidthFollowsLanguageEnabled);
    FIELD(ChineseFullwidthEnabled);
    FIELD(JapaneseFullwidthEnabled);
    FIELD(EnumerationCommaKeys);
    FIELD(HorizontalArrowSelectionEnabled);
    FIELD(MicrosoftShuangpinEnabled);
    FIELD(MidSentenceHelpcodeEnabled);
    FIELD(MidSentenceHelpcodeSemicolonEnabled);
    FIELD(MidSentenceHelpcodeUppercaseEnabled);
    FIELD(EndHelpcodeTriggers);
    FIELD(DirectHelpcodeEnabled);
    FIELD(DirectHelpcodeSlashEnabled);
    FIELD(DirectHelpcodeEndTriggerKeys);
    FIELD(PagingHelpcodeKeys);
    FIELD(VModeTrigger);
    FIELD(DiscardSpellingOnBlurEnabled);
    FIELD(ChineseAsciiSpacingEnabled);
    FIELD(CandidateSelectKeys);
    FIELD(JapaneseInputModeEnabled);
    FIELD(ZhuyinSchemeEnabled);
    FIELD(LanguageSwitchTarget);
    FIELD(CapsLockEnabled);
    FIELD(TsfDiagnosticLogEnabled);
    FIELD(StatisticsEnabled);
    FIELD(DateTimeModeEnabled);
#undef FIELD
    state["ManualPunctuationPrefersChinese"] = host.ManualPunctuation.PrefersChinese();
    state["ZhuyinCandidateListOpen"] = Global::ZhuyinCandidateListOpen.load();
    state["stripsSensitiveFlag"] = stripsSensitiveFlag.load();
    state["temporaryJapanese"] = temporaryJapanese.load();
    const std::string &style = GlobalSettings::getTsfPreeditStyle();
    state["preeditStyle"] = style == "pinyin" ? 1 : style == "empty" ? 2 : 0;
    return state;
}

void Reset()
{
    Global::hostState.~HostState();
    new (&Global::hostState) Global::HostState();
    Global::ZhuyinCandidateListOpen.store(false);
    stripsSensitiveFlag.store(false);
    temporaryJapanese.store(0);
    GlobalSettings::setTsfPreeditStyle("raw");
    posted.clear();
}

struct Case
{
    std::uint32_t type;
    const wchar_t *payload;
    std::vector<std::pair<std::string, long>> changes;
    std::vector<std::pair<UINT, WPARAM>> posts;
};

const std::vector<std::pair<UINT, WPARAM>> kNoPosts;

const Case kCases[] = {
    {Type::PagingCommaPeriodChanged, L"1", {{"PagingCommaPeriodEnabled", 1}}, kNoPosts},
    {Type::PagingCommaPeriodChanged, L"0", {}, kNoPosts},
    {Type::PagingCommaPeriodChanged, L"1|pinyin", {{"PagingCommaPeriodEnabled", 1}, {"preeditStyle", 1}}, kNoPosts},
    {Type::PagingCommaPeriodChanged, L"0|empty", {{"preeditStyle", 2}}, kNoPosts},
    {Type::SmartPunctuationChanged, L"1", {{"SmartPunctuationEnabled", 1}}, kNoPosts},
    {Type::SmartPunctuationRepeatToChineseChanged, L"1", {{"SmartPunctuationRepeatToChineseEnabled", 1}}, kNoPosts},
    {Type::SmartPunctuationSpaceConvertChanged, L"1", {{"SmartPunctuationSpaceConvertEnabled", 1}}, kNoPosts},
    {Type::SmartPunctuationDirectDigitChanged, L"1", {{"SmartPunctuationDirectDigitEnabled", 1}}, kNoPosts},
    {Type::SmartPunctuationDirectLetterChanged, L"1", {{"SmartPunctuationDirectLetterEnabled", 1}}, kNoPosts},
    {Type::PairedPunctuationChanged, L"0", {{"PairedPunctuationEnabled", 0}}, kNoPosts},
    {Type::HorizontalArrowSelectionChanged, L"1", {{"HorizontalArrowSelectionEnabled", 1}}, kNoPosts},
    {Type::MicrosoftShuangpinChanged, L"1", {{"MicrosoftShuangpinEnabled", 1}}, kNoPosts},
    {Type::MidSentenceHelpcodeChanged, L"1", {{"MidSentenceHelpcodeEnabled", 1}}, kNoPosts},
    {Type::MidSentenceHelpcodeSemicolonChanged, L"1", {{"MidSentenceHelpcodeSemicolonEnabled", 1}}, kNoPosts},
    {Type::MidSentenceHelpcodeUppercaseChanged, L"1", {{"MidSentenceHelpcodeUppercaseEnabled", 1}}, kNoPosts},
    {Type::DirectHelpcodeChanged, L"1", {{"DirectHelpcodeEnabled", 1}}, kNoPosts},
    {Type::DirectHelpcodeChanged, L"2", {{"DirectHelpcodeEnabled", 1}, {"DirectHelpcodeSlashEnabled", 0}}, kNoPosts},
    {Type::DirectHelpcodeEndTriggerChanged, L"3", {{"DirectHelpcodeEndTriggerKeys", 3}}, kNoPosts},
    {Type::DirectHelpcodeEndTriggerChanged, L"7", {{"DirectHelpcodeEndTriggerKeys", 3}}, kNoPosts},
    {Type::PagingHelpcodeKeysChanged, L"5", {{"PagingHelpcodeKeys", 5}}, kNoPosts},
    {Type::EndHelpcodeTriggersChanged, L"7", {{"EndHelpcodeTriggers", 7}}, kNoPosts},
    {Type::EnumerationCommaKeysChanged, L"2", {{"EnumerationCommaKeys", 2}}, kNoPosts},
    {Type::VModeChanged, L"2", {{"VModeTrigger", 2}}, kNoPosts},
    {Type::DateTimeModeChanged, L"1", {{"DateTimeModeEnabled", 1}}, kNoPosts},
    {Type::DiscardSpellingOnBlurChanged, L"1", {{"DiscardSpellingOnBlurEnabled", 1}}, kNoPosts},
    {Type::ChineseAsciiSpacingChanged, L"1", {{"ChineseAsciiSpacingEnabled", 1}}, kNoPosts},
    {Type::CandidateSelectKeysChanged, L"?", {{"CandidateSelectKeys", 15}}, kNoPosts},
    {Type::TsfDiagnosticLogChanged, L"1", {{"TsfDiagnosticLogEnabled", 1}}, kNoPosts},
    {Type::StatisticsEnabledChanged, L"1", {{"StatisticsEnabled", 1}}, kNoPosts},
    {Type::AiContextUploadChanged, L"0", {{"stripsSensitiveFlag", 1}}, kNoPosts},
    {Type::LegacyLanguageCycleChanged, L"1", {}, kNoPosts},
    {Type::ZhuyinSchemeChanged, L"1", {{"ZhuyinSchemeEnabled", 1}}, kNoPosts},
    {Type::ZhuyinCandidateListOpenChanged, L"1", {{"ZhuyinCandidateListOpen", 1}}, kNoPosts},
    {Type::LanguageSwitchTargetChanged, L"1", {{"LanguageSwitchTarget", 1}}, kNoPosts},
    {Type::InputModeChanged,
     L"1",
     {{"JapaneseInputModeEnabled", 1}},
     {{WM_ApplyManualPunctuation, TRUE}, {WM_RefreshLanguageBarTheme, 0}, {WM_SyncCharacterWidthFollowsLanguage, 0}}},
    {Type::CapsLockChanged,
     L"1",
     {{"CapsLockEnabled", 1}},
     {{WM_RefreshLanguageBarTheme, 1}, {WM_SyncCapsLockPunctuation, 1}}},
    {Type::CapsLockChanged, L"0", {}, {{WM_RefreshLanguageBarTheme, 1}, {WM_SyncCapsLockPunctuation, 0}}},
    {Type::PunctuationLockChanged, L"1", {{"PunctuationLockMode", 1}}, {{WM_ApplyPunctuationLock, 0}}},
    {Type::PunctuationLockChanged, L"2", {{"PunctuationLockMode", 2}}, {{WM_ApplyPunctuationLock, 0}}},
    {Type::ManualPunctuationChanged, L"2", {{"ManualPunctuationPrefersChinese", 0}}, {{WM_ApplyManualPunctuation, 0}}},
    {Type::FullwidthFollowsLanguageChanged,
     L"110",
     {{"FullwidthFollowsLanguageEnabled", 1}, {"ChineseFullwidthEnabled", 1}},
     {{WM_SyncCharacterWidthFollowsLanguage, 0}}},
    {Type::FullwidthFollowsLanguageChanged,
     L"001",
     {{"JapaneseFullwidthEnabled", 1}},
     {{WM_SyncCharacterWidthFollowsLanguage, 0}}},
    {Type::TemporaryJapanesePolicyChanged,
     L"3",
     {{"temporaryJapanese", 3}},
     {{WM_SyncEnglishCandidatesPunctuation, 1}}},
    {Type::TemporaryJapanesePolicyChanged,
     L"1",
     {{"temporaryJapanese", 1}},
     {{WM_SyncEnglishCandidatesPunctuation, 0}}},
};

struct Invalid
{
    std::uint32_t type;
    const wchar_t *payload;
};

const Invalid kInvalid[] = {
    {Type::PagingCommaPeriodChanged, L"2"},
    {Type::PagingCommaPeriodChanged, L"1|bogus"},
    {Type::PagingCommaPeriodChanged, L"1x"},
    {Type::SmartPunctuationChanged, L"2"},
    {Type::SmartPunctuationChanged, L"10"},
    {Type::SmartPunctuationChanged, L""},
    {Type::PairedPunctuationChanged, L"x"},
    {Type::DirectHelpcodeChanged, L"3"},
    {Type::DirectHelpcodeEndTriggerChanged, L"8"},
    {Type::EndHelpcodeTriggersChanged, L"8"},
    {Type::PagingHelpcodeKeysChanged, L"00"},
    {Type::EnumerationCommaKeysChanged, L"0"},
    {Type::CandidateSelectKeysChanged, L"@"},
    {Type::PunctuationLockChanged, L"3"},
    {Type::VModeChanged, L"3"},
    {Type::ManualPunctuationChanged, L"0"},
    {Type::FullwidthFollowsLanguageChanged, L"11"},
    {Type::FullwidthFollowsLanguageChanged, L"112"},
    {Type::LanguageSwitchTargetChanged, L"2"},
    {Type::TemporaryJapanesePolicyChanged, L"!"},
    {Type::ZhuyinSchemeChanged, L"2"},
    {Type::ZhuyinCandidateListOpenChanged, L"2"},
};

void Fill(FanyImeNamedpipeDataToTsfWorkerThread &frame, std::uint32_t type, const wchar_t *payload)
{
    frame = {};
    frame.msg_type = type;
    wcscpy_s(frame.data, payload);
}

HostSettingFrames::Target MakeTarget()
{
    return {stripsSensitiveFlag, temporaryJapanese,
            [](UINT message, WPARAM wparam) { posted.emplace_back(message, wparam); }};
}
} // namespace

int main()
{
    FanyImeNamedpipeDataToTsfWorkerThread frame{};
    for (const Case &item : kCases)
    {
        const std::string name = "type " + std::to_string(item.type) + " payload " +
                                 std::string(item.payload, item.payload + wcslen(item.payload));
        const HostSettingFrames::Rule *rule = HostSettingFrames::Find(item.type);
        Check(rule != nullptr, name + ": no rule");
        if (!rule)
            continue;
        Reset();
        Fill(frame, item.type, item.payload);
        Check(rule->valid(frame.data), name + ": rejected");
        State expected = Snapshot();
        for (const auto &[field, value] : item.changes)
            expected.at(field) = value;
        if (rule->apply)
            rule->apply(frame.data, MakeTarget());
        for (const auto &[field, value] : Snapshot())
            Check(value == expected.at(field), name + ": " + field + " is " + std::to_string(value) + ", expected " +
                                                   std::to_string(expected.at(field)));
        Check(posted == item.posts, name + ": posted messages differ");
    }

    Reset();
    Global::ZhuyinCandidateListOpen.store(true);
    Fill(frame, Type::ZhuyinSchemeChanged, L"0");
    HostSettingFrames::Find(Type::ZhuyinSchemeChanged)->apply(frame.data, MakeTarget());
    Check(!Global::ZhuyinCandidateListOpen.load(), "leaving Zhuyin closes its candidate list");

    for (const Invalid &item : kInvalid)
    {
        const HostSettingFrames::Rule *rule = HostSettingFrames::Find(item.type);
        Fill(frame, item.type, item.payload);
        Check(rule && !rule->valid(frame.data), "accepted bad payload of type " + std::to_string(item.type));
    }

    for (std::uint32_t type = 0; type <= Type::MaxKnown; ++type)
    {
        const HostSettingFrames::Rule *rule = HostSettingFrames::Find(type);
        const bool listed =
            std::any_of(std::begin(kCases), std::end(kCases), [type](const Case &item) { return item.type == type; });
        Check((rule != nullptr) == listed, "rule and case list disagree on type " + std::to_string(type));
        if (!rule)
            continue;
        const bool dropsPipe = type == Type::ZhuyinSchemeChanged || type == Type::ZhuyinCandidateListOpenChanged;
        Check(rule->invalidDisconnects == dropsPipe, "bad frame policy of type " + std::to_string(type));
        Check(rule->currentConnectionOnly == (type == Type::TemporaryJapanesePolicyChanged),
              "connection check of type " + std::to_string(type));
    }

    const std::vector<std::uint32_t> notSettings = {Type::SwitchToEnglish,
                                                    Type::SwitchToChinese,
                                                    Type::SwitchToPuncEn,
                                                    Type::SwitchToPuncCn,
                                                    Type::SwitchToFullwidth,
                                                    Type::SwitchToHalfwidth,
                                                    Type::CommitCurCandidate,
                                                    Type::FocusSessionReady,
                                                    Type::PipeReady,
                                                    Type::InsertText,
                                                    Type::UpdateVoiceComposition,
                                                    Type::CancelVoiceComposition,
                                                    Type::CommitVoiceComposition,
                                                    Type::CommitCandidateAndContinue,
                                                    Type::UiLessCandidatesChanged,
                                                    Type::SwitchLanguageByHotkey,
                                                    Type::UpdateInstallerReady,
                                                    Type::CancelComposition,
                                                    Type::InsertVoiceText,
                                                    Type::HostSettingsSnapshot,
                                                    23,
                                                    45};
    for (std::uint32_t type = 0; type <= Type::MaxKnown; ++type)
    {
        const bool isSetting = HostSettingFrames::Find(type) != nullptr;
        const bool other = std::find(notSettings.begin(), notSettings.end(), type) != notSettings.end();
        Check(isSetting != other, "message " + std::to_string(type) + " is neither a setting nor listed as not one");
    }

    if (failures != 0)
        return 1;
    std::puts("PASS host setting frames");
    return 0;
}
