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

enum class CaretTarget
{
    Previous,
    Next,
    Start,
    End,
};

struct TypeLetter
{
    char value;
};

struct InsertChar
{
    char value;
};

struct RewriteEndTrigger
{
    std::string raw;
};

struct MoveCaret
{
    CaretTarget to;
    bool by_unit = false;
};

struct EraseBackward
{
    bool by_unit = false;
    bool japanese = false;
};

struct EraseForward
{
};

using CompositionChange =
    std::variant<TypeLetter, InsertChar, RewriteEndTrigger, MoveCaret, EraseBackward, EraseForward>;

struct SymbolInput
{
    CompositionChange change;
    bool skips_preedit_reply = false;
};

struct EditKana
{
    KeyEvent input;
    bool jis;
    std::optional<EraseBackward> retraction;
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

struct ConvertJapaneseScript
{
    UINT keycode;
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

struct Edit
{
    enum class Kind
    {
        Change,
        DropTemporaryPrefix,
        EnterTemporaryJapanese,
    };
    Kind kind = Kind::Change;
    CompositionChange change;
    std::optional<SpecialMode> enter;
    bool reverse_input = false;
    bool arrow_moves_caret = false;
    bool lookup = true;
    bool restores_frame = false;
    bool skips_preedit_reply = false;
    bool bracket_committed = false;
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
    bool reads_back = true;
    bool highlight_expands = true;
};

struct AppendSymbol
{
    WCHAR symbol;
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
                                EditKana, StartBracketList, CommitText, ConvertJapaneseScript, CommitHighlighted,
                                Decline, CommitPunctuation, CommitZhuyin, SelectZhuyin, FeedZhuyin, Select, Edit,
                                AppendSymbol, Browse, CancelCreatingWord, ResetComposition, ForwardToEngine>;
} // namespace typing
