#include "typing/composition.h"

#include <algorithm>
#include "engine/contracts/date_time_input.h"
#include "ipc/candidate_text_policy.h"

namespace typing
{
namespace
{
bool IsLetter(unsigned char ch)
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

bool HasDigit(const std::string &raw)
{
    return std::any_of(raw.begin(), raw.end(), [](unsigned char ch) { return ch >= '0' && ch <= '9'; });
}

bool StartsWith(const std::string &raw, char prefix)
{
    return !raw.empty() && raw.front() == prefix;
}

bool LettersAfterPrefix(const std::string &raw)
{
    return std::all_of(raw.begin() + 1, raw.end(), IsLetter);
}

bool LettersOrSeparatorsAfterPrefix(const std::string &raw)
{
    return std::all_of(raw.begin() + 1, raw.end(), [](unsigned char ch) { return IsLetter(ch) || ch == '\''; });
}
} // namespace

void Composition::EnterMode(SpecialMode mode)
{
    modes_.set(static_cast<std::size_t>(mode));
}

bool Composition::InMode(SpecialMode mode) const
{
    return modes_.test(static_cast<std::size_t>(mode));
}

bool Composition::AnyModeEntered() const
{
    auto typed_modes = modes_;
    typed_modes.reset(static_cast<std::size_t>(SpecialMode::JapaneseBracket));
    typed_modes.reset(static_cast<std::size_t>(SpecialMode::NumpadDigits));
    return typed_modes.any();
}

void Composition::EnterJapaneseBracket(char key)
{
    ClearModes();
    EnterMode(SpecialMode::JapaneseBracket);
    japanese_bracket_key_ = key;
}

char Composition::JapaneseBracketKey() const
{
    return japanese_bracket_key_;
}

bool Composition::JapaneseBracketActive() const
{
    return InMode(SpecialMode::JapaneseBracket) && japanese_bracket_key_ != 0;
}

void Composition::ClearModes()
{
    modes_.reset();
    japanese_bracket_key_ = 0;
}

// U 模式：Shift+U 唤醒后整段组合都归它，只看唤醒标记与首字符。串里混进的撇号、
// 大写字母等照常进 raw（TSF 的按键缓冲同样收下它们，两侧才不会错位），只是查不出候选；
// 判据若要求其余全是 a-z，这种串就会掉回普通拼音路径。
bool Composition::RadicalActive(const std::string &raw) const
{
    return FanyImeIpc::IsRadicalComposition(InMode(SpecialMode::Radical), raw);
}

// T 后面是小写唤醒词，或者以数字、/ 或 : 开头的指定日期时间（形状见 engine/contracts/date_time_input.h）。后者
// 不再看其余字符：字母键照常进输入串，T2024a 仍算 T 模式，只是没有候选。
bool Composition::DateTimeActive(const std::string &raw) const
{
    if (!InMode(SpecialMode::DateTime) || !StartsWith(raw, 'T'))
        return false;
    return FanyImeDateTimeInput::IsSpecificBody(raw.data() + 1, raw.size() - 1) ||
           std::all_of(raw.begin() + 1, raw.end(), [](unsigned char ch) { return ch >= 'a' && ch <= 'z'; });
}

bool Composition::EmojiActive(const std::string &raw) const
{
    return InMode(SpecialMode::Emoji) && StartsWith(raw, 'E') && LettersOrSeparatorsAfterPrefix(raw);
}

bool Composition::KaomojiActive(const std::string &raw) const
{
    return InMode(SpecialMode::Kaomoji) && StartsWith(raw, 'M') && LettersOrSeparatorsAfterPrefix(raw);
}

// S 模式：符号编码只有字母（万象分组码与 codex 符号名），大写按小写查。
bool Composition::SymbolActive(const std::string &raw) const
{
    return InMode(SpecialMode::Symbol) && StartsWith(raw, 'S') && LettersAfterPrefix(raw);
}

bool Composition::JianpinActive(const std::string &raw) const
{
    return InMode(SpecialMode::Jianpin) && StartsWith(raw, 'J');
}

bool Composition::EnglishModeActive(const std::string &raw) const
{
    return InMode(SpecialMode::English) && StartsWith(raw, 'Y') && LettersAfterPrefix(raw);
}

bool Composition::EnglishModeHasInput(const std::string &raw) const
{
    return EnglishModeActive(raw) && raw.size() > 1;
}

// 小键盘敲进过数字、且数字还在的串（abc123）：整串原样，不当拼音或五笔码去查。引擎会跳过切不开的数字照样给候选，
// 选中就把数字丢了。数字删光后回到普通输入。只看标记不看字符不行：注音的输入串本来就有数字。
bool Composition::NumpadDigitsActive(const std::string &raw) const
{
    return InMode(SpecialMode::NumpadDigits) && HasDigit(raw);
}

// V 模式没有单独的触发标记：V（全拼还有 v）后面紧跟数字或左括号就是，和 TSF 用同一条规则
// （engine/contracts/v_mode_input.h），所以小写 v 开头的 vip 仍是普通输入。
bool Composition::VModeActive(const std::string &raw, FanyImeVModeInput::Trigger trigger)
{
    return FanyImeVModeInput::IsComposition(raw.data(), raw.size(), trigger);
}

// True whenever a U/T/E/M/S/J/Y special-mode composition is in progress, even when the
// typed text is not yet a complete keyword/letter sequence. Such input must never
// be interpreted as normal pinyin.
bool Composition::TypedTextModeActive(const std::string &raw, FanyImeVModeInput::Trigger trigger) const
{
    return RadicalActive(raw) || DateTimeActive(raw) || EmojiActive(raw) || KaomojiActive(raw) || SymbolActive(raw) ||
           JianpinActive(raw) || EnglishModeActive(raw) || VModeActive(raw, trigger) || NumpadDigitsActive(raw);
}

bool Composition::SpecialModeActive(const std::string &raw, FanyImeVModeInput::Trigger trigger) const
{
    return TypedTextModeActive(raw, trigger) || JapaneseBracketActive();
}

bool Composition::WubiLiteral(const std::string &raw, FanyImeVModeInput::Trigger trigger) const
{
    // T 模式按触发标记认，不按 DateTimeActive 的形状认：模式里敲了主体不收的键
    // （TdatE），组合只是不再出日期，里面的字母仍然不是要上屏的五笔码（tdat）。
    return (InMode(SpecialMode::DateTime) && StartsWith(raw, 'T')) || VModeActive(raw, trigger) ||
           NumpadDigitsActive(raw);
}

CompositionView Composition::View() const
{
    return {raw_input_with_cases,
            segmented_pinyin,
            shuangpin_raw_segmentation,
            shuangpin_quanpin_segmentation,
            has_shuangpin_forms(),
            creating_word.prefix_text,
            caret_position,
            japanese_romaji,
            japanese_kana,
            temporary_japanese};
}

void Composition::ApplyReadout(const EngineReadout &readout, const CompositionContext &context)
{
    const bool temporary_japanese_mode = InMode(SpecialMode::TemporaryJapanese);
    japanese_romaji = !context.english_input_mode && readout.scheme == SchemeType::JapaneseRomaji;
    temporary_japanese = temporary_japanese_mode;
    segmented_pinyin = readout.segmentation_with_cases;
    raw_input_with_cases = readout.raw_with_cases;
    if (context.english_input_mode)
    {
        // English candidates are queried by the raw spelling. Do not expose
        // the Chinese pinyin session's syllable boundaries in the preedit.
        segmented_pinyin = raw_input_with_cases;
    }
    if (readout.raw_with_cases.empty() && !temporary_japanese_mode)
    {
        ClearModes();
    }
    if (!context.english_input_mode)
    {
        if (temporary_japanese_mode)
        {
            // R is a visible mode prefix but is not part of the romaji sent to the
            // temporary Japanese engine. Keep both TSF and candidate-window preedit
            // aligned, including their caret coordinates.
            segmented_pinyin.insert(0, 1, 'R');
            raw_input_with_cases.insert(0, 1, 'R');
            caret_position = CaretAfterReadout(caret_position, true);
        }
        // Keep preedit identical to the typed special-mode sequence.
        if (TypedTextModeActive(raw_input_with_cases, context.v_mode_trigger))
        {
            segmented_pinyin = raw_input_with_cases;
        }
    }
    SyncShuangpinForms(readout, context);
}

void Composition::SyncShuangpinForms(const EngineReadout &readout, const CompositionContext &context)
{
    shuangpin_raw_segmentation.clear();
    shuangpin_quanpin_segmentation.clear();
    shuangpin_forms_source.clear();
    // 只有 segmented_pinyin 就是双拼会话自己的切分时才换成全拼：特殊模式、英文模式和 R 模式都会把它
    // 改写成按键原串，那些组合里的字母不是双拼编码。
    if (readout.scheme != SchemeType::Shuangpin || context.english_input_mode ||
        InMode(SpecialMode::TemporaryJapanese) || SpecialModeActive(raw_input_with_cases, context.v_mode_trigger) ||
        segmented_pinyin != readout.segmentation_with_cases || readout.shuangpin_forms.quanpin.empty())
    {
        return;
    }
    shuangpin_raw_segmentation = readout.shuangpin_forms.raw;
    shuangpin_quanpin_segmentation = readout.shuangpin_forms.quanpin;
    shuangpin_forms_source = segmented_pinyin;
}

void Composition::KeepWordOnly()
{
    ClearModes();
    raw_input_with_cases.clear();
    segmented_pinyin.clear();
    caret_position = 0;
    restored_selection_highlight = {};
}

void Composition::EndAfterCommit()
{
    caret_position = 0;
    raw_input_with_cases.clear();
    japanese_script_reading.clear();
    // The composition is over; stale snapshots must not survive into the
    // next one where they could restore an unrelated spelling.
    selection_history.clear();
    ClearModes();
}
} // namespace typing
