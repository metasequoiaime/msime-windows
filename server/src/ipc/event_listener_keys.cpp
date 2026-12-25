// 按键处理：按键分类、组合编辑（光标/退格/插入）、译文副候选页、五笔顶字，以及 HandleImeKey 主流程。
#include "ipc/event_listener_internal.h"
#include <Windows.h>
#include <string>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <utility>
#include "ipc.h"
#include "ipc/candidate_text_policy.h"
#include "ipc/candidate_translation_policy.h"
#include "ipc/candidate_commit_guard_policy.h"
#include "ipc/input_key_policy.h"
#include "ipc/key_behaviors.h"
#include "ipc/original_input_candidate_policy.h"
#include "engine/contracts/dictionary_lookup_keys.h"
#include "engine/local_modes/v_mode_query.h"
#include "engine/contracts/ipc_negotiation.h"
#include "engine/contracts/mid_sentence_helpcode.h"
#include "engine/contracts/multilingual_input.h"
#include "engine/contracts/jis_kana.h"
#include "engine/contracts/temporary_japanese_input.h"
#include "engine/contracts/japanese_bracket_candidates.h"
#include "engine/japanese/romaji_converter.h"
#include "engine/contracts/zhuyin_key_policy.h"
#include "defines/defines.h"
#include "defines/globals.h"
#include "utils/common_utils.h"
#include "global/globals.h"
#include "window/caret_state_indicator_policy.h"
#include "window/window_hook.h"
#include "utils/dr_dict_lookup_policy.h"
#include "config/ime_config.h"
#include "conversion/chinese_converter.h"
#include "session/session_factory.h"
#include "mixed/date_time_candidates.h"
#include "log/candidate_diag_log.h"
#include "statistics/stats_candidate_capture.h"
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

typing::KeySettings ReadKeySettings(WCHAR wch)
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
    return settings;
}

// 每颗键一次的会话准备，在取快照之前跑：客户端能力与设置读进请求，日语策略、候选键路由、减号守卫、AI 上下文来源
// 和两个改写请求写进会话。
void BeginKey(typing::KeyRequest &request, uint64_t client_id, uint64_t activation_epoch,
              typing::TypingSession &session)
{
    request.client = ReadClientCapabilities(client_id);
    request.settings = ReadKeySettings(request.key.wch);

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

// 快照只放值。引擎的形状查询只在这颗键用得到时才问；翻页辅助码那一问会让引擎重读配置，只有组合编辑插字前问。
typing::KeySnapshot TakeKeySnapshot(const typing::TypingSession &session, const typing::KeyRequest &request,
                                    bool ask_paging_helpcode = false)
{
    typing::KeySnapshot snapshot;
    const auto &composition = session.composition();
    snapshot.display_raw = composition.raw_input_with_cases;
    snapshot.caret = composition.caret_position;
    snapshot.temporary_japanese_mode = composition.InMode(typing::SpecialMode::TemporaryJapanese);
    snapshot.paging_helpcode_armed_raw = composition.paging_helpcode_armed_raw;
    const auto &list = session.candidate_list();
    snapshot.page_index = list.ui.page_index;
    snapshot.highlighted_index = list.ui.current_page_start() + list.ui.selected_index_in_page;
    snapshot.item_total_count = list.ui.item_total_count;
    snapshot.sub_page_active = list.SubPageActive();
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

bool ApplyCompositionEditKey(const typing::KeyRequest &request, UINT keycode, WCHAR wch, UINT modifiers_down,
                             bool client_supports_restore, bool &composition_restored)
{
    composition_restored = false;
    std::string raw = typing::Session().Engine()->get_pinyin_sequence_with_cases();
    auto &composition = typing::Session().composition();
    // The R prefix makes display raw differ from engine raw even at a valid body-start caret.
    composition.caret_position = FanyImeIpc::ResolveCompositionCaret(
        composition.caret_position, composition.raw_input_with_cases, raw,
        typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese));
    composition.caret_position = (std::min)(composition.caret_position, raw.size());
    const typing::KeySnapshot snapshot = TakeKeySnapshot(typing::Session(), request, client_supports_restore);

    // R2/R10：光标前缀重算总门控（与 Ctrl+Backspace / Ctrl+方向同一谓词族）。未协商、
    // UILess、专用英文、特殊模式组合一律维持整串转换，光标只是显示层插入点。
    const bool caret_resegmentation = FanyImeIpc::ShouldResegmentCompositionByCaret(
        client_supports_restore, IsUiLessMode(), typing::Session().english_input_mode(),
        IsSpecialModeCompositionActive(raw));
    // 箭头与 Ctrl+方向路径不改 raw、没有 pending 序列，喂完光标重解一次即可。串尾
    // 也必须显式喂：引擎 caret_ 只在 set_pinyin_sequence 触发的 apply_pending_sequence
    // 里复位，箭头路径绕过它——串尾不喂 nullopt（与 set_caret(size) 在量化边界上等
    // 价）会残留上一次前缀激活的 caret_，候选停在旧前缀上、空格结算走错前缀路径（R7）。
    const auto resegment_by_caret = [&]() {
        if (!caret_resegmentation)
        {
            return;
        }
        typing::Session().Engine()->set_caret(composition.caret_position < raw.size()
                                                  ? std::optional<std::size_t>(composition.caret_position)
                                                  : std::nullopt);
        typing::Session().Engine()->recompute_candidates();
    };

    // Ctrl+Left / Ctrl+Right jump the caret by one segmentation unit instead of
    // one character, consuming the same engine boundaries Ctrl+Backspace
    // deletes. The Server owns the unit model, so it moves the authoritative
    // caret and answers with CompositionRestored; TSF only applies that caret.
    // Everything unnegotiated, UILess or unit-less keeps the single-character
    // move below, so both sides agree on when the jump happens.
    const bool segment_caret = FanyImeIpc::IsSegmentCaretKey(keycode, modifiers_down);
    const bool segment_caret_supported = segment_caret && client_supports_restore && !IsUiLessMode() &&
                                         !typing::Session().english_input_mode() &&
                                         !IsSpecialModeCompositionActive(raw);
    if (keycode == VK_LEFT || keycode == VK_RIGHT)
    {
        if (segment_caret_supported)
        {
            const std::vector<std::size_t> boundaries = typing::Session().Engine()->segment_raw_boundaries();
            if (!boundaries.empty())
            {
                composition.caret_position =
                    keycode == VK_LEFT ? FanyImeIpc::PreviousSegmentBoundary(boundaries, composition.caret_position)
                                       : FanyImeIpc::NextSegmentBoundary(boundaries, composition.caret_position);
                composition_restored = true;
                resegment_by_caret();
                return true;
            }
        }
        if (keycode == VK_LEFT)
        {
            if (composition.caret_position > 0)
            {
                --composition.caret_position;
            }
        }
        else if (composition.caret_position < raw.size())
        {
            ++composition.caret_position;
        }
        resegment_by_caret();
        return true;
    }

    // Home / End: TSF moves its own caret to the same edge, as it does for plain Left / Right.
    if (keycode == VK_HOME || keycode == VK_END)
    {
        composition.caret_position = keycode == VK_HOME ? 0 : raw.size();
        resegment_by_caret();
        return true;
    }

    // A spelling emptied by a segment Backspace below keeps the creating-word
    // state alive with the word alone (PRD R3), so the empty-raw cleanup has to
    // know this key produced that state on purpose.
    bool keep_creating_word_after_empty_raw = false;

    if (keycode == VK_BACK && typing::Session().paging_helpcode_request() && client_supports_restore &&
        !IsUiLessMode() && !FanyImeIpc::IsSegmentBackspaceKey(keycode, modifiers_down) &&
        !composition.paging_helpcode_original.empty() && raw == composition.paging_helpcode_rewritten &&
        composition.caret_position == raw.size())
    {
        // 删的是翻页后敲进来的辅码：回到进辅助码之前的输入串（万象式直接辅助码下连同各音节的辅码），候选回到当时
        // 停的那一页与高亮，接着敲字母仍进辅助码。之后又改过输入串就只按下面照常删一个字符。
        raw = composition.paging_helpcode_original;
        composition.caret_position = raw.size();
        composition.restored_selection_highlight = composition.paging_helpcode_highlight;
        composition.clear_paging_helpcode();
        composition.paging_helpcode_armed_raw = raw;
        composition_restored = true;
    }
    else if (keycode == VK_BACK && typing::Session().direct_end_trigger_request() && client_supports_restore &&
             !IsUiLessMode() && !FanyImeIpc::IsSegmentBackspaceKey(keycode, modifiers_down))
    {
        // 删的是进入末尾辅助码的那个引导键：前面还是当时整理出的样子就恢复整理前的原串（句中辅码重新生效），
        // 否则只删光标前的一个字符。两种结果都回 CompositionRestored，TSF 照着重建，自己不删。
        if (!composition.direct_end_trigger_original.empty() && raw == composition.direct_end_trigger_rewritten)
        {
            raw = composition.direct_end_trigger_original;
            composition.caret_position = raw.size();
        }
        else if (composition.caret_position > 0)
        {
            raw.erase(composition.caret_position - 1, 1);
            --composition.caret_position;
        }
        composition.clear_direct_end_trigger();
        composition_restored = true;
        keep_creating_word_after_empty_raw =
            raw.empty() && FanyImeIpc::ShouldKeepCreatingWordAfterRawEmptied(composition.creating_word.active,
                                                                             IsUiLessMode(), client_supports_restore,
                                                                             composition.selection_history.size());
    }
    else if (keycode == VK_BACK)
    {
        // Ctrl+Backspace deletes one segmentation unit (one character's pinyin)
        // instead of one character. The boundaries are the engine's, so TSF
        // cannot mirror the deletion: it rebuilds from the CompositionRestored
        // reply, and everything unnegotiated or unit-less falls back to the
        // ordinary single-character behavior right below.
        const bool segment_backspace = FanyImeIpc::IsSegmentBackspaceKey(keycode, modifiers_down);
        const bool segment_supported = segment_backspace && client_supports_restore && !IsUiLessMode() &&
                                       !typing::Session().english_input_mode() && !IsSpecialModeCompositionActive(raw);
        if (segment_supported && FanyImeIpc::ShouldDropCreatingWordSegment(
                                     composition.creating_word.active, IsUiLessMode(), client_supports_restore,
                                     composition.caret_position, composition.selection_history.size()))
        {
            // R3: nothing is left before the caret, so the key removes the last
            // selected segment itself. Its spelling is discarded -- unlike the
            // retraction below the user asked to delete the segment, not to
            // edit its pinyin again -- and the raw stays empty.
            composition_restored = composition.drop_last_selection();
            keep_creating_word_after_empty_raw = composition_restored && composition.creating_word.active;
        }
        else if (segment_supported)
        {
            const std::vector<std::size_t> boundaries = typing::Session().Engine()->segment_raw_boundaries();
            const std::size_t start = FanyImeIpc::PreviousSegmentBoundary(boundaries, composition.caret_position);
            if (start < composition.caret_position)
            {
                raw.erase(start, composition.caret_position - start);
                composition.caret_position = start;
                FanyImeIpc::DropDanglingSegmentDelimiter(raw, start);
                composition_restored = true;
                // Emptying the raw does not end the word: the accumulated
                // segments stay on screen and the next Ctrl+Backspace drops one
                // of them (R3).
                keep_creating_word_after_empty_raw =
                    raw.empty() && FanyImeIpc::ShouldKeepCreatingWordAfterRawEmptied(
                                       composition.creating_word.active, IsUiLessMode(), client_supports_restore,
                                       composition.selection_history.size());
            }
        }

        if (!composition_restored &&
            FanyImeIpc::ShouldRetreatCreatingWordSelection(
                composition.creating_word.active, IsUiLessMode(), client_supports_restore, raw.size(),
                composition.selection_history.size(),
                composition.last_selection_raw_edited() && !typing::IsJapaneseInputMode(request, snapshot)))
        {
            // This Backspace must not also delete the character: the retraction
            // removes the segment and restores its raw spelling instead. The
            // restore is state only -- the engine sequence, its candidates and
            // the restored-caret prefix are applied exactly once by the tail
            // below, so nothing here may rebuild them; a helper that did cost
            // a second full candidate query on every retraction.
            // The visible R marker is not part of the engine spelling being restored.
            composition.raw_input_with_cases = raw;
            composition_restored = composition.restore_last_selection();
            if (composition_restored)
            {
                // The retraction already replaced the raw, the word and the
                // caret; the local copy must follow it so the tail below
                // re-applies the restored sequence with its caret prefix
                // recompute instead of clobbering it with the stale raw.
                raw = composition.raw_input_with_cases;
            }
        }
        else if (!composition_restored && composition.caret_position > 0)
        {
            raw.erase(composition.caret_position - 1, 1);
            --composition.caret_position;
            // Deleting the last raw character must not take the accumulated word
            // down with it: the composition stays alive showing the selected
            // segments alone -- the same R3 state a segment Backspace produces --
            // and the reply below tells the client to keep composing instead of
            // cancelling. The next Backspace then retracts the newest selection
            // from that empty raw (the empty-raw override of the edit lock)
            // rather than discarding everything the user picked.
            keep_creating_word_after_empty_raw =
                raw.empty() && FanyImeIpc::ShouldKeepCreatingWordAfterRawEmptied(
                                   composition.creating_word.active, IsUiLessMode(), client_supports_restore,
                                   composition.selection_history.size());
        }
    }
    else if (keycode == VK_DELETE)
    {
        if (composition.caret_position < raw.size())
        {
            raw.erase(composition.caret_position, 1);
        }
    }
    else
    {
        char input = 0;
        if (const auto paging_rewritten = typing::PagingHelpcodeRewrite(request, snapshot))
        {
            // 翻页后敲的字母进辅助码：输入串改写成「前面的输入 + 末尾段」，记下改写前的串和当时的页，删掉这个辅码时
            // 回得去。改写由 CompositionRestored 带给 TSF。
            const auto &ui = typing::Session().candidate_list().ui;
            composition.paging_helpcode_highlight = {
                ui.page_start(ui.page_index) + (std::max)(0, ui.selected_index_in_page),
                FanyImeIpc::NormalizeCandidatePagePrefix(raw, typing::Session().Engine()->prefix_end())};
            composition.paging_helpcode_original = raw;
            raw = *paging_rewritten;
            composition.paging_helpcode_rewritten = raw;
            composition.paging_helpcode_armed_raw.clear();
            composition.caret_position = raw.size();
            composition.note_raw_inserted();
            composition_restored = true;
        }
        else if (keycode >= 'A' && keycode <= 'Z')
        {
            input = typing::CompositionLetter(keycode, wch);
        }
        else if (keycode == VK_OEM_7 && wch == L'\'')
        {
            input = '\'';
        }
        else if (typing::IsMicrosoftShuangpinIngKey(request, snapshot))
        {
            input = ';';
        }
        else if (typing::IsMidSentenceHelpcodeMarkerKey(request, snapshot))
        {
            input = '`';
        }
        else if (typing::IsEndHelpcodeMarkerKey(request, snapshot))
        {
            input = FanyImeMidSentenceHelpcode::kEndMarker;
        }
        else if (const auto &prefix = snapshot.direct_end_trigger_prefix)
        {
            // 直接辅助码下用引导键进入末尾辅助码：各音节上的辅码删掉，整串改写成「纯双拼 + 末尾段开头」，记下
            // 原串供删掉这个引导键时恢复。改写由 CompositionRestored 带给 TSF。
            composition.direct_end_trigger_original = raw;
            raw = *prefix + FanyImeMidSentenceHelpcode::kEndMarker;
            composition.direct_end_trigger_rewritten = raw;
            composition.caret_position = raw.size();
            composition.note_raw_inserted();
            composition_restored = true;
        }
        else if (typing::IsDirectHelpcodeSlashKey(request, snapshot))
        {
            input = '/';
        }
        else if (typing::IsJapaneseLongVowelKey(request, snapshot))
        {
            input = '-';
        }
        else if (keycode == VK_OEM_MINUS && (wch == L'-' || wch == L'_'))
        {
            // Page-boundary minus and its Shift variant become literal input.
            input = static_cast<char>(wch);
        }
        else if (keycode == VK_OEM_PLUS && wch == L'+')
        {
            // Shift+= becomes a literal plus.
            input = static_cast<char>(wch);
        }
        else if (typing::IsDateTimeInputKey(request, snapshot) || typing::IsVModeInputKey(request, snapshot))
        {
            input = static_cast<char>(wch);
        }
        else
        {
            return false;
        }
        // U 模式里引号、分号、斜杠、大写字母这些键不能在这里吞掉：TSF 已经把它们当输入键记进了
        // 自己的按键缓冲，吞掉又不发 CompositionRestored 重同步，两侧的串和光标就会错位，之后的
        // 退格删的也不是同一个字符。照常插入，拆字查询对含非 a-z 的码返回空候选即可。
        if (input == '\'' && ((composition.caret_position > 0 && raw[composition.caret_position - 1] == '\'') ||
                              (composition.caret_position < raw.size() && raw[composition.caret_position] == '\'')))
        {
            return true;
        }
        // 0：上面已经整串改写过（直接辅助码下的 ;），没有要插入的字符。
        if (input != 0)
        {
            raw.insert(raw.begin() + static_cast<std::ptrdiff_t>(composition.caret_position), input);
            ++composition.caret_position;
            // Typing locks the newest selection (Rime's selected_before_editing):
            // Backspace must keep deleting these fresh characters instead of
            // retracting the selection out from under them. Caret moves never reach
            // here and deliberately do not lock.
            composition.note_raw_inserted();
        }
    }

    if (raw.empty() && !keep_creating_word_after_empty_raw)
    {
        // Without a kept state, TSF cancels the whole composition as soon as the
        // last remaining character is gone, so the accumulated word and the
        // snapshots a later Backspace could retract from must not survive here:
        // they would let a fresh pinyin composition retract a segment of the
        // previous one. Both Backspaces that legitimately empty the raw keep them
        // on purpose instead: the segment one through R3, the plain one because
        // its reply tells the client to keep composing with the word alone.
        composition.clear_creating_word();
        composition.selection_history.clear();
    }

    typing::Session().Engine()->set_pinyin_sequence(raw);
    typing::Session().Engine()->set_pinyin_sequence_with_cases(raw);
    // 五笔会把普通码的原样串裁成四码；T/V 模式的串得原样留着，形状判定才读得到，
    // 其中的字母也不能被当成码去查表、自动上屏或顶字（Tdate 归一出 tdat）。
    typing::Session().Engine()->set_wubi_literal_input(IsWubiLiteralComposition(raw));
    if (caret_resegmentation && composition.caret_position < raw.size())
    {
        // apply_pending_sequence() 会复位引擎光标：先让新 raw 生效，再喂光标做前缀
        // 重解（R2/R6）。caret 在串尾时不进这里，上一次 recompute 就是现状整串解码
        // （R7 零回归）。
        typing::Session().Engine()->recompute_candidates();
        typing::Session().Engine()->set_caret(composition.caret_position);
        typing::Session().Engine()->recompute_candidates();
    }
    else
    {
        typing::Session().Engine()->recompute_candidates();
    }
    composition.raw_input_with_cases = raw;
    return true;
}

// A literal character that would otherwise be swallowed as a candidate-navigation
// key becomes part of the raw spelling. The engine cannot split a spelling that
// carries it, so the candidate list collapses to the single fallback entry
// showing the typed string, and Space commits exactly that string.
//
// Only hosts that negotiated composition restore can apply the frame. Callers
// decide which keys qualify; this helper only checks that the append itself is
// meaningful.
std::optional<FanyNamedPipe::KeyOutcome> AppendLiteralToComposition(const typing::KeyRequest &request, WCHAR literal,
                                                                    uint64_t client_id, uint64_t activation_epoch)
{
    const std::string raw = typing::Session().Engine()->get_pinyin_sequence_with_cases();
    if (raw.empty() || typing::Session().composition().caret_position < raw.size() ||
        typing::Session().english_input_mode() || IsUiLessMode() ||
        typing::IsJapaneseInputMode(request, TakeKeySnapshot(typing::Session(), request)) ||
        IsSpecialModeCompositionActive(raw) || IsCandidateSubPageActive() || !request.client.composition_restore)
    {
        return std::nullopt;
    }

    // Reuse the ordinary edit-key path so the engine sequence, the literal-input
    // flag, wubi truncation and the caret rule all match a normal typed letter.
    const UINT keycode = literal == L'+' ? VK_OEM_PLUS : VK_OEM_MINUS;
    bool composition_restored = false;
    if (!ApplyCompositionEditKey(request, keycode, literal, request.key.modifiers, true, composition_restored))
    {
        return std::nullopt;
    }
    if (composition_restored)
    {
        return std::nullopt;
    }

    // PrepareCandidateList emits the same single fallback for an unsplittable
    // spelling, so later rebuilds keep the entry instead of dropping it right
    // before Space.
    FanyNamedPipe::PrepareCandidateList(client_id, activation_epoch);

    return FanyNamedPipe::Reply{Global::DataFromServerMsgType::CompositionRestored,
                                BuildCreateWordPipePayload(typing::Session().Engine()->get_pinyin_sequence_with_cases(),
                                                           typing::Session().composition().creating_word.word)};
}

// 按键延迟必须用高精度单调时钟。GetTickCount64 每个系统 tick 才前进一次（约 15.6 ms），
// 分辨不出 8 ms 阈值以下的差异。steady_clock 在 Windows 上走 QPC。
using KeyLatencyClock = std::chrono::steady_clock;
constexpr double kSlowStageThresholdMs = 8.0;

double ElapsedMilliseconds(KeyLatencyClock::time_point start, KeyLatencyClock::time_point end = KeyLatencyClock::now())
{
    return std::chrono::duration<double, std::milli>(end - start).count();
}

// HandleImeKey 的分段计时打点：构造记起点，Stop() 或析构时耗时 >=8ms 才打一条
// stage=handle-<sub> 分段日志（阈值、字段集与 ScopedServerKeyLatency 一致）。部分调用点
// 落在 if 条件里，RAII 作用域包不住条件求值，那些点用 Stop() 显式收口；Stop() 只生效
// 一次，之后析构不再打点。红线：行内仅 stage 名/request_id/client/epoch/elapsed_ms，
// 不得出现按键、候选词、预编辑或提交文本。
struct ScopedKeyStage
{
    ScopedKeyStage(uint64_t client_id, uint64_t activation_epoch, uint64_t request_id, const wchar_t *stage)
        : client_id_(client_id), activation_epoch_(activation_epoch), request_id_(request_id), stage_(stage)
    {
    }

    ~ScopedKeyStage()
    {
        Stop();
    }

    ScopedKeyStage(const ScopedKeyStage &) = delete;
    ScopedKeyStage &operator=(const ScopedKeyStage &) = delete;

    void Stop()
    {
        if (!stopped_)
        {
            stopped_ = true;
            const double elapsed_ms = ElapsedMilliseconds(started_at_);
            if (elapsed_ms >= kSlowStageThresholdMs)
            {
                DIAG_LOGF(L"[key-latency] side=server stage={} request={} client={} epoch={} elapsed_ms={:.3f}", stage_,
                          request_id_, client_id_, activation_epoch_, elapsed_ms);
            }
        }
    }

    uint64_t client_id_;
    uint64_t activation_epoch_;
    uint64_t request_id_;
    const wchar_t *stage_;
    KeyLatencyClock::time_point started_at_ = KeyLatencyClock::now();
    bool stopped_ = false;
};
} // namespace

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

