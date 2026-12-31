#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ipc/ipc.h"
#include "ipc/input_key_policy.h"
#include "engine/contracts/ipc_negotiation.h"
#include "statistics/stats_pipe.h"
#include "tests/includes/test_framework.h"
#include <aclapi.h>
#include <sddl.h>

TEST_CASE(ipc_reverse_pipes_buffer_multiple_complete_frames)
{
    REQUIRE(FANY_IME_TO_TSF_PIPE_FRAME_CAPACITY >= 64);
    REQUIRE(FANY_IME_TO_TSF_WORKER_PIPE_FRAME_CAPACITY >= 16);
    REQUIRE(sizeof(FanyImeNamedpipeDataToTsf) * FANY_IME_TO_TSF_PIPE_FRAME_CAPACITY >=
            sizeof(FanyImeNamedpipeDataToTsf) * 64);
    REQUIRE(sizeof(FanyImeNamedpipeDataToTsfWorkerThread) * FANY_IME_TO_TSF_WORKER_PIPE_FRAME_CAPACITY >=
            sizeof(FanyImeNamedpipeDataToTsfWorkerThread) * 16);
}

TEST_CASE(tsf_diagnostic_batches_have_a_bounded_versioned_frame)
{
    REQUIRE_EQ(FANY_IME_TSF_DIAGNOSTIC_MAGIC, 0x474F4C54u);
    REQUIRE_EQ(FANY_IME_TSF_DIAGNOSTIC_VERSION, 1u);
    REQUIRE_EQ(sizeof(FanyImeTsfDiagnosticBatchHeader), 28u);
    REQUIRE_EQ(FANY_IME_TSF_DIAGNOSTIC_MAX_FRAME_BYTES, 16u * 1024u);
    REQUIRE(sizeof(FanyImeTsfDiagnosticBatchHeader) < FANY_IME_TSF_DIAGNOSTIC_MAX_FRAME_BYTES);
}

