#pragma once

#include "../../../engine/contracts/enumeration_comma.h"
#include "../../../engine/contracts/manual_punctuation.h"
#include "../../../engine/contracts/multilingual_input.h"
#include "../../../engine/contracts/v_mode_input.h"

#include <atomic>

namespace Global
{
namespace PunctuationLock
{
constexpr int Follow = 0;
constexpr int AlwaysChinese = 1;
constexpr int AlwaysEnglish = 2;
} // namespace PunctuationLock

struct HostState
{
    std::atomic<int> PunctuationLockMode{PunctuationLock::Follow};
    std::atomic_bool PagingCommaPeriodEnabled{false};
    // Default off: the whole smart-punctuation family ships disabled and is only
    // enabled by an explicit user opt-in; the Server overwrites this on connect.
    std::atomic_bool SmartPunctuationEnabled{false};
    // Default off until the Server sends the persisted setting.
    std::atomic_bool SmartPunctuationRepeatToChineseEnabled{false};
    // Default off: a space right after a committed Chinese punctuation converts it
    // to its ASCII form (plain punctuation and individually-occurring pairs).
    std::atomic_bool SmartPunctuationSpaceConvertEnabled{false};
    // Default off: direct ASCII output for ',' '.' ':' after ASCII digits. Gated
    // in CCompositionProcessorEngine::ResolvePunctuation.
    std::atomic_bool SmartPunctuationDirectDigitEnabled{false};
    // Default off: direct ASCII output for ',' '.' ':' after ASCII letters. Gated
    // in CCompositionProcessorEngine::ResolvePunctuation.
    std::atomic_bool SmartPunctuationDirectLetterEnabled{false};
    // Default on until the Server sends the persisted setting.
    std::atomic_bool PairedPunctuationEnabled{true};
    // 按语言记忆全半角（input.fullwidth_follows_language）。默认关：未收到 Server
    // 的值前保持手动全半角；经 FullwidthFollowsLanguageChanged 同步。
    std::atomic_bool FullwidthFollowsLanguageEnabled{false};
    // 按语言记忆的全半角值（input.fullwidth_chinese / input.fullwidth_japanese），默认半角。
    std::atomic_bool ChineseFullwidthEnabled{false};
    std::atomic_bool JapaneseFullwidthEnabled{false};
    // 中文标点下出顿号的键，FanyImeEnumerationComma::kBackslash / kSlash 的组合。Server 连上之前（以及不发这个
    // 消息的旧 Server）保持历史行为：只有 \。规则见 engine/contracts/enumeration_comma.h。
    std::atomic<unsigned> EnumerationCommaKeys{FanyImeEnumerationComma::kLegacyKeys};
    // 横排候选时左右方向键移动高亮（Server 发 HorizontalArrowSelectionChanged）。开着时候选态下的左右键交给 Server
    // 决定移高亮还是移光标，TSF 只应用回复；Server 连上之前和旧 Server 都是关，左右键照旧本地移光标。
    std::atomic_bool HorizontalArrowSelectionEnabled{false};
    std::atomic_bool MicrosoftShuangpinEnabled{false};
    // 双拼句中辅助码开着、勾了反引号且当前是双拼：组合中的反引号按
    // engine/contracts/mid_sentence_helpcode.h 的形状规则当编码键吃掉，见 CompositionProcessorEngine_KeyClassify.cpp。
    std::atomic_bool MidSentenceHelpcodeEnabled{false};
    // 同上，换成分号触发键（设置里多选）。分号触发的段在按键缓冲里同样记成反引号。
    std::atomic_bool MidSentenceHelpcodeSemicolonEnabled{false};
    // 句中辅助码的大写触发生效：完整音节后的大写字母自己开一段。字母键照常吃，只改变反引号/分号与 ; 韵母
    // 判断时这一节怎么数（大写段不算键），规则见 engine/contracts/mid_sentence_helpcode.h。
    std::atomic_bool MidSentenceHelpcodeUppercaseEnabled{false};
    // 双拼末尾辅助码（间接）此刻生效的触发键，FanyImeEndHelpcode::kBacktick / kSemicolon / kUppercase 的组合。
    // 反引号、分号在输入末尾能开一段时当编码键吃掉，缓冲里记成 kEndMarker；大写位只改变 ; 韵母等判断时这一节
    // 怎么数。规则见 engine/contracts/mid_sentence_helpcode.h。
    std::atomic<unsigned> EndHelpcodeTriggers{0};
    // 双拼直接辅助码（万象式）开着且当前是双拼：四码后的 / 当编码键吃掉，; 韵母不再看奇偶，规则见
    // engine/contracts/direct_helpcode.h。
    std::atomic_bool DirectHelpcodeEnabled{false};
    // 直接辅助码开着时 / 是不是四码的终止键（设置里可以只留「第二位辅码大写」）。没勾时 / 仍按标点处理。
    std::atomic_bool DirectHelpcodeSlashEnabled{true};
    // 直接辅助码下进入末尾辅助码的引导键（Server 发 DirectHelpcodeEndTriggerChanged），FanyImeEndHelpcode::kBacktick /
    // kSemicolon 的组合。输入末尾形状合适的引导键、以及删掉它留下的末尾段开头的退格都交给 Server 改写输入串，TSF 照
    // 它的 CompositionRestored 重建缓冲，规则见 engine/contracts/direct_helpcode.h。
    std::atomic<unsigned> DirectHelpcodeEndTriggerKeys{0};
    // 翻页键触发辅助码此刻生效的翻页键分组（Server 发 PagingHelpcodeKeysChanged），FanyImePagingHelpcode::kMinusEqual
    // 等的 组合。上一颗交给 Server 的键是这些组里的翻页键时，紧跟的字母交给 Server
    // 决定进不进辅助码；缓冲末尾是一段短末尾段时的 退格也交给 Server。两者都照 Server 的 CompositionRestored
    // 重建缓冲，规则见 engine/contracts/paging_helpcode.h。
    std::atomic<unsigned> PagingHelpcodeKeys{0};
    // V 模式（数字转中文、算式计算）由哪个前缀开启：双拼只认大写 V，全拼 V、v 都认，关着或不是全拼/双拼时
    // 不开。V 后面的数字和 . + - * / ( ) 按 engine/contracts/v_mode_input.h 的规则当编码键吃掉。
    std::atomic<FanyImeVModeInput::Trigger> VModeTrigger{FanyImeVModeInput::Trigger::Off};
    // 离开时清除未选词的拼音（DiscardSpellingOnBlurChanged）。默认关：拼音留在原处，和收不到这个消息的旧 Server 一样。
    // 只决定键盘输入的拼音是否标成可丢弃的 InlinePreview::Spelling；语音预览始终丢弃，不受它控制。
    std::atomic_bool DiscardSpellingOnBlurEnabled{false};
    // 中英文间加空格（ChineseAsciiSpacingChanged）。默认关：收到 Server 的值之前上屏文字原样写入。
    std::atomic_bool ChineseAsciiSpacingEnabled{false};
    // 二三候选键（CandidateSelectKeysChanged）此刻生效的键，FanyImeCandidateSelectKeys::kSemicolon 等的组合。Server
    // 已按方案 算好（日语、注音为 0，全拼没开单引号选词时不含 kQuote）。默认 0：收不到这个消息的旧 Server 下 ; ' 与左右
    // Shift / Ctrl 照旧。规则见 engine/contracts/candidate_select_keys.h。
    std::atomic<unsigned> CandidateSelectKeys{0};
    std::atomic_bool JapaneseInputModeEnabled{false};
    std::atomic_bool ZhuyinSchemeEnabled{false};
    // Destination policy for language-switch hotkeys, received from the Server
    // (LanguageSwitchTargetChanged). TSF never reads this target from config.toml.
    std::atomic<FanyImeMultilingualInput::Target> LanguageSwitchTarget{FanyImeMultilingualInput::Target::Follow};
    std::atomic_bool CapsLockEnabled{false};
    FanyImeManualPunctuation::Memory ManualPunctuation;
    std::atomic_bool TsfDiagnosticLogEnabled{false};
    // Default off, like the persisted setting: until the Server sends the switch on
    // connect, the capture paths classify nothing and never touch the stats pipe.
    std::atomic_bool StatisticsEnabled{false};
    // Shift+T 日期时间模式是否开着（DateTimeModeChanged）。默认关：TSF 在收到 Server 的值之前按关处理，开头的 / 和 :
    // 与中间留空的段都仍是标点。Server 在这之前按它自己的开关判断，两边的输入串可能在这段时间里分叉。
    std::atomic_bool DateTimeModeEnabled{false};
};

inline HostState hostState;
} // namespace Global
