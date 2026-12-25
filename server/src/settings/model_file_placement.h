#pragma once

#include <Windows.h>

#include <filesystem>
#include <string>

namespace model_file
{

// 把 source 换到 target 上。target 被别的进程以 FILE_SHARE_DELETE 打开或映射着时照样换得成，
// 对方继续读到旧内容。失败时返回错误码，两个文件都原样不动；成功返回 ERROR_SUCCESS。
DWORD Replace(const std::filesystem::path &source, const std::filesystem::path &target);

// 正打开着 file 的进程的映像名，逗号分隔；查不到时为空。
std::string HoldersOf(const std::filesystem::path &file);

} // namespace model_file
