#pragma once

#include "typing/key_request.h"
#include "typing/key_snapshot.h"

#include <cstddef>

namespace typing
{
bool IsJapaneseInputMode(const KeyRequest &request, const KeySnapshot &snapshot);
bool JapaneseKeyTurnsPage(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsJapaneseLongVowelKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsJapaneseDisabledPagingKey(const KeyRequest &request, const KeySnapshot &snapshot);
std::size_t ClassificationCaret(const KeySnapshot &snapshot);
bool IsManualPinyinSeparatorKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsMicrosoftShuangpinIngKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsMicrosoftShuangpinIngKeyAtTypingCaret(const KeyRequest &request, const KeySnapshot &snapshot);
bool AsksDirectHelpcodeSlash(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsDirectHelpcodeSlashKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsDateTimeInputKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsVModeInputKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool AsksMidSentenceHelpcodeMarker(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsMidSentenceHelpcodeMarkerKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool AsksEndHelpcodeMarker(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsEndHelpcodeMarkerKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool AsksDirectHelpcodeEndTriggerPrefix(const KeyRequest &request, const KeySnapshot &snapshot);
bool AsksPagingHelpcodePrefix(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsSelectionKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsPagingKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsCandidateNavigationKeycode(UINT keycode);
bool IsCandidateNavigationKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool IsHorizontalArrowKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool ArrowMovesSelection(const KeyRequest &request, const KeySnapshot &snapshot);
bool ConvertsShuangpinOnEnter(const KeyRequest &request, const KeySnapshot &snapshot);
bool LearnsEnteredWord(const KeyRequest &request, const KeySnapshot &snapshot);
} // namespace typing
