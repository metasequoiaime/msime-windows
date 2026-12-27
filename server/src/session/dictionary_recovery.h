#pragma once

#include <filesystem>
#include <string>

// 词库缺失时的兜底（#1593）。msime.db 由安装程序在安装时生成，那一步失败后输入法照样能启动，
// 但只剩谷歌拼音整句兜底给的一条候选，看起来像「每页候选数量」设置不生效。
namespace dictionary_recovery
{
// 安装时没能生成词库，安装程序就把词库文本源留在数据目录的这个子目录里。
// 名字与 installer/msime_setup.iss 的 KeptDictionarySourceName 一致。
inline constexpr wchar_t kKeptSourceDirectory[] = L"msime-dictionary-source";

enum class DictionaryState
{
    Usable,
    // 文件不在、是没有词表的空库，或内容已损坏：可以整个重建。
    Unusable,
    // 文件在，但打不开（权限、磁盘错误）：里面的数据可能是好的，不能重建覆盖它。
    Unreadable,
};

DictionaryState InspectMainDictionary(const std::filesystem::path &database);

enum class RecoveryResult
{
    NotNeeded,
    Rebuilt,
    // 生成程序不在，多半被安全软件隔离了。单独列出来：不先放行它，重装也没用。
    ToolMissing,
    // 没有留下文本源。
    NoSource,
    Failed,
    Unreadable,
};

// 必须在任何引擎会话打开词库之前调用：替换文件时不能有人占着它。重建要十几秒到一分钟，期间阻塞。
RecoveryResult RecoverMainDictionary(const std::filesystem::path &data_dir, const std::filesystem::path &tools_dir);

// 给用户看的说明；不需要提示时为空。
std::wstring DescribeForUser(RecoveryResult result, const std::filesystem::path &data_dir);

// 本进程 exe 所在目录，词库生成与回放程序和它放在一起。
std::filesystem::path ExecutableDirectory();
} // namespace dictionary_recovery
