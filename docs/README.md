# 文档索引

按谁来读分开。

| 读者 | 索引 | 内容 |
|---|---|---|
| 用户 | [guide/](guide/README.md) | 安装、功能、Vim 模式、杀毒软件误报 |
| 改代码和发版的人 | [development/](development/README.md) | 项目结构、TSF 调试、跨模块设计、发版 |

两类读者都会对照的几份放在本层：

| 文档 | 内容 |
|---|---|
| [spec.md](spec.md) | 现行的跨组件规则在哪里定义、配置升级行为 |
| [glossary.md](glossary.md) | 本项目自定的词 |
| [code-signing-policy.md](code-signing-policy.md) | 代码签名策略 |
| [custom-shuangpin.example.toml](custom-shuangpin.example.toml) | 自定义双拼方案的写法样例 |
| [AGENTS.md](AGENTS.md) | 每类内容放哪、怎么写 |

组件自己的文档放在组件目录里，例如 `engine/docs/`（含实验记录[词库上下文重排](../engine/docs/context-candidate-rerank.md)）、`server/docs/`。决策记录见 [.agents/notes/](../.agents/notes/README.md)。
