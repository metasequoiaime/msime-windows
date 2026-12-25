#pragma once

#include "typing/key_event.h"

#include <string>
#include <variant>

namespace typing
{
struct SwitchLanguage
{
    bool ime_enabled;
    bool japanese;
    bool direct;
};

struct ToggleEnglish
{
    bool enable;
};

struct ToggleCharacterSet
{
    bool enabled;
};

struct LookUpHighlighted
{
};

struct CommitGloss
{
    int index_in_page;
};

struct EditKana
{
    KeyEvent input;
    bool jis;
    bool retract_selection;
    bool counts_as_typing;
};

struct StartBracketList
{
    char bracket;
};

struct CommitText
{
    std::wstring text;
};

struct CommitHighlighted
{
    WCHAR kana_punctuation;
    bool page_ready;
};

struct Decline
{
    UINT reply_type;
    bool disarm_japanese_minus_guard = false;
};

struct RemainingPath
{
    bool horizontal_arrow_key;
    bool arrow_moves_selection;
    bool letter_committed_bracket;
};

using KeyMeaning = std::variant<SwitchLanguage, ToggleEnglish, ToggleCharacterSet, LookUpHighlighted, CommitGloss,
                                EditKana, StartBracketList, CommitText, CommitHighlighted, Decline, RemainingPath>;
} // namespace typing
