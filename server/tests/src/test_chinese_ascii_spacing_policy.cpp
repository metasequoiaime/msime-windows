#include "ipc/chinese_ascii_spacing_policy.h"
#include "tests/includes/test_framework.h"

#include <string>

using FanyImeIpc::ApplySpacingWithinCommittedWord;
using FanyImeIpc::ChosenText;
using FanyImeIpc::CommitTextAfterCreatingWordPrefixSpaced;

namespace
{
std::string SameSpelling(const std::string &text)
{
    return text;
}

ChosenText Chosen(const std::string &word)
{
    return {word, word, true};
}
} // namespace

// 词条内部也加空格：主开关和子开关都开、来源是词条时才拆；两个开关缺一个都原样上屏。
TEST_CASE(chinese_ascii_spacing_within_word_needs_both_switches)
{
    const std::string karaoke = "\xE5\x8D\xA1\xE6\x8B\x89OK"; // 卡拉OK
    const std::string spaced = "\xE5\x8D\xA1\xE6\x8B\x89 OK"; // 卡拉 OK
    REQUIRE_EQ(ApplySpacingWithinCommittedWord(karaoke, true, true, SchemeType::Quanpin, CandidateSource::Database),
               spaced);
    REQUIRE_EQ(ApplySpacingWithinCommittedWord(karaoke, true, false, SchemeType::Quanpin, CandidateSource::Database),
               karaoke);
    REQUIRE_EQ(ApplySpacingWithinCommittedWord(karaoke, false, true, SchemeType::Quanpin, CandidateSource::Database),
               karaoke);
    // 3D打印 → 3D 打印：数字与字母之间不拆，只拆汉字与 ASCII 的交界。
    REQUIRE_EQ(ApplySpacingWithinCommittedWord("3D\xE6\x89\x93\xE5\x8D\xB0", true, true, SchemeType::Shuangpin,
                                               CandidateSource::Generated),
               std::string("3D \xE6\x89\x93\xE5\x8D\xB0"));
}

// 快捷短语、表情、日期时间、符号与英文词是按定义原样上屏的整段；日语与注音方案也不拆。
TEST_CASE(chinese_ascii_spacing_within_word_keeps_user_defined_and_other_scripts)
{
    const std::string mixed = "\xE9\x82\xAE\xE7\xAE\xB1"
                              "abc"; // 邮箱abc
    for (const CandidateSource source :
         {CandidateSource::QuickPhrase, CandidateSource::Emoji, CandidateSource::Kaomoji, CandidateSource::DateTime,
          CandidateSource::Symbol, CandidateSource::EnglishDictionary})
    {
        REQUIRE_EQ(ApplySpacingWithinCommittedWord(mixed, true, true, SchemeType::Quanpin, source), mixed);
    }
    REQUIRE_EQ(
        ApplySpacingWithinCommittedWord(mixed, true, true, SchemeType::JapaneseRomaji, CandidateSource::Database),
        mixed);
    REQUIRE_EQ(ApplySpacingWithinCommittedWord(mixed, true, true, SchemeType::Zhuyin, CandidateSource::Database),
               mixed);
    for (const CandidateSource source :
         {CandidateSource::UserDatabase, CandidateSource::CloudSuggestion, CandidateSource::AiSuggestion,
          CandidateSource::Fallback, CandidateSource::NeuralDesktop, CandidateSource::NeuralKeyboard,
          CandidateSource::Collocation})
    {
        REQUIRE_EQ(ApplySpacingWithinCommittedWord(mixed, true, true, SchemeType::Quanpin, source),
                   std::string("\xE9\x82\xAE\xE7\xAE\xB1 abc"));
    }
}

// 造词前缀接英文词是一次上屏，交界只有 Server 看得见：主开关开着就补，不需要子开关。
TEST_CASE(chinese_ascii_spacing_joins_creating_word_prefix_and_english_word)
{
    const ChosenText prefix = Chosen("\xE6\x88\x91\xE7\x94\xA8"); // 我用
    const ChosenText python = Chosen("Python");
    REQUIRE_EQ(CommitTextAfterCreatingWordPrefixSpaced(prefix, python, false, true, SameSpelling),
               std::string("\xE6\x88\x91\xE7\x94\xA8 Python"));
    REQUIRE_EQ(CommitTextAfterCreatingWordPrefixSpaced(prefix, python, false, false, SameSpelling),
               std::string("\xE6\x88\x91\xE7\x94\xA8Python"));
    // 没有前缀时就是候选本身，交界在文档里，归 TSF。
    REQUIRE_EQ(CommitTextAfterCreatingWordPrefixSpaced(Chosen(""), python, false, true, SameSpelling),
               std::string("Python"));
    // 交界是汉字挨汉字时整串照旧（OpenCC 的词组规则可能跨过段与段的交界，不能分开取）。
    const ChosenText han = Chosen("\xE5\x86\x99"); // 写
    REQUIRE_EQ(CommitTextAfterCreatingWordPrefixSpaced(prefix, han, false, true, SameSpelling),
               std::string("\xE6\x88\x91\xE7\x94\xA8\xE5\x86\x99"));
    // 前缀以标点结尾时不补。
    REQUIRE_EQ(
        CommitTextAfterCreatingWordPrefixSpaced(Chosen("\xE6\x88\x91\xEF\xBC\x8C"), python, false, true, SameSpelling),
        std::string("\xE6\x88\x91\xEF\xBC\x8C"
                    "Python"));
}

// 没选第一写法的段用屏幕上显示的文字拼，交界照样补；只动交界，两段内部不拆。
TEST_CASE(chinese_ascii_spacing_join_uses_displayed_text_and_leaves_segments_alone)
{
    const ChosenText prefix{"\xE5\x8D\xA1\xE6\x8B\x89OK", "\xE5\x8D\xA1\xE6\x8B\x89OK", false}; // 卡拉OK
    const ChosenText hall{"\xE5\x8E\x85", "\xE5\xBB\xB3", false};                               // 厅 → 廳
    REQUIRE_EQ(CommitTextAfterCreatingWordPrefixSpaced(prefix, hall, false, true, SameSpelling),
               std::string("\xE5\x8D\xA1\xE6\x8B\x89OK \xE5\xBB\xB3"));
    // 拆字列表：候选按 word 原样接在前缀后面。
    REQUIRE_EQ(CommitTextAfterCreatingWordPrefixSpaced(Chosen("\xE6\x88\x91"), Chosen("A"), true, true, SameSpelling),
               std::string("\xE6\x88\x91 A"));
}