// 把候选框换回 Ctrl+Enter 或选中「📅日期」之前的那一屏。子页期间输入串一个字都没动，session
// 里的候选还是原来那批，所以这里直接把存下来的 items / 页码 / 高亮位放回去。子页期间切过字形时，
// 放回的列表还是按旧字形展开的写法，要按当前字形换写法，显示与上屏才跟得上切换。随后这颗按键
// 继续走它本来的流程，就像子页从来没出现过一样。
void ExitCandidateSubPage()
{
    if (!typing::Session().candidate_list().ExitSubPage())
    {
        return;
    }
    RefreshCandidatePageUi(false);
    if (typing::Session().candidate_list().CharacterSet() != GetConfiguredCharacterSet())
        RespellCandidatesForCharacterSetChange();
}

// 混输里的「📅日期」入口：把候选框换成这组的全部格式（顺序与 Shift+T 模式同一份），空格/数字键
// 照常选一条上屏，其它键先换回原来那一屏（见 HandleImeKey）。
bool EnterDateTimeCandidatePage(const std::string &keyword)
{
    if (IsCandidateSubPageActive())
    {
        return false;
    }
    auto items = OrderedDateTimeCandidates(keyword);
    if (items.empty())
    {
        return false;
    }
    typing::Session().candidate_list().EnterDateTimePage(keyword, std::move(items));
    RefreshCandidatePageUi(true);
    PushUiLessCandidatesToOwner();
    return true;
}

void RebuildDateTimeCandidatePage()
{
    auto &list = typing::Session().candidate_list();
    if (!list.DateTimePageActive())
    {
        return;
    }
    list.RebuildDateTimePage(OrderedDateTimeCandidates(list.DateTimeKeyword()));
    RefreshCandidatePageUi(true);
}

// Ctrl+Enter：上屏高亮候选右边的那条译文（副候选）。Ctrl+数字：上屏指定序号候选的那条译文
// （forced_index_in_page，0 起）。只有一条译义就直接上屏；有多条时把候选框整个换成这几条
// 译义，空格/数字键照常选一条上屏（见 ProcessSelectionKey 的译文分支）。
KeyOutcome HandleTranslationCommitKey(int forced_index_in_page)
{
    // 拿不到译文时回 NavigationIgnored：这颗键已经被 TSF 吃掉了，必须给一条回复，
    // 而且这条回复既不上屏也不给 wch 补标点。
    const Reply ignored{Global::DataFromServerMsgType::NavigationIgnored};
    const bool japanese =
        typing::Session().Engine() && typing::Session().Engine()->current_scheme_type() == SchemeType::JapaneseRomaji;
    if (IsCandidateSubPageActive() || IsUiLessMode() || japanese || !AnyCandidateTranslationsEnabled() ||
        typing::Session().candidate_list().ui.items.empty())
    {
        return ignored;
    }

    EnsureCandidatePageReady();
    // 取用户看着的那一页上的译文。
    const auto acting = ActingCandidatePage();

    const int highlighted_position = (std::max)(0, acting.selected);
    const int page_position = forced_index_in_page >= 0 ? forced_index_in_page : highlighted_position;
    const size_t index = static_cast<size_t>(page_position);
    if (index >= acting.glosses.size() || index >= acting.words.size())
    {
        return ignored;
    }
    const auto senses = FanyImeIpc::SplitTranslationGloss(wstring_to_string(acting.glosses[index]));
    if (senses.empty())
    {
        return ignored;
    }

    if (senses.size() == 1)
    {
        // Normal/CommitExactText/NormalVerbatim 的回复由 SendCurrentDataToClient 负责收尾（ClearState）。
        return Reply{Global::DataFromServerMsgType::CommitExactText,
                     string_to_wstring(CandidateTextForOutput(senses.front()))};
    }

    std::vector<WordItem> translation_items;
    translation_items.reserve(senses.size());
    for (const auto &sense : senses)
    {
        translation_items.emplace_back(std::string{}, sense, 0, CandidateSource::Fallback);
    }
    typing::Session().candidate_list().EnterTranslationPage(std::move(translation_items));
    RefreshCandidatePageUi(true);
    return ignored;
}

namespace
{
// 把查词交给候选窗的界面线程（WM_DR_DICT_LOOKUP）：隐藏候选窗和定位弹窗都在那里做。弹窗要开在候选窗本该在的
// 光标处，那个锚点（TSF 光标、UIA 兜底光标、会话锚点）只在界面线程上，而且得在隐藏把它清掉之前读——所以调用方
// 要先调这里，再 ClearState（它投递的隐藏消息排在这条后面）。没有可查的词或投递失败时返回 false。
bool PostDictionaryLookup(std::wstring word)
{
    word = DrDictLookup::NormalizeWord(word);
    if (word.empty() || !SessionOutlets().window.CandidateWindow() ||
        !SessionOutlets().window.IsWindow(SessionOutlets().window.CandidateWindow()))
        return false;
    auto *text = new (std::nothrow) std::wstring(std::move(word));
    if (!text)
        return false;
    if (!SessionOutlets().window.PostWindowMessage(SessionOutlets().window.CandidateWindow(), WM_DR_DICT_LOOKUP, 0,
                                                   reinterpret_cast<LPARAM>(text)))
    {
        delete text;
        return false;
    }
    return true;
}
} // namespace

