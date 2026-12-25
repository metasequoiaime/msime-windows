# 候选页发布与交互：CandidatePages

- 状态：已实现（2026-11-06）；2026-11-16 去掉异步帧的合并窗口与帧预算
- 范围：`server/` 候选窗；不改 IPC、引擎、配置和 Direct2D presenter

## 背景

收进这个模块的原因和考虑过的备选见[记录](../.agents/notes/implemented/architecture/candidate-pages-own-publishing.md)。

## 模块

`server/src/ipc/candidate_pages.h` 的 `FanyImeIpc::CandidatePages` 把 **build 之后的 publish → show/defer → rendered echo → interaction/selection** 收进同一个 worker-affine 模块。

```cpp
struct CandidatePage {
    std::string input;
    std::uint64_t layout_epoch;
    int page_size;
    Global::CandidatePageSnapshotPtr snapshot;
    std::shared_ptr<const std::vector<WordItem>> items;
    std::uint64_t generation;
};

struct CandidateChoice {
    std::shared_ptr<const CandidatePage> page;
    WordItem item;
    int index_in_page;
    int absolute_index;
    bool waited;
    bool timed_out;
};

class CandidatePages {
public:
    explicit CandidatePages(SurfacePort &, milliseconds wait = 80ms);

    void Publish(CandidatePage);                 // 静默发布：下一次 show 画它，不请求帧
    void Show(CandidatePage);                    // 首帧/首选/翻页/换布局：发布并立即请求显示
    void Show();                                 // 显示已经发布的那一页
    bool Update(CandidatePage);                  // 异步结果：立即发布并请求显示
    bool UpdateCurrent();                        // 把已静默发布的页画出来
    bool HasPage() const;

    void Hide();
    void AllowAsyncUpdates();                    // 新按键：重新放行异步刷新
    void BlockAsyncUpdates();                    // 选词等用户动作：本段后续异步结果不再重画

    std::optional<CandidateChoice> CommitSlot(int index_in_page);       // 数字键
    std::optional<CandidateChoice> CommitHighlighted();                 // 空格
    std::optional<CandidateChoice> CommitAt(int index_in_page);         // 鼠标：不等待

    // UI 线程
    bool Painted(std::uint64_t generation, bool visible);
    void Gesture(std::uint64_t rendered_generation);
    void Visibility(bool visible);
};
```

## 不变量

1. **已渲染页是交互的唯一真相。** `Commit*` 只解析当前输入、`Painted` 回显过的页；`CandidateChoice` 自带页快照，上屏、调频、造词不得再读 worker 的最新 `items`。没有当前页可用时（首帧尚未画出或 UI-less 宿主）才用已发布页，避免丢键。
2. **发布不可变、代次单调。** `Publish/Show/Update` 只发布不可变 `CandidatePage`。
3. **异步结果到了就画。** 混输、重排、云/AI、译文的 `Update` 不设合并窗口、不限每个 input 的帧数；要不要重画由调用方判断（内容没变的回包在调用方就返回，重查只在可见首屏变化时请求显示）。不设合并窗口的原因见[记录](../.agents/notes/implemented/input-behavior/paint-async-candidates-on-arrival.md)。
4. **首帧立即。** `Show` 先发布再请求显示。
5. **latch 只冻结已渲染页。** `Gesture` 仅在 `generation == rendered_generation` 且页面可见时生效；生效后异步 `Update` 丢弃，直到新 input 的页发布或隐藏。
6. **键盘选词有界等待，鼠标不等待。** `CommitSlot/Highlighted` 只在当前页尚未画出、窗口可见且非 UI-less 时最多等 80ms；等待前先请求一帧。超时仍提交已渲染页；没有可用的已渲染页时才提交已发布页。`CommitAt` 不等待。
7. **隐藏清空可见真相。** `Hide` 清掉 published/rendered/latch；迟到结果不能复活候选窗。
8. **UI-less 宿主画的是共享页。** 异步结果直接发布；选词直接解析已发布页。

## 依赖与适配器
- `SurfacePort`：`publish(page)` 写共享内存和不可变快照，`request_show()/hide()` 发窗口消息，`visible()/uiless()` 读宿主状态。D2D presenter 继续从快照绘制；去重命中时也回显 `Painted`。
- 组合（候选词、辅助码、徽标、译文、候选混输策略）留在调用方；模块只认“页是值”，不认候选语义。

## 影响

- 调用方从约 15 个发布/show/settle/latch/wait 点收敛为 `Publish/Show/Update/Commit*`；
- 旧的 `CandidatePresentSettle` 及其测试已删除；latch 和渲染等待都在模块内部。合并窗口、帧预算和 worker 上的定时队列（`ClockPort`、`DecideSettleFlush`）已于 2026-11-16 移除；
- 测试在模块接口上用假 Surface、手工 `Painted` 覆盖发布未画、异步立即上屏、旧页点击、页大小错位和 UI-less 选词。
