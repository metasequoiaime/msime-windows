#include "typing/key_predicates.h"

#include "engine/contracts/date_time_input.h"
#include "engine/contracts/direct_helpcode.h"
#include "engine/contracts/mid_sentence_helpcode.h"
#include "engine/local_modes/v_mode_query.h"
#include "ipc/input_key_policy.h"

#include <windows.h>

#include <algorithm>

namespace typing
{
namespace
{
bool IsMicrosoftShuangpinIngKeyAt(const KeyRequest &request, const KeySnapshot &snapshot, std::size_t caret)
{
    if (request.key.keycode != VK_OEM_1 || request.key.wch != L';' || !request.settings.shuangpin_semicolon_final ||
        !snapshot.has_engine || snapshot.scheme != SchemeType::Shuangpin)
    {
        return false;
    }

    // 直接辅助码的辅码会打乱奇偶，改成只看前一个键是不是字母；TSF 按同一条规则吃键。
    if (request.settings.shuangpin_direct_helpcode)
    {
        return FanyImeDirectHelpcode::AcceptsSemicolonFinalAt(snapshot.raw.data(), snapshot.raw.size(), caret);
    }
    // 句中辅助码或末尾辅助码的大写触发生效时大写段不算这一节的键，末尾段同样不算；都没有时就是原来「最后一个 '
    // 之后数奇偶」。TSF 同规则。
    return FanyImeMidSentenceHelpcode::AcceptsSemicolonFinalAt(
        snapshot.raw.data(), snapshot.raw.size(), caret,
        {request.settings.mid_sentence_helpcode_uppercase, request.settings.end_helpcode_uppercase});
}

bool IsHelpcodeGuideKey(const KeyRequest &request)
{
    return (request.key.keycode == VK_OEM_3 && request.key.wch == L'`') ||
           (request.key.keycode == VK_OEM_1 && request.key.wch == L';');
}
} // namespace

// Match TSF classification, including the negotiated temporary R-mode policy.
bool IsJapaneseInputMode(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return FanyImeTemporaryJapanese::IsMode(request.settings.japanese_input_mode, snapshot.temporary_japanese_policy,
                                            snapshot.display_raw.data(), snapshot.display_raw.size());
}

bool JapaneseKeyTurnsPage(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return FanyImeTemporaryJapanese::CandidateKeyTurnsPage(
        snapshot.japanese_candidate_key, request.settings.paging_minus_equal, request.key.keycode, request.key.wch,
        snapshot.page_index, request.settings.paging_brackets);
}

// 日语模式下第一页的 '-' 不翻页，而是长音符（ー）的输入键。空编码时也要起头组合，
// 候选框第一项是长音符 ー、第二项是普通连字符 '-'（见日语候选提供者）。
bool IsJapaneseLongVowelKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return !JapaneseKeyTurnsPage(request, snapshot) &&
           FanyImeIpc::ResolveJapaneseKeyRoute(IsJapaneseInputMode(request, snapshot), request.key.keycode,
                                               request.key.wch, request.key.modifiers, snapshot.has_engine)
               .long_vowel;
}

// 未协商的客户端仍按旧规则处理。
bool IsJapaneseDisabledPagingKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return !JapaneseKeyTurnsPage(request, snapshot) &&
           FanyImeIpc::ResolveJapaneseKeyRoute(IsJapaneseInputMode(request, snapshot), request.key.keycode,
                                               request.key.wch, request.key.modifiers, snapshot.has_engine)
               .suppress_paging;
}

std::size_t ClassificationCaret(const KeySnapshot &snapshot)
{
    return snapshot.display_raw != snapshot.raw && snapshot.caret == 0
               ? snapshot.raw.size()
               : (std::min)(snapshot.caret, snapshot.raw.size());
}

bool IsManualPinyinSeparatorKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return request.key.keycode == VK_OEM_7 && request.key.wch == L'\'' && snapshot.has_engine &&
           snapshot.scheme != SchemeType::Wubi && (snapshot.has_pinyin_sequence || snapshot.temporary_japanese_mode);
}

bool IsMicrosoftShuangpinIngKeyAtTypingCaret(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return IsMicrosoftShuangpinIngKeyAt(request, snapshot, ClassificationCaret(snapshot));
}

bool IsMicrosoftShuangpinIngKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return IsMicrosoftShuangpinIngKeyAt(request, snapshot, (std::min)(snapshot.caret, snapshot.raw.size()));
}

// 双拼直接辅助码四码后的 /：光标前是「两键音节 + 两位辅码」的形状时它是编码键而不是标点。TSF 按同一条
// 形状规则（FanyImeDirectHelpcode::AcceptsSlashAt）预判吃键，光标按 IsMidSentenceHelpcodeMarkerKey 同样的
// 方式算。
bool AsksDirectHelpcodeSlash(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return request.key.keycode == VK_OEM_2 && request.key.wch == L'/' && !snapshot.english_input_mode &&
           snapshot.has_engine;
}

bool IsDirectHelpcodeSlashKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return AsksDirectHelpcodeSlash(request, snapshot) && snapshot.accepts_direct_helpcode_slash;
}

