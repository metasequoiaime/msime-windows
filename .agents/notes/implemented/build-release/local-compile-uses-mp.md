# 决策：本地 Release 编译用环境变量 `CL=/MP` 按文件并行

Status: implemented

## 决策

`windows/scripts/lcompile-release.ps1` 和 `server/scripts/lcompile-release.ps1` 只在 `cmake --build` 期间设置 `CL=/MP`，结束后还原。

## 理由

`cmake --build --parallel` 在 Visual Studio 生成器下只让互不依赖的项目并行，同一项目的源文件都交给一个 `cl.exe` 逐个编译。在 8 核 16 线程的机器上，64 位 TSF 全量编译从 109 秒降到 16 秒。`cl` 自己读取 `CL` 变量，MSBuild 的命令行和增量记录都不变，所以切换前后不会重编。

## 排除方案

- MSBuild 的 `UseMultiToolTask` 加 `EnforceProcessCountAcrossBuilds`：能限制编译进程总数，但读不对旧命令留下的增量记录。实测 `.obj` 全部缺失时它仍判定为最新，直接去链接，报 LNK1181。
- 在 `CMakeLists.txt` 里加 `/MP`：CI 用 Ninja，本来就按文件并行，还要经过 sccache，不需要这个选项。

## 代价

多个项目同时编译时，`cl.exe` 总数会超过逻辑处理器数。Server 全量编译实测峰值 55 个，可用内存约减少 5 GB。

## 相关

[TSF 与 Server 各自独立构建](separate-tsf-and-server-builds.md)
