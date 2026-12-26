// 按键处理：解码与准备、取快照、次序表、组合编辑（光标/退格/插入）、五笔顶字，以及 HandleImeKey 出口。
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

// 快照只放值。引擎的形状查询只在这颗键用得到时才问；翻页辅助码那一问会让引擎重读配置，只有组合编辑插字前问。
typing::KeySnapshot TakeKeySnapshot(const typing::TypingSession &session, const typing::KeyRequest &request,
                                    bool ask_paging_helpcode = false, const typing::KeyProgress &progress = {})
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

} // namespace

namespace FanyNamedPipe
{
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
} // namespace FanyNamedPipe

namespace
{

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
