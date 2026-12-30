#include "ipc/event_listener_internal.h"
#include "engine/contracts/jis_kana.h"
#include "engine/japanese/romaji_converter.h"
#include "ipc/input_key_policy.h"
#include "ipc/key_behaviors.h"
#include "typing/key_rules.h"
#include "utils/common_utils.h"

#include <algorithm>

using namespace event_listener_detail;

namespace FanyNamedPipe
{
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
void PublishRestoredCompositionCandidates(uint64_t client_id, uint64_t activation_epoch, typing::TypingSession &session)
{
    // One-shot: consume it even when this outcome hides instead of rebuilding, so
    // a position recorded on a page that no longer exists cannot leak into a
    // later frame.
    const typing::RestoredSelectionHighlight restored_highlight =
        session.composition().take_restored_selection_highlight();
    if (session.composition().raw_input_with_cases.empty())
    {
        HideCandidateWindowAndDropItems();
        return;
    }
    if (FanyImeIpc::IsCaretPrefixEmpty(session.Engine()->prefix_end(),
                                       session.Engine()->get_pinyin_sequence_with_cases().size()))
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
            session.Engine()->get_pinyin_sequence_with_cases(), session.Engine()->prefix_end());
        auto &ui = session.candidate_list().ui;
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

// A physical key may replace the previous kana. Return the resulting composition and
// raw caret together so editing and selection use the same spelling on both ends.
KeyOutcome Perform(const typing::EditKana &meaning, const typing::KeyRequest &request, const KeyOrigin &origin,
                   typing::TypingSession &session)
{
    const uint64_t client_id = origin.client_id;
    const uint64_t activation_epoch = origin.activation_epoch;
    const typing::KeyEvent &key = meaning.input;
    const bool jis = meaning.jis;
    auto &state = session.composition();
    auto raw = session.Engine()->get_pinyin_sequence_with_cases();
    const size_t marker = session.composition().InMode(typing::SpecialMode::TemporaryJapanese) ? 1 : 0;
    size_t caret = (std::min)(raw.size(), state.caret_position > marker ? state.caret_position - marker : 0);
    if (meaning.retraction)
    {
        state.caret_position = caret;
        ApplyCompositionChange(*meaning.retraction, request, session, true);
        raw = session.Engine()->get_pinyin_sequence_with_cases();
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
        const bool edited = raw != session.Engine()->get_pinyin_sequence_with_cases();
        if (edited)
        {
            if (meaning.counts_as_typing)
                state.note_raw_inserted();
            session.Engine()->set_pinyin_sequence(raw);
            session.Engine()->set_pinyin_sequence_with_cases(raw);
            session.Engine()->recompute_candidates();
        }
        if ((!edited || caret < raw.size()) && !IsUiLessMode())
        {
            session.Engine()->set_caret(caret < raw.size() ? std::optional<size_t>(caret) : std::nullopt);
            session.Engine()->recompute_candidates();
        }
    }
    state.japanese_romaji = true;
    state.japanese_kana = jis;
    state.temporary_japanese = session.composition().InMode(typing::SpecialMode::TemporaryJapanese);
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
                 [client_id, activation_epoch, &session] {
                     PublishRestoredCompositionCandidates(client_id, activation_epoch, session);
                 }};
}

KeyOutcome Perform(const typing::StartBracketList &meaning, const typing::KeyRequest &, const KeyOrigin &origin,
                   typing::TypingSession &session)
{
    const uint64_t client_id = origin.client_id;
    const uint64_t activation_epoch = origin.activation_epoch;
    const std::string raw(1, meaning.bracket);
    session.composition().EnterJapaneseBracket(raw.front());
    if (session.Engine())
    {
        // The Roman scheme strips punctuation from a raw spelling. Keep an
        // allowed one-character sentinel in the engine for page identity and
        // candidate expansion, while the TSF payload and composition state
        // still describe the real bracket the user pressed.
        session.Engine()->set_pinyin_sequence("q");
        session.Engine()->set_pinyin_sequence_with_cases("q");
        session.Engine()->set_caret(std::nullopt);
        session.Engine()->recompute_candidates();
    }
    auto &composition = session.composition();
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
        [client_id, activation_epoch, &session] {
            PublishRestoredCompositionCandidates(client_id, activation_epoch, session);
        }};
}

KeyOutcome Perform(const typing::ConvertJapaneseScript &meaning, const typing::KeyRequest &, const KeyOrigin &origin,
                   typing::TypingSession &session)
{
    const uint64_t client_id = origin.client_id;
    const uint64_t activation_epoch = origin.activation_epoch;
    auto &composition = session.composition();
    std::string reading = composition.japanese_script_reading;
    if (reading.empty())
    {
        reading = session.Engine()->get_pinyin_sequence_with_cases();
    }
    else
    {
        // 转换结果后面又接着打了一段罗马音：按原读音加后缀一起重新转换。
        reading += session.Engine()->get_pinyin_sequence_with_cases();
    }
    const std::wstring converted = japanese::ScriptTextFromRomaji(reading, meaning.keycode);
    if (converted.empty())
    {
        return Reply{Global::DataFromServerMsgType::OutofRange, L"OutofRange"};
    }

    // 转换结果作为“已选前缀”留在组合里：TSF 与候选窗都按 selected word 显示它，
    // 原始拼音清空，按回车时由 TSF 把显示的转换结果上屏（Server 随 HideCandidateWnd 清状态）。
    // 撤回记录只留一条、消费的是整段读音：退格回到转换前的罗马音，而不是丢掉整个组合。
    composition.creating_word.clear();
    composition.japanese_script_reading.clear();
    composition.selection_history.clear();
    composition.push_selection_snapshot(reading);
    composition.japanese_script_reading = reading;
    // word / output_text 也要写上：后面接着选候选时前缀按它们重新拼，只写 prefix_text 会丢掉转换结果。
    // 转换结果不是词典词，不参与简繁的整词写法。
    const std::string converted_text = wstring_to_string(converted);
    composition.creating_word.active = true;
    composition.creating_word.word = converted_text;
    composition.creating_word.output_text = converted_text;
    composition.creating_word.prefix_text = converted_text;
    composition.creating_word.all_first_spellings = false;
    composition.raw_input_with_cases.clear();
    composition.segmented_pinyin.clear();
    composition.caret_position = 0;
    composition.restored_selection_highlight = {};
    session.Engine()->set_pinyin_sequence("");
    session.Engine()->set_pinyin_sequence_with_cases("");
    session.Engine()->set_caret(std::nullopt);
    session.Engine()->recompute_candidates();
    return Reply{Global::DataFromServerMsgType::CompositionRestored,
                 FanyImeCreatingWord::Format({L"", converted, converted, std::nullopt}),
                 [client_id, activation_epoch, &session] {
                     PublishRestoredCompositionCandidates(client_id, activation_epoch, session);
                 }};
}

void NormalizeRModeCaret(SettleScope &scope)
{
    --scope.session.composition().caret_position;
}
} // namespace FanyNamedPipe
