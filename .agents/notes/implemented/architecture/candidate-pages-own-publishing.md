# 决策：候选页的发布、显示与选词收进 CandidatePages

Status: implemented

## 决策

`server/src/ipc/candidate_pages.h` 的 `CandidatePages` 负责候选页从发布、显示、绘制回显到交互选词的全过程。

## 理由

候选页曾经有两套数据：worker 线程每次按键、异步混输、神经重排都会重建的列表，和 UI 线程实际画出的快照（用户看到、点击和数字键选词依据的那一页）。发布、显示、锁定、选词分别读不同的一套，导致过：

- 首屏没变也发布新代次，选词要等一次从未发生的绘制；
- 用户在旧页上点击，锁定的却是新列表的顺序；
- 连打时每键重置定稿计时，快速结果在整个连打期间不上屏；
- 页大小、横排容量、末页不满时，「可见首页」的判定和实际渲染页不一致。

## 排除方案

- 最小三入口（Submit / Painted / Pick）：深度最高，但不覆盖页大小与布局代次和多场景。
- 多 presenter 的 Stage：支持多窗、reflow、快照环，但产品只有一个候选窗加 UI-less 宿主，过度设计。
- 维持分散状态：已经证明会出现两套数据的时序错误。

## 相关

接口与不变量见 [`docs/development/candidate-pages.md`](../../../../docs/development/candidate-pages.md)。