// Ctrl+Shift+Enter：在 DR Dict 里查高亮候选。
// 查得到词时，效果等于先按 Esc 退出输入再打开词典：清掉组合、什么也不上屏。必须在弹窗抢走焦点之前清，
// 否则宿主失焦时会把还挂着的预编辑当成文字留下。清法与造词态 Esc 相同（HandleCreatingWordEscape）：
// ClearState，回空负载的 CompositionRestored，TSF 据此取消组合。
// 没有可查的词（开关关着时 TSF 读到的配置比这里新或旧的那一瞬、没有候选）就什么也不动，回 NavigationIgnored：
// TSF 已经吃了这颗键，必须给一条既不上屏也不补标点的回复，不能落进下面的普通回车分支把预编辑上屏。
// 查预编辑（Ctrl+Alt+Enter）不走这里，见 HandleDictionaryPreeditLookupFromHook。
KeyOutcome HandleDictionaryLookupKey(uint64_t client_id)
{
    std::wstring word;
    if (GetConfiguredDrDictLookupCandidateHotkey() && !typing::Session().candidate_list().ui.items.empty())
    {
        // 查的是用户看着的那一页上高亮的候选。
        EnsureCandidatePageReady();
        const auto acting = ActingCandidatePage();
        const size_t index = static_cast<size_t>((std::max)(0, acting.selected));
        if (index < acting.words.size())
        {
            word = acting.words[index];
        }
    }
    if (!PostDictionaryLookup(std::move(word)))
    {
        return Reply{Global::DataFromServerMsgType::NavigationIgnored};
    }
    // 不认 CompositionRestored 的旧 TSF 没法让它取消组合，只能保留组合、回空。
    if (SessionOutlets().reply.ClientNegotiatedCompositionRestore(client_id))
    {
        ClearState();
        return Reply{Global::DataFromServerMsgType::CompositionRestored, FanyImeCreatingWord::Format({{}, {}, {}, 0})};
    }
    return Reply{Global::DataFromServerMsgType::NavigationIgnored};
}

// Ctrl+Alt+Enter：在 DR Dict 里查当前预编辑。按键由 Server 的低级键盘钩子在候选窗显示时截下（Edge / Chrome
// 不把按着 Alt 的键交给 TSF），这里在工作线程上、按候选页所属的客户端执行。效果与上面相同：查得到词就先
// 打开词典，再像 Esc 一样清掉组合。TSF 没收到这颗键，没有回复可带，所以经 Worker 管道主动发 CancelComposition；
// 只对声明了 ServerCompositionCancel 的 TSF 这样做，旧 TSF 会忽略这条消息，两边就只查词、都不动组合。
void HandleDictionaryPreeditLookupFromHook(uint64_t client_id, uint64_t activation_epoch)
{
    if (!GetConfiguredDrDictLookupPreeditHotkey())
        return;
    const auto &composition = typing::Session().composition();
    std::wstring word = DrDictLookup::PreeditLookupText(
        string_to_wstring(composition.creating_word.prefix_text), string_to_wstring(composition.raw_input_with_cases),
        typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese));
    if (!PostDictionaryLookup(std::move(word)))
        return;
    if (SessionOutlets().reply.ClientNegotiatedServerCompositionCancel(client_id) &&
        SessionOutlets().reply.SendToTsfWorkerThreadClientViaNamedpipe(
            client_id, activation_epoch, Global::DataFromServerMsgTypeToTsfWorkerThread::CancelComposition, L""))
    {
        ClearState();
    }
}

// 真顶字与自动上屏的推送负载："<消费字符数>\t<上屏文本>"。TSF 拿这个数字裁自己的
// 组合缓冲，所以服务端看到的是四码、用户已抢敲第五个字母时，第五个字母不会被旧快照覆盖。
// 消费数就是五笔完整码的字母数（engine/schemes/wubi_scheme.h 的 kMaxCodeLength）。
constexpr std::size_t kWubiCompleteCodeLength = 4;
std::wstring BuildWubiCommitAndContinuePayload(const std::wstring &text)
{
    return std::to_wstring(kWubiCompleteCodeLength) + L"\t" + text;
}

// Bring the candidate page in step with the CompositionRestored frame just sent.
// TSF applies that payload without touching its candidate presenter, so the page
// on screen has to follow here -- and that covers every frame the reply branch
// sends, not just the retraction: the unit Backspace deletion shortens the raw
// and the Ctrl+arrow unit jump moves the caret prefix, and both would otherwise
// leave the pre-key page (and its selection) on screen.
//   - the raw is gone: nothing to show. The selected segments may still be on
//     screen (a segment Backspace emptied the raw but kept the word), where TSF
//     deliberately leaves its presenter alone because ending it would send
//     HideCandidateWnd and reset this very composition; and a Backspace that
//     ended the word must never fall through to a rebuild that would publish the
//     empty-input fallback candidate;
//   - the caret prefix is empty: hide too (R4, the same rule as the ShowCandidate
//     task and the caret-arrow path);
//   - otherwise rebuild from the engine -- the old page holds the pre-frame
//     items -- and re-highlight the restored pick.
void PublishRestoredCompositionCandidates(uint64_t client_id, uint64_t activation_epoch)
{
    // One-shot: consume it even when this outcome hides instead of rebuilding, so
    // a position recorded on a page that no longer exists cannot leak into a
    // later frame.
    const typing::RestoredSelectionHighlight restored_highlight =
        typing::Session().composition().take_restored_selection_highlight();
    if (typing::Session().composition().raw_input_with_cases.empty())
    {
        HideCandidateWindowAndDropItems();
        return;
    }
    if (FanyImeIpc::IsCaretPrefixEmpty(typing::Session().Engine()->prefix_end(),
                                       typing::Session().Engine()->get_pinyin_sequence_with_cases().size()))
    {
        HideCandidateWindowAndDropItems();
        PushUiLessCandidatesToOwner();
        return;
    }

    PrepareCandidateList(client_id, activation_epoch);
    if (restored_highlight.absolute_index >= 0)
    {
        // A retraction re-highlights the item the user had picked on the rebuilt
        // page: no frequency update ran during the creating word, so a page
        // rebuilt for the same prefix still holds the same items in the same
        // order. A page for another prefix (the suffix was edited between the
        // pick and the retraction) does not, and the recorded position would land
        // on an unrelated candidate -- apply it only after the prefixes match.
        const std::string rebuilt_page_prefix = FanyImeIpc::NormalizeCandidatePagePrefix(
            typing::Session().Engine()->get_pinyin_sequence_with_cases(), typing::Session().Engine()->prefix_end());
        auto &ui = typing::Session().candidate_list().ui;
        if (rebuilt_page_prefix == restored_highlight.page_prefix && ui.item_total_count > 0 && ui.page_size > 0)
        {
            const int position = std::min(restored_highlight.absolute_index, ui.item_total_count - 1);
            const auto [page, index_in_page] = ui.locate(position);
            ui.page_index = page;
            ui.selected_index_in_page = index_in_page;
            ui.begin_selection();
            RefreshCandidatePageUi(false);
        }
    }
    RequestShowCandidateWindow();
    PushUiLessCandidatesToOwner();
}

// Esc inside the creating-word shape (see HasEscapeCreatingWordShape). TSF is
// holding for a CompositionRestored frame, so it is sent in both outcomes:
//   - keep (ShouldEscapeKeepSelectedWord): drop only the unselected spelling
//     and leave the selected word alone on screen -- the R3 state a segment
//     Backspace already produces, except that the candidate window stays up
//     showing just the word as its preedit. The selection history stays, so a
//     later Backspace can still retract the word;
//   - otherwise reset everything like any other Esc; the empty payload makes
//     TSF cancel its composition.
KeyOutcome HandleCreatingWordEscape(const std::string &input_before_key)
{
    if (FanyImeIpc::ShouldEscapeKeepSelectedWord(
            GetConfiguredEscapeKeepsSelectedWord(), input_before_key.size(),
            typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese)))
    {
        ResetRescoreRequeryBudget();
        typing::Session().Engine()->set_pinyin_sequence("");
        typing::Session().Engine()->set_pinyin_sequence_with_cases("");
        typing::Session().Engine()->recompute_candidates();
        UpdateCloudInput("");
        UpdateEnglishInput("");
        UpdateMixedInput({});
        UpdateAiInput("");
        typing::Session().late_results().ExpectEnglishAnswer(false);
        auto &composition = typing::Session().composition();
        composition.KeepWordOnly();
        return Reply{Global::DataFromServerMsgType::CompositionRestored,
                     BuildCreateWordPipePayload(std::string{}, composition.creating_word.prefix_text, 0), [] {
                         if (GetConfiguredCandidateWindowPreeditStyle() == "empty")
                         {
                             // The window draws no preedit, so an empty page would be a blank card.
                             HideCandidateWindowAndDropItems();
                             return;
                         }
                         // Keep the window up with the word alone as its preedit (Weasel style): an
                         // empty page, so the stale candidates of the dropped spelling go away.
                         typing::Session().candidate_list().ui.set_items({});
                         RefreshCandidatePageUi(true);
                     }};
    }

    DismissCandidateWindow();
    ClearState();
    return Reply{Global::DataFromServerMsgType::CompositionRestored, FanyImeCreatingWord::Format({{}, {}, {}, 0})};
}

// Switches typing::Session().Engine() to the active language's scheme. The outgoing session
// is parked rather than dropped, so cycling back reuses it instead of building
// a new engine (and reopening msime.db) while the client waits for the reply.
void SwitchSessionForLanguageSwitch()
{
    const SchemeType wanted = GetConfiguredActiveInputScheme();
    typing::Session().engine_sessions().SwitchTo(wanted, CreateInputSessionFromConfig);
}

KeyOutcome HandleLanguageSwitchKey(uint64_t client_id, bool requester_ime_enabled, bool requester_japanese,
                                   bool direct = false)
{
    using FanyImeMultilingualInput::Mode;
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
    const std::string raw =
        typing::Session().Engine() ? typing::Session().Engine()->get_pinyin_sequence_with_cases() : std::string{};
    const std::wstring commit_text = string_to_wstring(
        typing::Session().composition().creating_word.prefix_text +
        (typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese) ? "R" + raw : raw));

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
    SwitchSessionForLanguageSwitch();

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
        SwitchSessionForLanguageSwitch();
        SessionOutlets().window.PostWindowMessage(SessionOutlets().window.ToolbarWindow(), UPDATE_FTB_INPUT_MODE,
                                                  wanted_mode == "japanese" ? 1 : 0, 0);
        // Every client, the focused one included: no key reply carries this change.
        SessionOutlets().reply.BroadcastConfiguredInputModeState();
    }
    if (!from_ime_enabled)
        SessionOutlets().reply.SendToTsfWorkerThreadViaNamedpipe(
            Global::DataFromServerMsgTypeToTsfWorkerThread::SwitchToCn, L"");
}

// A physical key may replace the previous kana. Return the resulting composition and
// raw caret together so editing and selection use the same spelling on both ends.
static KeyOutcome HandleJapaneseKanaEdit(const typing::KeyRequest &request, uint64_t client_id,
                                         uint64_t activation_epoch, bool jis)
{
    const typing::KeyEvent &key = request.key;
    auto &state = typing::Session().composition();
    auto raw = typing::Session().Engine()->get_pinyin_sequence_with_cases();
    const size_t marker = typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese) ? 1 : 0;
    size_t caret = (std::min)(raw.size(), state.caret_position > marker ? state.caret_position - marker : 0);
    if (key.keycode == VK_RETURN)
    {
        return Reply{Global::DataFromServerMsgType::CommitExactText, typing::JapaneseScriptText(raw, VK_F6)};
    }

    if (key.keycode == VK_BACK && !state.selection_history.empty())
    {
        state.caret_position = caret;
        bool restored = false;
        ApplyCompositionEditKey(request, VK_BACK, 0, 0, true, restored);
        raw = typing::Session().Engine()->get_pinyin_sequence_with_cases();
        caret = state.caret_position;
    }
    else
    {
        if (!jis)
            japanese::EditRomajiUnits(raw, caret, key.keycode, key.wch, japanese::JapaneseRawCapacity - marker);
        else if (const auto literal = japanese::EditJisKana(raw, caret, key.keycode, key.wch))
        {
            // A voicing mark without a compatible preceding kana is literal.
            return Reply{Global::DataFromServerMsgType::CommitExactText,
                         typing::JapaneseScriptText(raw, VK_F6) + literal};
        }
        if (raw.size() + marker > japanese::JapaneseRawCapacity)
        {
            return Reply{Global::DataFromServerMsgType::NavigationIgnored};
        }
        const bool edited = raw != typing::Session().Engine()->get_pinyin_sequence_with_cases();
        if (edited)
        {
            if (!japanese::JisEditKey(key.keycode))
                state.note_raw_inserted();
            typing::Session().Engine()->set_pinyin_sequence(raw);
            typing::Session().Engine()->set_pinyin_sequence_with_cases(raw);
            typing::Session().Engine()->recompute_candidates();
        }
        if ((!edited || caret < raw.size()) && !IsUiLessMode())
        {
            typing::Session().Engine()->set_caret(caret < raw.size() ? std::optional<size_t>(caret) : std::nullopt);
            typing::Session().Engine()->recompute_candidates();
        }
    }
    state.japanese_romaji = true;
    state.japanese_kana = jis;
    state.temporary_japanese = typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese);
    state.raw_input_with_cases = (marker ? "R" : "") + raw;
    state.segmented_pinyin = state.raw_input_with_cases;
    state.caret_position = marker + caret;
    // The negotiated romaji editor reconstructs the preview and its caret map
    // from the original spelling. Sending that map as well can overflow the frame.
    return Reply{Global::DataFromServerMsgType::CompositionRestored,
                 jis ? BuildCreateWordPipePayload(state.raw_input_with_cases, state.creating_word.prefix_text,
                                                  state.caret_position)
                     : FanyImeCreatingWord::Format({string_to_wstring(state.raw_input_with_cases),
                                                    string_to_wstring(state.creating_word.prefix_text),
                                                    {},
                                                    state.caret_position}),
                 [client_id, activation_epoch] { PublishRestoredCompositionCandidates(client_id, activation_epoch); }};
}

