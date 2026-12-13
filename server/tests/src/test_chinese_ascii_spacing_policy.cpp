#include "ipc/chinese_ascii_spacing_policy.h"
#include "tests/includes/test_framework.h"

using FanyImeIpc::ApplyChineseAsciiSpacing;

// UTF-8 bytes for the literals below are spelled out where the point is the
// codepoint class itself, mirroring test_candidate_text_policy.cpp.

// 我用Python写了3个脚本 -> 我用 Python 写了 3 个脚本
TEST_CASE(chinese_ascii_spacing_separates_han_from_letters_and_digits_within_one_commit)
{
    const std::string mixed = "\xE6\x88\x91\xE7\x94\xA8"
                              "Python"
                              "\xE5\x86\x99\xE4\xBA\x86"
                              "3"
                              "\xE4\xB8\xAA\xE8\x84\x9A\xE6\x9C\xAC";
    const std::string spaced = "\xE6\x88\x91\xE7\x94\xA8"
                               " Python "
                               "\xE5\x86\x99\xE4\xBA\x86"
                               " 3 "
                               "\xE4\xB8\xAA\xE8\x84\x9A\xE6\x9C\xAC";
    REQUIRE_EQ(ApplyChineseAsciiSpacing(mixed, ""), spaced);
}

TEST_CASE(chinese_ascii_spacing_uses_previous_commit_for_cross_commit_boundaries)
{
    const std::string han = "\xE6\x88\x91\xE7\x94\xA8";  // 我用
    const std::string han2 = "\xE5\x86\x99\xE4\xBA\x86"; // 写了
    REQUIRE_EQ(ApplyChineseAsciiSpacing("Python", han), std::string(" Python"));
    REQUIRE_EQ(ApplyChineseAsciiSpacing(han2, "Python"), std::string(" ") + han2);
    REQUIRE_EQ(ApplyChineseAsciiSpacing("\xE4\xB8\xAA", "3"), std::string(" \xE4\xB8\xAA")); // 个 after 3
    REQUIRE_EQ(ApplyChineseAsciiSpacing("3", han2), std::string(" 3"));
    // 上一段以空格结尾（英文模式补的尾随空格记进了显示文字）时不重复补。
    REQUIRE_EQ(ApplyChineseAsciiSpacing(han2, "Python "), han2);
    REQUIRE_EQ(ApplyChineseAsciiSpacing("Python", "\xE6\x88\x91\xE7\x94\xA8 "), std::string("Python"));
}

TEST_CASE(chinese_ascii_spacing_never_doubles_an_existing_space)
{
    const std::string already = "\xE6\x88\x91\xE7\x94\xA8"
                                " Python "
                                "\xE5\x86\x99\xE4\xBA\x86"
                                " 3 "
                                "\xE4\xB8\xAA";
    REQUIRE_EQ(ApplyChineseAsciiSpacing(already, ""), already);
    REQUIRE_EQ(ApplyChineseAsciiSpacing("  Python", "\xE6\x88\x91\xE7\x94\xA8"), std::string("  Python"));
}

TEST_CASE(chinese_ascii_spacing_leaves_same_class_and_punctuation_alone)
{
    REQUIRE_EQ(ApplyChineseAsciiSpacing("hello123world", "\xE6\x88\x91"), std::string(" hello123world"));
    REQUIRE_EQ(ApplyChineseAsciiSpacing("\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x96\xE7\x95\x8C", ""),
               std::string("\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x96\xE7\x95\x8C"));
    // 标点是 Other 类：汉字后跟标点、标点后跟字母都不补。
    REQUIRE_EQ(ApplyChineseAsciiSpacing("\xE4\xBD\xA0\xE5\xA5\xBD,world", ""),
               std::string("\xE4\xBD\xA0\xE5\xA5\xBD,world"));
    REQUIRE_EQ(ApplyChineseAsciiSpacing("world", "\xE4\xBD\xA0\xE5\xA5\xBD\xEF\xBC\x8C"), std::string("world"));
    // 全角字母不在范围内。
    REQUIRE_EQ(ApplyChineseAsciiSpacing("\xEF\xBC\xB1ython", "\xE6\x88\x91\xE7\x94\xA8"),
               std::string("\xEF\xBC\xB1ython"));
}

TEST_CASE(chinese_ascii_spacing_handles_empty_and_malformed_input)
{
    REQUIRE_EQ(ApplyChineseAsciiSpacing("", "\xE6\x88\x91\xE7\x94\xA8"), std::string(""));
    REQUIRE_EQ(ApplyChineseAsciiSpacing("Python", ""), std::string("Python"));
    // 非法 UTF-8 字节原样保留，不崩；它按 Other 类处理，后面跟的字母不因为它补空格。
    const std::string malformed = std::string("\xFF\xFE", 2) + "abc";
    REQUIRE_EQ(ApplyChineseAsciiSpacing(malformed, "\xE6\x88\x91\xE7\x94\xA8"), malformed);
    // 被截断的多字节序列原样保留。
    const std::string truncated = std::string("\xE4\xBD", 2);
    REQUIRE_EQ(ApplyChineseAsciiSpacing(truncated, "abc"), truncated);
}
