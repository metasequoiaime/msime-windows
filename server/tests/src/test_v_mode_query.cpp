#include "tests/includes/test_framework.h"
#include "engine/contracts/v_mode_input.h"
#include "engine/local_modes/v_mode_query.h"

#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace
{
std::vector<std::string> words(const std::string &code)
{
    std::vector<std::string> texts;
    for (const auto &item : metasequoia::local_modes::query_v_mode(code))
        texts.push_back(item.word);
    return texts;
}

void require_words(const std::string &code, std::vector<std::string> expected)
{
    const std::vector<std::string> actual = words(code);
    REQUIRE_EQ(actual.size(), expected.size());
    for (std::size_t index = 0; index < expected.size(); ++index)
        REQUIRE_EQ(actual[index], expected[index]);
}
} // namespace

// V 模式：V 后接数字转中文，接算式给结果。候选逐行照 Rust 版 expression.rs，Server 按原串识别 V 模式、
// 取候选，规则与 TSF 共用。
TEST_CASE(v_mode_converts_integers_to_chinese)
{
    // 整数：小写读法、大写读法、金额。
    require_words("123", {"一百二十三", "壹佰贰拾叁", "壹佰贰拾叁元整"});
    require_words("10", {"十", "壹拾", "壹拾元整"});
    require_words("14", {"十四", "壹拾肆", "壹拾肆元整"});
    require_words("0", {"零", "零", "零元整"});
    require_words("100200", {"十万零二百", "壹拾万零贰佰", "壹拾万零贰佰元整"});
    require_words("1010", {"一千零一十", "壹仟零壹拾", "壹仟零壹拾元整"});
    const auto trillion = words("1000000000000");
    REQUIRE_EQ(trillion.size(), static_cast<std::size_t>(3));
    REQUIRE_EQ(trillion[0], std::string("一万亿"));
    REQUIRE_EQ(trillion[1], std::string("壹万亿"));
    REQUIRE_EQ(words("999999999999999").size(), static_cast<std::size_t>(3));
    // 整数部分不小于 10^15 时没有候选。
    REQUIRE(words("1000000000000000").empty());
    const auto items = metasequoia::local_modes::query_v_mode("123");
    REQUIRE(items[0].source == CandidateSource::Generated);
    REQUIRE(items[0].pinyin.empty());
    REQUIRE_EQ(items[0].weight, std::int64_t{3});
    REQUIRE_EQ(items[1].weight, std::int64_t{2});
    REQUIRE_EQ(items[2].weight, std::int64_t{1});
}

TEST_CASE(v_mode_converts_decimals_to_chinese)
{
    // 小数：小写点读、金额（至多两位小数才有金额）。
    require_words("123.45", {"一百二十三点四五", "壹佰贰拾叁元肆角伍分"});
    require_words("10.05", {"十点零五", "壹拾元零伍分"});
    require_words("0.5", {"零点五", "伍角"});
    require_words("12.00", {"十二点零零", "壹拾贰元整"});
    require_words("3.14159", {"三点一四一五九"});
    // 1. 和 .5 不算数字；日期也不在这里出，那是 T 模式的事。
    REQUIRE(words("1.").empty());
    REQUIRE(words(".5").empty());
    REQUIRE(words("1..2").empty());
    REQUIRE(words("2026.10.1").empty());
}