KeyOutcome StartJapaneseBracketCandidateComposition(const std::string &raw, uint64_t client_id,
                                                    uint64_t activation_epoch)
{
    typing::Session().composition().EnterJapaneseBracket(raw.front());
    if (typing::Session().Engine())
    {
        // The Roman scheme strips punctuation from a raw spelling. Keep an
        // allowed one-character sentinel in the engine for page identity and
        // candidate expansion, while the TSF payload and composition state
        // still describe the real bracket the user pressed.
        typing::Session().Engine()->set_pinyin_sequence("q");
        typing::Session().Engine()->set_pinyin_sequence_with_cases("q");
        typing::Session().Engine()->set_caret(std::nullopt);
        typing::Session().Engine()->recompute_candidates();
    }
    auto &composition = typing::Session().composition();
    composition.clear_creating_word();
    composition.selection_history.clear();
    composition.restored_selection_highlight = {};
    composition.japanese_romaji = true;
    composition.japanese_kana = false;
    composition.temporary_japanese = false;
    composition.segmented_pinyin = raw;
    composition.raw_input_with_cases = raw;
    composition.caret_position = raw.size();
    // Keep the same payload shape as a Roman Japanese key: the DLL derives its
    // local preedit from the buffer, and the Server owns the candidate page.
    return Reply{
        Global::DataFromServerMsgType::CompositionRestored,
        FanyImeCreatingWord::Format(
            {string_to_wstring(raw), string_to_wstring(composition.creating_word.prefix_text), {}, std::nullopt}),
        [client_id, activation_epoch] { PublishRestoredCompositionCandidates(client_id, activation_epoch); }};
}

/**
 * @brief
 *
 * 调频、造词也都在这里处理。
 *
 */
