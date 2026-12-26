// 按键处理：解码与准备、取快照、次序表、以及 HandleImeKey 出口。
#include "ipc/event_listener_internal.h"
#include <Windows.h>
#include <string>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <utility>
#include "ipc.h"
#include "ipc/candidate_text_policy.h"
#include "ipc/input_key_policy.h"
#include "ipc/key_behaviors.h"
#include "engine/contracts/mid_sentence_helpcode.h"
#include "engine/contracts/temporary_japanese_input.h"
#include "defines/defines.h"
#include "defines/globals.h"
#include "utils/common_utils.h"
#include "global/globals.h"
#include "config/ime_config.h"
#include "session/session_factory.h"
#include "log/candidate_diag_log.h"
#include "typing/key_rules.h"
#include "typing/preedit.h"

using namespace event_listener_detail;

namespace
{
typing::ClientCapabilities ReadClientCapabilities(uint64_t client_id)
{
    typing::ReplyOutlet &reply = SessionOutlets().reply;
    typing::ClientCapabilities client;
    client.temporary_japanese = reply.ClientNegotiatedTemporaryJapanese(client_id);
    client.reverse_temporary_input = reply.ClientNegotiatedReverseTemporaryInput(client_id);
    client.japanese_kana_layout = reply.ClientNegotiatedJapaneseKanaLayout(client_id);
    client.japanese_unit_editing = reply.ClientNegotiatedJapaneseUnitEditing(client_id);
    client.japanese_candidate_keys = reply.ClientNegotiatedJapaneseCandidateKeys(client_id);
    client.japanese_script_keys = reply.ClientNegotiatedJapaneseScriptKeys(client_id);
    client.japanese_bracket_candidates = reply.ClientNegotiatedJapaneseBracketCandidates(client_id);
    client.japanese_mode_shortcut = reply.ClientNegotiatedJapaneseModeShortcut(client_id);
    client.language_switch_request = reply.ClientNegotiatedLanguageSwitchRequest(client_id);
    client.input_state_shortcuts = reply.ClientNegotiatedInputStateShortcuts(client_id);
    client.composition_restore = reply.ClientNegotiatedCompositionRestore(client_id);
    client.caret_state_indicator = reply.ClientNegotiatedCaretStateIndicator(client_id);
    client.verbatim_candidate = reply.ClientNegotiatedVerbatimCandidate(client_id);
    // The requester's punctuation compartment (bit 0 of its StatusSnapshot). With
    // Chinese punctuation off, Japanese marks stay ASCII as in Chinese mode.
    // Character width is applied by the TSF when it commits the text, after the
    // Japanese-specific marks have already resolved to their fixed glyphs.
    const int requester_status = RecallClientStatusSnapshot(client_id);
    client.ascii_punctuation = requester_status >= 0 && (requester_status & 1) == 0;
    return client;
}

typing::KeySettings ReadKeySettings(UINT keycode, WCHAR wch)
{
    typing::KeySettings settings;
    settings.japanese_input_mode = GetActiveInputMode() == "japanese";
    settings.japanese_romaji_schema = GetConfiguredJapaneseSchema() == "romaji";
    settings.japanese_bracket_candidates = GetConfiguredJapaneseBracketCandidates();
    settings.japanese_comma_period_paging = JapaneseCommaPeriodPagingActive();
    settings.paging_minus_equal = GetConfiguredPagingMinusEqualEnabled();
    settings.paging_comma_period = GetConfiguredPagingCommaPeriodEnabled();
    settings.paging_brackets = GetConfiguredPagingBracketsEnabled();
    settings.paging_tab = GetConfiguredPagingTabEnabled();
    settings.paging_page_up_down = GetConfiguredPagingPageUpDownEnabled();
    settings.candidate_arrow_navigation = GetConfiguredCandidateArrowNavigationEnabled();
    settings.word_to_character = GetConfiguredWordToCharacterEnabled();
    settings.word_to_character_minus_equal = GetConfiguredWordToCharacterKeys() == "minus_equal";
    settings.character_set_shortcut = GetConfiguredCharacterSetShortcutEnabled();
    settings.enter_learns_english_word = GetConfiguredEnterLearnsEnglishWord();
    settings.radical_mode = GetConfiguredRadicalModeEnabled();
    settings.date_time_mode = GetConfiguredDateTimeModeEnabled();
    settings.date_time_input = IsDateTimeModeActive();
    settings.emoji_mode = GetConfiguredEmojiModeEnabled();
    settings.kaomoji_mode = GetConfiguredKaomojiModeEnabled();
    settings.symbol_mode = GetConfiguredSymbolModeEnabled();
    settings.jianpin_mode = GetConfiguredJianpinModeEnabled();
    settings.y_mode = GetConfiguredYModeEnabled();
    settings.r_mode = GetConfiguredRModeEnabled();
    settings.shuangpin_semicolon_final = IsConfiguredShuangpinSemicolonFinal();
    settings.shuangpin_direct_helpcode = GetConfiguredShuangpinDirectHelpcodeEnabled();
    settings.mid_sentence_helpcode_trigger = IsConfiguredMidSentenceHelpcodeTrigger(wch);
    settings.mid_sentence_helpcode_uppercase = IsConfiguredMidSentenceHelpcodeUppercaseTrigger();
    settings.end_helpcode_trigger = IsConfiguredEndHelpcodeTrigger(wch);
    settings.end_helpcode_uppercase = IsConfiguredEndHelpcodeUppercaseTrigger();
    settings.v_mode_trigger = CurrentVModeTrigger();
    settings.escape_keeps_selected_word = GetConfiguredEscapeKeepsSelectedWord();
    settings.paging_helpcode_key = IsConfiguredPagingHelpcodeKey(keycode);
    return settings;
}

// 每颗键一次的会话准备，在取快照之前跑：客户端能力与设置读进请求，日语策略、候选键路由、减号守卫、AI 上下文来源
// 和两个改写请求写进会话。
void BeginKey(typing::KeyRequest &request, uint64_t client_id, uint64_t activation_epoch,
              typing::TypingSession &session)
{
    request.client = ReadClientCapabilities(client_id);
    request.settings = ReadKeySettings(request.key.keycode, request.key.wch);

    session.set_temporary_japanese_policy(request.client.temporary_japanese ? FanyNamedPipe::TemporaryJapanesePolicy()
                                                                            : FanyImeTemporaryJapanese::Policy{0});
    if (request.client.reverse_temporary_input)
        session.set_temporary_japanese_policy(session.temporary_japanese_policy() | FanyImeTemporaryJapanese::Reverse);

    session.composition().japanese_kana = (session.temporary_japanese_policy() & FanyImeTemporaryJapanese::JisKana) &&
                                          request.client.japanese_kana_layout;
    if (!typing::IsCandidateNavigationKeycode(request.key.keycode))
        session.composition().japanese_minus_guard = false;
    const auto &previous_raw = session.composition().raw_input_with_cases;
    session.set_japanese_candidate_key(FanyImeTemporaryJapanese::RouteCandidateKey(
        request.client.japanese_candidate_keys, request.settings.japanese_input_mode,
        session.temporary_japanese_policy(), previous_raw.data(), previous_raw.size(), request.key.keycode,
        request.key.wch, request.key.modifiers));
    NoteKeyField(client_id, activation_epoch, request.sensitive_field);
    session.set_direct_end_trigger_request(request.direct_end_trigger_rewrite);
    session.set_paging_helpcode_request(request.paging_helpcode_rewrite);
}
} // namespace

