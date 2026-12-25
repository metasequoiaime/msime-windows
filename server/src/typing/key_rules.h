#pragma once

#include "typing/key_meaning.h"
#include "typing/key_request.h"
#include "typing/key_snapshot.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace typing
{
// key_rules_japanese.cpp
bool IsJapaneseInputMode(const KeyRequest &request, const KeySnapshot &snapshot);
std::wstring JapaneseScriptText(std::string_view raw, UINT key);
bool JapaneseKeyTurnsPage(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsJapaneseLongVowelKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsJapaneseDisabledPagingKey(const KeyRequest &request, const KeySnapshot &snapshot);
std::optional<KeyMeaning> InterpretJapaneseSpecialKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool PreparesJapaneseCandidatePage(const KeyRequest &request, const KeySnapshot &snapshot);
std::optional<KeyMeaning> InterpretJapaneseCandidateKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool NormalizesRModeCaret(const KeyRequest &request, const KeySnapshot &snapshot);

// key_rules.cpp
std::optional<KeyMeaning> InterpretSwitchKey(const KeyRequest &request, const KeySnapshot &snapshot);
std::optional<KeyMeaning> InterpretLookupKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsHorizontalArrowKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool ArrowMovesSelection(const KeyRequest &request, const KeySnapshot &snapshot);
bool LeavesSubPage(const KeyRequest &request, const KeySnapshot &snapshot);
bool DropsBracketList(const KeyRequest &request, const KeySnapshot &snapshot);
KeyMeaning InterpretRemainingPath(const KeyRequest &request, const KeySnapshot &snapshot);
char CompositionLetter(UINT keycode, WCHAR wch);
bool IsCandidateNavigationKeycode(UINT keycode);
bool IsCandidateNavigationKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsPagingKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsSelectionKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsManualPinyinSeparatorKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsMicrosoftShuangpinIngKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsDirectHelpcodeSlashKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsDateTimeInputKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsVModeInputKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsMidSentenceHelpcodeMarkerKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsEndHelpcodeMarkerKey(const KeyRequest &request, const KeySnapshot &snapshot);
std::optional<std::string> PagingHelpcodeRewrite(const KeyRequest &request, const KeySnapshot &snapshot);

std::size_t ClassificationCaret(const KeySnapshot &snapshot);
bool AsksDirectHelpcodeSlash(const KeyRequest &request, const KeySnapshot &snapshot);
bool AsksMidSentenceHelpcodeMarker(const KeyRequest &request, const KeySnapshot &snapshot);
bool AsksEndHelpcodeMarker(const KeyRequest &request, const KeySnapshot &snapshot);
bool AsksDirectHelpcodeEndTriggerPrefix(const KeyRequest &request, const KeySnapshot &snapshot);
bool AsksPagingHelpcodePrefix(const KeyRequest &request, const KeySnapshot &snapshot);

struct KeyKinds
{
    bool paging = false;
    bool selection = false;
    bool caret_move = false;
    bool composition_edit = false;
    bool commit_punctuation = false;
    bool forward_to_engine = false;
    int word_character_direction = 0;
    bool manual_pinyin_separator = false;
    bool microsoft_shuangpin_ing = false;
    bool japanese_long_vowel = false;
    bool date_time_input = false;
    bool v_mode_input = false;
};

KeyKinds ClassifyKey(const KeyRequest &request, const KeySnapshot &snapshot, bool arrow_moves_selection);
} // namespace typing
