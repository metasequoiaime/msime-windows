#pragma once

// 本地语音模型包（sherpa-onnx 发的 *.tar.bz2）的进程内解包：bzip2 自己解，tar 头自己读。
//
// 不借系统 tar.exe：Windows 自带的 bsdtar 把 bz2 交给外部 bzip2.exe 过滤，机器上没有这个程序就整包解不开，
// 还把「缺 bzip2」报成「压缩包不完整」（issue #1603）。进程内解则不依赖 PATH、不启子进程，也就没有句柄继承
// 与工作目录那套约定要维护。

#include <Windows.h>

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace bz2_tar
{

struct Spec
{
    // 压缩包顶层目录。root 之外的成员跳过（现实包会夹带 pax_global_header、__MACOSX/、同级 LICENSE）。
    std::string root;
    // 需要的成员，相对 root。写成文件名只取这一项，写成目录名取整棵子树；没点名的成员直接跳过。
    std::vector<std::string> wanted;
    // 落盘前从相对路径前端丢掉几段：运行库包里的 lib/ 不该跟着落地。
    int strip = 0;
    // 解出的总字节上限，只拦构造过的包把盘写满。0 表示不限。
    unsigned long long budget = 0;
    // 压缩包字节数，只用来按比例报进度；<=0 不报。
    long long compressed_size = 0;
};

// 从已打开（且最好已锁住）的句柄解到 destination，只落 Spec 点名的成员，失败时半成品留在原地由调用方清理。
// on_progress 收到 0-100，可为空。返回 false 时 error 是可直接给用户看的说明。
bool Extract(HANDLE archive, const std::filesystem::path &destination, const Spec &spec,
             const std::function<void(int percent)> &on_progress, std::string &error);

} // namespace bz2_tar