TEST_CASE(ipc_pipe_ready_is_a_distinct_server_reply)
{
    REQUIRE_EQ(Global::DataFromServerMsgType::PipeReady, 9u);
    REQUIRE(Global::DataFromServerMsgType::PipeReady > Global::DataFromServerMsgType::MovePageNext);
    REQUIRE_EQ(Global::DataFromServerMsgType::CommitExactText, 10u);
    REQUIRE(Global::DataFromServerMsgType::CommitExactText > Global::DataFromServerMsgType::PipeReady);
    REQUIRE_EQ(Global::DataFromServerMsgType::UiLessComposition, 11u);
    REQUIRE(Global::DataFromServerMsgType::UiLessComposition > Global::DataFromServerMsgType::CommitExactText);
    REQUIRE_EQ(Global::DataFromServerMsgType::LanguageSwitchDestination, 15u);
    REQUIRE_EQ(Global::DataFromServerMsgType::CommitLongText, 16u);
    REQUIRE_EQ(Global::DataFromServerMsgType::NormalVerbatim, 17u);
    REQUIRE_EQ(Global::DataFromServerMsgType::MaxKnown, Global::DataFromServerMsgType::NormalVerbatim);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::FocusSessionReady, 8u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::PipeReady, 9u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::InsertText, 10u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationChanged, 11u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::PairedPunctuationChanged, 12u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::MicrosoftShuangpinChanged, 13u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationRepeatToChineseChanged, 14u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::UpdateVoiceComposition, 15u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::CancelVoiceComposition, 16u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::CommitVoiceComposition, 17u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::InputModeChanged, 18u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::CapsLockChanged, 19u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::TsfDiagnosticLogChanged, 20u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::PunctuationLockChanged, 21u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationSpaceConvertChanged, 22u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationDirectDigitChanged, 24u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationDirectLetterChanged, 25u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::StatisticsEnabledChanged, 26u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::CommitCandidateAndContinue, 27u);
    // Opcode 23 (the removed paired-symbol space conversion) is intentionally
    // left unused, and the number is never recycled: a shipped test build would
    // otherwise misread a new frame. New frames take the next free number.
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeChanged, 28u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeSemicolonChanged, 29u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::DirectHelpcodeChanged, 30u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeUppercaseChanged, 31u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::VModeChanged, 32u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::LegacyLanguageCycleChanged, 33u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::AiContextUploadChanged, 34u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::UiLessCandidatesChanged, 35u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::TemporaryJapanesePolicyChanged, 36u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::EndHelpcodeTriggersChanged, 37u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::EnumerationCommaKeysChanged, 38u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::HorizontalArrowSelectionChanged, 39u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::UpdateInstallerReady, 40u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::DirectHelpcodeEndTriggerChanged, 41u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::CancelComposition, 42u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::InsertVoiceText, 43u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::PagingHelpcodeKeysChanged, 44u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::ZhuyinSchemeChanged, 46u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::ZhuyinCandidateListOpenChanged, 47u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::DateTimeModeChanged, 48u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::DiscardSpellingOnBlurChanged, 49u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::ChineseAsciiSpacingChanged, 50u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::CandidateSelectKeysChanged, 51u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::LanguageSwitchTargetChanged, 52u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::FullwidthFollowsLanguageChanged, 53u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::ManualPunctuationChanged, 54u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::HostSettingsSnapshot, 55u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::SwitchLanguageByHotkey, 56u);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::MaxKnown, 56u);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::FocusSessionReady >
            Global::DataFromServerMsgTypeToTsfWorkerThread::PagingCommaPeriodChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::PipeReady >
            Global::DataFromServerMsgTypeToTsfWorkerThread::FocusSessionReady);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::InsertText >
            Global::DataFromServerMsgTypeToTsfWorkerThread::PipeReady);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::InsertText);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::PairedPunctuationChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::MicrosoftShuangpinChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::PairedPunctuationChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationRepeatToChineseChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::MicrosoftShuangpinChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::UpdateVoiceComposition >
            Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationRepeatToChineseChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::CancelVoiceComposition >
            Global::DataFromServerMsgTypeToTsfWorkerThread::UpdateVoiceComposition);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::CommitVoiceComposition >
            Global::DataFromServerMsgTypeToTsfWorkerThread::CancelVoiceComposition);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::InputModeChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::CommitVoiceComposition);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::CapsLockChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::InputModeChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::TsfDiagnosticLogChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::CapsLockChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::PunctuationLockChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::TsfDiagnosticLogChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationSpaceConvertChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::PunctuationLockChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationDirectDigitChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationSpaceConvertChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationDirectLetterChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationDirectDigitChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::StatisticsEnabledChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationDirectLetterChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::CommitCandidateAndContinue >
            Global::DataFromServerMsgTypeToTsfWorkerThread::StatisticsEnabledChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::CommitCandidateAndContinue);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeSemicolonChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::DirectHelpcodeChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeSemicolonChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeUppercaseChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::DirectHelpcodeChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::VModeChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeUppercaseChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::LegacyLanguageCycleChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::VModeChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::AiContextUploadChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::LegacyLanguageCycleChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::UiLessCandidatesChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::AiContextUploadChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::EndHelpcodeTriggersChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::TemporaryJapanesePolicyChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::EnumerationCommaKeysChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::EndHelpcodeTriggersChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::HorizontalArrowSelectionChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::EnumerationCommaKeysChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::UpdateInstallerReady >
            Global::DataFromServerMsgTypeToTsfWorkerThread::HorizontalArrowSelectionChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::DirectHelpcodeEndTriggerChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::UpdateInstallerReady);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::CancelComposition >
            Global::DataFromServerMsgTypeToTsfWorkerThread::DirectHelpcodeEndTriggerChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::InsertVoiceText >
            Global::DataFromServerMsgTypeToTsfWorkerThread::CancelComposition);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::PagingHelpcodeKeysChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::InsertVoiceText);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::ZhuyinSchemeChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::PagingHelpcodeKeysChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::ZhuyinCandidateListOpenChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::ZhuyinSchemeChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::DateTimeModeChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::ZhuyinCandidateListOpenChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::DiscardSpellingOnBlurChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::DateTimeModeChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::ChineseAsciiSpacingChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::DiscardSpellingOnBlurChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::CandidateSelectKeysChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::ChineseAsciiSpacingChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::LanguageSwitchTargetChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::CandidateSelectKeysChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::FullwidthFollowsLanguageChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::LanguageSwitchTargetChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::ManualPunctuationChanged >
            Global::DataFromServerMsgTypeToTsfWorkerThread::FullwidthFollowsLanguageChanged);
    REQUIRE(Global::DataFromServerMsgTypeToTsfWorkerThread::HostSettingsSnapshot >
            Global::DataFromServerMsgTypeToTsfWorkerThread::ManualPunctuationChanged);
    REQUIRE_EQ(Global::DataFromServerMsgTypeToTsfWorkerThread::MaxKnown,
               Global::DataFromServerMsgTypeToTsfWorkerThread::SwitchLanguageByHotkey);
}

