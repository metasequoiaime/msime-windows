# 候选页发布与交互：CandidatePages

- 状态：已实现（2026-11-06）；2026-11-16 去掉异步帧的合并窗口与帧预算；窗口阶段、隐藏投递与绘制等待归进本模块
- 范围：`server/` 候选窗；不改 IPC、引擎、配置和 Direct2D presenter

## 背景

收进这个模块的原因和考虑过的备选见[记录](../../.agents/notes/implemented/architecture/candidate-pages-own-publishing.md)。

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

    // 任务线程
    void Publish(CandidatePage);                 // 静默发布：下一次 show 画它，不请求帧
    void Show(CandidatePage);                    // 首帧/首选/翻页/换布局：发布并立即请求显示
    void Show();                                 // 显示已经发布的那一页
    bool Update(CandidatePage);                  // 异步结果：立即发布并请求显示
    bool UpdateCurrent();                        // 把已静默发布的页画出来
    bool HasPage() const;
    std::uint64_t PublishedGeneration() const;   // 当前这一版，丢页后为 0

    void Hide();                                 // 丢页、记为 Hidden、让窗口消失
    void Withdraw();                             // 记为 Hidden、投隐藏消息，页保留（宿主接管绘制）
    void DismissWindow(bool late = false);       // 只投隐藏消息，阶段与页都不动

    std::optional<CandidateChoice> CommitSlot(int index_in_page);       // 数字键
    std::optional<CandidateChoice> CommitHighlighted();                 // 空格
    std::optional<CandidateChoice> CommitAt(int index_in_page);         // 鼠标：不等待
    std::optional<SeenPage> Seen();                                     // 按键动作依据的页
    std::optional<WordItem> ItemOnPage(std::uint64_t generation, int index_in_page) const;
    PublishedPaintWait WaitForPublishedPaint();  // 没有模块页可取时，先等最新发布的那一版画出来
    bool TakeInteraction();                      // 认领界面线程记下的鼠标操作
    std::uint64_t LastPublishedGeneration() const;                      // 只增不减
    void Gesture(std::uint64_t rendered_generation);                    // TakeInteraction 内部使用

    // 界面线程也可以调
    void SetPhase(WindowPhase);                  // 取锁
    bool Painted(std::uint64_t generation, int shown_count = -1);       // 取锁
    void NoteInteraction(std::uint64_t painted_generation);             // 不取锁
    bool OnScreen() const;                       // 不取锁，键盘钩子里可用
    WindowPhase Phase() const;                   // 不取锁
    std::uint64_t LastPaintedGeneration() const; // 不取锁，键盘钩子里可用
};
```

## 窗口阶段

| 阶段 | 算在屏上 | 谁写 |
|---|---|---|
| `Hidden` | 否 | 任务线程（`Hide`、`Withdraw`）；界面线程（处理隐藏消息、`CandidatePresenter::Hide`、独占全屏） |
| `AwaitingAnchor` | 是 | 界面线程：要显示但还没有可用的光标位置 |
| `Shown` | 是 | 界面线程：画成功 |
| `PaintFailed` | 否 | 界面线程：画失败、撤下窗口排重试 |

两个线程经同一把锁写阶段，后写者生效。离开屏幕时画出的页作废。`Painted` 不改阶段。

`Withdraw` 与 `DismissWindow` 的区别：`Withdraw` 把窗口记为不在屏上，之后选词不等绘制、画出的页作废；`DismissWindow` 只投一条隐藏消息（`late` 标记迟到的隐藏，界面给 50 ms 宽限），阶段由界面线程处理消息时写。

## 锁的次序

`CandidatePages` 的锁在外，组合视图与页快照的锁在内；界面线程取视图或快照时只持那一把。`SurfacePort` 的回调在持锁时执行，只做投消息、写共享内存、换指针，不回调本模块，不 `SendMessage`。任务线程只在条件变量上带超时等待，等待时放锁；`Painted` 与阶段变化唤醒它。

`request_show` 在专用英文的答复还没到时扣住显示，判断归 `server/src/typing/late_results.h` 的 `ShouldHoldShow`；晚到结果收不收主要看它的 `Judge` 表。表外还有这几处判断：

- 回包入队时按代次查请求记录（`Find`），查不到就不入队；出队处理时再看记录里的宿主与焦点是否还在。
- 停手重查走 `RunIdleRequery`：打字中最先跳过，不进表，什么都不做；表里拒收时只在有会话时重载配置。
- Jev 置顶过的那一项在重新组页时只在主列表第一页首项才提到前面。
- 晚到结果触发的重新显示另过 `CanMergeAsyncCandidates`。
- 译义重画另核候选页归属；重排另有按输入计的额度（`TryAcquireRescore`）。

## 晚到结果与注解的约定

- 代次由 `LateResults::Issue` 签发，只增不减，后台模块停止再启动也不清零；后台模块靠“和上次看到的不一样”醒来。
- `Issue` 在记录锁内调 `start` 并写记录。AI 命中缓存时不经防抖、后台线程立刻回包，锁若提前放开，`Find` 会查到空记录，这条候选就丢了。
- `Find` 供后台线程调用。云请求的签发有两个线程：任务线程打字时签发，界面线程在设置里关掉云候选时签发空请求。所以取引擎查询、读“云候选开着没有”、签发、记来源要在同一次持锁里完成（`IssueComposedUnderLock`），否则两步之间插进来的作废会被随后带着拼音的签发盖掉。开关放在取查询之后读：测试在取查询时关掉开关，读得早就会红。AI、英文、混输只在任务线程上签发。其余成员只在任务线程上用。
- `LateContext` 的默认值全是拒收的取值，调用处漏填一项，那个来源就一直收不到。
- 专用英文的答复还没到时候选窗没有显示，这时按方向键移高亮不算开始选词，答复照收。
- 音标请求只记最近发出的一批：与它相同时不再给出；翻页换了一批或答复到达之后，同一批会再给出。
- 上屏历史归 `typing/input_history`：按键带 `SensitiveField` 标记时上屏的文字不记，换焦点会话清空；AI 请求前另过 `StripCredentialLikeText`。输入框端在每段组字开始时查输入框类型（应用属性，`GetAppProperty`），当前连接收到过 Server 的 `AiContextUploadChanged` 就打这个标记，与 AI 开关的值无关。宿主拒绝同步读会话时按普通输入框处理。
- 密码类输入框只有一道门，在 `typing/outlets.h` 的 `AsyncRequestGate` 与 `LearningGate`：`SessionOutlets()` 只露出这两个门，联网请求的内容在门里清空（仍往下传，让后台丢掉等着的请求），学习写入在门里丢弃，候选选中次数与只读查询照常。给出口接口加方法时门不实现就编不过；门里只能经 `FieldGuarded` 取到下层出口，要在 `OutsideSensitiveFields` 与 `InEveryField` 里选一个。进出这类输入框时（`NoteKeyField`）另把在途的云、AI、翻译请求作废。DR Dict 停靠弹窗的高亮词在这类输入框里为空。
- 两端的诊断日志不记打了哪个键：按键一律经 `engine/contracts/diagnostic_key_label.h` 换成类别或功能键名再写。
- 回复类型只经返回值与参数传（`typing::KeyReply`）：没有默认值，`ProcessSelectionKey` 的返回值必须接住。
- 设置页关掉云候选时，发现变化的界面线程当场签发一个空输入的云请求（`CancelCloudCandidateRequest`，不读引擎会话）：等待中的请求不发，之后到达的旧答复对不上代次。
- 引擎会话归 `typing/engine_sessions`，换会话只经它的方法；当前会话从 `typing::Session().Engine()` 取。
- 译义请求记的是当前页登记过的签名（`HasTranslationSignature`），答复到达后不清。
- 云与 AI 候选经 `MergeOnlineCandidate` 并进列表：先查列表里有没有同一底词或写法，没有才调一次“引擎受理”（`OnlineRules::accept`，里面调 `apply_online_candidate` 再从引擎候选里取出那一项），受理之后才删旧、插入、归一化。引擎受理要排在读列表之后、改列表之前。
- 改过列表的晚到结果（云、AI、专用英文、混输）都经 `CandidateList::ShowFromFirstPage` 回第一页首项；Jev 置顶只换次序，不回第一页。

## 不变量

1. **已渲染页是交互的唯一真相。** `Commit*` 只解析当前输入、`Painted` 回显过的页；`CandidateChoice` 自带页快照，上屏、调频、造词不得再读 worker 的最新 `items`。没有当前页可用时（首帧尚未画出或 UI-less 宿主）才用已发布页，避免丢键。
2. **发布不可变、代次单调。** `Publish/Show/Update` 只发布不可变 `CandidatePage`。
3. **异步结果到了就画。** 混输、重排、云/AI、译文的 `Update` 不设合并窗口、不限每个 input 的帧数；要不要重画由调用方判断（内容没变的回包在调用方就返回，重查只在可见首屏变化时请求显示）。不设合并窗口的原因见[记录](../../.agents/notes/implemented/input-behavior/paint-async-candidates-on-arrival.md)。
4. **首帧立即。** `Show` 先发布再请求显示。
5. **latch 只冻结已渲染页。** 界面线程用 `NoteInteraction` 记下代次，任务线程在处理下一个任务前 `TakeInteraction`；仅当它等于画出的代次且窗口在屏上时冻结；生效后异步 `Update` 丢弃，直到新 input 的页发布或隐藏。
6. **键盘选词有界等待，鼠标不等待。** `CommitSlot/Highlighted` 只在当前页尚未画出、窗口可见且非 UI-less 时最多等 80ms；等待前先请求一帧。超时仍提交已渲染页；没有可用的已渲染页时才提交已发布页。`CommitAt` 不等待。
7. **隐藏清空可见真相。** `Hide` 清掉 published/rendered/latch；迟到结果不能复活候选窗。
8. **UI-less 宿主画的是共享页。** 异步结果直接发布；选词直接解析已发布页。

## 依赖与适配器
- `SurfacePort`：`publish(page)` 写共享内存和不可变快照，`request_show()/hide()/dismiss_window(late)` 发窗口消息（`dismiss_window` 是任务线程上唯一投隐藏消息的地方），`uiless()` 读宿主状态。D2D presenter 继续从快照绘制；去重命中时也回显 `Painted`。
- 一页的文字、辅助码、徽标、译文、音标与翻页箭头由 `server/src/typing/page_builder.h` 的 `BuildPage(list, annotations, settings)` 算出，只看这三个参数，并把这一页的文字、译义、页宽与收拢后的高亮记回 `list.ui`；当前列表自己的状态（字形、混输行属于哪次输入、AI 置顶项、子页）只经 `CandidateList` 的方法改，换字形是 `ChangeCharacterSet`；晚到候选并进列表的插法是 `server/src/typing/candidate_merge.h` 的纯函数；模块只认“页是值”，不认候选语义。

## 影响

- 调用方从约 15 个发布/show/settle/latch/wait 点收敛为 `Publish/Show/Update/Commit*`；
- 旧的 `CandidatePresentSettle` 及其测试已删除；latch 和渲染等待都在模块内部。合并窗口、帧预算和 worker 上的定时队列（`ClockPort`、`DecideSettleFlush`）已于 2026-11-16 移除；
- 测试在模块接口上用假 Surface、手工 `Painted` 覆盖发布未画、异步立即上屏、旧页点击、页大小错位和 UI-less 选词。
