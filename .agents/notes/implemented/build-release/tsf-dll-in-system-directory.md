# 决策：TSF DLL 装在系统目录

Status: implemented

## 决策

安装器把 TSF DLL 装到 `System32\IME\MetasequoiaIME\msime_v*\`，x86 的装到 `SysWOW64` 下同名目录。

## 理由

CS2 等开启 Trusted Mode 的游戏只放行位于系统目录且有代码签名的第三方 in-proc DLL。装在 Program Files 下的 DLL 会被拒绝加载，游戏里切不出输入法。

## 排除方案

装在 Program Files 下：原因同上。

## 相关

#925。现行规则见 [`windows/AGENTS.md`〈资源、注册与日志〉](../../../../windows/AGENTS.md#资源注册与日志)。
