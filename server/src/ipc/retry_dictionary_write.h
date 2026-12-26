#pragma once

namespace FanyImeIpc
{
// 调用 write（返回写入是否成功），失败时再调用，共 attempts 次，成功就停。返回最后是否写成。
// 两次调用之间不等待，write 自己等锁。
template <typename Write> bool RetryDictionaryWrite(int attempts, Write &&write)
{
    for (int attempt = 0; attempt < attempts; ++attempt)
    {
        if (write())
            return true;
    }
    return false;
}
} // namespace FanyImeIpc
