# 决策：发版决定点是把 develop 提升到 main，之后全自动

Status: implemented

## 决策

发版由把 `develop` 合进 `main` 触发，之后构建、签名、发布全自动。合进 `develop` 不产生版本号。

## 理由

默认分支曾经就是 `main`，消耗版本号的决定权落在「有没有人合了一个 `fix:`」上，用户会看到一串只差一两个提交的版本，release notes 也跟着碎。`develop` 模型把这个决定权收了回来：攒几个修复、这次值不值得发，都在提升之前决定。

换来的是从合并到安装包可下载之间没有人工环节，不会出现改动躺在 draft 里没人发。

## 排除方案

为了省签名次数而攒版本：签名额度不是约束。证书每月允许 3000 次签名，发布次数远低于这个量级。

## 相关

现行发版节奏与链条见 [`docs/development/product-release.md`](../../../../docs/development/product-release.md#发布节奏)。