TEST_CASE(v_mode_evaluates_expressions_like_rust)
{
    // 算式：结果、算式=结果、金额（结果能当金额时才有）。
    require_words("1+2*3", {"7", "1+2*3=7", "柒元整"});
    require_words("1+2", {"3", "1+2=3", "叁元整"});
    require_words("2*(3+4)", {"14", "2*(3+4)=14", "壹拾肆元整"});
    require_words("0.1+0.2", {"0.3", "0.1+0.2=0.3", "叁角"});
    require_words("10-12", {"-2", "10-12=-2"});
    require_words("-(1-1)", {"0", "-(1-1)=0", "零元整"});
    // ^ 是乘方，% 是取余，同级左结合。
    require_words("2^10", {"1024", "2^10=1024", "壹仟零贰拾肆元整"});
    require_words("7%3", {"1", "7%3=1", "壹元整"});
    require_words("1/3", {"0.333333333333333", "1/3=0.333333333333333"});
    // 只看结果行：算式=结果那一行照抄输入，在这里没有信息量。
    const auto first_word = [](const char *code) { return words(code)[0]; };
    REQUIRE_EQ(first_word("2*6%4"), std::string("0"));
    REQUIRE_EQ(first_word("3*10%7"), std::string("2"));
    REQUIRE_EQ(first_word("6%4*2"), std::string("4"));
    REQUIRE_EQ(first_word("12/4*3"), std::string("9"));
    REQUIRE_EQ(first_word("1-2+3"), std::string("2"));
    REQUIRE_EQ(first_word("2+3*4^2"), std::string("50"));
    REQUIRE_EQ(first_word("1234567890123+1"), std::string("1234567890124"));
    REQUIRE_EQ(first_word("98765432101.55+1"), std::string("98765432102.55"));
    const auto max = words("(2^1023)*1.9999999999999998");
    REQUIRE_EQ(max.size(), static_cast<std::size_t>(2));
    REQUIRE_EQ(max[0], std::string("1.79769313486232e308"));
    REQUIRE_EQ(max[1], std::string("(2^1023)*1.9999999999999998=1.79769313486232e308"));
    REQUIRE_EQ(words("10^20"), std::vector<std::string>({"1e20", "10^20=1e20"}));
    REQUIRE_EQ(first_word("-2*3"), std::string("-6"));
}

TEST_CASE(v_mode_refuses_disputed_powers)
{
    // 链式乘方和乘方前的负号有歧义，不出候选；加括号才能算。
    for (const char *code : {"2^3^2", "-2^2", "3*-2^2", "-(1+1)^2", "2^-3^2"})
        REQUIRE(words(code).empty());
    const auto first_word = [](const char *code) { return words(code)[0]; };
    REQUIRE_EQ(first_word("2^(3^2)"), std::string("512"));
    REQUIRE_EQ(first_word("(2^3)^2"), std::string("64"));
    REQUIRE_EQ(first_word("(-2)^2"), std::string("4"));
    REQUIRE_EQ(first_word("-(2^2)"), std::string("-4"));
    REQUIRE_EQ(first_word("2^-2"), std::string("0.25"));
}

TEST_CASE(v_mode_rejects_incomplete_or_foreign_input)
{
    // 2**10 不再是乘方：* 后面紧跟 * 解析失败。写错、没写完、除零都不出候选。
    for (const char *code :
         {"", "1+", "(1+2", "1/0", "0/0", "*3", "2**10", "2*", "2**", "2^99999", "1+a", "１+2", "12a", "2(3)", "1+2)"})
    {
        REQUIRE(words(code).empty());
    }
    std::string result;
    REQUIRE(!metasequoia::local_modes::evaluate_v_mode_expression("2**10", result));
    REQUIRE(!metasequoia::local_modes::evaluate_v_mode_expression("2^3^2", result));
    REQUIRE(metasequoia::local_modes::evaluate_v_mode_expression("2^10", result));
    REQUIRE_EQ(result, std::string("1024"));
}

TEST_CASE(v_mode_formats_results_like_rust)
{
    using metasequoia::local_modes::v_mode_number_text;
    const auto text = [](double value) { return v_mode_number_text(value).value_or(std::string{}); };
    REQUIRE_EQ(text(0.1 + 0.2), std::string("0.3"));
    REQUIRE_EQ(text(0.1 * 3.0), std::string("0.3"));
    REQUIRE_EQ(text(-0.0), std::string("0"));
    REQUIRE_EQ(text(1e-7), std::string("1e-7"));
    REQUIRE_EQ(text(1e20), std::string("1e20"));
    REQUIRE_EQ(text(123456789012.6), std::string("123456789012.6"));
    REQUIRE_EQ(text(1.2345678901234), std::string("1.2345678901234"));
    REQUIRE_EQ(text(9007199254740991.0), std::string("9007199254740991"));
    REQUIRE_EQ(text(1.7976931348623157e308), std::string("1.79769313486232e308"));
    REQUIRE_EQ(text(-1.7976931348623157e308), std::string("-1.79769313486232e308"));
    REQUIRE(!v_mode_number_text(std::numeric_limits<double>::infinity()).has_value());
    REQUIRE(!v_mode_number_text(std::numeric_limits<double>::quiet_NaN()).has_value());
    REQUIRE(!v_mode_number_text(std::pow(2.0, 1023.0) * 2.0).has_value());
}

