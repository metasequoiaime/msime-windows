#include "v_mode_query.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace metasequoia::local_modes
{
namespace
{
constexpr const char *kReadingDigits[] = {"零", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
constexpr const char *kFinancialDigits[] = {"零", "壹", "贰", "叁", "肆", "伍", "陆", "柒", "捌", "玖"};
constexpr const char *kReadingUnits[] = {"", "十", "百", "千"};
constexpr const char *kFinancialUnits[] = {"", "拾", "佰", "仟"};
constexpr const char *kGroupUnits[] = {"", "万", "亿", "万亿"};
// 万亿以上没有通用的读法，读法和大写都只到 16 位。
constexpr std::size_t kMaxIntegerDigits = 16;
// 括号嵌套的上限，防止病态输入把递归下降打爆栈。
constexpr int kMaxExpressionDepth = 64;
// 能进 V 模式算式的全部字符，与 Rust 版的 SPELLING_SYMBOLS 是同一张表。表外字符一出，整串没有候选。
constexpr const char *kSpellingSymbols = "0123456789+-*/.()%^";
// 结果保留 15 位有效数字；整数部分小于 2^53 的不用舍入，双精度本来就精确。
constexpr int kSignificantDigits = 15;
constexpr double kExactIntegerLimit = 9007199254740992.0;

bool all_digits(const std::string &text)
{
    return !text.empty() &&
           std::all_of(text.begin(), text.end(), [](unsigned char ch) { return ch >= '0' && ch <= '9'; });
}

bool is_digit(char ch)
{
    return ch >= '0' && ch <= '9';
}

std::string strip_leading_zeros(const std::string &digits)
{
    const std::size_t first = digits.find_first_not_of('0');
    return first == std::string::npos ? std::string{} : digits.substr(first);
}

// 去掉前导零后是否不小于 limit（同为十进制数字串）。Rust 版的纯数字上限是 10^15，读法上限是 16 位。
bool digits_at_least(const std::string &digits, const char *limit)
{
    const std::string trimmed = strip_leading_zeros(digits);
    if (trimmed.empty())
        return false;
    return trimmed.size() > std::strlen(limit) || (trimmed.size() == std::strlen(limit) && trimmed >= limit);
}

// 四位以内的一节，节内的零按「中间有零读一个零，末尾的零不读」处理。
std::string group_text(unsigned group, const char *const *digits, const char *const *units)
{
    static constexpr unsigned kPowers[] = {1000, 100, 10, 1};
    std::string text;
    bool pending_zero = false;
    for (int position = 0; position < 4; ++position)
    {
        const unsigned digit = group / kPowers[position] % 10;
        if (digit == 0)
        {
            pending_zero = !text.empty();
            continue;
        }
        if (pending_zero)
        {
            text += digits[0];
            pending_zero = false;
        }
        text += digits[digit];
        text += units[3 - position];
    }
    return text;
}

// 按四位一节从高到低拼，节与节之间：前面有数、这一节不满千或中间隔了全零的节，就补一个零。
std::string integer_text(const std::string &digits_text, bool financial)
{
    const char *const *digits = financial ? kFinancialDigits : kReadingDigits;
    const char *const *units = financial ? kFinancialUnits : kReadingUnits;
    const std::string digits_only = strip_leading_zeros(digits_text);
    if (digits_only.empty())
        return digits[0];
    if (digits_only.size() > kMaxIntegerDigits)
        return {};

    const std::size_t group_count = (digits_only.size() + 3) / 4;
    const std::size_t head = digits_only.size() - (group_count - 1) * 4;
    std::string text;
    bool need_zero = false;
    for (std::size_t index = 0; index < group_count; ++index)
    {
        const std::size_t start = index == 0 ? 0 : head + (index - 1) * 4;
        const std::size_t length = index == 0 ? head : 4;
        const unsigned group = static_cast<unsigned>(std::stoul(digits_only.substr(start, length)));
        if (group == 0)
        {
            need_zero = true;
            continue;
        }
        if (!text.empty() && (need_zero || group < 1000))
            text += digits[0];
        need_zero = false;
        text += group_text(group, digits, units);
        text += kGroupUnits[group_count - 1 - index];
    }
    // 读法里打头的「一十」说成「十」：十五、十万；大写照写「壹拾」。
    if (!financial && text.rfind("一十", 0) == 0)
        text.erase(0, std::strlen("一"));
    return text;
}

std::string spelled_digits(const std::string &digits, const char *const *table)
{
    std::string text;
    for (const char digit : digits)
        text += table[digit - '0'];
    return text;
}

// 纯数字：整数，或「整数.小数」，各至少一位。
bool split_number(const std::string &input, std::string &integer, std::string &fraction)
{
    const std::size_t dot = input.find('.');
    integer = input.substr(0, dot);
    fraction = dot == std::string::npos ? std::string{} : input.substr(dot + 1);
    return all_digits(integer) && (dot == std::string::npos || all_digits(fraction));
}

bool is_plain_number(const std::string &input)
{
    return input.find_first_not_of("0123456789.") == std::string::npos;
}

// 金额：恰好两位小数时按分读；超过两位（算式结果常常是 3.333333）先四舍五入到分。
std::string money_for_parts(const std::string &integer, const std::string &fraction)
{
    if (fraction.size() <= 2)
        return chinese_money(integer, fraction);
    const double value = std::strtod((integer + "." + fraction).c_str(), nullptr);
    if (!std::isfinite(value) || std::fabs(value) >= 1e13)
        return {};
    const long long cents = std::llround(value * 100.0);
    char buffer[16] = {};
    std::snprintf(buffer, sizeof(buffer), "%02lld", cents % 100);
    return chinese_money(std::to_string(cents / 100), std::string(buffer, 2));
}

// 候选里的金额行：照 Rust 版 amount_in_capitals，只认非负、至多两位小数、整数部分小于 10^15，超过就不出。
std::optional<std::string> amount_in_capitals(const std::string &number)
{
    std::string integer;
    std::string fraction;
    if (!split_number(number, integer, fraction))
        return std::nullopt;
    if (digits_at_least(integer, "1000000000000000"))
        return std::nullopt;
    const std::string text = chinese_money(integer, fraction);
    return text.empty() ? std::nullopt : std::optional<std::string>(text);
}

// 纯数字的候选行，照 Rust 版 number_rows：整数是 小写读法、大写读法、金额；小数是 小写点读、金额（至多两位小数
// 才有）。整数部分不小于 10^15 时整串没有候选。
std::vector<std::string> number_rows(const std::string &input)
{
    std::string integer;
    std::string fraction;
    if (!split_number(input, integer, fraction))
        return {};
    if (digits_at_least(integer, "1000000000000000"))
        return {};

    std::vector<std::string> texts;
    const std::string reading = integer_text(integer, false);
    const std::string financial = integer_text(integer, true);
    if (fraction.empty())
    {
        texts.push_back(reading);
        texts.push_back(financial);
        const std::optional<std::string> amount = amount_in_capitals(input);
        if (amount)
            texts.push_back(*amount);
    }
    else
    {
        texts.push_back(reading + "点" + spelled_digits(fraction, kReadingDigits));
        const std::optional<std::string> amount = amount_in_capitals(input);
        if (amount)
            texts.push_back(*amount);
    }
    return texts;
}

// 算式的候选行，照 Rust 版 expression_rows：结果、算式=结果、金额（结果能当金额时才有）。
std::vector<std::string> expression_rows(const std::string &input, const std::string &result)
{
    std::vector<std::string> texts{result, input + "=" + result};
    const std::optional<std::string> amount = amount_in_capitals(result);
    if (amount)
        texts.push_back(*amount);
    return texts;
}

// 链式乘方和乘方前的负号有歧义（2^3^2 是 2^(3^2) 还是 (2^3)^2？-2^2 是 -4 还是 4？），照 Rust 版
// power_is_disputed 判定：这两种写法不出候选，用户加括号消歧后才能算。判定在求值之前，与 Rust 同序。
bool power_is_disputed(const std::string &code)
{
    // 从 index 起跳过一个操作数（可带正负号），返回停下来处的位置：先跳符号，再跳数字（可带小数点）或整个括号组。
    const auto operand_end = [&](std::size_t index) {
        while (index < code.size() && (code[index] == '+' || code[index] == '-'))
            ++index;
        if (index < code.size() && code[index] == '(')
        {
            int depth = 1;
            ++index;
            while (index < code.size())
            {
                if (code[index] == ')')
                {
                    --depth;
                    if (depth == 0)
                    {
                        ++index;
                        break;
                    }
                }
                else if (code[index] == '(')
                {
                    ++depth;
                }
                ++index;
            }
        }
        else
        {
            while (index < code.size() && (is_digit(code[index]) || code[index] == '.'))
                ++index;
        }
        return index;
    };
    const auto is_operand_start_sign = [&](std::size_t index) {
        return code[index] == '-' &&
               (index == 0 || code[index - 1] == '+' || code[index - 1] == '-' || code[index - 1] == '*' ||
                code[index - 1] == '/' || code[index - 1] == '%' || code[index - 1] == '^' || code[index - 1] == '(');
    };
    for (std::size_t index = 0; index < code.size(); ++index)
    {
        const bool sign = is_operand_start_sign(index);
        if (code[index] == '^' || sign)
        {
            const std::size_t end = operand_end(index + 1);
            if (end < code.size() && code[end] == '^')
                return true;
        }
    }
    return false;
}

// 求值语法照 exmex（Rust 版用的库）：sum → term → power → unary → primary，同级左结合，一元正负号比所有
// 二元运算符都紧。
class ExpressionParser
{
  public:
    explicit ExpressionParser(const std::string &text) : text_(text)
    {
    }

    bool parse(double &value)
    {
        return sum(value, 0) && position_ == text_.size();
    }

  private:
    bool sum(double &value, int depth)
    {
        if (!term(value, depth))
            return false;
        while (position_ < text_.size() && (text_[position_] == '+' || text_[position_] == '-'))
        {
            const char op = text_[position_++];
            double right = 0;
            if (!term(right, depth))
                return false;
            value = op == '+' ? value + right : value - right;
        }
        return true;
    }

    bool term(double &value, int depth)
    {
        if (!power(value, depth))
            return false;
        while (position_ < text_.size() &&
               (text_[position_] == '*' || text_[position_] == '/' || text_[position_] == '%'))
        {
            const char op = text_[position_++];
            double right = 0;
            if (!power(right, depth))
                return false;
            if (op == '*')
                value = value * right;
            else if (op == '/')
                value = value / right;
            else
                value = std::fmod(value, right);
        }
        return true;
    }

    // ^ 左结合（和 exmex 一样），所以 2^3^2 求值层是 512；不出候选靠上面的 power_is_disputed。
    bool power(double &value, int depth)
    {
        if (!unary(value, depth))
            return false;
        while (position_ < text_.size() && text_[position_] == '^')
        {
            ++position_;
            double exponent = 0;
            if (!unary(exponent, depth + 1))
                return false;
            value = std::pow(value, exponent);
        }
        return true;
    }

    bool unary(double &value, int depth)
    {
        if (depth > kMaxExpressionDepth || position_ >= text_.size())
            return false;
        const char ch = text_[position_];
        if (ch == '+' || ch == '-')
        {
            ++position_;
            if (!unary(value, depth + 1))
                return false;
            value = ch == '-' ? -value : value;
            return true;
        }
        return primary(value, depth);
    }

    bool primary(double &value, int depth)
    {
        if (depth > kMaxExpressionDepth || position_ >= text_.size())
            return false;
        if (text_[position_] == '(')
        {
            ++position_;
            if (!sum(value, depth + 1) || position_ >= text_.size() || text_[position_] != ')')
                return false;
            ++position_;
            return true;
        }
        return number(value);
    }

    // 数字至少一位，小数点两边都要有数字：1.、.5、1.2.3 都不认。
    bool number(double &value)
    {
        const std::size_t start = position_;
        while (position_ < text_.size() && is_digit(text_[position_]))
            ++position_;
        if (position_ == start)
            return false;
        if (position_ < text_.size() && text_[position_] == '.')
        {
            ++position_;
            if (position_ >= text_.size() || !is_digit(text_[position_]))
                return false;
            while (position_ < text_.size() && is_digit(text_[position_]))
                ++position_;
        }
        value = std::strtod(text_.substr(start, position_ - start).c_str(), nullptr);
        return true;
    }

    const std::string &text_;
    std::size_t position_ = 0;
};

// 指数写法照 Rust 的 {:e}：不带 + 号，指数不补零。
std::string rust_exponent(std::string text)
{
    const std::size_t e = text.find('e');
    if (e == std::string::npos)
        return text;
    std::string mantissa = text.substr(0, e);
    std::string exponent = text.substr(e + 1);
    bool negative = false;
    if (!exponent.empty() && (exponent.front() == '+' || exponent.front() == '-'))
    {
        negative = exponent.front() == '-';
        exponent.erase(0, 1);
    }
    const std::size_t first = exponent.find_first_not_of('0');
    exponent = first == std::string::npos ? std::string("0") : exponent.substr(first);
    return mantissa + "e" + (negative ? "-" : "") + exponent;
}

std::optional<std::string> format_number(double value)
{
    if (!std::isfinite(value))
        return std::nullopt;
    double rounded = value;
    if (!(std::fmod(value, 1.0) == 0.0 && std::fabs(value) < kExactIntegerLimit))
    {
        char buffer[64] = {};
        std::snprintf(buffer, sizeof(buffer), "%.*e", kSignificantDigits - 1, value);
        const std::string text = rust_exponent(buffer);
        rounded = std::strtod(text.c_str(), nullptr);
        if (!std::isfinite(rounded))
            return text;
    }
    if (rounded == 0.0)
        rounded = 0.0;
    const double magnitude = std::fabs(rounded);
    char buffer[64] = {};
    if (magnitude != 0.0 && !(magnitude >= 1e-6 && magnitude < 1e16))
    {
        const std::to_chars_result scientific =
            std::to_chars(buffer, buffer + sizeof(buffer), rounded, std::chars_format::scientific);
        if (scientific.ec != std::errc())
            return std::nullopt;
        return rust_exponent(std::string(buffer, scientific.ptr));
    }
    const std::to_chars_result fixed =
        std::to_chars(buffer, buffer + sizeof(buffer), rounded, std::chars_format::fixed);
    if (fixed.ec != std::errc())
        return std::nullopt;
    return std::string(buffer, fixed.ptr);
}
} // namespace

std::string chinese_number_reading(const std::string &digits)
{
    return all_digits(digits) ? integer_text(digits, false) : std::string{};
}

std::string chinese_financial_number(const std::string &digits)
{
    return all_digits(digits) ? integer_text(digits, true) : std::string{};
}

std::string chinese_money(const std::string &integer_digits, const std::string &fraction_digits)
{
    if (!all_digits(integer_digits) || fraction_digits.size() > 2 ||
        (!fraction_digits.empty() && !all_digits(fraction_digits)))
        return {};
    const std::string integer = integer_text(integer_digits, true);
    if (integer.empty())
        return {};
    const bool integer_zero = strip_leading_zeros(integer_digits).empty();
    const unsigned jiao = fraction_digits.size() >= 1 ? static_cast<unsigned>(fraction_digits[0] - '0') : 0;
    const unsigned fen = fraction_digits.size() >= 2 ? static_cast<unsigned>(fraction_digits[1] - '0') : 0;

    std::string text = integer_zero ? std::string{} : integer + "元";
    if (jiao == 0 && fen == 0)
        return integer_zero ? std::string(kFinancialDigits[0]) + "元整" : text + "整";
    if (jiao > 0)
        text += std::string(kFinancialDigits[jiao]) + "角";
    else if (!integer_zero)
        text += kFinancialDigits[0]; // 壹佰元零伍分
    if (fen > 0)
        text += std::string(kFinancialDigits[fen]) + "分";
    return text;
}

bool evaluate_v_mode_expression(const std::string &expression, std::string &result)
{
    double value = 0;
    if (expression.empty() || power_is_disputed(expression) || !ExpressionParser(expression).parse(value))
        return false;
    const std::optional<std::string> text = format_number(value);
    if (!text)
        return false;
    result = *text;
    return true;
}

std::optional<std::string> v_mode_number_text(double value)
{
    return format_number(value);
}

std::vector<WordItem> query_v_mode(const std::string &input, int limit)
{
    if (limit <= 0 || input.empty() || input.find_first_not_of(kSpellingSymbols) != std::string::npos)
        return {};

    std::vector<std::string> texts;
    if (is_plain_number(input))
        texts = number_rows(input);
    else
    {
        std::string result;
        if (evaluate_v_mode_expression(input, result))
            texts = expression_rows(input, result);
    }

    const std::size_t count = std::min(texts.size(), static_cast<std::size_t>(std::min(limit, kResultLimit)));
    std::vector<WordItem> results;
    results.reserve(count);
    for (std::size_t index = 0; index < count; ++index)
        results.emplace_back("", std::move(texts[index]), static_cast<std::int64_t>(count - index),
                             CandidateSource::Generated);
    return results;
}

std::string v_mode_money_text(const std::string &input)
{
    if (input.empty())
        return {};
    std::string integer;
    std::string fraction;
    if (is_plain_number(input))
    {
        if (!split_number(input, integer, fraction))
            return {};
        return money_for_parts(integer, fraction);
    }
    std::string result;
    if (!evaluate_v_mode_expression(input, result))
        return {};
    const bool negative = !result.empty() && result.front() == '-';
    if (negative || !split_number(result, integer, fraction))
        return {};
    return money_for_parts(integer, fraction);
}
} // namespace metasequoia::local_modes
