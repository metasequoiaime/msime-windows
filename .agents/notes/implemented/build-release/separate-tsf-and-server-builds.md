# 决策：TSF 与 Server 各自独立构建，没有顶层 CMakeLists

Status: implemented

## 决策

`windows/`、`server/`、`ui/` 是各自独立的 CMake 工程，各带 `vcpkg.json` 和 preset，仓库根没有聚合的 `CMakeLists.txt`。

## 理由

TSF DLL 用静态 CRT，Server 用动态 CRT，两者的 vcpkg manifest 与编译选项互不兼容。

## 排除方案

合成一个 build tree：两套配置会互相污染。

## 相关

构建命令见 [`CONTRIBUTING.md`〈构建〉](../../../../CONTRIBUTING.md#构建)。
