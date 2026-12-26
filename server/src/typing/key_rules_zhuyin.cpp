#include "typing/key_rules.h"

#include "engine/contracts/zhuyin_key_policy.h"

#include <windows.h>

namespace typing
{
// 注音（大千標準鍵盤）獨立按鍵流：共用 engine/contracts/zhuyin_key_policy.h 規則，
// 區分主鍵盤 0-9 與小鍵盤、Enter 送出轉換後繁體中文而非原始 ASCII、Space 作為一聲／開候選清單。
// 候選列表開合狀態隨同步回執（Preedit / CompositionRestored / UiLessComposition）下發，消除跨管道競態；
// 本區塊內所有按鍵（含 PassThrough）一律明確結束，絕不落回拼音的规则。
std::optional<KeyMeaning> InterpretZhuyinKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    if (snapshot.english_input_mode || !snapshot.has_engine || snapshot.scheme != SchemeType::Zhuyin)
    {
        return std::nullopt;
    }
    const KeyEvent &key = request.key;
    const UINT raw_keycode = request.raw_keycode;
    const bool was_composing = !snapshot.raw.empty();
    const bool was_list_open = snapshot.zhuyin_list_open;
    const FanyImeZhuyin::KeyContext context{
        /*zhuyin_active=*/true,
        was_composing,
        was_list_open,
        snapshot.caps_lock_on,
        static_cast<uint32_t>(key.modifiers),
    };
    const auto action = FanyImeZhuyin::ClassifyKey(raw_keycode, static_cast<uint32_t>(key.wch), context);
    const KeyEvent raw_key{raw_keycode, key.wch, key.modifiers};

    if (action == FanyImeZhuyin::KeyAction::CommitEnter)
    {
        return CommitZhuyin{KeyEvent{VK_RETURN, key.wch, key.modifiers}, true, was_composing};
    }
    if (action == FanyImeZhuyin::KeyAction::ShiftPunctuation)
    {
        return CommitZhuyin{raw_key, false, was_composing};
    }
    if (action == FanyImeZhuyin::KeyAction::NavigateList && was_list_open)
    {
        const bool shift_down = (key.modifiers & FanyImeZhuyin::kModShift) != 0;
        const auto browse = [](CandidateMove move, int offset, UINT reply_type) {
            Browse list{move, offset, reply_type};
            list.reads_back = list.highlight_expands = list.timed = false;
            return list;
        };
        if (raw_keycode == VK_UP)
            return browse(CandidateMove::Highlight, -1, FanyImeReplyType::MoveSelectionPrevious);
        if (raw_keycode == VK_DOWN)
            return browse(CandidateMove::Highlight, 1, FanyImeReplyType::MoveSelectionNext);
        if (raw_keycode == VK_PRIOR || (raw_keycode == VK_TAB && shift_down))
            return browse(CandidateMove::Page, -1, FanyImeReplyType::MovePagePrevious);
        if (raw_keycode == VK_NEXT || raw_keycode == VK_TAB)
            return browse(CandidateMove::Page, 1, FanyImeReplyType::MovePageNext);
        return browse(CandidateMove::None, 0, FanyImeReplyType::NavigationIgnored);
    }
    if (action == FanyImeZhuyin::KeyAction::SelectByNumber && was_list_open)
    {
        std::optional<int> slot;
        if (raw_keycode >= '1' && raw_keycode <= '9')
            slot = static_cast<int>(raw_keycode - '1');
        else if (raw_keycode >= VK_NUMPAD1 && raw_keycode <= VK_NUMPAD9)
            slot = static_cast<int>(raw_keycode - VK_NUMPAD1);
        return SelectZhuyin{slot};
    }
    if (action == FanyImeZhuyin::KeyAction::Input || action == FanyImeZhuyin::KeyAction::ToneOrSpace ||
        action == FanyImeZhuyin::KeyAction::OpenList || action == FanyImeZhuyin::KeyAction::Backspace ||
        action == FanyImeZhuyin::KeyAction::Escape)
    {
        return FeedZhuyin{raw_key, was_list_open, action == FanyImeZhuyin::KeyAction::Input};
    }
    // Hold, PassThrough, and a select/navigate key that arrived after the list already closed: the
    // composition does not change. TSF only sends keys it claimed, and it may be waiting for this
    // reply (its view of the list can lag by one key), so always answer with the unchanged state --
    // that also resyncs TSF if it thought a composition or list was open. Never fall through to
    // the Pinyin key path.
    return FeedZhuyin{std::nullopt, was_list_open, false};
}
} // namespace typing