TEST_CASE(ipc_client_suspension_is_a_distinct_nonterminal_route_reset)
{
    REQUIRE_EQ(FanyImePipeEventType::InputStateAction, 17u);
    REQUIRE_EQ(FanyImeProtocol::InputStateShortcuts, 1u << 7);
    REQUIRE_EQ(FanyImeProtocol::TemporaryJapaneseLongVowel, 1u << 8);
    REQUIRE_EQ(FanyImeProtocol::ServerCompositionCancel, 1u << 9);
    REQUIRE_EQ(FanyImePipeEventType::ClientActivated, 11u);
    REQUIRE_EQ(FanyImePipeEventType::ClientDeactivated, 12u);
    REQUIRE_EQ(FanyImePipeEventType::StatusSnapshot, 13u);
    REQUIRE_EQ(FanyImePipeEventType::ClientSuspended, 14u);

    REQUIRE(FanyImePipeEventType::IsRouteDeactivation(FanyImePipeEventType::ClientDeactivated));
    REQUIRE(FanyImePipeEventType::IsRouteDeactivation(FanyImePipeEventType::ClientSuspended));
    REQUIRE(FanyImePipeEventType::IsTerminalDeactivation(FanyImePipeEventType::ClientDeactivated));
    REQUIRE(!FanyImePipeEventType::IsTerminalDeactivation(FanyImePipeEventType::ClientSuspended));
    REQUIRE(!FanyImePipeEventType::IsRouteDeactivation(FanyImePipeEventType::ClientActivated));
}

TEST_CASE(ipc_focus_restored_is_an_appended_opcode_and_not_a_route_reset)
{
    REQUIRE_EQ(FanyImePipeEventType::FocusRestored, 15u);
    REQUIRE(!FanyImePipeEventType::IsRouteDeactivation(FanyImePipeEventType::FocusRestored));
    REQUIRE(!FanyImePipeEventType::IsTerminalDeactivation(FanyImePipeEventType::FocusRestored));
}

TEST_CASE(ipc_hide_caret_state_is_append_only_and_not_a_candidate_or_route_reset)
{
    REQUIRE_EQ(FanyImePipeEventType::HideCaretState, 16u);
    REQUIRE(FanyImePipeEventType::HideCaretState != FanyImePipeEventType::HideCandidateWnd);
    REQUIRE(!FanyImePipeEventType::IsRouteDeactivation(FanyImePipeEventType::HideCaretState));
    REQUIRE(!FanyImePipeEventType::IsTerminalDeactivation(FanyImePipeEventType::HideCaretState));
    REQUIRE_EQ(sizeof(FanyImeNamedpipeData), 304u);
}

TEST_CASE(ipc_focus_field_state_is_an_appended_optional_event)
{
    REQUIRE_EQ(FanyImePipeEventType::FocusFieldState, 18u);
    REQUIRE_EQ(FanyImeProtocol::FocusFieldAttestation, 1u << 10);
    REQUIRE((FanyImeProtocol::Capabilities & FanyImeProtocol::FocusFieldAttestation) == 0u);
    REQUIRE((FanyImeProtocol::RequiredCapabilities & FanyImeProtocol::FocusFieldAttestation) == 0u);
    REQUIRE_EQ(FanyImePipeEventType::VoiceInsertReceipt, 19u);
    REQUIRE_EQ(FanyImeProtocol::VoiceInsertReceipt, 1u << 11);
    REQUIRE((FanyImeProtocol::RequiredCapabilities & FanyImeProtocol::VoiceInsertReceipt) == 0u);
    REQUIRE_EQ(FanyImeProtocol::LanguageSwitchTarget, 1u << 23);
    REQUIRE((FanyImeProtocol::RequiredCapabilities & FanyImeProtocol::LanguageSwitchTarget) == 0u);
    REQUIRE(!FanyImePipeEventType::IsRouteDeactivation(FanyImePipeEventType::FocusFieldState));
    REQUIRE(!FanyImePipeEventType::IsTerminalDeactivation(FanyImePipeEventType::FocusFieldState));
}

