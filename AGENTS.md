# AGENTS.md — 水杉输入法 Windows 端

组织级约定和跨仓边界见 [组织 AGENTS.md](https://github.com/metasequoiaime/.github/blob/main/AGENTS.md)。

本文件只放每次改动都要知道的规矩。

## 动手前按任务读

| 要做什么 | 先读 |
|---|---|
| 改按键、焦点、edit session、管道客户端、注册（`windows/`） | [windows/AGENTS.md](windows/AGENTS.md) |
| 改候选、配置、词库、管道服务、各窗口与设置页（`server/`） | [server/AGENTS.md](server/AGENTS.md) |
| 改输入会话、候选查询、辅助码（`engine/`） | [engine/AGENTS.md](engine/AGENTS.md) |
| 改语音模块（`engine/voice/`） | [engine/voice/AGENTS.md](engine/voice/AGENTS.md) |
| 改皮肤（`skins/`）、设置页的元素或文案 | [skins/README.md](skins/README.md)、[server/AGENTS.md 的窗口一节](server/AGENTS.md#窗口与设置窗口的维护边界)（要同步更新设计参考稿） |
| 改控件库 `msimeui`（`ui/`） | [ui/AGENTS.md](ui/AGENTS.md) |
| 新增或改配置项、改出厂默认值 | 下面〈组件之间的边界〉、[docs/spec.md 的配置升级](docs/spec.md#配置升级)、[server/AGENTS.md](server/AGENTS.md) |
| 增改 IPC 消息 | [engine/contracts/README.md](engine/contracts/README.md)、[windows/AGENTS.md 的 IPC 协议](windows/AGENTS.md#ipc-协议单一契约) |
| 在真实软件里实测、发版前测试 | 下面〈在实际软件里实测〉、[docs/development/release-testing.md](docs/development/release-testing.md) |
| 打包、签名、发版、改产品锁 | [docs/development/product-release.md](docs/development/product-release.md)、[installer/README.md](installer/README.md) |
| 构建、提交前检查 | [CONTRIBUTING.md](CONTRIBUTING.md) |
| 查现行的跨组件规则和术语 | [docs/spec.md](docs/spec.md)、[docs/glossary.md](docs/glossary.md) |
| 写文档或决策记录 | [docs/AGENTS.md](docs/AGENTS.md) |

改一个组件之前先确认它有没有自己的 AGENTS.md，那份比本文件更具体。有的工具不会自动读子目录里的这份文件，要自己打开。各目录放什么见 [docs/development/project-structure.md](docs/development/project-structure.md)。

## 分支与提交

- 默认分支是 `develop`：日常改动从 `develop` 切分支并合回 `develop`。
- `main` 是发布分支，只在发版时由维护者从 `develop` 合入，`release.yml` 也只监听 `main`。合进去之后会自动构建、签名，并对外发布「自动构建」预发布版，中间没有人工确认；这批提交里有没有 `fix:`、`feat:` 决定出不出新版本。特性分支直接提到 `main` 会被 `Branch guard` 拦下。见[组织 AGENTS.md 的分支模型](https://github.com/metasequoiaime/.github/blob/main/AGENTS.md#分支模型)。
- 提交信息用 `type(scope): 摘要`，scope 用目录名（`windows`、`server`、`engine`、`ui`、`installer`）。不要添加 `Co-Authored-By`、`Generated with` 或其他 AI 生成标记。
- 一次改动同时涉及 `windows/`、`server/` 和 `engine/` 时，放在同一个 PR 里。
- 只暂存本次任务涉及的显式路径，禁止 `git add -A` / `git add .`。

## 组件之间的边界

Windows 端的全部一方源码在本仓。**合仓改变的是仓库数量，不是运行时结构**：DLL 与 Server 仍是两个进程、隔着版本化的命名管道；`ui/` 仍是不依赖输入法业务的通用 GUI 库。不要因为它们现在在同一棵树里，就在组件之间直接互相 include 或共享全局状态。

- **协议的唯一来源是 `engine/contracts/`**。IPC 线格式、opcode、语音分帧和设置窗口的消息定义（`engine/contracts/webview/`，名字是历史遗留）都在那里，`windows/` 和 `server/` 各自引用同一份头文件。不要在任何一侧重新定义或复制一份。
- **`ui/` 不许反向依赖产品**。它不读 Server 配置、IPC、引擎、词库或全局输入状态；业务通过数据和回调接入。`ui/scripts/check-boundary.py` 在 CI 里检查已知的反向依赖，新增依赖会红。
- **界面只有 Direct2D 一套**，不要再引入浏览器内核或网页前端。窗口、设置进程与设计参考稿见 [server/AGENTS.md](server/AGENTS.md#窗口与设置窗口的维护边界)。
- **候选与输入状态的权威在 Server 和引擎**，界面只负责展示和发出用户动作，不要在 presenter 或设置窗口里复制状态机。
- **界面文字直接用简体中文写在代码里，不做多语言**，没有 i18n 框架和语言包，也不要再引入。唯一的例外是设置窗口的「繁体显示」开关，见 [server/AGENTS.md](server/AGENTS.md#窗口与设置窗口的维护边界)。
- **新增配置项必须同时写进出厂模板 `installer/default_config/config.default.toml`。** 这个文件是安装包真正打进去的那一份，Server 升级时用 `MergeConfigIntoTemplate` 以它为骨架重建用户配置：**模板里没有的键会被丢弃**。只在 `ime_config.cpp` 里加读取和默认值，代码本身能跑，但用户在设置页改过的值会在下次升级时静默消失，而且没有任何编译期或运行期报错。同一个提交里要一并更新的还有 `server/assets/config/config.toml`（开发和 CI 测试用的工作配置），以及设置页的配置读写映射。没有副作用和联动、输入框里的 TSF DLL 不读、也不是整组交出的开关与下拉项，在 `server/src/config/bool_config_items.h` 或 `value_config_items.h` 加一行即可（枚举名等于键名的大驼峰），读写、快照、分发都由表生成。其余的手写：`server/src/settings/settings_config_bridge.cpp` 里 `BuildConfigMessage` 的字段列表和 `ApplyConfigUpdate` 的 `path == "..."` 分发两边都要加，漏掉任一边的表现是「设置页能点，重开就回退」。TSF DLL 也要用的开关，在 `engine/contracts/host_settings.h` 的 `FANY_IME_HOST_SWITCHES` 加一行，再在 `server/src/config/host_settings_view.cpp` 的 `Configured` 加读取器；不要在 `windows/` 里另写读 `config.toml` 的分支。会把内容发到外面的开关，读法写 `FlagThatSendsTextOut`。
- **`engine/` 是本仓的一等代码，不是 vendored 第三方。** 需要为 Windows 改引擎就直接改。哪几个子目录是上游副本见 [engine/AGENTS.md](engine/AGENTS.md)，来源与裁剪清单见 [engine/UPSTREAM.md](engine/UPSTREAM.md)。

## 构建

- **用户想编译验证但没装工具链时，优先用 dev-build workflow 而不是让用户装 vcpkg**，触发、下载与安装步骤见 [CONTRIBUTING.md](CONTRIBUTING.md#没有本地工具链时dev-build-workflow)。
- 没有顶层聚合的 `CMakeLists.txt`，这是有意的：`windows/`（静态 CRT）、`server/`（动态 CRT）、`ui/` 各自用 `cmake -S <目录>` 配置，见 [CONTRIBUTING.md](CONTRIBUTING.md#构建)。
- 构建 `windows/` 或 `server/` 前先 `git submodule update --init --recursive`。引擎普通 clone 即可。
- 格式会卡 CI。版本固定为 clang-format `18.1.8`，不要用 PATH 上的 `clang-format`；Windows 上用 `.\scripts\format.ps1`（加 `-Write` 就地修复），不用 `format.sh`。见 [CONTRIBUTING.md](CONTRIBUTING.md#提交前)。
- 改签名相关代码前，先看清改的是正式发布、Nightly 还是 Dev build 哪一条通道，见 [installer/README.md](installer/README.md#三个通道怎么选)。

## 在实际软件里实测

输入行为的改动（按键、上屏、焦点、候选窗）由 agent 自己到真实软件里测，不要写完代码就把实测留给用户；会封号的软件除外，见下面第一条。单元测试和 pipe-probe 通过不能代替这一步。发版前还要按[功能清单](docs/development/release-testing.md)完整测一轮。

- **微信这类可能封号的软件只能由用户手动测。** 微信、QQ、企业微信等会检测自动化操作的聊天软件，以及带反作弊的游戏，agent 不要对它们发键、模拟点击、读取控件或注入，用户同意占用前台也不行。改为给用户一份手动步骤：在哪个输入框、按什么键、期望看到什么，再根据用户反馈和诊断日志排查。可以另找同类控件的软件先自测，但汇报时要写明原软件还没验证。拿不准会不会封号的，先问用户。
- **在出问题的那个软件里测。** 用户报的是 Excel、VS Code 或浏览器里的问题，就在同一个软件、同一种输入框里先复现，改完再按同样步骤验证；记事本里正常不算验证过。没有指明软件时，按 [windows/AGENTS.md 的回归清单](windows/AGENTS.md#构建与验证)选宿主。软件没装、要登录或复现不了时，直接告诉用户，不要换一个软件测完就说修好了。
- **先确认测的是新版本。** 替换已安装的 DLL 或 Server 要管理员权限，先征得用户同意；步骤见 [docs/development/windows-tsf-dev.md](docs/development/windows-tsf-dev.md#快速验证-dll-改动)。换了 DLL 要重启目标软件，重启前确认里面没有用户未保存的内容。发键前确认当前输入法是水杉、目标进程加载的是刚装的那个 DLL：安装后系统可能切到别的输入法，能打出中文不代表测的是水杉。
- **发键前先跟用户约好。** 真实按键只会进前台窗口，会和用户正在打的字混在一起。说明要用哪个软件、大约多久，得到同意再开始；每次发键前核对前台窗口是不是目标，不是就立刻停下，不要抢回来。
- **按键要真的经过输入法。** 用 `SendInput` 发虚拟键码和扫描码，`dwExtraInfo` 留 0。`KEYEVENTF_UNICODE`、`WM_CHAR`、粘贴和直接设置控件文字都绕过输入法，测了不算。目标软件以管理员身份运行时，普通权限发的键进不去。
- **不碰用户的内容。** 用新建的空白文档或空输入框。网页聊天框、评论框这类回车就会发送的地方，不要按回车。为测试改过的设置要改回去；测试输入会进用户的词频和统计，发键前一并说明。
- **看实际结果。** 读回输入框里的文字；候选、高亮、页码和输入串用 `python tests/app/ime.py state` 读，每次选词前先核对，不要靠截图认字，用法见 [release-testing.md](docs/development/release-testing.md#不看截图直接读候选)；外观和行内预编辑才看截图。偶发问题要重复多次并记下次数。结果不对时查[诊断日志](docs/development/windows-tsf-dev.md#诊断日志)。
- **如实汇报。** 写明软件及版本、操作步骤、期望和实际结果，以及哪些没测、为什么。手感、动画是否顺眼、真人语音这类仍请用户判断。

## 产品输入清单

`product-lock.json` 只记录仍来自仓外的输入：词库 Release 的 tag、source commit 和每个产物的 SHA256。引擎、Server、GUI 框架、安装器和辅助码是本仓的目录，不在清单里。发布构建不能临时覆盖词库版本。怎么更新、为什么这样固定见 [docs/development/product-release.md](docs/development/product-release.md)。

## 决策记录

下列情形在 [.agents/notes/](.agents/notes/README.md) 记一条，放进 `{状态}/{类别}/` 文件夹，和实现它的改动放在同一个 PR：

- 选了一个方案而没选另一个，并且有具体理由；
- 否决了看起来合理的做法；
- 踩到根因不明显的坑；
- 推翻之前的决策，或写下反直觉的做法。

改某个行为前，先在 [.agents/notes/](.agents/notes/README.md) 里查有没有对应记录。