// Shift+T 指定日期时间的数字、/ 和 :：插入后 T 后面那一串还能接成某种日期时间形状时它是编码键，否则数字
// 仍是选词键、/ 和 : 仍是标点；Shift+数字的字符不是数字，始终选词。日期时间模式关着时，开头的 / 和 : 与中间留空的段
// 都仍是标点，规则见 FanyImeDateTimeInput::AcceptsAt。TSF 按同一个值（DateTimeModeChanged）预判吃键，两边的输入串才
// 不会分叉。小键盘数字到这里时已经归一成主键盘数字（NormalizeNumpadDigitKey），TSF 同样收它。光标按
// IsDirectHelpcodeSlashKey 同样的方式算。
bool IsDateTimeInputKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    const UINT keycode = request.key.keycode;
    const WCHAR wch = request.key.wch;
    const bool digit = keycode >= '0' && keycode <= '9' && wch >= L'0' && wch <= L'9';
    const bool slash = keycode == VK_OEM_2 && wch == L'/';
    const bool colon = keycode == VK_OEM_1 && wch == L':';
    if ((!digit && !slash && !colon) || !snapshot.has_engine)
    {
        return false;
    }
    return FanyImeDateTimeInput::AcceptsAt(snapshot.raw.data(), snapshot.raw.size(), ClassificationCaret(snapshot),
                                           static_cast<char>(wch), request.settings.date_time_input);
}

// V 模式的数字和 . + - * / ( )：插入后仍是一段 V 模式输入时是编码键，不再选词、翻页或当标点。只看字符不看
// 键位，主键盘和小键盘一样；出 ! 这类符号的 Shift+数字仍是普通标点，不再是选词键（选词改用字母）。TSF 按同一条规则
// （FanyImeVModeInput::AcceptsAt）和同一个 Trigger（VModeChanged）预判吃键。光标按 IsDirectHelpcodeSlashKey
// 同样的方式算。
bool IsVModeInputKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    if (request.key.wch > 0x7f || !snapshot.has_engine)
    {
        return false;
    }
    return FanyImeVModeInput::AcceptsAt(snapshot.raw.data(), snapshot.raw.size(), ClassificationCaret(snapshot),
                                        static_cast<char>(request.key.wch), request.settings.v_mode_trigger);
}

// 句中辅助码的触发键（反引号或分号，按设置里勾选的）：开关开着、双拼，且光标前这一节能接一段时，
// 它是编码键而不是标点，输入串里一律记成反引号。光标可以在句中（用箭头移回去补辅助码）。TSF 端按
// 同一条形状规则（FanyImeMidSentenceHelpcode::AcceptsMarkerAt）预判吃键，光标也按
// ApplyCompositionChange 插字时的同一个位置算。分号先让给 ing 韵母（IsMicrosoftShuangpinIngKey），
// 两侧判断顺序一致。
bool AsksMidSentenceHelpcodeMarker(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return IsHelpcodeGuideKey(request) && request.settings.mid_sentence_helpcode_trigger &&
           !snapshot.english_input_mode && snapshot.has_engine &&
           !(request.key.wch == L';' && IsMicrosoftShuangpinIngKeyAt(request, snapshot, ClassificationCaret(snapshot)));
}

bool IsMidSentenceHelpcodeMarkerKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return AsksMidSentenceHelpcodeMarker(request, snapshot) && snapshot.accepts_mid_sentence_helpcode_marker;
}

// 双拼末尾辅助码（间接）的触发键（反引号或分号，按设置里勾选的、且没被句中辅助码占着的）：开关开着、
// 关着直接触发、双拼，且光标在输入串末尾、前面是一个个完整音节时，它是编码键而不是标点，输入串里一律
// 记成 FanyImeMidSentenceHelpcode::kEndMarker。TSF 按同一条形状规则（AcceptsEndMarkerAt）预判吃键；
// 分号同样先让给 ing 韵母。
bool AsksEndHelpcodeMarker(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return IsHelpcodeGuideKey(request) && request.settings.end_helpcode_trigger && !snapshot.english_input_mode &&
           snapshot.has_engine &&
           !(request.key.wch == L';' && IsMicrosoftShuangpinIngKeyAt(request, snapshot, ClassificationCaret(snapshot)));
}

bool IsEndHelpcodeMarkerKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return AsksEndHelpcodeMarker(request, snapshot) && snapshot.accepts_end_helpcode_marker;
}

// 直接辅助码下用引导键（末尾辅助码设置里勾了的反引号、分号）进入末尾辅助码：TSF 把输入末尾形状合适的引导键、
// 以及删掉它留下的末尾段开头的退格打上
// FanyImePipeFlags::DirectHelpcodeEndTriggerRewrite 交过来，并且一定会读这次的回复。是否这样处理以标记为准，
// 不再按配置和形状重算：配置刚改、TSF 还没收到新状态时，两边仍按同一个约定走。
//
// 这颗引导键真的要改写输入串：TSF 打了标记，且直接辅助码的切分里每个音节都是「完整双拼 + 0~2 个辅码」，引擎返回
// 去掉辅码后的纯双拼。改写不了时引导键照旧当标点（上屏高亮候选 + 标点），TSF 等的回帧就是那一帧。
bool AsksDirectHelpcodeEndTriggerPrefix(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return request.direct_end_trigger_rewrite && request.client.composition_restore && IsHelpcodeGuideKey(request) &&
           !snapshot.english_input_mode && snapshot.has_engine && !snapshot.ui_less &&
           !IsJapaneseInputMode(request, snapshot);
}

