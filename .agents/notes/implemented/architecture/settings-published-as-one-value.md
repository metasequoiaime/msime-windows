# 决策：全部设置是一份不可变的值，整份替换

Status: implemented

## 决策

- `server/src/config` 的全部设置项（含表驱动的开关、单选项、同步、语音、AI、翻译快照和 vim 应用名单）放在一个 `ImeSettings` 里。读方取 `CurrentImeSettings()`，拿到的那一份此后不变。
- 写方只有两条路，都持同一把写锁：重载（`LoadImeConfig`）和 `EditImeSettings`。都是复制当前值、改副本、整份发布。
- `EditImeSettings` 的回调返回 `false` 时副本照样发布。所以副本里只放已经写进文件、或原本就先改内存的改动，写失败时内存停在哪一步由各 setter 自己决定。
- 回调里不能再调 `SetConfigured*`、`SetAiAssistantProviders`、`ReloadImeConfigIfChanged` 或 `ReadLoadedImeConfig`：写锁不可重入。要复用另一个 setter 的逻辑，抽成接收 `ImeSettings &` 的函数。
- 回调里要读设置就读副本，不调 `GetConfigured*`：读取函数看到的是改之前的那一份。
- 回调里写文件后的配置变更通知推迟到发布并释放写锁之后发出。
- 读取函数按值返回。不要把 `CurrentImeSettings()->成员` 绑到引用上或直接放进范围 `for`：那个临时指针一析构，这份设置可能就没了。
- 写方持锁时可能在等落盘。界面线程的定时轮询走 `TryReloadAndReadImeConfig`，拿不到锁就跳过，下一轮再看，候选窗和按键不跟着停。
- 运行时的中英日切换（`g_active_input_mode`）不是设置，单独保留。

## 理由

旧做法是约 99 个无锁的可变全局，重载和 setter 原地改写，别的线程同时按引用读，字符串和容器会读到已释放的内存。

## 排除方案

- 每项设置各自加锁或改原子：读方仍可能看到一半新一半旧，新增一项还要记得加保护。
- 读方每线程缓存一份、按版本号刷新：同一线程在取到引用后再调一次读取函数就可能把它换掉，省下的只是一次短锁。
