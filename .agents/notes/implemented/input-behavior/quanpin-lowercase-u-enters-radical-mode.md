# 决策：全拼下小写 u 直接进入 U 模式

Status: implemented

## 决策

- 全拼、U 模式开着、还没有输入时，按小写 `u` 等同于 `Shift + U`，进入部件拆字反查。双拼仍只认 `Shift + U`，五笔不受影响。
- Server 与引擎的组合串统一以大写 `U` 开头；TSF 的按键缓冲里仍是用户敲的小写 `u`，所以按回车上屏的是原样的 `update`，不是 `Update`。
- 不另设开关，跟随 `utility.radical_mode`。

## 理由

- 普通话拼音没有以 u 开头的音节，全拼下 u 打头不会和拼音冲突；微软拼音也是这样做的（#1668）。先按 `Shift + U` 再打部件会打断连续输入。
- 双拼里 u 是合法的声母键（小鹤 u = sh），不能放开。

## 代价

- U 模式开着时，u 开头的字母词（`upan` → U盘）和英文混输候选（`user`、`update`）在全拼下不再出现，要用就关掉 U 模式。英文单词仍可以敲完直接回车原样上屏，或切到英文输入。

## 排除方案

- 查不到拆字时退回普通候选：`u` 之后每敲一个键都可能在两种候选之间跳，选词消费输入串的规则也不同，状态比收益复杂。
- 加单独的开关：多一个配置项只为区分两种唤醒键，不想要小写 u 的用户多半也不用 U 模式。

## 相关

- `server/src/typing/key_rules.cpp` 的 `InterpretSpecialModeKey`、`engine/core/input_session.cpp` 的 `handle_character`。
