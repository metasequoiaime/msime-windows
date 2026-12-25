#include "ipc/event_listener_internal.h"
#include "config/ime_config.h"
#include "defines/defines.h"
#include "engine/contracts/multilingual_input.h"
#include "global/globals.h"
#include "ipc/key_behaviors.h"
#include "session/session_factory.h"
#include "utils/common_utils.h"
#include "window/caret_state_indicator_policy.h"
#include "window/window_hook.h"

using namespace event_listener_detail;

namespace FanyNamedPipe
{
// Switches typing::Session().Engine() to the active language's scheme. The outgoing session
// is parked rather than dropped, so cycling back reuses it instead of building
// a new engine (and reopening msime.db) while the client waits for the reply.
static void SwitchSessionForLanguageSwitch(typing::TypingSession &session)
{
    const SchemeType wanted = GetConfiguredActiveInputScheme();
    session.engine_sessions().SwitchTo(wanted, CreateInputSessionFromConfig);
}

KeyOutcome Perform(const typing::ToggleEnglish &meaning, const typing::KeyRequest &)
{
    SetEnglishInputMode(meaning.enable);
    ClearState();
    return NoReply{"切英文模式不等回复"};
}

KeyOutcome Perform(const typing::ToggleCharacterSet &meaning, const typing::KeyRequest &request)
{
    if (meaning.enabled)
    {
        const std::string previous = GetConfiguredCharacterSet();
        const std::string next = previous == "traditional" ? "simplified" : "traditional";
        // The packet's point[] is this key's badge anchor, not the
        // candidate anchor: read it locally and leave Global::caret_anchor alone.
        // Legacy clients leave the struct-default point there instead.
        const bool changed = SetConfiguredCharacterSet(next) && GetConfiguredCharacterSet() != previous;
        if (changed && GetConfiguredCharacterSet() == "traditional")
            SessionOutlets().async.PreloadChineseConverter();
        if (changed && request.client.caret_state_indicator)
        {
            PostCaretStateBadge(FanyImeUi::SingleStateBadge(FanyImeUi::CaretStateKind::CharacterSet,
                                                            GetConfiguredCharacterSet() == "traditional"),
                                request.badge_x, request.badge_y);
        }
        if (changed)
            RespellCandidatesForCharacterSetChange();
    }
    return NoReply{"简繁切换不改组合"};
}

KeyOutcome Perform(const typing::SwitchLanguage &meaning, const typing::KeyRequest &, const KeyOrigin &origin,
                   typing::TypingSession &session)
{
    using FanyImeMultilingualInput::Mode;
    const uint64_t client_id = origin.client_id;
    const bool requester_ime_enabled = meaning.ime_enabled;
    const bool requester_japanese = meaning.japanese;
    const bool direct = meaning.direct;
    // Switch from the requester's own state. With ime_mode_scope=app the
    // Server's global CN/EN mode can describe another host.
    Mode destination;
    if (direct)
    {
        // Toggle from the requester's own language: TSF
        // projects the following keys from that state, not from the Server's.
        // A shortcut disabled while queued keeps the active language.
        const bool japanese =
            GetConfiguredJapaneseShortcutEnabled() ? !requester_japanese : GetActiveInputMode() == "japanese";
        destination = japanese ? Mode::Japanese : Mode::Chinese;
    }
    else if (SessionOutlets().reply.ClientNegotiatedLanguageSwitchTarget(client_id))
    {
        destination = FanyImeMultilingualInput::DestinationForTarget(requester_ime_enabled, requester_japanese,
                                                                     GetConfiguredLanguageSwitchTarget(),
                                                                     GetActiveInputMode() == "japanese");
    }
    else
    {
        // Older clients have no configured-target capability; keep the
        // default-language/English behavior for them.
        destination = FanyImeMultilingualInput::DestinationForTarget(requester_ime_enabled, requester_japanese,
                                                                     FanyImeMultilingualInput::Target::Follow,
                                                                     GetActiveInputMode() == "japanese");
    }
    // Match the existing language toggle: retain an already selected word
    // prefix, then commit the remaining raw spelling without choosing or
    // learning a candidate.
    const std::string raw = session.Engine() ? session.Engine()->get_pinyin_sequence_with_cases() : std::string{};
    const std::wstring commit_text =
        string_to_wstring(session.composition().creating_word.prefix_text +
                          (session.composition().InMode(typing::SpecialMode::TemporaryJapanese) ? "R" + raw : raw));

    bool native_mode_changed = false;
    if (destination != Mode::English)
    {
        const std::string wanted_mode = destination == Mode::Japanese ? "japanese" : "chinese";
        if (wanted_mode != GetActiveInputMode())
        {
            native_mode_changed = SetActiveInputMode(wanted_mode, direct);
            if (!native_mode_changed)
            {
                // The target was turned off after it was read. Never
                // claim a language the Server is not in.
                destination = GetActiveInputMode() == "japanese" ? Mode::Japanese : Mode::Chinese;
            }
        }
    }
    SetEnglishInputMode(false);
    ClearState();
    SwitchSessionForLanguageSwitch(session);

    const bool next_ime_enabled = destination != Mode::English;
    g_authoritative_cn_mode = next_ime_enabled ? 1 : 0;
    const int remembered = RecallClientStatusSnapshot(client_id);
    const int packed_state = ((remembered >= 0 ? remembered : 0) & ~0x4) | (g_authoritative_cn_mode << 2);
    RememberClientStatusSnapshot(client_id, packed_state);
    PublishStatusSnapshotValue(packed_state);
    SessionOutlets().window.PostWindowMessage(SessionOutlets().window.ToolbarWindow(), UPDATE_FTB_INPUT_MODE,
                                              GetActiveInputMode() == "japanese" ? 1 : 0, 0);
    // The originating client takes its native-language state from the main
    // reply, after committing. Other hosts still receive the global language.
    if (native_mode_changed)
        SessionOutlets().reply.BroadcastConfiguredInputModeState(client_id);

    // The exact commit and destination share one correlated reply. TSF applies
    // them in one edit session before it drains the next key, so a fast Shift then
    // letter cannot be classified using the old language/compartment.
    return Reply{Global::DataFromServerMsgType::LanguageSwitchDestination,
                 FanyImeMultilingualInput::BuildPayload(destination, commit_text)};
}

// The toolbar has no requester state bits, so the clicked icon says whether the
// IME was open and the native language is the Server's active one, which is what
// that icon showed. TSF still owns OPENCLOSE: English and back go through the
// ordinary worker switches, Chinese <-> Japanese is a Server-side change only.
void HandleToolbarLanguageToggle(bool from_ime_enabled)
{
    using FanyImeMultilingualInput::Mode;
    const bool japanese = GetActiveInputMode() == "japanese";
    const Mode destination = FanyImeMultilingualInput::DestinationForTarget(
        from_ime_enabled, japanese, GetConfiguredLanguageSwitchTarget(), japanese);
    if (destination == Mode::English)
    {
        SessionOutlets().reply.SendToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::SwitchToEn, L"");
        return;
    }

    const std::string wanted_mode = destination == Mode::Japanese ? "japanese" : "chinese";
    if (wanted_mode != GetActiveInputMode() && SetActiveInputMode(wanted_mode))
    {
        SetEnglishInputMode(false);
        DismissCandidateWindow();
        ClearState();
        SwitchSessionForLanguageSwitch(typing::Session());
        SessionOutlets().window.PostWindowMessage(SessionOutlets().window.ToolbarWindow(), UPDATE_FTB_INPUT_MODE,
                                                  wanted_mode == "japanese" ? 1 : 0, 0);
        // Every client, the focused one included: no key reply carries this change.
        SessionOutlets().reply.BroadcastConfiguredInputModeState();
    }
    if (!from_ime_enabled)
        SessionOutlets().reply.SendToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::SwitchToCn, L"");
}
} // namespace FanyNamedPipe
