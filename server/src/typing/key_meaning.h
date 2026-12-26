#pragma once

#include "typing/composition.h"
#include "typing/key_event.h"

#include <cstddef>
#include <optional>
#include <string>
#include <variant>

namespace typing
{
// 消费数就是五笔完整码的字母数（engine/schemes/wubi_scheme.h 的 kMaxCodeLength）。
inline constexpr std::size_t kWubiCompleteCodeLength = 4;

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
    UINT reply_type = FanyImeReplyType::CommitExactText;
    std::optional<std::string> learn_word;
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

struct CommitPunctuation
{
    int character_direction;
    bool count_first_word;
};

struct CommitZhuyin
{
    KeyEvent input;
    bool enter;
    bool composing;
};

struct SelectZhuyin
{
    std::optional<int> slot;
};

struct FeedZhuyin
{
    std::optional<KeyEvent> input;
    bool list_open;
    bool preedit_reply;
};

struct Select
{
    UINT keycode;
    int index_in_page = -1;
    bool read_back = true;
};

struct KeystrokeTail
{
    std::optional<char> wubi_letter;
    bool at_wubi_code_end = false;
    bool lookup = true;
    bool restores_frame = false;
    bool sends_preedit = false;
    bool edits = false;
    bool caret_move = false;
    bool backspace = false;
    bool deletes = false;
    bool bracket_committed = false;
};

struct Edit
{
    enum class Kind
    {
        Key,
        DropTemporaryPrefix,
        EnterTemporaryJapanese,
    };
    Kind kind = Kind::Key;
    std::optional<SpecialMode> enter;
    bool reverse_input = false;
    bool arrow_moves_caret = false;
    KeystrokeTail tail;
};

enum class CandidateMove
{
    None,
    Page,
    Highlight,
};

struct Browse
{
    CandidateMove move = CandidateMove::None;
    int offset = 0;
    UINT reply_type = FanyImeReplyType::NavigationIgnored;
    bool forward_to_engine = false;
    bool arms_minus_guard = false;
    bool arms_paging_helpcode = false;
};

struct AppendSymbol
{
    WCHAR symbol;
    Browse otherwise;
};

struct BrowseZhuyinList
{
    CandidateMove move;
    int offset;
    UINT reply_type;
};

struct CancelCreatingWord
{
    bool keep_word;
};

struct ResetComposition
{
    bool dismiss_window;
};

struct ForwardToEngine
{
    std::optional<std::string> learn_word;
};

using KeyMeaning = std::variant<SwitchLanguage, ToggleEnglish, ToggleCharacterSet, LookUpHighlighted, CommitGloss,
                                EditKana, StartBracketList, CommitText, CommitHighlighted, Decline, CommitPunctuation,
                                CommitZhuyin, SelectZhuyin, FeedZhuyin, Select, Edit, AppendSymbol, Browse,
                                BrowseZhuyinList, CancelCreatingWord, ResetComposition, ForwardToEngine>;
} // namespace typing
