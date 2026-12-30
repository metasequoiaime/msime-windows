# 决策：日文 F6-F9 转换保留组合状态

Status: implemented

## 决策

- 日文模式下，组字时按 F6-F9 不再直接上屏。转换结果作为已选前缀（`creating_word.prefix_text`）留在组合里，原始罗马音清空，Server 另外记录一段 `japanese_script_reading`；再次按 F6-F9 时用这段读音重新转换。TSF 收到 `CompositionRestored` 后把转换结果作为组合文字显示，回车由 TSF 结束组合并保留文字，Server 随 `HideCandidateWnd` 清状态。
- 转换后按退格回到转换前的罗马音：转换时压入一条消费整段读音的撤回记录，走已有的「撤回上一次选词」路径。转换后接着打字再选候选，候选接在转换结果后面。
- 对已经上屏的文档选区，F6-F9 是 TSF 本地编辑：在 edit session 里读取选区、转换后原地写回并重新设置选区，不经过 Server。转换函数放在 `engine/japanese/romaji_converter.cpp`，TSF 与 Server 共用同一套假名 / 全半角规则。

## 理由

- 原来的实现直接返回 `CommitText`，按下 F6-F9 就上屏，无法像常见日文输入法那样反复切换平假名、片假名和半角片假名后再决定上屏。
- 新增 `FanyImeProtocol::JapaneseScriptComposition` 能力位：只有声明了它的客户端才启用新行为，旧 DLL 仍按原来的直接上屏处理，避免升级过程中两边状态分叉。TSF 只在协商到该能力位后，才在空输入串时把已选前缀也送到 F6-F9 路由。
- 复用组合已有的「已选前缀 + 剩余输入」结构，TSF 与 Server 的预编辑、回车和清理路径都已经存在，不需要新增一条 Server 驱动的预编辑通道。
- 保留原始读音才能在 F7 之后按 F9 仍得到全角罗马字；只转换当前显示文字会丢掉读音。
- 文档选区的转换只改文档文本，没有候选或输入状态，放在 TSF 本地可以覆盖所有 TSF 输入框，也避免为一次选区改写发键给 Server。

## 排除方案

- 保留原始罗马音、只把转换结果当成显示覆盖：默认 raw 预编辑样式下 TSF 自己从按键缓冲生成日文预编辑，需要新增 Server 到 TSF 的覆盖预编辑通道，改动更大。
- 选区转换也交给 Server：选区不在组字状态里，Server 拿不到文档选区，还要处理焦点和并发编辑。

## 相关

- 共享转换：`engine/japanese/romaji_converter.h` 的 `ScriptTextFromRomaji`、`ConvertScriptText`。
- 按键路由：`engine/contracts/temporary_japanese_input.h` 的 `RouteScriptKey`（已选前缀允许空 raw）。
- 能力协商：`engine/contracts/ipc_negotiation.h` 的 `JapaneseScriptComposition`。
