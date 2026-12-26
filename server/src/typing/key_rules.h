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
std::wstring JapaneseScriptText(std::string_view raw, UINT key);
std::optional<KeyMeaning> InterpretJapaneseSpecialKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool PreparesJapaneseCandidatePage(const KeyRequest &request, const KeySnapshot &snapshot);
std::optional<KeyMeaning> InterpretJapaneseCandidateKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool NormalizesRModeCaret(const KeyRequest &request, const KeySnapshot &snapshot);

// key_rules.cpp
std::optional<KeyMeaning> InterpretSwitchKey(const KeyRequest &request, const KeySnapshot &snapshot);
std::optional<KeyMeaning> InterpretLookupKey(const KeyRequest &request, const KeySnapshot &snapshot);
bool LeavesSubPage(const KeyRequest &request, const KeySnapshot &snapshot);
bool DropsBracketList(const KeyRequest &request, const KeySnapshot &snapshot);
std::optional<KeyMeaning> InterpretVModeKey(const KeyRequest &request, const KeySnapshot &snapshot);
std::optional<KeyMeaning> InterpretEnterKey(const KeyRequest &request, const KeySnapshot &snapshot);
std::optional<KeyMeaning> InterpretSpecialModeKey(const KeyRequest &request, const KeySnapshot &snapshot);
std::optional<KeyMeaning> InterpretCancelKey(const KeyRequest &request, const KeySnapshot &snapshot);
std::optional<KeyMeaning> InterpretPunctuationKey(const KeyRequest &request, const KeySnapshot &snapshot);
std::optional<KeyMeaning> InterpretSelectionKey(const KeyRequest &request, const KeySnapshot &snapshot);
std::optional<KeyMeaning> InterpretEditKey(const KeyRequest &request, const KeySnapshot &snapshot);
std::optional<KeyMeaning> InterpretBrowseKey(const KeyRequest &request, const KeySnapshot &snapshot);
KeyMeaning InterpretForwardedKey(const KeyRequest &request, const KeySnapshot &snapshot);
char CompositionLetter(UINT keycode, WCHAR wch);
std::optional<std::string> PagingHelpcodeRewrite(const KeyRequest &request, const KeySnapshot &snapshot);
std::optional<CompositionChange> TypedKeyChange(const KeyRequest &request, const KeySnapshot &snapshot);

// key_rules_zhuyin.cpp
std::optional<KeyMeaning> InterpretZhuyinKey(const KeyRequest &request, const KeySnapshot &snapshot);
} // namespace typing
