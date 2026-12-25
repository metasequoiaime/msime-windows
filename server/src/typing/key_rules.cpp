#include "typing/key_rules.h"

#include "engine/contracts/date_time_input.h"
#include "engine/contracts/dictionary_lookup_keys.h"
#include "engine/contracts/direct_helpcode.h"
#include "engine/contracts/ipc_negotiation.h"
#include "engine/contracts/mid_sentence_helpcode.h"
#include "engine/contracts/multilingual_input.h"
#include "ipc/candidate_translation_policy.h"
#include "ipc/input_key_policy.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace typing
{
namespace
{
bool IsCommitWithHighlightedCandidatePunctuationInCandidateMode(const KeyRequest &request, const KeySnapshot &snapshot)
{
    const UINT keycode = request.key.keycode;
    if (keycode == VK_TAB)
    {
        return false;
    }
    if ((keycode == VK_OEM_MINUS || keycode == VK_OEM_PLUS) && !IsJapaneseDisabledPagingKey(request, snapshot))
    {
        return false;
    }
    // 日语模式下 '-' 走长音符输入，不能当作上屏标点。
    if (IsJapaneseLongVowelKey(request, snapshot))
    {
        return false;
    }
    const bool has_active_composition = snapshot.has_pinyin_sequence;
    if ((keycode == VK_OEM_COMMA || keycode == VK_OEM_PERIOD) && request.settings.paging_comma_period &&
        has_active_composition)
    {
        return false;
    }
    if ((keycode == VK_OEM_4 || keycode == VK_OEM_6) && request.settings.paging_brackets && has_active_composition)
    {
        return false;
    }

    static const std::unordered_set<WCHAR> kCommitWithHighlightedCandidatePunctuation = {
        L'`',  //
        L'!',  //
        L'@',  //
        L'#',  //
        L'$',  //
        L'%',  //
        L'^',  //
        L'&',  //
        L'*',  //
        L'-',  // Numpad arithmetic keys are not candidate paging keys.
        L'+',  //
        L'_',  // 日语模式禁用 -/= 翻页后，这两个字符退回标点上屏。
        L'=',  //
        L'(',  //
        L')',  //
        L'[',  //
        L']',  //
        L'\\', //
        L'/',  //
        L';',  //
        L':',  //
        L'\'', //
        L'"',  //
        L',',  //
        L'<',  //
        L'.',  //
        L'>',  //
        L'?'   //
    };
    return kCommitWithHighlightedCandidatePunctuation.find(request.key.wch) !=
           kCommitWithHighlightedCandidatePunctuation.end();
}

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

// 字母键写进 raw 的那个字母：键产生了字母就照收（保留大小写），否则取键位本身的小写字母。
// 插入与顶字重建共用这一条，preedit 才与用户敲键一致。
char CompositionLetter(UINT keycode, WCHAR wch)
{
    return (wch >= L'A' && wch <= L'Z') || (wch >= L'a' && wch <= L'z') ? static_cast<char>(wch)
                                                                        : static_cast<char>(keycode + ('a' - 'A'));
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
// ApplyCompositionEditKey 插字时的同一个位置算。分号先让给 ing 韵母（IsMicrosoftShuangpinIngKey），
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

// 返回接上这个辅码之后的整串。
std::optional<std::string> PagingHelpcodeRewrite(const KeyRequest &request, const KeySnapshot &snapshot)
{
    if (!AsksPagingHelpcodePrefix(request, snapshot) || !snapshot.paging_helpcode_prefix)
    {
        return std::nullopt;
    }
    // 辅码不分大小写，一律记成小写：大写字母在句中/末尾辅助码的大写触发里另有意思，记成小写两侧解析才不会分叉。
    const char letter = CompositionLetter(request.key.keycode, request.key.wch);
    return *snapshot.paging_helpcode_prefix + static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
}

bool IsSelectionKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    if (request.key.keycode == VK_SPACE)
        return true;
    if (FanyImeIpc::IsCandidateDigitKey(request.key.keycode))
    {
        // T 模式指定日期时间：接得上的数字是编码键；V 模式里的数字也是。
        return !IsDateTimeInputKey(request, snapshot) && !IsVModeInputKey(request, snapshot);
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

KeyKinds ClassifyKey(const KeyRequest &request, const KeySnapshot &snapshot, bool arrow_moves_selection)
{
    const UINT keycode = request.key.keycode;
    KeyKinds kinds;
    kinds.paging = IsPagingKey(request, snapshot);
    kinds.manual_pinyin_separator = IsManualPinyinSeparatorKey(request, snapshot);
    kinds.microsoft_shuangpin_ing = IsMicrosoftShuangpinIngKey(request, snapshot);
    // 句中辅助码与末尾辅助码（间接）的引导键在这之后的判断里待遇相同：只进输入串。
    const bool helpcode_marker =
        IsMidSentenceHelpcodeMarkerKey(request, snapshot) || IsEndHelpcodeMarkerKey(request, snapshot);
    const bool direct_helpcode_slash = IsDirectHelpcodeSlashKey(request, snapshot);
    // 直接辅助码下用引导键进入末尾辅助码：改写得了就当编辑键改写输入串；改写不了时照旧当标点，TSF 等的回帧
    // 就是标点那一帧。
    const bool direct_helpcode_end_trigger =
        AsksDirectHelpcodeEndTriggerPrefix(request, snapshot) && snapshot.direct_end_trigger_prefix.has_value();
    kinds.date_time_input = IsDateTimeInputKey(request, snapshot);
    // V 模式的数字和 . + - * / ( )：只进输入串，不选词、不翻页、不当标点。字母选词走 V 模式的
    // IsSelectionLetter 分支，不进组合编辑。
    kinds.v_mode_input = IsVModeInputKey(request, snapshot);
    // 日语模式下 '-' 是长音符输入键，既不翻页也不做词转字。
    kinds.japanese_long_vowel = IsJapaneseLongVowelKey(request, snapshot);
    kinds.word_character_direction = FanyImeIpc::WordToCharacterDirection(
        keycode, request.key.wch, request.key.modifiers,
        request.settings.word_to_character && !kinds.v_mode_input && !JapaneseKeyTurnsPage(request, snapshot),
        request.settings.word_to_character_minus_equal, kinds.japanese_long_vowel);
    kinds.commit_punctuation =
        kinds.word_character_direction != 0 ||
        (!kinds.manual_pinyin_separator && !kinds.microsoft_shuangpin_ing && !helpcode_marker &&
         !direct_helpcode_slash && !direct_helpcode_end_trigger && !kinds.date_time_input && !kinds.v_mode_input &&
         IsCommitWithHighlightedCandidatePunctuationInCandidateMode(request, snapshot));
    kinds.selection = IsSelectionKey(request, snapshot);
    // 移高亮的左右键不碰组合，交给候选导航分支。Home / End 把光标移到串首 / 串尾。
    kinds.caret_move = ((keycode == VK_LEFT || keycode == VK_RIGHT) && !arrow_moves_selection) || keycode == VK_HOME ||
                       keycode == VK_END;
    kinds.composition_edit =
        kinds.caret_move || keycode == VK_BACK || keycode == VK_DELETE || (keycode >= 'A' && keycode <= 'Z') ||
        kinds.manual_pinyin_separator || kinds.microsoft_shuangpin_ing || helpcode_marker || direct_helpcode_slash ||
        direct_helpcode_end_trigger || kinds.japanese_long_vowel || kinds.date_time_input || kinds.v_mode_input;
    kinds.forward_to_engine = !kinds.commit_punctuation && !kinds.selection && !kinds.paging && !kinds.composition_edit;
    return kinds;
}

std::optional<KeyMeaning> InterpretSwitchKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    const KeyEvent &key = request.key;
    // MainPipeClientThread only enqueues this from a negotiated client with a known action.
    if (request.input_state_action)
    {
        return ToggleEnglish{!snapshot.english_input_mode};
    }

    const UINT language_switch_request = request.language_switch_request;
    if (language_switch_request && FanyImeProtocol::IsJapaneseModeShortcut(key.keycode, key.modifiers) &&
        request.client.japanese_mode_shortcut)
    {
        return SwitchLanguage{true, FanyImeMultilingualInput::LanguageSwitchRequestJapanese(language_switch_request),
                              true};
    }
    if (FanyImeMultilingualInput::IsLanguageSwitchRequest(key.keycode, key.modifiers | language_switch_request) &&
        request.client.language_switch_request)
    {
        return SwitchLanguage{FanyImeMultilingualInput::LanguageSwitchRequestImeEnabled(language_switch_request),
                              FanyImeMultilingualInput::LanguageSwitchRequestJapanese(language_switch_request), false};
    }

    if (FanyImeProtocol::IsCharacterSetShortcut(key.keycode, key.modifiers))
    {
        return ToggleCharacterSet{snapshot.native_chinese_mode && request.settings.character_set_shortcut};
    }

    if (FanyImeIpc::IsEnglishModeToggleKey(key.keycode, key.modifiers) && !request.client.input_state_shortcuts)
    {
        return ToggleEnglish{!snapshot.english_input_mode};
    }
    return std::nullopt;
}

// DR Dict 查高亮候选（Ctrl+Shift+Enter）。放在子页退出之前。查预编辑的 Ctrl+Alt+Enter 由键盘钩子
// 截下，TSF 不会发来，见 HandleDictionaryPreeditLookupFromHook。
std::optional<KeyMeaning> InterpretLookupKey(const KeyRequest &request, const KeySnapshot &)
{
    const KeyEvent &key = request.key;
    if (FanyImeDictionaryLookupKeys::IsCandidateLookupKey(key.keycode, key.modifiers))
    {
        return LookUpHighlighted{};
    }
    if (FanyImeIpc::IsTranslationCommitKey(key.keycode, key.modifiers))
    {
        return CommitGloss{-1};
    }
    // Ctrl+数字：上屏指定序号候选的译文（Ctrl+Enter 上屏当前高亮那条），两条 chord 落到同一个
    // 处理 branch。译文总开关（general.candidate_translations）关掉时 TSF 直接不吃它们，这里仍进
    // 同一个 branch 回 NavigationIgnored——不要改成先判总开关再放行，那样会落到下面的普通选词分支，
    // Ctrl+1 直接上屏第一个候选。
    if (FanyImeIpc::IsTranslationDigitKey(key.keycode, key.modifiers))
    {
        const uint32_t digit_position = FanyImeIpc::TranslationDigitPosition(key.keycode, key.modifiers);
        return CommitGloss{static_cast<int>(digit_position) - 1};
    }
    return std::nullopt;
}

bool IsHorizontalArrowKey(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return request.horizontal_arrow && (request.key.keycode == VK_LEFT || request.key.keycode == VK_RIGHT) &&
           (request.key.modifiers & 0b00000111u) == 0 && !snapshot.ui_less && request.client.composition_restore;
}

// 横排候选的左右键在这里决定是移高亮还是移光标（规则见 ShouldArrowMoveCandidateSelection）。要在下面 R 模式
// 把光标换回引擎坐标之前判断：此刻光标和 raw_input_with_cases 都还是含 R 前缀的显示坐标，串尾的含义一致。
bool ArrowMovesSelection(const KeyRequest &request, const KeySnapshot &snapshot)
{
    return IsHorizontalArrowKey(request, snapshot) &&
           FanyImeIpc::ShouldArrowMoveCandidateSelection(request.key.keycode,
                                                         snapshot.caret >= snapshot.display_raw.size(),
                                                         snapshot.highlighted_index, snapshot.item_total_count);
}

// 译文页、日期页只认选词和翻页/移动高亮。其它任何键都先把候选框换回原来那一屏，然后照常处理，
// 所以退格、字母、回车、标点在子页上的表现和没打开过它时完全一致。
bool LeavesSubPage(const KeyRequest &request, const KeySnapshot &snapshot)
{
    if (!snapshot.sub_page_active)
    {
        return false;
    }
    // Shift 放行是给 Shift+Tab 上一页留的；Ctrl/Alt 组合一律退出。
    const bool stays_on_sub_page = (request.key.modifiers & 0b00000110u) == 0 &&
                                   (IsSelectionKey(request, snapshot) || IsCandidateNavigationKey(request, snapshot) ||
                                    snapshot.progress.arrow_moves_selection);
    return !stays_on_sub_page;
}

bool DropsBracketList(const KeyRequest &request, const KeySnapshot &snapshot)
{
    const UINT keycode = request.key.keycode;
    const bool continues_bracket_list = keycode == VK_ESCAPE || keycode == VK_BACK || keycode == VK_DELETE ||
                                        IsSelectionKey(request, snapshot) || IsPagingKey(request, snapshot) ||
                                        IsCandidateNavigationKey(request, snapshot);
    return snapshot.japanese_bracket_active && !continues_bracket_list;
}

KeyMeaning InterpretRemainingPath(const KeyRequest &, const KeySnapshot &snapshot)
{
    return RemainingPath{snapshot.progress.horizontal_arrow_key, snapshot.progress.arrow_moves_selection,
                         snapshot.progress.letter_committed_bracket};
}
} // namespace typing