namespace FanyNamedPipe
{
// 快照只放值。引擎的形状查询只在这颗键用得到时才问；翻页辅助码那一问会让引擎重读配置，只有组合编辑插字前问。
typing::KeySnapshot TakeKeySnapshot(const typing::TypingSession &session, const typing::KeyRequest &request,
                                    bool ask_paging_helpcode, const typing::KeyProgress &progress)
{
    typing::KeySnapshot snapshot;
    snapshot.progress = progress;
    snapshot.native_chinese_mode = g_authoritative_cn_mode != 0;
    const auto &composition = session.composition();
    snapshot.japanese_minus_guard = composition.japanese_minus_guard;
    snapshot.japanese_bracket_active = composition.JapaneseBracketActive();
    snapshot.creating_word_active = composition.creating_word.active;
    snapshot.creating_word_prefix = composition.creating_word.prefix_text;
    snapshot.has_selection_history = !composition.selection_history.empty();
    snapshot.any_mode_entered = composition.AnyModeEntered();
    snapshot.display_raw = composition.raw_input_with_cases;
    snapshot.caret = composition.caret_position;
    snapshot.temporary_japanese_mode = composition.InMode(typing::SpecialMode::TemporaryJapanese);
    snapshot.paging_helpcode_armed_raw = composition.paging_helpcode_armed_raw;
    const auto &list = session.candidate_list();
    snapshot.page_index = list.ui.page_index;
    snapshot.highlighted_index = list.ui.current_page_start() + list.ui.selected_index_in_page;
    snapshot.item_total_count = list.ui.item_total_count;
    snapshot.sub_page_active = list.SubPageActive();
    snapshot.has_generated_candidates =
        !list.ui.items.empty() && list.ui.items.front().source == CandidateSource::Generated;
    snapshot.item_count = list.ui.items.size();
    snapshot.english_input_mode = session.english_input_mode();
    snapshot.ui_less = session.ui_less();
    snapshot.temporary_japanese_policy = session.temporary_japanese_policy();
    snapshot.japanese_candidate_key = session.japanese_candidate_key();

    const auto &engine = session.Engine();
    if (!engine)
    {
        return snapshot;
    }
    snapshot.has_engine = true;
    snapshot.scheme = engine->current_scheme_type();
    snapshot.has_pinyin_sequence = !engine->get_pinyin_sequence().empty();
    snapshot.raw = engine->get_pinyin_sequence_with_cases();
    snapshot.special_mode_composition = composition.SpecialModeActive(snapshot.raw, request.settings.v_mode_trigger);
    if (snapshot.scheme == SchemeType::Zhuyin && !snapshot.english_input_mode)
    {
        snapshot.zhuyin_list_open = engine->zhuyin_list_open();
        snapshot.caps_lock_on = SessionOutlets().window.GetServerCapsLockState() != 0;
    }
    if (typing::LearnsEnteredWord(request, snapshot))
        snapshot.all_complete_pure_pinyin = engine->is_all_complete_pure_pinyin();
    if (typing::ConvertsShuangpinOnEnter(request, snapshot))
        snapshot.quanpin = engine->get_quanpin();
    const std::size_t caret = typing::ClassificationCaret(snapshot);
    if (typing::AsksDirectHelpcodeSlash(request, snapshot))
        snapshot.accepts_direct_helpcode_slash = engine->accepts_direct_helpcode_slash(caret);
    if (typing::AsksMidSentenceHelpcodeMarker(request, snapshot))
        snapshot.accepts_mid_sentence_helpcode_marker = engine->accepts_mid_sentence_helpcode_marker(caret);
    if (typing::AsksEndHelpcodeMarker(request, snapshot))
        snapshot.accepts_end_helpcode_marker = engine->accepts_end_helpcode_marker(caret);
    if (typing::AsksDirectHelpcodeEndTriggerPrefix(request, snapshot))
        snapshot.direct_end_trigger_prefix = engine->direct_helpcode_end_trigger_prefix(snapshot.raw);
    if (ask_paging_helpcode && typing::AsksPagingHelpcodePrefix(request, snapshot))
        snapshot.paging_helpcode_prefix = engine->paging_helpcode_prefix(snapshot.raw);
    return snapshot;
}
} // namespace FanyNamedPipe

