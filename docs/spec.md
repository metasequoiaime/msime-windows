# 现行规则

跨组件的现行规则在下表指向的位置定义，改规则时改那一处。

| 规则 | 定义在 |
|---|---|
| 进程与组件边界、协议的唯一来源 | [根 AGENTS.md〈组件之间的边界〉](../AGENTS.md#组件之间的边界) |
| 握手、版本与能力位、新旧两端的兼容 | [engine/contracts/README.md](../engine/contracts/README.md) |
| TSF 侧收发消息的规则 | [windows/AGENTS.md〈IPC 协议〉](../windows/AGENTS.md#ipc-协议单一契约) |
| 按键处理失败时用户看到什么 | [windows/AGENTS.md〈按键失败〉](../windows/AGENTS.md#按键失败不回放) |
| 全拼分表命名 | [engine/AGENTS.md〈全拼分表命名〉](../engine/AGENTS.md#全拼分表命名跨仓硬约定) |
| 用户数据的合并规则 | [user-data-sync.md〈数据域与合并规则〉](development/user-data-sync.md#数据域与合并规则) |
| 数据目录的解析与安装卸载时的处理 | [installer/README.md〈数据目录〉](../installer/README.md#数据目录) |
| 产品输入怎么固定 | [product-release.md](development/product-release.md) |

## 配置升级

安装新版后，Server 以出厂模板为骨架重建用户的 `config.toml`（`server/src/config/ime_config_template.cpp`）：

- 模板里没有的键被丢弃，用户填过真值的凭证键除外（`ReapplyRealCredentials` 会写回）。改名或拆分过的键由 `MergeTomlIntoTemplate` 逐个迁移。
- 用户改过的值保留。
- 仍等于上一版默认值的键跟随新默认值；`KeepsPreviousDefaultOnUpgrade` 里登记的键除外，它们保留原值。
- 新增的键，老用户拿到的是模板里的默认值。要让他们保持旧行为，在 `MergeTomlIntoTemplate` 里给缺这个键的老配置补值（例如 `input.enumeration_comma_slash`）；登记进 `KeepsPreviousDefaultOnUpgrade` 对新键不起作用。
- 没有上一版默认值可比时，保留用户的值。