static KeyOutcome ProcessImeKey(const FanyImeNamedpipeData &packet, uint64_t client_id, uint64_t activation_epoch,
                                uint64_t request_id, FanyImeIpc::TopCommitHideLedger &top_commit_hides)
{
    typing::KeyRequest request = typing::DecodeKeyPacket(packet);
    BeginKey(request, client_id, activation_epoch, typing::Session());
    const typing::KeyEvent &key = request.key;
    const bool jis_request = request.japanese_kana_key && request.client.japanese_kana_layout;
    const bool unit_request = request.japanese_unit_edit_key && request.client.japanese_unit_editing;
    const bool ascii_punctuation = request.client.ascii_punctuation;
    const auto &previous_raw = typing::Session().composition().raw_input_with_cases;
    const bool standalone_mark =
        (request.japanese_mark || (jis_request && japanese::JisMark(key.wch))) &&
        FanyImeTemporaryJapanese::RouteStandaloneMark(
            request.settings.japanese_input_mode, typing::Session().temporary_japanese_policy(), previous_raw.data(),
            previous_raw.size(), key.keycode, key.wch, key.modifiers);

    // MainPipeClientThread only enqueues this from a negotiated client with a known action.
    if (packet.event_type == FanyImePipeEventType::InputStateAction)
    {
        SetEnglishInputMode(!typing::Session().english_input_mode());
        ClearState();
        return NoReply{"输入状态动作不是按键"};
    }

    const UINT language_switch_request = request.language_switch_request;
    if (language_switch_request && FanyImeProtocol::IsJapaneseModeShortcut(key.keycode, key.modifiers) &&
        request.client.japanese_mode_shortcut)
    {
        return HandleLanguageSwitchKey(
            client_id, true, FanyImeMultilingualInput::LanguageSwitchRequestJapanese(language_switch_request), true);
    }
    if (FanyImeMultilingualInput::IsLanguageSwitchRequest(key.keycode, key.modifiers | language_switch_request) &&
        request.client.language_switch_request)
    {
        return HandleLanguageSwitchKey(
            client_id, FanyImeMultilingualInput::LanguageSwitchRequestImeEnabled(language_switch_request),
            FanyImeMultilingualInput::LanguageSwitchRequestJapanese(language_switch_request));
    }

    if (FanyImeProtocol::IsCharacterSetShortcut(key.keycode, key.modifiers))
    {
        if (g_authoritative_cn_mode != 0 && request.settings.character_set_shortcut)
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
                                    packet.point[0], packet.point[1]);
            }
            if (changed)
                RespellCandidatesForCharacterSetChange();
        }
        return NoReply{"简繁切换不改组合"};
    }

    if (FanyImeIpc::IsEnglishModeToggleKey(key.keycode, key.modifiers) && !request.client.input_state_shortcuts)
    {
        SetEnglishInputMode(!typing::Session().english_input_mode());
        ClearState();
        return NoReply{"旧客户端的英文模式快捷键不等回复"};
    }

    // DR Dict 查高亮候选（Ctrl+Shift+Enter）。放在子页退出之前。查预编辑的 Ctrl+Alt+Enter 由键盘钩子
    // 截下，TSF 不会发来，见 HandleDictionaryPreeditLookupFromHook。
    if (FanyImeDictionaryLookupKeys::IsCandidateLookupKey(key.keycode, key.modifiers))
    {
        return HandleDictionaryLookupKey(client_id);
    }
    if (FanyImeIpc::IsTranslationCommitKey(key.keycode, key.modifiers))
    {
        return HandleTranslationCommitKey(-1);
    }
    // Ctrl+数字：上屏指定序号候选的译文（Ctrl+Enter 上屏当前高亮那条），两条 chord 落到同一个
    // 处理 branch。译文总开关（general.candidate_translations）关掉时 TSF 直接不吃它们，这里仍进
    // 同一个 branch 回 NavigationIgnored——不要改成先判总开关再放行，那样会落到下面的普通选词分支，
    // Ctrl+1 直接上屏第一个候选。
    if (FanyImeIpc::IsTranslationDigitKey(key.keycode, key.modifiers))
    {
        const uint32_t digit_position = FanyImeIpc::TranslationDigitPosition(key.keycode, key.modifiers);
        return HandleTranslationCommitKey(static_cast<int>(digit_position) - 1);
    }
    // 横排候选的左右键在这里决定是移高亮还是移光标（规则见 ShouldArrowMoveCandidateSelection）。要在下面 R 模式
    // 把光标换回引擎坐标之前判断：此刻光标和 raw_input_with_cases 都还是含 R 前缀的显示坐标，串尾的含义一致。
    typing::KeySnapshot snapshot = TakeKeySnapshot(typing::Session(), request);
    const bool horizontal_arrow_key = request.horizontal_arrow && (key.keycode == VK_LEFT || key.keycode == VK_RIGHT) &&
                                      (key.modifiers & 0b00000111u) == 0 && !snapshot.ui_less &&
                                      request.client.composition_restore;
    const bool arrow_moves_selection =
        horizontal_arrow_key &&
        FanyImeIpc::ShouldArrowMoveCandidateSelection(key.keycode, snapshot.caret >= snapshot.display_raw.size(),
                                                      snapshot.highlighted_index, snapshot.item_total_count);

    // 译文页、日期页只认选词和翻页/移动高亮。其它任何键都先把候选框换回原来那一屏，然后照常处理，
    // 所以退格、字母、回车、标点在子页上的表现和没打开过它时完全一致。
    if (snapshot.sub_page_active)
    {
        // Shift 放行是给 Shift+Tab 上一页留的；Ctrl/Alt 组合一律退出。
        const bool stays_on_sub_page = (key.modifiers & 0b00000110u) == 0 &&
                                       (typing::IsSelectionKey(request, snapshot) ||
                                        typing::IsCandidateNavigationKey(request, snapshot) || arrow_moves_selection);
        if (!stays_on_sub_page)
        {
            ExitCandidateSubPage();
            snapshot = TakeKeySnapshot(typing::Session(), request);
        }
    }

    if ((unit_request || jis_request) &&
        (!typing::IsJapaneseInputMode(request, snapshot) || typing::Session().english_input_mode() ||
         !typing::Session().Engine() ||
         (unit_request && !FanyImeTemporaryJapanese::RouteRomajiUnitEdit(
                              request.settings.japanese_input_mode, typing::Session().temporary_japanese_policy(),
                              previous_raw.data(), previous_raw.size(), typing::Session().composition().caret_position,
                              key.keycode, key.wch, key.modifiers))))
    {
        return Reply{Global::DataFromServerMsgType::NavigationIgnored};
    }
    if (unit_request || (jis_request && !japanese::JisMark(key.wch)))
    {
        return HandleJapaneseKanaEdit(request, client_id, activation_epoch, jis_request);
    }
    if (FanyImeTemporaryJapanese::IsScriptKey(key.keycode) && request.client.japanese_script_keys)
    {
        Reply script{Global::DataFromServerMsgType::OutofRange};
        const auto &display = typing::Session().composition().raw_input_with_cases;
        if (!typing::Session().english_input_mode() && typing::Session().Engine() &&
            FanyImeTemporaryJapanese::RouteScriptKey(true, request.settings.japanese_input_mode,
                                                     typing::Session().temporary_japanese_policy(), display.data(),
                                                     display.size(), key.keycode, key.modifiers))
        {
            const auto suffix =
                typing::JapaneseScriptText(typing::Session().Engine()->get_pinyin_sequence_with_cases(), key.keycode);
            if (!suffix.empty())
            {
                script = {Global::DataFromServerMsgType::CommitExactText,
                          string_to_wstring(typing::Session().composition().creating_word.prefix_text) + suffix};
            }
        }
        return script;
    }
    if (standalone_mark)
    {
        if (previous_raw.empty() && !typing::Session().composition().creating_word.active &&
            request.settings.japanese_romaji_schema &&
            FanyImeJapaneseBrackets::ShouldStartCandidates(request.settings.japanese_bracket_candidates,
                                                           request.client.japanese_bracket_candidates,
                                                           ascii_punctuation, key.wch))
        {
            return StartJapaneseBracketCandidateComposition(std::string(1, static_cast<char>(key.wch)), client_id,
                                                            activation_epoch);
        }
        return Reply{Global::DataFromServerMsgType::CommitExactText,
                     std::wstring(1, ascii_punctuation ? key.wch : FanyImeTemporaryJapanese::JapaneseMark(key.wch))};
    }
    // Navigation, including PageDown/Tab, can overtake the host's ShowCandidate
    // notification. Resolve this key against the page for the current spelling.
    if (typing::Session().japanese_candidate_key() ||
        (typing::IsJapaneseInputMode(request, snapshot) && typing::IsCandidateNavigationKey(request, snapshot) &&
         snapshot.has_pinyin_sequence))
    {
        const bool ready = EnsureCandidatePageForComposition(client_id, activation_epoch);
        snapshot = TakeKeySnapshot(typing::Session(), request);
        if (ready && typing::Session().japanese_candidate_key() && request.settings.paging_minus_equal &&
            key.keycode == VK_OEM_MINUS && key.wch == L'-' && typing::Session().candidate_list().ui.page_index == 0 &&
            typing::Session().composition().japanese_minus_guard)
        {
            typing::Session().composition().japanese_minus_guard = false;
            return Reply{Global::DataFromServerMsgType::NavigationIgnored};
        }
        WCHAR punctuation = FanyImeTemporaryJapanese::CandidatePunctuation(key.keycode, key.wch);
        // ASCII punctuation keeps the typed character, as in Chinese mode.
        if (punctuation && ascii_punctuation && key.wch >= 0x21 && key.wch <= 0x7e)
            punctuation = key.wch;
        if (typing::Session().japanese_candidate_key() && punctuation &&
            !typing::JapaneseKeyTurnsPage(request, snapshot) &&
            !FanyImeIpc::JapaneseCommaPeriodTurnsPage(typing::Session().japanese_candidate_key(),
                                                      request.settings.japanese_comma_period_paging, key.keycode))
        {
            const auto acting = ActingCandidatePage();
            // Like Chinese punctuation, commit the highlighted candidate, not the first one.
            const int highlighted = acting.selected >= 0 && static_cast<size_t>(acting.selected) < acting.words.size()
                                        ? acting.selected
                                        : 0;
            const auto candidate = FanyImeIpc::HighlightedCandidateText(acting.words, highlighted);
            Reply committed{Global::DataFromServerMsgType::OutofRange};
            if (typing::Session().Engine())
            {
                // Preserve unfinished keys when a separator or incomplete spelling has no candidate.
                const auto &raw = typing::Session().Engine()->get_pinyin_sequence_with_cases();
                std::wstring body = ready ? candidate : std::wstring{};
                const WordItem *selected = acting.Item(highlighted);
                if (body.empty())
                    body = typing::JapaneseScriptText(raw, VK_F6);
                else if (selected && !selected->pinyin.empty() && selected->pinyin.size() < raw.size() &&
                         raw.compare(0, selected->pinyin.size(), selected->pinyin) == 0)
                    body += typing::JapaneseScriptText(std::string_view(raw).substr(selected->pinyin.size()), VK_F6);
                committed = {Global::DataFromServerMsgType::CommitExactText, body + punctuation};
            }
            return committed;
        }
    }

    // Set when this letter pushed the highlighted bracket out: the rest of the function then handles the letter
    // as the first key of a new composition, and the candidate window has to be asked for again at the end.
    bool letter_committed_bracket = false;
    if (typing::Session().composition().JapaneseBracketActive())
    {
        const bool letter_key = key.keycode >= 'A' && key.keycode <= 'Z';
        const bool continuesBracketList = key.keycode == VK_ESCAPE || key.keycode == VK_BACK ||
                                          key.keycode == VK_DELETE || typing::IsSelectionKey(request, snapshot) ||
                                          typing::IsPagingKey(request, snapshot) ||
                                          typing::IsCandidateNavigationKey(request, snapshot);
        if (!continuesBracketList)
        {
            std::wstring bracket;
            if (letter_key)
            {
                ScopedKeyStage commit_bracket{client_id, activation_epoch, request_id, L"handle-selection"};
                EnsureCandidatePageForComposition(client_id, activation_epoch);
                const typing::KeyReply selected =
                    ProcessSelectionKey(VK_SPACE, client_id, activation_epoch, /*forced_index_in_page=*/-1,
                                        /*count_first_word=*/false, /*resolve_live_page=*/true);
                commit_bracket.Stop();
                if (selected.type == Global::DataFromServerMsgType::Normal)
                    bracket = typing::Session().candidate_list().ui.selected_text;
            }
            // Every other key drops the one-key list. A letter continues below exactly like one typed with no
            // composition, so mode prefixes such as the temporary-pinyin R are recognized as usual.
            ClearState();
            typing::Session().candidate_list().ui.selected_text.clear();
            if (!bracket.empty())
            {
                // The letter's own reply is not read in every preedit style, so the bracket travels on the worker
                // pipe. TSF trims the one bracket from its buffer and keeps the letters typed after it.
                ScopedKeyStage push_bracket_commit{client_id, activation_epoch, request_id, L"handle-worker-push"};
                if (SessionOutlets().reply.SendToTsfWorkerThreadClientViaNamedpipe(
                        client_id, activation_epoch,
                        Global::DataFromServerMsgTypeToTsfWorkerThread::CommitCandidateAndContinue, L"1\t" + bracket))
                {
                    top_commit_hides.Note(client_id, activation_epoch, GetTickCount64());
                    letter_committed_bracket = true;
                }
                push_bracket_commit.Stop();
            }
        }
    }

    if (typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese) &&
        !typing::Session().composition().raw_input_with_cases.empty() &&
        typing::Session().composition().raw_input_with_cases.front() == 'R' &&
        typing::Session().composition().caret_position > 0)
    {
        // The published preedit has one extra display-only prefix. Normalize
        // the caret before every R-mode key, including paging and selection.
        --typing::Session().composition().caret_position;
    }

    const std::string input_before_key =
        typing::Session().Engine() ? typing::Session().Engine()->get_pinyin_sequence_with_cases() : std::string{};
    // 顶字要的是「插入之前」的原始串长度与光标位置：ApplyCompositionEditKey 会把第五个字母插进
    // 本地 raw 并把光标推到 5，之后再问就分不清「用户又敲了一个字母」和「本来就停在别处」。引擎
    // 随后会把 raw 裁回四码，这个快照是唯一能区分两者的地方（raw_length_before_key == 4 且光标
    // 在末尾 = 用户正在往后打，不是回来改码）。
    const std::size_t raw_length_before_key = input_before_key.size();
    const std::size_t caret_before_key = typing::Session().composition().caret_position;
    const bool shift_only = (key.modifiers & 0b00000111u) == 0b00000001u;
    const std::optional<SchemeType> scheme =
        typing::Session().Engine() ? std::optional<SchemeType>(typing::Session().Engine()->current_scheme_type())
                                   : std::nullopt;
    const bool chinese_scheme = scheme == SchemeType::Quanpin || scheme == SchemeType::Shuangpin;
    const bool shuangpin_scheme = scheme == SchemeType::Shuangpin;
    // T 模式对五笔同样开放，但五笔不能并进 chinese_scheme：那个变量还给 U/E/M/S/J/Y/R 触发与
    // ShouldLearnEnteredEnglishWord 用，并进去会让五笔连带打开其它本地模式（R7）。
    const bool date_time_scheme = chinese_scheme || scheme == SchemeType::Wubi;

    // 注音（大千標準鍵盤）獨立按鍵流：共用 engine/contracts/zhuyin_key_policy.h 規則，
    // 區分主鍵盤 0-9 與小鍵盤、Enter 送出轉換後繁體中文而非原始 ASCII、Space 作為一聲／開候選清單。
    // 候選列表開合狀態隨同步回執（Preedit / CompositionRestored / UiLessComposition）下發，消除跨管道競態；
    // 本區塊內所有按鍵（含 PassThrough）一律明確結束，絕不落回拼音 HandleImeKey。
    if (!typing::Session().english_input_mode() && scheme == SchemeType::Zhuyin)
    {
        const bool was_composing = !input_before_key.empty();
        const bool was_list_open = typing::Session().Engine()->zhuyin_list_open();
        const FanyImeZhuyin::KeyContext zhuyin_ctx{
            /*zhuyin_active=*/true,
            was_composing,
            was_list_open,
            SessionOutlets().window.GetServerCapsLockState() != 0,
            static_cast<uint32_t>(key.modifiers),
        };
        const auto action = FanyImeZhuyin::ClassifyKey(request.raw_keycode, static_cast<uint32_t>(key.wch), zhuyin_ctx);
        const auto zhuyin_composition_restored = [](bool now_open) {
            if (typing::Session().composition().raw_input_with_cases.empty())
            {
                return Reply{Global::DataFromServerMsgType::CompositionRestored, FanyImeCreatingWord::Format({})};
            }
            const std::wstring remaining = string_to_wstring(typing::Session().composition().raw_input_with_cases);
            const std::wstring preedit = FanyImeZhuyin::EncodePreeditListOpen(GetTsfPreedit(), now_open);
            return Reply{
                Global::DataFromServerMsgType::CompositionRestored,
                FanyImeCreatingWord::Format({remaining, {}, preedit, typing::Session().composition().caret_position})};
        };

        if (action == FanyImeZhuyin::KeyAction::CommitEnter)
        {
            typing::Session().Engine()->handle_key(VK_RETURN, key.modifiers, key.wch);
            std::string committed = typing::Session().Engine()->take_zhuyin_committed();
            DismissCandidateWindow();
            if (!committed.empty())
            {
                return Reply{Global::DataFromServerMsgType::CommitExactText, string_to_wstring(committed),
                             [] { ClearState(); }};
            }
            // Incomplete pending bopomofo with no converted text: cancel composition cleanly.
            return Reply{Global::DataFromServerMsgType::CompositionRestored, FanyImeCreatingWord::Format({}),
                         [] { ClearState(); }};
        }
        if (action == FanyImeZhuyin::KeyAction::ShiftPunctuation)
        {
            typing::Session().Engine()->handle_key(request.raw_keycode, key.modifiers, key.wch);
            std::string committed = typing::Session().Engine()->take_zhuyin_committed();
            if (was_composing)
            {
                DismissCandidateWindow();
                return Reply{Global::DataFromServerMsgType::CommitExactText, string_to_wstring(committed),
                             [] { ClearState(); }};
            }
            ClearState();
            return NoReply{"空闲时的注音 Shift 标点不回帧"};
        }
        if (action == FanyImeZhuyin::KeyAction::NavigateList && was_list_open)
        {
            auto &ui = typing::Session().candidate_list().ui;
            UINT result = Global::DataFromServerMsgType::NavigationIgnored;
            bool refresh = false;
            const bool shift_down = (key.modifiers & FanyImeZhuyin::kModShift) != 0;
            if (request.raw_keycode == VK_UP)
            {
                result = Global::DataFromServerMsgType::MoveSelectionPrevious;
                ui.begin_selection();
                refresh = ui.move_selection(-1);
            }
            else if (request.raw_keycode == VK_DOWN)
            {
                result = Global::DataFromServerMsgType::MoveSelectionNext;
                ui.begin_selection();
                refresh = ui.move_selection(1);
            }
            else if (request.raw_keycode == VK_PRIOR)
            {
                result = Global::DataFromServerMsgType::MovePagePrevious;
                refresh = MoveCandidatePage(-1) != PageMoveResult::Unchanged;
            }
            else if (request.raw_keycode == VK_NEXT)
            {
                result = Global::DataFromServerMsgType::MovePageNext;
                refresh = MoveCandidatePage(1) != PageMoveResult::Unchanged;
            }
            else if (request.raw_keycode == VK_TAB)
            {
                const int dir = shift_down ? -1 : 1;
                result = shift_down ? Global::DataFromServerMsgType::MovePagePrevious
                                    : Global::DataFromServerMsgType::MovePageNext;
                refresh = MoveCandidatePage(dir) != PageMoveResult::Unchanged;
            }
            if (IsUiLessMode())
            {
                if (refresh)
                {
                    RefreshCandidatePageUi(false);
                }
                else
                {
                    EnsureCandidatePageReady();
                }
                if (!ui.page_words.empty())
                {
                    ui.selected_index_in_page =
                        std::clamp(ui.selected_index_in_page, 0, static_cast<int>(ui.page_words.size()) - 1);
                }
                return UiLessPage{};
            }
            return Reply{result, std::nullopt, [refresh] {
                             if (refresh)
                             {
                                 RefreshCandidatePageUi(true);
                             }
                         }};
        }
        if (action == FanyImeZhuyin::KeyAction::SelectByNumber && was_list_open)
        {
            const auto acting = ActingCandidatePage();
            int slot = acting.selected;
            if (request.raw_keycode >= '1' && request.raw_keycode <= '9')
                slot = static_cast<int>(request.raw_keycode - '1');
            else if (request.raw_keycode >= VK_NUMPAD1 && request.raw_keycode <= VK_NUMPAD9)
                slot = static_cast<int>(request.raw_keycode - VK_NUMPAD1);
            if (const auto absolute = FanyImeIpc::ZhuyinSelectionIndex(acting, slot))
                typing::Session().Engine()->select_zhuyin_candidate(*absolute);
            const bool now_list_open = typing::Session().Engine()->zhuyin_list_open();
            typing::Session().composition().segmented_pinyin =
                typing::Session().Engine()->get_pinyin_segmentation_with_cases();
            typing::Session().composition().raw_input_with_cases =
                typing::Session().Engine()->get_pinyin_sequence_with_cases();
            typing::Session().composition().caret_position =
                typing::Session().composition().raw_input_with_cases.size();
            if (now_list_open)
            {
                PrepareCandidateList(client_id, activation_epoch);
                RequestShowCandidateWindow();
            }
            else
            {
                DismissCandidateWindow();
            }
            Reply restored = zhuyin_composition_restored(now_list_open);
            restored.then = [now_list_open] {
                if (IsUiLessMode() && now_list_open)
                {
                    PushUiLessCandidatesToOwner();
                }
            };
            return restored;
        }
        if (action == FanyImeZhuyin::KeyAction::Input || action == FanyImeZhuyin::KeyAction::ToneOrSpace ||
            action == FanyImeZhuyin::KeyAction::OpenList || action == FanyImeZhuyin::KeyAction::Backspace ||
            action == FanyImeZhuyin::KeyAction::Escape)
        {
            typing::Session().Engine()->handle_key(request.raw_keycode, key.modifiers, key.wch);
            const std::string auto_committed = typing::Session().Engine()->take_zhuyin_committed();
            const bool now_list_open = typing::Session().Engine()->zhuyin_list_open();

            typing::Session().composition().segmented_pinyin =
                typing::Session().Engine()->get_pinyin_segmentation_with_cases();
            typing::Session().composition().raw_input_with_cases =
                typing::Session().Engine()->get_pinyin_sequence_with_cases();
            typing::Session().composition().caret_position =
                typing::Session().composition().raw_input_with_cases.size();

            if (!auto_committed.empty())
            {
                const std::size_t consumed_chars =
                    input_before_key.size() > typing::Session().composition().raw_input_with_cases.size()
                        ? (input_before_key.size() - typing::Session().composition().raw_input_with_cases.size())
                        : 0;
                SessionOutlets().reply.SendToTsfWorkerThreadClientViaNamedpipe(
                    client_id, activation_epoch,
                    Global::DataFromServerMsgTypeToTsfWorkerThread::CommitCandidateAndContinue,
                    std::to_wstring(consumed_chars) + L"\t" + string_to_wstring(auto_committed));
            }

            if (now_list_open)
            {
                PrepareCandidateList(client_id, activation_epoch);
                RequestShowCandidateWindow();
            }
            else if (typing::Session().composition().raw_input_with_cases.empty())
            {
                DismissCandidateWindow();
                ClearState();
            }
            else
            {
                DismissCandidateWindow();
            }

            if (action == FanyImeZhuyin::KeyAction::Input)
            {
                if (IsUiLessMode())
                {
                    PrepareCandidateList(client_id, activation_epoch);
                    return UiLessPage{};
                }
                return Reply{Global::DataFromServerMsgType::Preedit,
                             FanyImeZhuyin::EncodePreeditListOpen(GetTsfPreedit(), now_list_open)};
            }
            // ToneOrSpace, OpenList, Backspace, Escape all use FUNCTION_SERVER_CANDIDATE_KEY on TSF
            // and consume CompositionRestored (carrying both rebuilt buffer/preedit and list state).
            Reply restored = zhuyin_composition_restored(now_list_open);
            restored.then = [now_list_open] {
                if (IsUiLessMode() && now_list_open)
                {
                    PushUiLessCandidatesToOwner();
                }
            };
            return restored;
        }
        // Hold, PassThrough, and a select/navigate key that arrived after the list already closed: the
        // composition does not change. TSF only sends keys it claimed, and it may be waiting for this
        // reply (its view of the list can lag by one key), so always answer with the unchanged state --
        // that also resyncs TSF if it thought a composition or list was open. Never fall through to
        // the Pinyin key path.
        return zhuyin_composition_restored(was_list_open);
    }
    // V 模式（V + 数字 / 算式）：候选是现算的，不进词库也不调频，顺序固定。字母选词，a 是第一个；
    // ￥ 把当前数字或算式上屏成金额；回车（含小键盘回车）上屏第一个候选，也就是算式结果。
    // 这段必须排在回车提交原文和「上屏高亮候选 + 标点」之前，否则 V1+2 回车上屏的是原文、￥ 被当标点。
    if (!typing::Session().english_input_mode() && IsVModeCompositionActive(input_before_key))
    {
        const bool command_modifier_down = (key.modifiers & 0b00000110u) != 0;
        // 输入不完整 / 算式算不了时列表里只有兜底的原样上屏那条，它不是候选，别让字母和回车选中它。
        const bool has_v_mode_candidates =
            !typing::Session().candidate_list().ui.items.empty() &&
            typing::Session().candidate_list().ui.items.front().source == CandidateSource::Generated;
        const WCHAR selection_char =
            FanyImeVModeInput::IsSelectionLetter(key.wch) ? key.wch : static_cast<WCHAR>(key.keycode);
        const int selection_index =
            has_v_mode_candidates && !command_modifier_down && FanyImeVModeInput::IsSelectionLetter(selection_char)
                ? FanyImeVModeInput::SelectionIndex(selection_char)
                : -1;
        if (selection_index >= 0 &&
            static_cast<std::size_t>(selection_index) < typing::Session().candidate_list().ui.items.size())
        {
            ScopedKeyStage select_v_mode{client_id, activation_epoch, request_id, L"handle-selection"};
            const typing::KeyReply selected =
                ProcessSelectionKey(static_cast<UINT>(selection_char), client_id, activation_epoch, selection_index);
            select_v_mode.Stop();
            return Reply{selected};
        }
        // 中文标点下 Shift+4 打的是 '$'，PunctuationTable 把它映射成 ￥；直接按出全角 ￥ / 半角 ¥ 的键盘也认。
        // TSF 那边两条都走「上屏高亮候选 + 标点」，等的是这里的 CommitExactText。
        const unsigned int wch_code = static_cast<unsigned int>(key.wch);
        const bool currency_key =
            wch_code == static_cast<unsigned int>(L'$') || FanyImeVModeInput::IsCurrencySymbol(wch_code);
        if (!command_modifier_down && currency_key)
        {
            const std::string money = metasequoia::local_modes::v_mode_money_text(input_before_key.substr(1));
            if (!money.empty())
            {
                return Reply{Global::DataFromServerMsgType::CommitExactText, string_to_wstring(money)};
            }
        }
        if (!command_modifier_down && key.keycode == VK_RETURN && has_v_mode_candidates)
        {
            ScopedKeyStage select_v_mode_result{client_id, activation_epoch, request_id, L"handle-selection"};
            const typing::KeyReply selected = ProcessSelectionKey(key.keycode, client_id, activation_epoch, 0);
            select_v_mode_result.Stop();
            return Reply{selected};
        }
    }
    const bool pinyin_commit = FanyImeIpc::IsPinyinCommitKey(key.keycode, key.modifiers) && !input_before_key.empty();
    const bool convert_shuangpin = pinyin_commit &&
                                   typing::Session().Engine()->current_scheme_type() == SchemeType::Shuangpin &&
                                   !typing::Session().english_input_mode() &&
                                   !typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese) &&
                                   !IsSpecialModeCompositionActive(input_before_key);
    if (key.keycode == VK_RETURN && !input_before_key.empty() && !convert_shuangpin &&
        request.settings.enter_learns_english_word)
    {
        std::string english_word;
        // V 模式没有触发标记，按输入串认：回车上屏的 V123 不是要学的英文词。
        const bool shift_letter_special_mode =
            typing::Session().composition().AnyModeEntered() || IsVModeCompositionActive(input_before_key);
        if (FanyImeIpc::ShouldLearnEnteredEnglishWord(typing::Session().english_input_mode(), shift_letter_special_mode,
                                                      chinese_scheme,
                                                      typing::Session().Engine()->is_all_complete_pure_pinyin()))
            english_word = typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese)
                               ? "R" + input_before_key
                               : input_before_key;
        SessionOutlets().learning.EnqueueLearnEnteredEnglishWordTask(english_word);
    }
    if (pinyin_commit)
    {
        const std::string raw = typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese)
                                    ? "R" + input_before_key
                                    : input_before_key;
        const std::string text = FanyImeIpc::EnteredPinyinText(
            raw, convert_shuangpin ? typing::Session().Engine()->get_quanpin() : std::string{}, convert_shuangpin);
        return Reply{Global::DataFromServerMsgType::CommitExactText,
                     string_to_wstring(typing::Session().composition().creating_word.prefix_text + text)};
    }
    if (chinese_scheme && !typing::Session().english_input_mode() && request.settings.radical_mode &&
        input_before_key.empty() && key.keycode == 'U' && key.wch == L'U' && shift_only)
        typing::Session().composition().EnterMode(typing::SpecialMode::Radical);
    if (date_time_scheme && !typing::Session().english_input_mode() && request.settings.date_time_mode &&
        input_before_key.empty() && key.keycode == 'T' && key.wch == L'T' && shift_only)
        typing::Session().composition().EnterMode(typing::SpecialMode::DateTime);
    if (chinese_scheme && !typing::Session().english_input_mode() && request.settings.emoji_mode &&
        input_before_key.empty() && key.keycode == 'E' && key.wch == L'E' && shift_only)
        typing::Session().composition().EnterMode(typing::SpecialMode::Emoji);
    if (chinese_scheme && !typing::Session().english_input_mode() && request.settings.kaomoji_mode &&
        input_before_key.empty() && key.keycode == 'M' && key.wch == L'M' && shift_only)
        typing::Session().composition().EnterMode(typing::SpecialMode::Kaomoji);
    if (chinese_scheme && !typing::Session().english_input_mode() && request.settings.symbol_mode &&
        input_before_key.empty() && key.keycode == 'S' && key.wch == L'S' && shift_only)
        typing::Session().composition().EnterMode(typing::SpecialMode::Symbol);
    // 超级简拼只留给双拼：全拼直接打声母就是简拼，Shift+J 在全拼下按普通大写 J 处理。
    if (shuangpin_scheme && !typing::Session().english_input_mode() && request.settings.jianpin_mode &&
        input_before_key.empty() && key.keycode == 'J' && key.wch == L'J' && shift_only)
        typing::Session().composition().EnterMode(typing::SpecialMode::Jianpin);
    if (chinese_scheme && !typing::Session().english_input_mode() && request.settings.y_mode &&
        input_before_key.empty() && key.keycode == 'Y' && key.wch == L'Y' && shift_only)
        typing::Session().composition().EnterMode(typing::SpecialMode::English);
    const bool reverse_r = scheme == SchemeType::JapaneseRomaji &&
                           (typing::Session().temporary_japanese_policy() & FanyImeTemporaryJapanese::Reverse);
    const bool r_mode_trigger_key = (chinese_scheme || reverse_r) &&
                                    !typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese) &&
                                    !typing::Session().english_input_mode() && request.settings.r_mode &&
                                    input_before_key.empty() && key.keycode == 'R' && key.wch == L'R' && shift_only;
    if (r_mode_trigger_key)
    {
        typing::Session().engine_sessions().EnterTemporary([reverse_r] {
            return CreateTemporaryInputSession(reverse_r ? SchemeType::Quanpin : SchemeType::JapaneseRomaji);
        });
        typing::Session().composition().EnterMode(typing::SpecialMode::TemporaryJapanese);
    }

    if (FanyImeIpc::HasEscapeCreatingWordShape(key.keycode, typing::Session().composition().creating_word.active,
                                               IsUiLessMode(), request.client.composition_restore))
    {
        return HandleCreatingWordEscape(input_before_key);
    }

    if (FanyImeIpc::IsBackendIndependentCompositionResetKey(key.keycode))
    {
        // TSF completes/cancels the composition locally. Keep every backend in
        // lockstep, invalidate async candidates, and do not manufacture a
        // reply for this locally consumed key.
        DismissCandidateWindow();
        ClearState();
        return NoReply{"复位键由 TSF 在本地处理"};
    }

    const typing::KeyKinds kinds =
        typing::ClassifyKey(request, TakeKeySnapshot(typing::Session(), request), arrow_moves_selection);

    // Punctuation needs a synchronous highlighted-candidate response on the TSF pipe.
    // Reply before cloud-query and candidate recomputation work so the TSF-side
    // timeout sentinel keeps its original meaning instead of masking latency here.
    if (kinds.commit_punctuation)
    {
        typing::KeyReply reply{Global::DataFromServerMsgType::Normal};
        const bool has_active_composition =
            typing::Session().Engine() != nullptr && !typing::Session().Engine()->get_pinyin_sequence().empty();
        if (has_active_composition)
        {
            ScopedKeyStage ensure_punct{client_id, activation_epoch, request_id, L"handle-candidates"};
            const bool page_ready = EnsureCandidatePageForComposition(client_id, activation_epoch);
            ensure_punct.Stop();
            // 标点带出的是用户看着的那一页上的高亮候选。
            const auto acting = ActingCandidatePage();
            auto &ui = typing::Session().candidate_list().ui;
            // A stale highlight must not turn a usable page into a rejected
            // commit that repeats as a no-op on every punctuation press.
            const int selected =
                acting.words.empty() ? 0 : std::clamp(acting.selected, 0, static_cast<int>(acting.words.size()) - 1);
            const std::wstring highlighted = FanyImeIpc::HighlightedCandidateText(acting.words, selected);
            if (FanyImeIpc::ShouldRejectPunctuationCommit(has_active_composition, page_ready, highlighted.empty()))
            {
                // TSF would replace the preedit with the punctuation if we sent
                // Normal with an empty candidate string. Leave the composition
                // intact and answer like an out-of-range selection instead. The
                // reply must still go out: a missing reply is read as a transport
                // failure.
                CAND_DIAG_LOGF(L"punctuation-page-missing key={} input_units={} page_units={}",
                               FanyImeDiagnosticKey::Label(key.keycode, L'\0'),
                               typing::Session().Engine()
                                   ? typing::Session().Engine()->get_pinyin_sequence_with_cases().size()
                                   : 0,
                               acting.words.size());
                return Reply{Global::DataFromServerMsgType::OutofRange, L"OutofRange"};
            }
            ui.selected_text = highlighted;

            WordItem highlighted_item;
            const bool highlighted_resolved = acting.Item(selected) != nullptr;
            if (highlighted_resolved)
            {
                highlighted_item = *acting.Item(selected);
            }
            // 首词命中率：标点收尾带上屏候选时也是一次中文候选提交（用户决策 1：只有
            // 「纯标点收尾不带候选」才排除）。真正上屏的那条候选要么是高亮项，要么（高亮
            // 停在「📅日期」入口上时）是本页第一条；is_first 按实际提交的那条算。
            // 日语候选与 ProcessSelectionKey 的 japanese_candidate 门同款排除：日语 UI
            // 模式与 R 模式临时日语解析出的 WordItem scheme 都是 JapaneseRomaji，
            // 标点收尾把它们带出来的路径不经过 ProcessSelectionKey，必须在这里单独
            // 挡住（用户决策 3）。
            int committed_index_in_page = -2;
            WordItem committed_item;
            bool committed_verbatim = false;
            if (highlighted_resolved && metasequoia::local_modes::is_date_time_menu_item(highlighted_item))
            {
                // 「📅日期」入口不是要上屏的字：高亮停在它上面时，标点带出本页首个候选。
                ui.selected_text = FanyImeIpc::HighlightedCandidateText(acting.words, 0);
                // 计数门要看真正上屏的那条（本页第一条），不是高亮的日期入口（DateTime 会被排除）。
                if (const WordItem *first = acting.Item(0))
                {
                    committed_item = *first;
                    committed_index_in_page = 0;
                    committed_verbatim = committed_item.source == CandidateSource::QuickPhrase;
                }
            }
            else if (highlighted_resolved)
            {
                committed_index_in_page = selected;
                committed_item = highlighted_item;
                committed_verbatim = highlighted_item.source == CandidateSource::QuickPhrase;
                if (kinds.word_character_direction != 0)
                {
                    const auto edge = kinds.word_character_direction < 0 ? FanyImeIpc::HanCharacterEdge::First
                                                                         : FanyImeIpc::HanCharacterEdge::Last;
                    const auto character = FanyImeIpc::ExtractHanCharacter(CandidateOutputText(highlighted_item), edge);
                    if (character)
                    {
                        reply.type = Global::DataFromServerMsgType::CommitExactText;
                        ui.selected_text = string_to_wstring(*character);
                        committed_verbatim = false;
                    }
                }
            }
            if (committed_verbatim && request.client.verbatim_candidate)
            {
                // 标点带走的高亮候选是快捷短语时，短语正文保持原样，只转换补上的标点。
                reply.type = Global::DataFromServerMsgType::NormalVerbatim;
            }
            if (committed_index_in_page >= 0 && !typing::Session().english_input_mode() &&
                committed_item.scheme != SchemeType::JapaneseRomaji &&
                MsimeStats::CountsTowardFirstWordSelection(committed_item))
            {
                // 造词途中按标点收尾时，前面各段也要都是首位才算命中（同 ProcessSelectionKey）。
                const auto &creating_word = typing::Session().composition().creating_word;
                const bool prior_segments_first = !creating_word.active || creating_word.all_segments_first;
                const bool original_row_first =
                    !acting.items->empty() && FanyImeIpc::IsOriginalInputCandidate(acting.items->front());
                SessionOutlets().learning.RecordCandidateSelection(
                    prior_segments_first && FanyImeIpc::IsFirstPageFirstBehindOriginalRow(
                                                original_row_first, acting.page_index, committed_index_in_page));
            }
            return Reply{reply};
        }
        else
        {
            if (typing::Session().composition().creating_word.active)
            {
                // The creating word outlived its raw spelling. Answer Normal
                // with no candidate text: TSF prepends its own
                // word_for_creating_word mirror and commits the word plus the
                // punctuation, then this reply's ClearState closes both sides.
                return Reply{Global::DataFromServerMsgType::Normal, std::wstring{}};
            }
            else
            {
                // Pure punctuation with no composition: the TSF handles it
                // locally and does not read a reply, so do not leave a dead
                // frame in the reply pipe.
                ClearState();
            }
        }
        return NoReply{"没有组合的纯标点由 TSF 在本地处理"};
    }

    /* 先处理一下通用的按键，包括所有可能的按键，如普通的拼音字符按键、空格、Tab
     * 等等，然后再在下面处理其中的特殊的按键 */
    bool composition_restored = false;
    // The client arms its Backspace reply hold from its own creating-word mirror,
    // which mirrors the state before this key. Capture that shape here so the
    // reply below can still answer a Backspace that ends the word (the post-key
    // shape is gone by then, and the hold would otherwise burn its full timeout).
    bool retreat_backspace_shape_before_key = false;
    // 前缀重算让所有编辑键（含字母/Delete）都需要协商结果；段操作（Ctrl+Backspace /
    // Ctrl+方向）的键位与修饰键条件仍由各自的 chord 判定把守，这里放宽键位限制不影
    // 响它们。
    const bool client_supports_restore = kinds.composition_edit && request.client.composition_restore;
    const bool r_mode_prefix_backspace =
        typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese) && key.keycode == VK_BACK &&
        input_before_key.empty() && typing::Session().composition().selection_history.empty();
    if (r_mode_prefix_backspace)
    {
        ClearState();
    }
    else if (kinds.composition_edit && !r_mode_trigger_key)
    {
        retreat_backspace_shape_before_key =
            key.keycode == VK_BACK &&
            FanyImeIpc::HasRetreatBackspaceShape(typing::Session().composition().creating_word.active, IsUiLessMode(),
                                                 client_supports_restore);
        ScopedKeyStage engine_edit{client_id, activation_epoch, request_id, L"handle-engine"};
        ApplyCompositionEditKey(request, key.keycode, key.wch, key.modifiers, client_supports_restore,
                                composition_restored);
        // 横排候选左右键移的是光标：TSF 不再自己移，等 CompositionRestored 里的光标（原地不动也要回这一帧）。
        if (horizontal_arrow_key)
        {
            composition_restored = true;
        }
    }
    else if (kinds.forward_to_engine)
    {
        ScopedKeyStage engine_forward{client_id, activation_epoch, request_id, L"handle-engine"};
        typing::Session().Engine()->handle_key(key.keycode, key.modifiers, key.wch);
    }
    typing::Session().composition().ApplyReadout(ReadCompositionEngine(), CurrentCompositionContext());

    // 五笔四码唯一自动上屏：敲满四码且码表只给一个候选时，直接走与空格完全相同的提交路径，
    // 用户不必再按一次空格。判定只发生在字母键插入之后（上面的 ApplyCompositionEditKey）：
    // 退格、方向键、composition_restored 等路径都不会到这里，所以「打满第四键就上屏」只有
    // 这一个入口。开关默认开；关掉后组合停在四码上等用户选。两个开关作用在不同的按键上：
    // 本分支只看第四键（落键前 raw 是 3 码），下面的顶字分支只看第五键，第四键上不会互相影响。
    const bool letter_key = key.keycode >= 'A' && key.keycode <= 'Z';
    if (!typing::Session().english_input_mode() && letter_key &&
        FanyImeIpc::ShouldAutoCommitCompleteWubiCode(GetConfiguredWubiFourCodeAutoCommit(),
                                                     typing::Session().Engine()->wubi_unique_four_code(),
                                                     typing::Session().composition().creating_word.active))
    {
        // 候选页是异步发布的：此刻 ui.items / ui.page_words 可能还停在第 3 码那一拍，而提交
        // 路径读的正是这两份数据。先按当前组合同步重建一次，否则会把上一拍的候选上屏。
        // forced_index_in_page = 0 让结算不进入渲染等待（与鼠标点击同类），自动上屏的语义
        // 是「这个码只有一个候选」，必须显式取 0 而不是跟随页内选择。
        ScopedKeyStage prepare_auto_commit{client_id, activation_epoch, request_id, L"handle-candidates"};
        PrepareCandidateList(client_id, activation_epoch);
        prepare_auto_commit.Stop();
        typing::Session().candidate_list().ui.select_first_on_page();
        ScopedKeyStage select_auto_commit{client_id, activation_epoch, request_id, L"handle-selection"};
        const typing::KeyReply selected =
            ProcessSelectionKey(VK_SPACE, client_id, activation_epoch, /*forced_index_in_page=*/0,
                                /*count_first_word=*/false, /*resolve_live_page=*/true);
        select_auto_commit.Stop();
        ScopedKeyStage push_auto_commit{client_id, activation_epoch, request_id, L"handle-worker-push"};
        if (selected.type == Global::DataFromServerMsgType::Normal)
        {
            // 真上屏只能靠 worker 管道推送：字母键在默认 raw 预编辑样式下不读请求-回复管道，
            // 回一帧 Normal 既不会上屏，还会被 TSF 当成「不属于本次请求」的帧缓存起来，
            // 而本函数返回前 Server 已经清掉组合，两边就此分叉。推送携带消费的 4 个字符，
            // TSF 裁自己的缓冲；快打时用户已多敲的字母因此不会被旧快照覆盖。
            if (SessionOutlets().reply.SendToTsfWorkerThreadClientViaNamedpipe(
                    client_id, activation_epoch,
                    Global::DataFromServerMsgTypeToTsfWorkerThread::CommitCandidateAndContinue,
                    BuildWubiCommitAndContinuePayload(typing::Session().candidate_list().ui.selected_text)))
            {
                ClearState();
                // 推送同样会引来 HideCandidateWnd；用户若已抢敲下一个字母，那时服务端组合
                // 就是这个字母，不能被这次 Hide 清掉。
                top_commit_hides.Note(client_id, activation_epoch, GetTickCount64());
            }
        }
        push_auto_commit.Stop();
        // UILess 与 pinyin 预编辑样式会为字母键等一帧回复（上限 50ms）：给它们一帧免得空等；
        // raw 样式不读回复，塞一帧反而变成死帧。
        if (IsUiLessMode() || GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Pinyin)
        {
            return Reply{selected};
        }
        return NoReply{"raw 预编辑样式不读字母键的回复"};
    }

    // 真顶字：完整四码（不论是否唯一）之后再敲一个字母时，先上屏该码的首选候选，再把这个字母
    // 留作下一次组合的开头——用户已经在打下一个字，字母绝不能丢。这条路径有自己的开关，
    // 与上面的自动上屏开关互相独立。开关关闭只在混输开启时生效：字母并入混输串，两端一致。
    // 混输关闭时引擎会把码裁回四位，Server 丢掉这个字母而 raw 预编辑样式的 TSF 已经显示了它，
    // 两边就此分叉，所以这时仍走顶字。判定复用同一份引擎事实，
    // 但不要求唯一；上屏取候选 0（首选），不进入 30ms 渲染等待。
    if (!typing::Session().english_input_mode() && letter_key && raw_length_before_key == kWubiCompleteCodeLength &&
        caret_before_key == raw_length_before_key &&
        FanyImeIpc::ShouldCommitCompleteWubiCodeOnNextKey(
            GetConfiguredWubiFifthCodeTopCommit(), GetConfiguredWubiMixedPinyin(),
            typing::Session().Engine()->wubi_four_code_is_complete(), /*key_is_letter=*/true, /*caret_at_end=*/true,
            typing::Session().composition().creating_word.active))
    {
        ScopedKeyStage prepare_top_commit{client_id, activation_epoch, request_id, L"handle-candidates"};
        PrepareCandidateList(client_id, activation_epoch);
        prepare_top_commit.Stop();
        typing::Session().candidate_list().ui.select_first_on_page();
        ScopedKeyStage select_top_commit{client_id, activation_epoch, request_id, L"handle-selection"};
        const typing::KeyReply selected =
            ProcessSelectionKey(VK_SPACE, client_id, activation_epoch, /*forced_index_in_page=*/0,
                                /*count_first_word=*/true, /*resolve_live_page=*/true);
        select_top_commit.Stop();
        const std::wstring committed_text = typing::Session().candidate_list().ui.selected_text;

        // 用刚敲下的这个字母重建服务端组合。ProcessSelectionKey 已经把引擎与组合清空，这里
        // 把字母写回去；引擎此刻的 raw 仍是被裁回的四码，所以必须显式设置而不是继续追加。
        // 大小写照 ApplyCompositionEditKey 的同一套规则取，保持 preedit 与用户敲键一致。
        const std::string next_raw(1, typing::CompositionLetter(key.keycode, key.wch));
        typing::Session().composition().clear_creating_word();
        typing::Session().composition().selection_history.clear();
        typing::Session().Engine()->set_pinyin_sequence(next_raw);
        typing::Session().Engine()->set_pinyin_sequence_with_cases(next_raw);
        ScopedKeyStage recompute_top_commit{client_id, activation_epoch, request_id, L"handle-engine"};
        typing::Session().Engine()->recompute_candidates();
        recompute_top_commit.Stop();
        typing::Session().composition().raw_input_with_cases =
            typing::Session().Engine()->get_pinyin_sequence_with_cases();
        typing::Session().composition().segmented_pinyin =
            typing::Session().Engine()->get_pinyin_segmentation_with_cases();
        SyncShuangpinPreeditForms();
        typing::Session().composition().caret_position = typing::Session().composition().raw_input_with_cases.size();
        ScopedKeyStage prepare_rebuild_top_commit{client_id, activation_epoch, request_id, L"handle-candidates"};
        PrepareCandidateList(client_id, activation_epoch);
        prepare_rebuild_top_commit.Stop();
        // 组合被提交时 TSF 会送 HideCandidateWnd 把候选窗藏起来；顶字重建的新组合必须
        // 显式把窗口再请出来，否则后续整词的候选（xyyf 的统计）用户永远看不到。
        RequestShowCandidateWindow();

        // 推送与用户下一个按键是两条独立路径：TSF 裁的是它自己那一刻的缓冲，所以「服务端说
        // 消费 4 个、TSF 手里已经有 5 个」时，第 5 个自然留下来继续组词。服务端的组合也正好
        // 是同一批多出来的字母，两边都从同一条按键流派生，不会错位。不要 ClearState：重建的
        // 组合正是下一次按键要用的状态。
        ScopedKeyStage push_top_commit{client_id, activation_epoch, request_id, L"handle-worker-push"};
        if (selected.type == Global::DataFromServerMsgType::Normal)
        {
            // 推送会让 DLL 结束旧组合，TSF 随之发来 HideCandidateWnd；标记本客户端的余码
            // 组合仍然存活，HideCandidate 处理器据此跳过 ClearState。推送失败就不会有这次 Hide，
            // 也就不记账。
            if (SessionOutlets().reply.SendToTsfWorkerThreadClientViaNamedpipe(
                    client_id, activation_epoch,
                    Global::DataFromServerMsgTypeToTsfWorkerThread::CommitCandidateAndContinue,
                    BuildWubiCommitAndContinuePayload(committed_text)))
            {
                top_commit_hides.Note(client_id, activation_epoch, GetTickCount64());
            }
        }
        push_top_commit.Stop();
        // UILess 与 pinyin 预编辑样式会为字母键等一帧回复（上限 50ms）。这里绝不能回 Normal
        // （SendCurrentDataToClient 会 ClearState，把刚重建的组合再清掉），只能回渲染帧。
        if (IsUiLessMode())
        {
            return UiLessPage{};
        }
        if (GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Pinyin)
        {
            return Reply{Global::DataFromServerMsgType::Preedit, GetTsfPreedit()};
        }
        return NoReply{"raw 预编辑样式不读字母键的回复"};
    }

    //
    // 先判断要不要触发云联想
    // 判断依据：
    //  - 拼音序列长度是偶数
    //  - 最后一个字符不是大写字母
    //
    // Paging / selection must not bump async generations or re-apply cached
    // cloud/AI results (that previously reset page_index and re-cached duplicates).
    const bool suppress_async_lookup = kinds.paging || kinds.selection;

    const auto cloud_query_state = typing::Session().Engine()->get_cloud_query_state();
    if (!typing::Session().english_input_mode() && !suppress_async_lookup &&
        !IsSpecialModeCompositionActive(typing::Session().Engine()->get_pinyin_sequence_with_cases()) &&
        cloud_query_state.should_query)
    {
        ScopedKeyStage cloud_query{client_id, activation_epoch, request_id, L"handle-async-query"};
        UpdateCloudInput(cloud_query_state.query_text, client_id, activation_epoch);
    }

    const bool ai_eligible =
        !typing::Session().english_input_mode() &&
        !IsSpecialModeCompositionActive(typing::Session().Engine()->get_pinyin_sequence_with_cases()) &&
        (typing::Session().Engine()->current_scheme_type() == SchemeType::Quanpin ||
         typing::Session().Engine()->current_scheme_type() == SchemeType::Shuangpin) &&
        typing::Session().Engine()->is_all_complete_pure_pinyin() &&
        !typing::Session().Engine()->has_active_helpcode() && !typing::Session().composition().creating_word.active;
    if (!suppress_async_lookup)
    {
        ScopedKeyStage ai_query{client_id, activation_epoch, request_id, L"handle-async-query"};
        UpdateAiInput(ai_eligible ? typing::Session().Engine()->get_pinyin_segmentation() : std::string{}, client_id,
                      activation_epoch);
    }

    // The shape the key leaves behind: a Backspace that keeps the creating word
    // alive still owes the client's hold a frame even when nothing was restored
    // (a plain deletion behind the edit lock, or a no-op).
    const bool retreat_backspace_shape_after_key =
        key.keycode == VK_BACK &&
        FanyImeIpc::HasRetreatBackspaceShape(typing::Session().composition().creating_word.active, IsUiLessMode(),
                                             client_supports_restore);

    // 翻页键触发辅助码：打了标记的字母和退格 TSF 不自己改缓冲，等这一帧照着重建。进了辅助码、回到翻页时的页，
    // 还是照常插入或删一个字符，都回同一种帧，候选随它重建（回到那一页时由 restored_selection_highlight 定位）。
    const bool paging_helpcode_reply = typing::Session().paging_helpcode_request() && client_supports_restore &&
                                       !IsUiLessMode() &&
                                       ((key.keycode >= 'A' && key.keycode <= 'Z') || key.keycode == VK_BACK);

    const auto publish_caret_move = [client_id, activation_epoch, request_id, client_supports_restore] {
        // R2/R4：前缀重算生效时光标移动会改变候选内容——前缀为空则收起候选窗，
        // 其余（含移回串尾）一律从引擎重读重建页面。移回串尾时引擎已按整串重算，
        // 但页面 items 还是旧前缀候选，只刷新页面会让那批旧候选参与结算（真机回归：
        // ni'hao'ya 右移回串尾后空格只上屏「你好」+「ya」）。整串解码（未启用或未协商）
        // 维持只刷新页面的现状（R7/AC8 零差异）。
        const std::string caret_raw = typing::Session().Engine()->get_pinyin_sequence_with_cases();
        const std::size_t prefix_end = typing::Session().Engine()->prefix_end();
        const bool caret_resegmentation = FanyImeIpc::ShouldResegmentCompositionByCaret(
            client_supports_restore, IsUiLessMode(), typing::Session().english_input_mode(),
            IsSpecialModeCompositionActive(caret_raw));
        switch (FanyImeIpc::ResolveCaretArrowCandidatePublish(caret_resegmentation, prefix_end, caret_raw.size()))
        {
        case FanyImeIpc::CaretArrowCandidatePublish::Hide:
            HideCandidateWindowAndDropItems();
            break;
        case FanyImeIpc::CaretArrowCandidatePublish::RebuildFromEngine:
            // 窗口可能因之前的前缀为空状态被收起（单音节后缀从 caret=0 右移两次），
            // 必须显式请求显示；PrepareCandidateList 末尾自带 RefreshCandidatePageUi(false)。
            {
                ScopedKeyStage prepare_arrow_rebuild{client_id, activation_epoch, request_id, L"handle-candidates"};
                PrepareCandidateList(client_id, activation_epoch);
            }
            RequestShowCandidateWindow();
            break;
        case FanyImeIpc::CaretArrowCandidatePublish::RefreshPageOnly: {
            ScopedKeyStage refresh_arrow_page{client_id, activation_epoch, request_id, L"handle-candidates"};
            RefreshCandidatePageUi(true);
        }
        break;
        }
    };
    std::optional<KeyOutcome> edit_frame;

    //
    // 普通的拼音字符，发送 preedit 到 TSF 端
    //
    if (paging_helpcode_reply ||
        (typing::Session().japanese_candidate_key() && kinds.japanese_long_vowel && client_supports_restore))
    {
        edit_frame = Reply{Global::DataFromServerMsgType::CompositionRestored,
                           BuildCreateWordPipePayload(typing::Session().composition().raw_input_with_cases,
                                                      typing::Session().composition().creating_word.prefix_text,
                                                      typing::Session().composition().caret_position),
                           [client_id, activation_epoch, request_id] {
                               ScopedKeyStage publish_paging_helpcode{client_id, activation_epoch, request_id,
                                                                      L"handle-candidates"};
                               PublishRestoredCompositionCandidates(client_id, activation_epoch);
                           }};
    }
    else if (FanyImeIpc::ShouldSendCompositionReply(
                 key.keycode >= 'A' && key.keycode <= 'Z', kinds.manual_pinyin_separator, kinds.microsoft_shuangpin_ing,
                 kinds.japanese_long_vowel, kinds.date_time_input || kinds.v_mode_input))
    {
        const auto show_window_after_bracket = [client_id, activation_epoch, request_id, letter_committed_bracket] {
            if (!letter_committed_bracket)
            {
                return;
            }
            // TSF ends the bracket's composition and hides the window; the new composition needs it back.
            if (!IsUiLessMode())
            {
                ScopedKeyStage prepare_next_letter{client_id, activation_epoch, request_id, L"handle-candidates"};
                PrepareCandidateList(client_id, activation_epoch);
            }
            RequestShowCandidateWindow();
        };
        if (IsUiLessMode())
        {
            ScopedKeyStage prepare_reply_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
            PrepareCandidateList(client_id, activation_epoch);
            prepare_reply_uiless.Stop();
            edit_frame = UiLessPage{show_window_after_bracket};
        }
        else if (typing::CarriesPreedit(GlobalSettings::getTsfPreeditStyle(),
                                        typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese),
                                        typing::Session().Engine()->current_scheme_type() == SchemeType::Quanpin))
        {
            edit_frame = Reply{Global::DataFromServerMsgType::Preedit, GetTsfPreedit(), show_window_after_bracket};
        }
        else
        {
            show_window_after_bracket();
        }
    }
    else if (key.keycode == VK_BACK || key.keycode == VK_DELETE || composition_restored)
    {
        if (IsUiLessMode())
        {
            if (typing::Session().Engine()->get_pinyin_sequence().empty())
            {
                ClearState();
                edit_frame = Reply{Global::DataFromServerMsgType::UiLessComposition, L"\t"};
            }
            else
            {
                ScopedKeyStage prepare_backspace_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
                PrepareCandidateList(client_id, activation_epoch);
                prepare_backspace_uiless.Stop();
                edit_frame = UiLessPage{};
            }
        }
        else if (FanyImeIpc::ShouldAnswerRetreatBackspace(composition_restored, retreat_backspace_shape_before_key,
                                                          retreat_backspace_shape_after_key))
        {
            // Unlike an ordinary deletion, the retraction and the unit caret
            // jump are not mirrored by TSF on its own: for a deletion TSF
            // rebuilds its keystroke buffer from this payload, and for a jump
            // it applies the caret field. It must therefore be sent in both
            // preedit styles, and the trailing caret field pins the
            // authoritative caret.
            //
            // Every Backspace the client may be holding for gets this frame --
            // retreat, plain character deletion behind the edit lock, or a
            // no-op behind an empty history: the DLL arms its hold from the
            // creating-word mirror it saw before the key (word_for_creating_word),
            // and without this frame the default raw preedit style would send no
            // reply at all, burning the hold's full 50 ms timeout. The pre-key
            // shape keeps that promise for the Backspace that deletes the last
            // raw character and ends the word: the post-key shape is gone by
            // then, while the client is still holding. The payload then
            // describes the state the key left behind -- restored, unchanged, or
            // one character shorter when the caret deletion in
            // ApplyCompositionEditKey ran -- which is what the hold applies in
            // every outcome. The candidate page follows it below.
            edit_frame = Reply{
                Global::DataFromServerMsgType::CompositionRestored,
                BuildCreateWordPipePayload(typing::Session().composition().raw_input_with_cases,
                                           typing::Session().composition().creating_word.prefix_text,
                                           typing::Session().composition().caret_position),
                [client_id, activation_epoch, request_id, is_caret_move = kinds.caret_move, publish_caret_move] {
                    {
                        ScopedKeyStage publish_restored{client_id, activation_epoch, request_id, L"handle-candidates"};
                        PublishRestoredCompositionCandidates(client_id, activation_epoch);
                    }
                    if (is_caret_move)
                    {
                        publish_caret_move();
                    }
                }};
        }
        else if (GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Pinyin)
        {
            if (!typing::Session().Engine()->get_pinyin_sequence().empty())
            {
                edit_frame = Reply{Global::DataFromServerMsgType::Preedit, GetTsfPreedit()};
            }
        }
    }
    else if (IsUiLessMode() && kinds.composition_edit && !kinds.caret_move && key.keycode != VK_BACK)
    {
        ScopedKeyStage prepare_edit_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
        PrepareCandidateList(client_id, activation_epoch);
        prepare_edit_uiless.Stop();
        edit_frame = UiLessPage{};
    }
    if (edit_frame)
    {
        return std::move(*edit_frame);
    }

    //
    // 在以下情况下，TSF 端会请求候选字符串
    //  - 空格，会上屏第一个候选项
    //  - 数字，会上屏相应序号对应的候选项
    //
    // 空格和数字键可能会触发造词，如果数字键上屏的汉字字符串所对应的拼音比实际的拼音要短的话，
    // 那么，就可能会触发造词事件，那么，就要适时改变候选框的状态
    //
    /* VK_SPACE, Digits (T-mode digits that extend a date/time are input) */
    if (key.keycode == VK_SPACE ||
        (!kinds.date_time_input && !kinds.v_mode_input && FanyImeIpc::IsCandidateDigitKey(key.keycode)))
    {
        ScopedKeyStage select_space_digit{client_id, activation_epoch, request_id, L"handle-selection"};
        const typing::KeyReply selected = ProcessSelectionKey(key.keycode, client_id, activation_epoch);
        select_space_digit.Stop();
        return Reply{selected};
    }
    else if (kinds.caret_move)
    {
        if (IsUiLessMode())
        {
            ScopedKeyStage prepare_arrow_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
            PrepareCandidateList(client_id, activation_epoch);
            prepare_arrow_uiless.Stop();
            return UiLessPage{};
        }
        publish_caret_move();
        return NoReply{"移光标由 TSF 自己完成"};
    }
    else if ((typing::IsCandidateNavigationKey(request, TakeKeySnapshot(typing::Session(), request)) ||
              arrow_moves_selection) &&
             !kinds.v_mode_input)
    {
        auto &ui = typing::Session().candidate_list().ui;
        UINT result = Global::DataFromServerMsgType::NavigationIgnored;
        bool refresh = false;

        const auto move_page = [&](int offset, UINT response_type) {
            result = response_type;
            // Keyboard paging keeps the in-page selection where it is; the wheel
            // path in WorkerThread is the one that restarts it at the top.
            ScopedKeyStage move_page_nav{client_id, activation_epoch, request_id, L"handle-candidates"};
            if (MoveCandidatePage(offset) != PageMoveResult::Unchanged)
            {
                if (offset > 0 && typing::Session().japanese_candidate_key() && key.keycode == VK_OEM_PLUS)
                    typing::Session().composition().japanese_minus_guard = true;
                refresh = true;
            }
        };
        const auto move_selection = [&](int offset, UINT response_type) {
            result = response_type;
            // 要在下面的扩展之前标记：扩展得按「已开始选词」只追加，不能重排已显示的候选。
            ui.begin_selection();
            if (offset > 0 && (ui.is_selection_at_last_candidate() ||
                               (ui.is_selection_at_current_page_end() && ui.is_next_page_partial_last_page())))
            {
                ScopedKeyStage expand_nav{client_id, activation_epoch, request_id, L"handle-candidates"};
                ExpandCandidatesKeepingPagePosition();
            }
            if (ui.move_selection(offset))
            {
                refresh = true;
            }
        };

        const bool shift_down = (key.modifiers & 0b00000001u) != 0;
        // Shift+- / Shift+= append the ASCII symbol to the raw spelling. The key
        // stays claimed by the IME, so the reply has to rebuild the composition;
        // MoveCandidatePage would otherwise swallow it as a page turn. Hosts that
        // cannot apply the frame fall through to the ordinary paging path.
        if (request.settings.paging_minus_equal &&
            FanyImeIpc::IsShiftedPagingSymbolKey(key.keycode, key.wch, key.modifiers))
        {
            if (auto appended = AppendLiteralToComposition(request, key.wch, client_id, activation_epoch))
            {
                return std::move(*appended);
            }
        }
        if (key.keycode == VK_OEM_MINUS && request.settings.paging_minus_equal)
        {
            move_page(-1, Global::DataFromServerMsgType::MovePagePrevious);
        }
        else if (key.keycode == VK_OEM_PLUS && request.settings.paging_minus_equal)
        {
            move_page(1, Global::DataFromServerMsgType::MovePageNext);
        }
        else if (key.keycode == VK_OEM_COMMA && request.settings.paging_comma_period)
        {
            move_page(-1, Global::DataFromServerMsgType::MovePagePrevious);
        }
        else if (key.keycode == VK_OEM_PERIOD && request.settings.paging_comma_period)
        {
            move_page(1, Global::DataFromServerMsgType::MovePageNext);
        }
        else if (key.keycode == VK_OEM_4 && request.settings.paging_brackets)
        {
            move_page(-1, Global::DataFromServerMsgType::MovePagePrevious);
        }
        else if (key.keycode == VK_OEM_6 && request.settings.paging_brackets)
        {
            move_page(1, Global::DataFromServerMsgType::MovePageNext);
        }
        else if (key.keycode == VK_TAB && request.settings.paging_tab)
        {
            move_page(shift_down ? -1 : 1, shift_down ? Global::DataFromServerMsgType::MovePagePrevious
                                                      : Global::DataFromServerMsgType::MovePageNext);
        }
        else if (key.keycode == VK_PRIOR && request.settings.paging_page_up_down)
        {
            move_page(-1, Global::DataFromServerMsgType::MovePagePrevious);
        }
        else if (key.keycode == VK_NEXT && request.settings.paging_page_up_down)
        {
            move_page(1, Global::DataFromServerMsgType::MovePageNext);
        }
        else if (arrow_moves_selection)
        {
            if (key.keycode == VK_LEFT)
            {
                move_selection(-1, Global::DataFromServerMsgType::MoveSelectionPrevious);
            }
            else
            {
                move_selection(1, Global::DataFromServerMsgType::MoveSelectionNext);
            }
        }
        else if (request.settings.candidate_arrow_navigation && (key.keycode == VK_UP || key.keycode == VK_DOWN))
        {
            if (key.keycode == VK_UP)
            {
                move_selection(-1, Global::DataFromServerMsgType::MoveSelectionPrevious);
            }
            else
            {
                move_selection(1, Global::DataFromServerMsgType::MoveSelectionNext);
            }
        }

        // 翻页键触发辅助码：开着的翻页键记下此刻的输入串，之后的字母进不进辅助码看输入串还是不是这一串、当前在不在
        // 第一页（见 PagingHelpcodeRewrite）。翻回第一页不用清：那时页码就把它挡住了，再往后翻又能接着用。
        if ((result == Global::DataFromServerMsgType::MovePageNext ||
             result == Global::DataFromServerMsgType::MovePagePrevious) &&
            IsConfiguredPagingHelpcodeKey(key.keycode) && !typing::Session().english_input_mode() &&
            typing::Session().Engine() != nullptr)
        {
            typing::Session().composition().paging_helpcode_armed_raw =
                typing::Session().Engine()->get_pinyin_sequence_with_cases();
        }

        if (IsUiLessMode())
        {
            if (refresh)
            {
                ScopedKeyStage refresh_nav_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
                RefreshCandidatePageUi(false);
            }
            else
            {
                ScopedKeyStage ensure_nav_uiless{client_id, activation_epoch, request_id, L"handle-candidates"};
                EnsureCandidatePageReady();
            }
            // Prefer selection index in page for host-drawn lists.
            if (!ui.page_words.empty())
            {
                ui.selected_index_in_page =
                    std::clamp(ui.selected_index_in_page, 0, static_cast<int>(ui.page_words.size()) - 1);
            }
            return UiLessPage{};
        }
        return Reply{result, std::nullopt, [client_id, activation_epoch, request_id, refresh] {
                         if (refresh)
                         {
                             ScopedKeyStage refresh_nav{client_id, activation_epoch, request_id, L"handle-candidates"};
                             RefreshCandidatePageUi(true);
                         }
                     }};
    }
    return NoReply{"其余的键 TSF 不等回复"};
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
    Answer(ProcessImeKey(packet, client_id, activation_epoch, request_id, top_commit_hides), client_id,
           activation_epoch, request_id);
}
} // namespace FanyNamedPipe
