#include "typing/key_request.h"

#include "engine/contracts/candidate_select_keys.h"
#include "engine/contracts/multilingual_input.h"
#include "engine/contracts/numpad_digit_input.h"
#include "ipc/input_key_policy.h"

namespace typing
{
KeyRequest DecodeKeyPacket(const FanyImeNamedpipeData &packet)
{
    KeyRequest request;
    KeyEvent &key = request.key;
    key = {packet.keycode, packet.wch, packet.modifiers_down & ~FanyImePipeFlags::UiLess};
    const auto take = [&key](UINT flags) {
        const UINT taken = key.modifiers & flags;
        key.modifiers &= ~flags;
        return taken;
    };

    // Preserve the raw VK before numpad normalization so Zhuyin can distinguish main-keyboard
    // 0-9 (Dachen phonetic/tone keys) from numpad VK_NUMPAD0..9.
    request.raw_keycode = key.keycode;
    request.input_state_action = packet.event_type == FanyImePipeEventType::InputStateAction;
    request.badge_x = packet.point[0];
    request.badge_y = packet.point[1];
    // TSF classifies VK_NUMPAD0..9 as candidate digit keys. Keep the IPC
    // contract symmetric before any selection/composition predicates run.
    key.keycode = FanyImeIpc::NormalizeNumpadDigitKey(key.keycode);
    // 二三候选键（; ' 或左右 Shift / Ctrl）：TSF 已按当前配置和编码判断过这一下是选词，并打上标记。
    // 在任何选词、编码判断之前把它改写成数字 2 / 3，且 Wch 清零：V 模式、日期、T 模式这些把数字当编码的
    // 分支看的是字符，没有字符就只会当选词。修饰位一并清掉，免得被当成 Ctrl+数字（译文上屏）。
    if (take(FanyImePipeFlags::CandidateSlotSelect) != 0)
    {
        if (const uint32_t digit = FanyImeCandidateSelectKeys::DigitForKey(key.keycode, key.wch); digit != 0)
        {
            key.keycode = digit;
            key.wch = 0;
            key.modifiers &= ~7u;
        }
    }
    request.japanese_kana_key = take(FanyImePipeFlags::JapaneseKanaKey) != 0;
    request.japanese_unit_edit_key = take(FanyImePipeFlags::JapaneseUnitEditKey) != 0;
    request.japanese_mark = take(FanyImePipeFlags::JapaneseMarkRequest) != 0;
    request.sensitive_field = take(FanyImePipeFlags::SensitiveField) != 0;
    // 横排候选的左右键：TSF 只在这项生效、且协商过 CompositionRestore 时打这个标记，并且一定会读这次的回复。
    // 是否生效以标记为准而不是再查配置：配置刚改、TSF 还没收到新状态时，两边仍按同一个约定走。
    request.horizontal_arrow = take(FanyImePipeFlags::HorizontalArrowSelection) != 0;
    // 同理：直接辅助码下进入末尾辅助码的引导键和删掉它的退格。
    request.direct_end_trigger_rewrite = take(FanyImePipeFlags::DirectHelpcodeEndTriggerRewrite) != 0;
    // 同理：翻页键触发辅助码。
    request.paging_helpcode_rewrite = take(FanyImePipeFlags::PagingHelpcodeRewrite) != 0;
    // 同理：TSF 已经把这颗小键盘数字插进自己的缓冲，这里照着插，不选词。
    request.numpad_digit_input =
        take(FanyImePipeFlags::NumpadDigitInput) != 0 && FanyImeNumpadDigitInput::IsNumpadDigit(request.raw_keycode);
    // Only the explicit request bit carries a target destination: a plain
    // VK_SHIFT is still the legacy binary toggle.
    request.language_switch_request = take(FanyImeMultilingualInput::LanguageSwitchRequestMask);
    return request;
}
} // namespace typing