namespace FanyNamedPipe
{
struct ScopedServerKeyLatency
{
    uint64_t client_id;
    uint64_t activation_epoch;
    uint64_t request_id;
    KeyLatencyClock::time_point started_at = KeyLatencyClock::now();

    ~ScopedServerKeyLatency()
    {
        const double elapsed_ms = ElapsedMilliseconds(started_at);
        if (elapsed_ms >= kSlowStageThresholdMs)
        {
            DIAG_LOGF(L"[key-latency] side=server stage=handle request={} client={} epoch={} elapsed_ms={:.3f}",
                      request_id, client_id, activation_epoch, elapsed_ms);
        }
    }
};

namespace
{
struct KeyStepTable
{
    KeyStep steps[17];
    typing::KeyMeaning (*last)(const typing::KeyRequest &, const typing::KeySnapshot &);
};

constexpr KeyStepTable kKeySteps{
    {
        &typing::InterpretSwitchKey,
        &typing::InterpretLookupKey,
        KeySettle{&typing::LeavesSubPage, &LeaveSubPage},
        &typing::InterpretJapaneseSpecialKey,
        KeySettle{&typing::PreparesJapaneseCandidatePage, &PrepareJapaneseCandidatePage},
        &typing::InterpretJapaneseCandidateKey,
        KeySettle{&typing::DropsBracketList, &DropBracketList},
        KeySettle{&typing::NormalizesRModeCaret, &NormalizeRModeCaret},
        &typing::InterpretZhuyinKey,
        &typing::InterpretVModeKey,
        &typing::InterpretEnterKey,
        &typing::InterpretSpecialModeKey,
        &typing::InterpretCancelKey,
        &typing::InterpretPunctuationKey,
        &typing::InterpretSelectionKey,
        &typing::InterpretEditKey,
        &typing::InterpretBrowseKey,
    },
    &typing::InterpretForwardedKey,
};
} // namespace

typing::KeyMeaning InterpretKey(const typing::KeyRequest &request, typing::KeySnapshot &snapshot,
                                const std::function<void(const KeySettle &, typing::KeySnapshot &)> &settle)
{
    for (const KeyStep &step : kKeySteps.steps)
    {
        if (const KeyRule *rule = std::get_if<KeyRule>(&step))
        {
            if (auto meaning = (*rule)(request, snapshot))
            {
                return std::move(*meaning);
            }
        }
        else if (const KeySettle *pending = std::get_if<KeySettle>(&step); pending->applies(request, snapshot))
        {
            settle(*pending, snapshot);
        }
    }
    return kKeySteps.last(request, snapshot);
}

namespace
{
struct KeyRun
{
    const typing::KeyRequest &request;
    const KeyOrigin &origin;
    typing::TypingSession &session;
    FanyImeIpc::TopCommitHideLedger &top_commit_hides;
};

template <typename Meaning>
auto Run(const Meaning &meaning, const KeyRun &run) -> decltype(Perform(meaning, run.request))
{
    return Perform(meaning, run.request);
}

template <typename Meaning>
auto Run(const Meaning &meaning, const KeyRun &run) -> decltype(Perform(meaning, run.request, run.session))
{
    return Perform(meaning, run.request, run.session);
}

template <typename Meaning>
auto Run(const Meaning &meaning,
         const KeyRun &run) -> decltype(Perform(meaning, run.request, run.session.composition()))
{
    return Perform(meaning, run.request, run.session.composition());
}

template <typename Meaning>
auto Run(const Meaning &meaning, const KeyRun &run) -> decltype(Perform(meaning, run.request, run.origin, run.session))
{
    return Perform(meaning, run.request, run.origin, run.session);
}

template <typename Meaning>
auto Run(const Meaning &meaning,
         const KeyRun &run) -> decltype(Perform(meaning, run.request, run.origin, run.session.candidate_list()))
{
    return Perform(meaning, run.request, run.origin, run.session.candidate_list());
}

template <typename Meaning>
auto Run(const Meaning &meaning,
         const KeyRun &run) -> decltype(Perform(meaning, run.request, run.origin, run.session, run.top_commit_hides))
{
    return Perform(meaning, run.request, run.origin, run.session, run.top_commit_hides);
}
} // namespace

static KeyOutcome ProcessImeKey(const FanyImeNamedpipeData &packet, const KeyOrigin &origin,
                                FanyImeIpc::TopCommitHideLedger &top_commit_hides)
{
    typing::TypingSession &session = typing::Session();
    typing::KeyRequest request = typing::DecodeKeyPacket(packet);
    BeginKey(request, origin.client_id, origin.activation_epoch, session);
    typing::KeyProgress progress;
    typing::KeySnapshot snapshot = TakeKeySnapshot(session, request);
    progress.horizontal_arrow_key = typing::IsHorizontalArrowKey(request, snapshot);
    progress.arrow_moves_selection = typing::ArrowMovesSelection(request, snapshot);
    snapshot.progress = progress;
    SettleScope scope{request, origin, session, top_commit_hides, progress};
    const typing::KeyMeaning meaning =
        InterpretKey(request, snapshot, [&](const KeySettle &settle, typing::KeySnapshot &current) {
            settle.apply(scope);
            current = TakeKeySnapshot(session, request, false, progress);
        });
    const KeyRun run{request, origin, session, top_commit_hides};
    return std::visit([&run](const auto &chosen) -> KeyOutcome { return Run(chosen, run); }, meaning);
}

static void Answer(const KeyOutcome &outcome, uint64_t client_id, uint64_t activation_epoch, uint64_t request_id)
{
    if (const auto *frame = std::get_if<Reply>(&outcome))
    {
        if (frame->text)
        {
            typing::Session().candidate_list().ui.selected_text = *frame->text;
        }
        SendCurrentDataToClient(client_id, activation_epoch, request_id, frame->reply);
        if (frame->then)
        {
            frame->then();
        }
    }
    else if (const auto *page = std::get_if<UiLessPage>(&outcome))
    {
        SendUiLessCompositionToClient(client_id, activation_epoch, request_id);
        if (page->then)
        {
            page->then();
        }
    }
}

void HandleImeKey(const FanyImeNamedpipeData &packet, uint64_t client_id, uint64_t activation_epoch,
                  uint64_t request_id, FanyImeIpc::TopCommitHideLedger &top_commit_hides)
{
    const ScopedServerKeyLatency latency{client_id, activation_epoch, request_id};
    Answer(ProcessImeKey(packet, {client_id, activation_epoch, request_id}, top_commit_hides), client_id,
           activation_epoch, request_id);
}
} // namespace FanyNamedPipe
