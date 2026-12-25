# 术语表

本项目自定、在代码与文档里反复出现的词。

| 词 | 意思 |
|---|---|
| 焦点令牌（focus token） | 标识一次焦点会话激活的编号，TSF 端随请求发给 Server。完整重置时换新，用旧令牌的回复和状态作废。 |
| 组合纪元（composition epoch） | TSF 端的计数，composition 开始或清除时加一（`windows/src/Composition/Composition.cpp`）。回复到达时纪元已变，说明它属于上一段组合。 |
| UI-less 宿主 | 自己绘制候选列表的宿主程序，Server 只向它提供候选数据。 |