TEST_CASE(ipc_uiless_flag_is_outside_key_modifier_mask)
{
    REQUIRE_EQ(FanyImePipeFlags::UiLess, 0x80000000u);
    REQUIRE((FanyImePipeFlags::UiLess & FanyImeIpc::kKeyModifierMask) == 0u);
    REQUIRE((FanyImeIpc::kModifierUiLess & FanyImeIpc::kKeyModifierMask) == 0u);
}

TEST_CASE(ipc_pipe_dacl_admits_only_the_owning_account)
{
    const std::wstring sddl = FanyImeIpc::BuildPipeSecurityDescriptorSddl(L"S-1-5-21-1-2-3-1001");

    // Everyone must never appear: the pipe namespace is machine-global, so a WD ACE lets any local account connect to
    // the server, and FILE_ALL_ACCESS additionally lets it add instances to a name the server already owns.
    REQUIRE(sddl.find(L";;;WD)") == std::wstring::npos);
    REQUIRE(sddl.find(L"(A;;FA;;;S-1-5-21-1-2-3-1001)") != std::wstring::npos);
    REQUIRE(sddl.find(L"(A;;FA;;;SY)") != std::wstring::npos);
    REQUIRE(sddl.find(L"S:(ML;;NW;;;LW)") != std::wstring::npos);
}

TEST_CASE(ipc_pipe_dacl_gives_app_containers_connect_only_rights)
{
    const std::wstring sddl = FanyImeIpc::BuildPipeSecurityDescriptorSddl(L"S-1-5-21-1-2-3-1001");

    REQUIRE(sddl.find(L"(A;;FA;;;AC)") == std::wstring::npos);
    REQUIRE(sddl.find(L"(A;;0x12019b;;;AC)") != std::wstring::npos);
    REQUIRE((FanyImeIpc::kPipeClientAccessMask & FILE_CREATE_PIPE_INSTANCE) == 0u);
    REQUIRE((FanyImeIpc::kPipeClientAccessMask & FILE_READ_DATA) != 0u);
    REQUIRE((FanyImeIpc::kPipeClientAccessMask & FILE_WRITE_DATA) != 0u);
    REQUIRE((FanyImeIpc::kPipeClientAccessMask & FILE_WRITE_ATTRIBUTES) != 0u);
    REQUIRE((FanyImeIpc::kPipeClientAccessMask & SYNCHRONIZE) != 0u);
}

TEST_CASE(ipc_pipe_security_descriptor_fails_closed_without_an_owner_sid)
{
    REQUIRE(FanyImeIpc::BuildPipeSecurityDescriptorSddl(L"").empty());
}

TEST_CASE(ipc_session_pipe_name_carries_the_decimal_session_suffix)
{
    REQUIRE_EQ(FanyImeBuildSessionPipeName(FANY_IME_NAMED_PIPE, 0), std::wstring(L"\\\\.\\pipe\\FanyImeNamedPipe-0"));
    REQUIRE_EQ(FanyImeBuildSessionPipeName(FANY_IME_AUX_NAMED_PIPE, 7),
               std::wstring(L"\\\\.\\pipe\\FanyImeAuxNamedPipe-7"));
    REQUIRE(FanyImeBuildSessionPipeName(nullptr, 1).empty());
    const std::wstring expected =
        FanyImeBuildSessionPipeName(FANY_IME_NAMED_PIPE, static_cast<uint32_t>(FanyImeIpc::CurrentPipeSessionId()));
    REQUIRE_EQ(FanyImeIpc::BuildSessionPipeName(FANY_IME_NAMED_PIPE), expected);
}