TEST_CASE(v_mode_commits_money_on_the_currency_symbol)
{
    REQUIRE_EQ(metasequoia::local_modes::v_mode_money_text("123"), std::string("壹佰贰拾叁元整"));
    REQUIRE_EQ(metasequoia::local_modes::v_mode_money_text("123.45"), std::string("壹佰贰拾叁元肆角伍分"));
    // 超过两位小数四舍五入到分，算式结果同样处理。
    REQUIRE_EQ(metasequoia::local_modes::v_mode_money_text("123.456"), std::string("壹佰贰拾叁元肆角陆分"));
    REQUIRE_EQ(metasequoia::local_modes::v_mode_money_text("10/3"), std::string("叁元叁角叁分"));
    REQUIRE_EQ(metasequoia::local_modes::v_mode_money_text("2^10"), std::string("壹仟零贰拾肆元整"));
    REQUIRE(metasequoia::local_modes::v_mode_money_text("1-9").empty());
    REQUIRE(metasequoia::local_modes::v_mode_money_text("2^3^2").empty());
    REQUIRE(metasequoia::local_modes::v_mode_money_text("abc").empty());
}

TEST_CASE(v_mode_uses_letters_to_select_and_currency_to_commit)
{
    using FanyImeVModeInput::IsCurrencySymbol;
    using FanyImeVModeInput::IsSelectionLetter;
    using FanyImeVModeInput::SelectionIndex;
    REQUIRE(IsSelectionLetter('a'));
    REQUIRE(IsSelectionLetter('z'));
    REQUIRE(IsSelectionLetter('A'));
    REQUIRE(!IsSelectionLetter('1') && !IsSelectionLetter('+') && !IsSelectionLetter('.'));
    REQUIRE_EQ(SelectionIndex('a'), 0);
    REQUIRE_EQ(SelectionIndex('A'), 0);
    REQUIRE_EQ(SelectionIndex('e'), 4);
    REQUIRE_EQ(SelectionIndex('z'), 25);
    REQUIRE_EQ(SelectionIndex('1'), -1);
    // Shift+4 在中文键盘上打出全角 ￥，半角 ¥ 也认。
    REQUIRE(IsCurrencySymbol(0xFFE5u));
    REQUIRE(IsCurrencySymbol(0x00A5u));
    REQUIRE(!IsCurrencySymbol(0x0024u));
}

TEST_CASE(v_mode_composition_follows_the_scheme_trigger)
{
    using FanyImeVModeInput::Trigger;
    const std::string upper = "V12";
    const std::string lower = "v12";
    const std::string word = "vip";
    // 全拼大小写都认；双拼只认大写；关着都不认。
    REQUIRE(FanyImeVModeInput::IsComposition(upper.data(), upper.size(), Trigger::AnyCase));
    REQUIRE(FanyImeVModeInput::IsComposition(lower.data(), lower.size(), Trigger::AnyCase));
    REQUIRE(FanyImeVModeInput::IsComposition(upper.data(), upper.size(), Trigger::UppercaseOnly));
    REQUIRE(!FanyImeVModeInput::IsComposition(lower.data(), lower.size(), Trigger::UppercaseOnly));
    REQUIRE(!FanyImeVModeInput::IsComposition(upper.data(), upper.size(), Trigger::Off));
    // 小写 v 后面接字母仍是普通输入。
    REQUIRE(!FanyImeVModeInput::IsComposition(word.data(), word.size(), Trigger::AnyCase));
    // ^ 和 % 是编码键，但不能开启 V 模式。
    REQUIRE(FanyImeVModeInput::IsOperator('^') && FanyImeVModeInput::IsOperator('%') &&
            FanyImeVModeInput::IsOperator('*'));
    REQUIRE(!FanyImeVModeInput::IsStartChar('^') && !FanyImeVModeInput::IsStartChar('%'));
    REQUIRE(FanyImeVModeInput::AcceptsAt(upper.data(), upper.size(), 2, '^', Trigger::UppercaseOnly));
    REQUIRE(!FanyImeVModeInput::AcceptsAt(upper.data(), upper.size(), 1, '%', Trigger::UppercaseOnly));
}
