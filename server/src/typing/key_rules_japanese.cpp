#include "typing/key_rules.h"

#include "engine/contracts/japanese_bracket_candidates.h"
#include "engine/contracts/jis_kana.h"
#include "engine/japanese/romaji_converter.h"
#include "ipc/input_key_policy.h"
#include "typing/key_predicates.h"
#include "utils/common_utils.h"

#include <windows.h>

namespace typing
{

std::wstring JapaneseScriptText(std::string_view raw, UINT key)
{
    return japanese::ScriptTextFromRomaji(raw, key);
}

std::optional<KeyMeaning> InterpretJapaneseSpecialKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    const KeyEvent &key = request.key;
    const std::string &display = snapshot.display_raw;
    const bool jis_request = request.japanese_kana_key && request.client.japanese_kana_layout;
    const bool unit_request = request.japanese_unit_edit_key && request.client.japanese_unit_editing;
    if ((unit_request || jis_request) &&
        (!IsJapaneseInputMode(request, snapshot) || snapshot.english_input_mode || !snapshot.has_engine ||
         (unit_request && !FanyImeTemporaryJapanese::RouteRomajiUnitEdit(
                              request.settings.japanese_input_mode, snapshot.temporary_japanese_policy, display.data(),
                              display.size(), snapshot.caret, key.keycode, key.wch, key.modifiers))))
    {
        return Decline{FanyImeReplyType::NavigationIgnored};
    }
    if (unit_request || (jis_request && !japanese::JisMark(key.wch)))
    {
        if (key.keycode == VK_RETURN)
        {
            return CommitText{JapaneseScriptText(snapshot.raw, VK_F6)};
        }
        std::optional<EraseBackward> retraction;
        if (key.keycode == VK_BACK && snapshot.has_selection_history)
            retraction = EraseBackward{false, IsJapaneseInputMode(request, snapshot)};
        return EditKana{key, jis_request, retraction, !japanese::JisEditKey(key.keycode)};
    }
    if (FanyImeTemporaryJapanese::IsScriptKey(key.keycode) && request.client.japanese_script_keys)
    {
        if (!snapshot.english_input_mode && snapshot.has_engine)
        {
            const bool selected_prefix = snapshot.creating_word_active && !snapshot.creating_word_prefix.empty();
            // Full Japanese mode keeps the converted text as a composition with
            // its reading stored, so F6-F9 can convert again and Enter decides
            // when to commit. Temporary R-mode keeps its existing commit.
            if (request.settings.japanese_input_mode && request.client.japanese_script_composition)
            {
                if (!snapshot.japanese_script_reading.empty())
                {
                    if (FanyImeTemporaryJapanese::RouteScriptKey(true, true, snapshot.temporary_japanese_policy,
                                                                 display.data(), display.size(), key.keycode,
                                                                 key.modifiers, /*has_selected_prefix=*/true))
                    {
                        return ConvertJapaneseScript{key.keycode};
                    }
                }
                else if (!snapshot.creating_word_active &&
                         FanyImeTemporaryJapanese::RouteScriptKey(true, true, snapshot.temporary_japanese_policy,
                                                                  display.data(), display.size(), key.keycode,
                                                                  key.modifiers))
                {
                    return ConvertJapaneseScript{key.keycode};
                }
            }
            if (FanyImeTemporaryJapanese::RouteScriptKey(true, request.settings.japanese_input_mode,
                                                         snapshot.temporary_japanese_policy, display.data(),
                                                         display.size(), key.keycode, key.modifiers, selected_prefix))
            {
                const auto suffix = JapaneseScriptText(snapshot.raw, key.keycode);
                if (!suffix.empty())
                {
                    return CommitText{string_to_wstring(snapshot.creating_word_prefix) + suffix};
                }
            }
        }
        return Decline{FanyImeReplyType::OutofRange};
    }
    const bool standalone_mark = (request.japanese_mark || (jis_request && japanese::JisMark(key.wch))) &&
                                 FanyImeTemporaryJapanese::RouteStandaloneMark(
                                     request.settings.japanese_input_mode, snapshot.temporary_japanese_policy,
                                     display.data(), display.size(), key.keycode, key.wch, key.modifiers);
    if (standalone_mark)
    {
        const bool ascii_punctuation = request.client.ascii_punctuation;
        if (display.empty() && !snapshot.creating_word_active && request.settings.japanese_romaji_schema &&
            FanyImeJapaneseBrackets::ShouldStartCandidates(request.settings.japanese_bracket_candidates,
                                                           request.client.japanese_bracket_candidates,
                                                           ascii_punctuation, key.wch))
        {
            return StartBracketList{static_cast<char>(key.wch)};
        }
        return CommitText{
            std::wstring(1, ascii_punctuation ? key.wch : FanyImeTemporaryJapanese::JapaneseMark(key.wch))};
    }
    return std::nullopt;
}

// Navigation, including PageDown/Tab, can overtake the host's ShowCandidate
// notification. Resolve this key against the page for the current spelling.
bool PreparesJapaneseCandidatePage(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return snapshot.japanese_candidate_key ||
           (IsJapaneseInputMode(request, snapshot) && IsCandidateNavigationKey(request, snapshot) &&
            snapshot.has_pinyin_sequence);
}

std::optional<KeyMeaning> InterpretJapaneseCandidateKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    const KeyEvent &key = request.key;
    if (!snapshot.japanese_candidate_key)
    {
        return std::nullopt;
    }
    if (snapshot.progress.japanese_page_ready && request.settings.paging_minus_equal && key.keycode == VK_OEM_MINUS &&
        key.wch == L'-' && snapshot.page_index == 0 && snapshot.japanese_minus_guard)
    {
        return Decline{FanyImeReplyType::NavigationIgnored, true};
    }
    WCHAR punctuation = FanyImeTemporaryJapanese::CandidatePunctuation(key.keycode, key.wch);
    // ASCII punctuation keeps the typed character, as in Chinese mode.
    if (punctuation && request.client.ascii_punctuation && key.wch >= 0x21 && key.wch <= 0x7e)
        punctuation = key.wch;
    if (punctuation && !JapaneseKeyTurnsPage(request, snapshot) &&
        !FanyImeIpc::JapaneseCommaPeriodTurnsPage(snapshot.japanese_candidate_key,
                                                  request.settings.japanese_comma_period_paging, key.keycode))
    {
        return CommitHighlighted{punctuation, snapshot.progress.japanese_page_ready};
    }
    return std::nullopt;
}

// The published preedit has one extra display-only prefix. Normalize
// the caret before every R-mode key, including paging and selection.
bool NormalizesRModeCaret(const KeyRequest &, const KeySnapshot &snapshot)
{
    return snapshot.temporary_japanese_mode && !snapshot.display_raw.empty() && snapshot.display_raw.front() == 'R' &&
           snapshot.caret > 0;
}
} // namespace typing