TEST_CASE(stats_pipe_name_carries_the_decimal_session_suffix)
{
    // Named pipes are machine-global; a missing or non-decimal suffix would let
    // concurrent sessions fight over one listener, so the DLL and Server must
    // build the exact same name.
    REQUIRE_EQ(MsimeStats::BuildStatsPipeName(0), std::wstring(L"\\\\.\\pipe\\FanyImeStatsNamedPipe-0"));
    REQUIRE_EQ(MsimeStats::BuildStatsPipeName(7), std::wstring(L"\\\\.\\pipe\\FanyImeStatsNamedPipe-7"));
    REQUIRE_EQ(MsimeStats::BuildStatsPipeName(42), std::wstring(L"\\\\.\\pipe\\FanyImeStatsNamedPipe-42"));
    REQUIRE_EQ(std::wstring(FANY_IME_STATS_PIPE_NAME_PREFIX) + L"12", MsimeStats::BuildStatsPipeName(12));
}

TEST_CASE(ipc_pipe_sddl_parses_to_a_valid_security_descriptor)
{
    const std::wstring sddl = FanyImeIpc::BuildPipeSecurityDescriptorSddl(L"S-1-5-21-1-2-3-1001");
    PSECURITY_DESCRIPTOR sd = nullptr;
    REQUIRE(ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr) != FALSE);
    REQUIRE(sd != nullptr);
    LocalFree(sd);
}

TEST_CASE(ipc_pipe_first_instance_and_peer_verification)
{
    HANDLE token = nullptr;
    REQUIRE(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) != FALSE);
    DWORD needed = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    REQUIRE(needed > 0);
    std::vector<BYTE> user_buf(needed);
    REQUIRE(GetTokenInformation(token, TokenUser, user_buf.data(), needed, &needed) != FALSE);
    CloseHandle(token);

    LPWSTR sid_string = nullptr;
    REQUIRE(ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(user_buf.data())->User.Sid, &sid_string) != FALSE);
    const std::wstring sddl = FanyImeIpc::BuildPipeSecurityDescriptorSddl(sid_string);
    LocalFree(sid_string);

    PSECURITY_DESCRIPTOR sd = nullptr;
    REQUIRE(ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr) != FALSE);
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;

    const std::wstring pipe_name = L"\\\\.\\pipe\\FanyImeTestPeerVerify-" + std::to_wstring(GetCurrentProcessId());
    constexpr DWORD kPipeOpenMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE;
    constexpr DWORD kPipeMode = PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS;
    HANDLE server_pipe = CreateNamedPipeW(pipe_name.c_str(), kPipeOpenMode, kPipeMode, 1, 256, 256, 0, &sa);
    REQUIRE(server_pipe != INVALID_HANDLE_VALUE);

    // App container hosts compare the pipe owner with their own account.
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR pipe_sd = nullptr;
    REQUIRE_EQ(GetSecurityInfo(server_pipe, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr,
                               nullptr, &pipe_sd),
               static_cast<DWORD>(ERROR_SUCCESS));
    REQUIRE(EqualSid(owner, reinterpret_cast<TOKEN_USER *>(user_buf.data())->User.Sid) != FALSE);
    LocalFree(pipe_sd);

    // FILE_FLAG_FIRST_PIPE_INSTANCE must reject a second listener trying to squat on the same pipe name.
    HANDLE duplicate_pipe = CreateNamedPipeW(pipe_name.c_str(), kPipeOpenMode, kPipeMode, 1, 256, 256, 0, &sa);
    REQUIRE(duplicate_pipe == INVALID_HANDLE_VALUE);

    constexpr DWORD kClientFlags = SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION;
    HANDLE client_pipe =
        CreateFileW(pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, kClientFlags, nullptr);
    REQUIRE(client_pipe != INVALID_HANDLE_VALUE);
    REQUIRE(ConnectNamedPipe(server_pipe, nullptr) != FALSE || GetLastError() == ERROR_PIPE_CONNECTED);

    REQUIRE(FanyImeIpc::VerifyPipePeerProcess(server_pipe, false));
    REQUIRE(FanyImeIpc::VerifyPipePeerProcess(client_pipe, true));
    REQUIRE(!FanyImeIpc::VerifyPipePeerProcess(INVALID_HANDLE_VALUE, false));
    REQUIRE(!FanyImeIpc::VerifyPipePeerProcess(INVALID_HANDLE_VALUE, true));

    CloseHandle(client_pipe);
    DisconnectNamedPipe(server_pipe);
    CloseHandle(server_pipe);
    LocalFree(sd);
}
