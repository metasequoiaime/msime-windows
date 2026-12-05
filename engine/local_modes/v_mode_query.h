#pragma once

#include "../core/word_item.h"

#include <optional>
#include <string>
#include <vector>

namespace metasequoia::local_modes
{
// 候选行数的上限，与 Rust 版的 RESULT_LIMIT 一致。
constexpr int kResultLimit = 9;

// V 模式的候选，input 是 V（或全拼的 v）后面那一串，形状见 contracts/v_mode_input.h。
// 候选逐行照 Rust 版 expression.rs：同一串输入两版给出同样的行、同样的顺序、逐字相同的文字。
// 顺序固定，不调频（这批候选不进词库），只由输入决定。
//
// 纯数字转中文，整数部分要小于 10^15：
//   123      一百二十三、壹佰贰拾叁、壹佰贰拾叁元整
//   123.45   一百二十三点四五、壹佰贰拾叁元肆角伍分（超过两位小数不出金额）
//
// 含运算符的是算式，支持 + - * / % ^ 和括号、一元正负号，同级左结合：
//   2^10      1024、2^10=1024、壹仟零贰拾肆元整
//   1/3       0.333333333333333、1/3=0.333333333333333
// 链式乘方（2^3^2）和乘方前带负号（-2^2）有歧义，不出候选；加括号（2^(3^2)、(-2)^2）才能算。
// 除以零、写错或没写完时没有候选。日期不在这里出：那是 T 模式的事，与 Rust 版的有意差异。
std::vector<WordItem> query_v_mode(const std::string &input, int limit = kResultLimit);

// ￥ 直接上屏的金额：纯数字按分读，超过两位小数的算式结果四舍五入到分；不是合法输入时返回空串。
std::string v_mode_money_text(const std::string &input);

// 下面几个单独给出来供测试和别处复用。整数部分是十进制数字串，可以带前导零。
// 读法：一百二十三、十五、一万零一十；超过 16 位返回空串。
std::string chinese_number_reading(const std::string &digits);
// 大写：壹佰贰拾叁、壹拾伍；超过 16 位返回空串。
std::string chinese_financial_number(const std::string &digits);
// 金额大写：整数部分加至多两位小数，壹佰贰拾叁元肆角伍分；超出范围返回空串。
std::string chinese_money(const std::string &integer_digits, const std::string &fraction_digits);
// 算式求值的结果文本，不是合法算式或有歧义的乘方时返回 false。
bool evaluate_v_mode_expression(const std::string &expression, std::string &result);
// 结果数字的文本，照 Rust 版 format_number：整数且 |x| < 2^53 保留全部位，否则 15 位有效数字；
// 1e-6 到 1e16 之间写成小数，此外写成 1e20、1e-7、1.79769313486232e308；非有限返回空。
std::optional<std::string> v_mode_number_text(double value);
} // namespace metasequoia::local_modes
