# 参与 MSIME-Windows 开发

组织级的通用约定（行为准则、PR 要求、安全上报）见[组织贡献指南](https://github.com/metasequoiaime/.github/blob/main/CONTRIBUTING.md)。这份文档只讲本仓特有的东西：环境、怎么把它编出来、改哪一层、以及提交前要跑什么。

想找活干的话先看[招募开源开发者](https://github.com/metasequoiaime/.github/blob/main/RECRUITING.md)和 [good first issue](https://github.com/metasequoiaime/MSIME-Windows/issues?q=is%3Aissue+is%3Aopen+label%3A%22good+first+issue%22)。不写代码也有事情可做：词库条目、文档、图标资源、兼容性测试都在 [no-code](https://github.com/metasequoiaime/MSIME-Windows/issues?q=is%3Aissue+is%3Aopen+label%3Ano-code) 标签下。

## 环境

- Windows 10 / 11
- Visual Studio 2026（需要 C++ 桌面开发工作负载）
- CMake 3.25+
- vcpkg，并把 `VCPKG_ROOT` 设进环境变量
- Python 3.10+
- Inno Setup 6.6+（只有要打安装包时才需要）

Boost 按 `-DBoost_ROOT=...` → 环境变量 `BOOST_ROOT` → `%USERPROFILE%\scoop\apps\boost\current` 的顺序解析。preset 里的 vcpkg 路径取自 `$env{VCPKG_ROOT}`，不需要改文件。

### 没有本地工具链时：dev-build workflow

只想验证一个小改动、不想为它装一整套工具链的话，让 CI 编。`Dev build` workflow 平时不跑主分支（develop 和 main 有自己的 CI 和发布流），三种触发方式：

```powershell
# 特性分支一推就自动编，不需要任何手动操作
git push -u origin fix/xxx

# 或者手动触发，可选单个组件快速迭代
gh workflow run dev-build.yml --ref <你的分支> -f component=all

# 等 run 结束拿产物；agent 也可以在这里等
gh run list --workflow=dev-build.yml --branch <你的分支> --limit 1 --json databaseId,status
gh run watch <runId> --exit-status
gh run download <runId> -n dev-installer
```

开向 develop 的 PR 也会自动跑一次，评审者和 fork 贡献者都能从 PR 的检查页拿到安装包。版本号带 `-dev.<日期>.<commit>`，一眼可辨，设置页的更新检查不会提示它升级。产物保留 7 天。

#### 怎么装

网页上打开那次运行的页面，滚到底部 Artifacts，点 `dev-installer` 下载。**别去点 `dev-tsf-*` 和 `dev-server`**：它们是打包用的中间产物，安装包里已经包含全部内容。

解压后目录里有三个文件：

```
MetasequoiaIME_Setup_v0.7.1-dev.<日期>.<commit>.exe
dev-build.cer
import-dev-trust.ps1
```

在**管理员** PowerShell 里跑一次导入：

```powershell
cd <解压目录>
pwsh -File .\import-dev-trust.ps1
```

看到 `有效期至：<日期>` 就说明成功，然后双击安装包。

**每次换新的 dev 构建都要重跑这个脚本。** 证书是每次运行现场生成的，指纹每次都不同；脚本按固定 subject 清旧导新，所以受信任存储不会越堆越多。嫌麻烦的话用 [nightly 通道](installer/README.md#三个通道怎么选)，它的证书固定，导一次就够。

证书有效期 90 天。下载后放太久才装的话，脚本会发现证书已过期并直接退出——这时候要回仓库重新下载新构建，而不是继续装旧包。

#### 边界

`workflow_dispatch` 需要仓库写权限；fork PR 的构建用 `pull_request` 触发（只读 token，无 secrets），首个 run 要维护者点一次批准；`component=tip` 或 `server` 只编译单个组件出裸二进制，其中 `component=server` 的产物会额外签名并附带 `dev-server-certificate`，因为带 `uiAccess` 的 Server 没有可信签名会静默失效；这个 workflow 不出 release、不碰更新清单，合并门槛仍然由 PR 上的 CI 把守。

推送 `win7*` 开头的分支不会触发，那些分支属于 Windows 7 移植的工作，Windows 7 版有[专门的仓库](https://github.com/metasequoiaime/msime-win7)。

#### 短期改动与长期分支

第一次改，或者只是想确认这个思路编得过，用上面这个 workflow。它跟着分支走，几十行的补丁从推上去到拿到安装包基本不用管。

要在一个分支上连着改好几天、反复推、反复评，每次都等一轮干净 runner 重新编译不划算。这时候用 `.devcontainer/` 里的容器：

```bash
# 容器里，把 Linux 侧的检查一次跑完（不编译 Windows 组件，原因见下面的「边界」）
bash .devcontainer/check-linux.sh

# 评审某个 PR：先把该 PR 的 head 拉进临时 worktree，再跑同一套检查，外加改动文件的格式
bash .devcontainer/check-pr.sh <PR 号>
```

在 GitHub 上开 Codespace 按 `.devcontainer/devcontainer.json` 建环境，镜像自带 CMake、GCC/Clang 与 Python 3。这个容器只跑得起不需要 Windows 的那部分检查：TSF DLL、Server 和 `msimeui` 在代码里引用 `windows.h` 并使用 `d2d1`、`user32` 这类 Windows 库，GCC 编不动，而 Codespaces 也不提供 Windows 容器。需要看编译结果和真实输入效果时，仍然回到 dev-build workflow 拿安装包。

容器里别提交证书、token 或个人目录路径。`check-linux.sh` 覆盖的是能在 Linux 上复现的部分；`ctest` 那条 Server 单元测试要 MSVC 编出来的产物，只能在 Windows 或 CI 上跑。

#### 注意事项
只想看设置窗口的界面、不想为一个页面改动装整套输入法时，同一次构建还会出一个 `dev-settings-portable` 压缩包：

```powershell
gh run download <runId> -n dev-settings-portable
```

解压到普通目录（不要放 `Program Files`），双击 `run-settings.cmd` 即可。它不写注册表、不装 TSF、不需要管理员权限，也不需要导入证书；数据目录指向包内的 `data\`，实例名加了后缀，可以和已安装的正式版同时开着。改动写进包内的 `data\config.toml`，删掉整个目录就是卸载。代价是看不到真实输入效果（候选窗、上屏、皮肤在实际输入时的样子），那些仍然要靠安装包。

几个边界：`workflow_dispatch` 需要仓库写权限；fork PR 的构建用 `pull_request` 触发（只读 token，无 secrets），首个 run 要维护者点一次批准；`component=tip` 或 `server` 只编译单个组件出裸二进制；这个 workflow 不出 release、不碰更新清单，合并门槛仍然由 PR 上的 CI 把守。

## 取代码

```powershell
git clone --recursive https://github.com/metasequoiaime/MSIME-Windows.git
cd MSIME-Windows
```

忘了 `--recursive` 的话补一句 `git submodule update --init --recursive`。`vendor/` 下是 opencc 和 cpp-pinyin，缺了它们 Server 编不过。输入引擎在 `engine/`，是本仓的目录而不是 submodule，普通 clone 就有。

词库不在版本库里，构建时从 `dict-*` release 按锁定的 tag 和摘要取用：

```powershell
python scripts/product_lock.py fetch-dictionaries --staging-root .
```

## 构建

没有顶层聚合的 `CMakeLists.txt`，这是有意的：TSF DLL 用静态 CRT、Server 用动态 CRT，两者的 vcpkg manifest 与编译选项互不兼容，合成一个 build tree 会互相污染。每个组件是独立的 CMake 工程，从仓库根目录指定 `-S`：

```powershell
cmake -S windows -B windows/build64 -A x64        # TSF 文本服务 DLL
cmake -S server  -B server/build    -A x64        # Server
cmake -S ui      -B ui/build        -A x64        # 自研 GUI 框架 msimeui
```

`server/` 通过 `add_subdirectory` 把 `../ui` 的 `msimeui` 和 `../engine` 拉进自己的构建，这是仅有的跨组件构建引用。

每个组件也各自带了本地脚本，比手敲 cmake 省事：

```powershell
.\windows\scripts\prepare_env.py    # 生成 .clangd 并把 preset 指向本机 vcpkg
.\windows\scripts\lcompile.ps1 64   # Debug；换 32 编 32 位
.\server\scripts\lcompile.ps1
```

各组件更细的说明在各自的 README 与 AGENTS.md 里，那两份文件写给人和 AI 都一样有效：

- [`windows/AGENTS.md`](windows/AGENTS.md) — TSF 层的构建、注册与**手工回归清单**（这份清单是本仓最难替代的知识，改 TSF 前先读）
- [`server/README.md`](server/README.md) — Server 的开发构建与本地词库准备
- [`ui/README.md`](ui/README.md) — GUI 框架的构建与边界约束
- [`installer/README.md`](installer/README.md) — 打包
- [`AGENTS.md`](AGENTS.md) — 跨组件契约：协议只有一份来源，改哪边要同时改哪边

## 打一个可安装的包

从仓库根开始，严格按顺序。任一步失败先修，不要拿旧产物继续打包：

```powershell
Set-Location .\windows
.\scripts\lcompile-release-both.ps1

Set-Location ..\server
.\scripts\lcompile-release.ps1

Set-Location ..\installer
$version = (Get-Content ..\version.txt -Raw).Trim() + '-local'
.\Prepare-PackageFiles.ps1 -RepoRoot .. -TsfDirectory windows -ServerDirectory server -NoticesDirectory . -TargetVersion $version
.\Sign-PackageBinaries-Local.ps1
.\Compile-Installer.ps1 -TargetVersion $version
.\Sign-Installer-Local.ps1
```

- `Prepare-PackageFiles.ps1` 收集 Server Release、x86/x64 TSF DLL、词库和随包资源，所以必须在两个 C++ 组件编译完成、词库产物备好之后运行。
- `Sign-PackageBinaries-Local.ps1` 和 `Sign-Installer-Local.ps1` 用的是本机测试证书，只用于内部安装验证。前者可能创建证书并尝试写入本机受信任存储。不要把本机证书指纹或私钥提交进仓库。
- `Compile-Installer.ps1` 调用 Inno Setup 命令行编译器 `ISCC.exe` 编译同目录的 `msime_setup.iss`，安装包输出到该版本目录的 `Output\`。机器上须预先安装 Inno Setup 6.6+；脚本找不到编译器时显式传入：

  ```powershell
  .\Compile-Installer.ps1 -IsccPath 'C:\Program Files\Inno Setup 7\ISCC.exe'
  ```

只想要包、不想启动安装程序时，可以直接用 `.\test.ps1 -NoInstall`；版本默认从 `version.txt` 派生 `<版本>-local`，用 `-TargetVersion` 覆盖。

## 拆分 PR

- **最小化 PR。** 修 bug 的 PR 只带让这个 bug 消失的最小改动。出现“顺手把发布、选择或状态机收进一个模块”这类重构冲动时，先合并修复 PR，再从 `develop` 开重构 PR；重构可以依赖已合并的修复，但不应该让修复等重构。
- **Stacked PR。** 修复和重构必须同时评审时，先开修复 PR（base `develop`），再从它的 head 切重构分支，并把重构 PR 的 base 指向修复分支。修复 PR 合并后，把重构 PR 的 base 改回 `develop`，确认 CI 对应的是最新 head，再合并。
- **测试跟随生产代码。** 测试放在它覆盖的生产代码所在的 PR：修复 PR 保留修复实际使用/新增策略的测试；被后续重构删除的旧策略测试留在修复 PR，随后续 PR 一起删除；只覆盖新模块的测试只放在重构 PR，不要提前塞进修复 PR。

## 改动前要知道的几条边界

- **一个 PR 的体量要能读得完。** 推荐控制在一千行左右，除非确实必要不要超过五千行。输入法的改动大量靠人眼核对协议、状态机和绘制路径，行数一多，评审者只能扫个大概，漏掉的问题最后都会变成用户那边的问题。确实要穿过这个量级的话，以能独立验证的最小步骤拆成几个 PR，每个都能单独跑 CI，也能单独装一次看效果。仓库的 `dependencies` 检查只盯依赖清单的变动，拦不住 PR 体量，这条靠人。
- **功能性 PR 尽量不要引入新的依赖。** 每加一个依赖，就要有人长期跟进它的安全公告、许可证和 Windows 上的构建陷阱，而这些东西通常比它省下的那点代码贵得多。确实绕不开时，先开 Issue 说明要解决的问题、评估过的替代方案和来源许可证，或者到 [QQ 群或 Telegram 群](https://github.com/metasequoiaime/.github/blob/main/CONTRIBUTING.md#交流) 里讨论，达成一致再动代码。纯 CI、构建脚本层面的依赖调整可以不卡这一条，但同样要在 PR 里写明理由。
- **协议的唯一来源是 `engine/contracts/`。** IPC 线格式、opcode、语音分帧和设置窗口的消息定义都在那里，两侧引用同一份头文件，不要在任何一侧另写一份。
- **`engine/` 是本仓的一等代码。** 要为 Windows 改引擎就直接改，和改 `server/` 一样评审和测试；引擎和调用它的代码可以、也应该在同一个 PR 里。例外是 `engine/` 下的 `ngram/kenlm/`、`ngram/octagram/darts.h`、`utfcpp/`、`voice/third_party/`，那是上游副本。`googlepinyinime-rev/` 已与上游解绑，可以直接改，保留它原有的排版与许可。见 [engine/UPSTREAM.md](engine/UPSTREAM.md)。
- **`ui/` 不许反向依赖产品。** 它不读 Server 配置、IPC、引擎、词库或全局输入状态。`ui/scripts/check-boundary.py` 在 CI 里检查。
- **界面只有 Direct2D 一套，全部在 `server/`。** 候选窗、工具栏、托盘菜单在 `server/src/window/`，设置窗口在 `server/src/settings/native/`，都用 `ui/` 的 `msimeui` 绘制。改设置窗口的消息 `type` 或 JSON 字段时，`engine/contracts/webview/` 与 `settings_config_bridge.cpp`、`settings_app.cpp` 一起改。
- **候选与输入状态的权威在 Server 和引擎**，界面只负责展示。

## 提交前

```powershell
ctest --test-dir server/build --output-on-failure       # Server 单元测试（引擎随 Server 一起构建）
python -m unittest discover -s tests                    # 产品级组合验证
.\scripts\format.ps1 <改动的 .cpp/.h 文件...>            # 格式（需要 uvx）；CI 另用 scripts/format.sh --check 查全部
bash scripts/ci/check-developer-paths.sh                # 构建输入里不许出现个人目录路径
```

`scripts/format.sh` 覆盖 `server/`、`windows/`、`ui/`、`log/` 和 `engine/`（排除引擎里的第三方副本和生成的头文件），CI 用 `--check` 卡格式。注意两个坑：

- **版本必须是 clang-format `18.1.8`**。`format.sh` 把版本钉死在这个值并从 PyPI 装，不同版本的默认排版不一致，用系统自带的 clang-format 本地过了、CI 仍可能红。`quality.yml` 的 `Check formatting` 步骤只跑 C++（`server`/`windows`/`ui`/`log`/`engine`）。**PATH 上的 `clang-format` 几乎肯定不是这个版本**，它会报一堆不存在的排版问题。
- **`format.sh` 在 Windows 上跑不起来**：它假设 venv 是 Unix 布局（`bin/pip`、`bin/clang-format`），而 Windows 的 `python -m venv` 生成的是 `Scripts/`，脚本会以 `No such file or directory` 退出。用同一个钉版工具的 PowerShell 入口：

  ```powershell
  .\scripts\format.ps1 <改动的 .cpp/.h 文件...>        # 等价于 CI 的 --check
  .\scripts\format.ps1 -Write <改动的 .cpp/.h 文件...>  # 就地修复
  ```

  `--style=file` 会就近找每个子树自己的 `.clang-format`（`server/`、`engine/voice/` 等各有一份，列宽等规则不同），别用固定 `--style` 覆盖。

改了 TSF 层就照 [`windows/AGENTS.md`](windows/AGENTS.md#构建与验证) 的手工回归清单跑一遍。输入法很难靠读代码判断对错，**PR 里必须写清你怎么验证的**：系统版本、宿主程序、操作步骤、观察到的结果、跑过的测试命令。

`git status --short` 确认只暂存本次任务涉及的路径，不要 `git add -A`。提交信息用 `type(scope): 摘要`，不要加 `Co-Authored-By` 或任何 AI 生成标记。

分支从 `develop` 切，PR 也合回 `develop`——它是本仓默认分支，开 PR 时不用改 base。`main` 是发布分支，只在发版时由维护者从 `develop` 合入；特性分支直接提到 `main` 会被 `Branch guard` 检查拦下，把 base 改回 `develop` 即可。发布链条见 [docs/development/product-release.md](docs/development/product-release.md)。

不要在 PR、Issue、截图或日志里泄露 API Key。仓库开了 secret scanning 和 push protection，但那是最后一道防线不是第一道。
