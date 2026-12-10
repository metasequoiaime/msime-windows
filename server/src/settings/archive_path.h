#pragma once

#include <string_view>

namespace archive_path
{

// 归档成员路径能不能安全地落到 Windows 目录树里：拒绝对路径、盘符、反斜杠与 ADS 冒号、控制字符，
// 拒空段与 "."/".."（不许爬出目标目录），拒尾随点号/空格（Windows 会悄悄吃掉它们）和设备名。
//
// ZIP 与 tar.bz2 两条解包路径共用这一条规则：写侧和读侧都拦，构造过的归档根本走不到落盘。
bool IsSafeArchivePath(std::string_view path);

} // namespace archive_path
