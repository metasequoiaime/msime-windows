#pragma once

// 中英文之间自动加空格（input.chinese_ascii_spacing）在 Server 这一侧的部分：同一次上屏内部。
//
// 上屏文字和文档里前后文字的交界不归这里管。Server 看不到文档，靠「记住上一次上屏」去猜会在光标移动、
// 直接敲的空格和回车、带标点上屏之后猜错，所以交界交给 TSF：它在上屏那一刻读光标两侧的真实字符
// （engine/contracts/chinese_ascii_spacing.h，开关经 ChineseAsciiSpacingChanged 同步过去）。
//
// 这里只剩 TSF 看不出来的两处：
// - 造词前缀接英文词（「我用」+「Python」）是一次上屏，TSF 收到的是一整段，分不出交界在哪。
// - 一条候选内部（「卡拉OK」）补不补是用户的另一个选择（input.chinese_ascii_spacing_within_word），
//   而且只对词库、整句、云和 AI 这类「词条」做；快捷短语、表情、日期时间按定义原样上屏。
// Header-only so the portable tests can pin it without linking the server stack.

#include "engine/contracts/chinese_ascii_spacing.h"
#include "engine/core/word_item.h"
#include "ipc/candidate_text_policy.h"

#include <string>

namespace FanyImeIpc
{
// 日语与注音候选不补：日文排版不在汉字与拉丁字母之间加空格，注音按繁体词库原样上屏。
inline bool SchemeAllowsChineseAsciiSpacing(SchemeType scheme)
{
    return scheme != SchemeType::JapaneseRomaji && scheme != SchemeType::Zhuyin;
}

// 能在内部补空格的候选：词库与用户词库的词、各种整句、云与 AI 候选。英文词本身没有汉字；快捷短语、
// 表情、颜文字、符号、日期时间是用户或格式定义好的整段，原样上屏。
inline bool CandidateAllowsSpacingWithinWord(CandidateSource source)
{
    switch (source)
    {
    case CandidateSource::Database:
    case CandidateSource::UserDatabase:
    case CandidateSource::CloudSuggestion:
    case CandidateSource::AiSuggestion:
    case CandidateSource::Generated:
    case CandidateSource::Fallback:
    case CandidateSource::NeuralDesktop:
    case CandidateSource::NeuralKeyboard:
    case CandidateSource::Collocation:
        return true;
    case CandidateSource::EnglishDictionary:
    case CandidateSource::QuickPhrase:
    case CandidateSource::Emoji:
    case CandidateSource::Kaomoji:
    case CandidateSource::DateTime:
    case CandidateSource::Symbol:
        return false;
    }
    return false;
}

/**
 * 一段真正上屏的候选文字在内部补空格后的样子。spacing 是主开关，within_word 是「词条内部也加空格」；
 * 两个都开、方案与来源都允许时才动，否则原样返回。
 */
inline std::string ApplySpacingWithinCommittedWord(const std::string &text, bool spacing, bool within_word,
                                                   SchemeType scheme, CandidateSource source)
{
    if (!spacing || !within_word || !SchemeAllowsChineseAsciiSpacing(scheme) ||
        !CandidateAllowsSpacingWithinWord(source))
        return text;
    return FanyImeChineseAsciiSpacing::SpaceWithinUtf8(text);
}

/**
 * 造词前缀接上本次选中的候选后要上屏的文字（CommitTextAfterCreatingWordPrefix），主开关开着时在两段的
 * 交界按需补一个空格。只看交界：两段各自内部不动，那归 ApplySpacingWithinCommittedWord。
 * 交界是汉字挨着 ASCII 字母/数字时，两段分别取输出文字再拼：OpenCC 的词组规则不会跨过拉丁字母，
 * 和整串取的结果一样。
 */
template <typename FirstSpellingOf>
std::string CommitTextAfterCreatingWordPrefixSpaced(const ChosenText &prefix, const ChosenText &candidate,
                                                    bool radical_candidate_list, bool spacing,
                                                    FirstSpellingOf &&first_spelling_of)
{
    std::string joined =
        CommitTextAfterCreatingWordPrefix(prefix, candidate, radical_candidate_list, first_spelling_of);
    if (!spacing || prefix.word.empty())
        return joined;
    std::string left;
    std::string right;
    if (radical_candidate_list)
    {
        left = ChosenTextForOutput(prefix, first_spelling_of);
        right = candidate.word;
    }
    else if (prefix.first_spellings && candidate.first_spellings)
    {
        left = first_spelling_of(prefix.word);
        right = first_spelling_of(candidate.word);
    }
    else
    {
        left = prefix.output_text;
        right = candidate.output_text;
    }
    namespace Spacing = FanyImeChineseAsciiSpacing;
    if (!Spacing::NeedsSpace(Spacing::LastClassUtf8(left), Spacing::FirstClassUtf8(right)))
        return joined;
    return left + ' ' + right;
}
} // namespace FanyImeIpc
