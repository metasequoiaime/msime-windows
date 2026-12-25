# 决策：用户自选的输入法图标，文件名随内容变

Status: implemented

## 决策

所选图标存成 `MetasequoiaImeTip-<16 位内容哈希>.ico`，不原地覆盖 `MetasequoiaImeTip.ico`。换图标后提示用户自己重启「Windows 资源管理器」，程序不结束它。

## 理由

- shell 按路径缓存语言配置图标，原地覆盖后 Win+Space 一直显示旧图标，直到资源管理器重启。
- 路径变了之后 explorer.exe 仍要重启才显示新图标（真机确认过）。
- 资源管理器是用户的桌面会话，静默重启会丢掉打开的窗口状态。

## 排除方案

- 原地覆盖固定文件名。
- 程序自动结束 explorer.exe。

## 相关

现行约束见 [`windows/AGENTS.md`〈资源、注册与日志〉](../../../../windows/AGENTS.md#资源注册与日志)。