// 翻页键触发辅助码（engine/contracts/paging_helpcode.h）：TSF 给翻页后紧跟的字母、以及删一段短末尾段的退格打上
// FanyImePipeFlags::PagingHelpcodeRewrite 交过来，并且一定会读这次的回复（CompositionRestored）。
//
// 这颗字母要不要进辅助码：TSF 打了标记；按下开着的翻页键之后输入串没再变过（没再敲、没选词、没撤回）；当前不在
// 第一页；光标在末尾；会话认为前面的输入合适（见 engine paging_helpcode_prefix）。
bool AsksPagingHelpcodePrefix(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return request.paging_helpcode_rewrite && request.key.keycode >= 'A' && request.key.keycode <= 'Z' &&
           !snapshot.english_input_mode && snapshot.has_engine && !snapshot.ui_less &&
           !IsJapaneseInputMode(request, snapshot) && !snapshot.sub_page_active &&
           !snapshot.paging_helpcode_armed_raw.empty() && snapshot.paging_helpcode_armed_raw == snapshot.raw &&
           snapshot.caret == snapshot.raw.size() && snapshot.page_index > 0;
}

bool IsSelectionKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    if (request.key.keycode == VK_SPACE)
        return true;
    if (FanyImeIpc::IsCandidateDigitKey(request.key.keycode))
    {
        // T 模式指定日期时间：接得上的数字是编码键；V 模式里的数字也是；设成输入数字的小键盘同样是。
        return !request.numpad_digit_input && !IsDateTimeInputKey(request, snapshot) &&
               !IsVModeInputKey(request, snapshot);
    }
    return false;
}

bool IsPagingKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    if (IsJapaneseDisabledPagingKey(request, snapshot))
    {
        return false;
    }
    const UINT keycode = request.key.keycode;
    return keycode == VK_OEM_MINUS || keycode == VK_OEM_PLUS || keycode == VK_TAB || keycode == VK_PRIOR ||
           keycode == VK_NEXT || keycode == VK_LEFT || keycode == VK_RIGHT || keycode == VK_UP || keycode == VK_DOWN ||
           ((keycode == VK_OEM_COMMA || keycode == VK_OEM_PERIOD) && request.settings.paging_comma_period) ||
           ((keycode == VK_OEM_4 || keycode == VK_OEM_6) && request.settings.paging_brackets);
}

bool IsCandidateNavigationKeycode(UINT keycode)
{
    return keycode == VK_OEM_MINUS || keycode == VK_OEM_PLUS || keycode == VK_OEM_COMMA || keycode == VK_OEM_PERIOD ||
           keycode == VK_OEM_4 || keycode == VK_OEM_6 || keycode == VK_TAB || keycode == VK_PRIOR ||
           keycode == VK_NEXT || keycode == VK_UP || keycode == VK_DOWN;
}

bool IsCandidateNavigationKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return !IsJapaneseDisabledPagingKey(request, snapshot) && IsCandidateNavigationKeycode(request.key.keycode);
}

bool IsHorizontalArrowKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return request.horizontal_arrow && (request.key.keycode == VK_LEFT || request.key.keycode == VK_RIGHT) &&
           (request.key.modifiers & 0b00000111u) == 0 && !snapshot.ui_less && request.client.composition_restore;
}

// 横排候选的左右键在这里决定是移高亮还是移光标（规则见 ShouldArrowMoveCandidateSelection）。要在 NormalizeRModeCaret
// 把光标换回引擎坐标之前判断：此刻光标和 raw_input_with_cases 都还是含 R 前缀的显示坐标，串尾的含义一致。
bool ArrowMovesSelection(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return IsHorizontalArrowKey(request, snapshot) &&
           FanyImeIpc::ShouldArrowMoveCandidateSelection(request.key.keycode,
                                                         snapshot.caret >= snapshot.display_raw.size(),
                                                         snapshot.highlighted_index, snapshot.item_total_count);
}

bool ConvertsShuangpinOnEnter(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return FanyImeIpc::IsPinyinCommitKey(request.key.keycode, request.key.modifiers) && !snapshot.raw.empty() &&
           snapshot.scheme == SchemeType::Shuangpin && !snapshot.english_input_mode &&
           !snapshot.temporary_japanese_mode && !snapshot.special_mode_composition;
}

bool LearnsEnteredWord(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return request.key.keycode == VK_RETURN && !snapshot.raw.empty() && !ConvertsShuangpinOnEnter(request, snapshot) &&
           request.settings.enter_learns_english_word;
}
} // namespace typing
