# 结构检查

本地一条命令跑完全部结构规则，git hook、agent hook、CI 用同一份：

```bash
scripts/check-structure.sh      # 或 scripts/check-structure.ps1
python -B -m unittest discover -s scripts/ci -p "test_*.py"   # 规则的自测
```

只用 Python 3.11 以上的标准库。

## 基线

`baseline.json` 记存量违反：按规则、文件列出每处那一行的内容。判红只比每条规则的总数，搬文件、改名、拆文件不算新增。两条规则例外：`candidate-phase-write` 按文件和阶段值比，`global-pending-removal` 按全局名字比。超出时只列基线里没有的行。

`scripts/check-structure.sh --update-baseline` 按当前分布重写基线，判红的规则总数只能持平或减少，只提示的规则可以上调（基线里整条规则还没有记录时写入当前数量）。总数没超但分布变了，检查会提示跑它。

基线文件能手工改大，检查拦不住。每次输出末尾打一行各规则的存量总数，评审时看它和 `baseline.json` 有没有变大。

## 可变全局登记

查 `server/src`、`windows/src`、`engine`、`ui` 里命名空间作用域上的可变变量。`server/src/config` 里的全局由单独的一项改动收进设置对象，暂不要求登记（它仍算别处全局的使用方）。第三方与导入副本不查：`engine/voice/platforms`（默认不构建）、`engine/voice/third_party`、`engine/ngram/kenlm`、`engine/ngram/octagram/darts.h`、`engine/utfcpp`、`engine/googlepinyinime-rev`；`test`、`tests`、`third_party`、`examples` 目录也不查。

能消除的全局改成参数、返回值或对象成员。消不掉的允许存在、也允许新增，条件是在 `globals.toml` 里登记：名字、所在文件、是什么、归哪个模块、谁能写、为什么消不掉（`keep`）。同类的可以一组共用说明，名字逐个列。

`remove`（待消除与打算怎么消）只留给 `baseline.json` 里 `global-pending-removal` 记下的存量，个数只许减少。新的全局标成 `remove`、或把别的登记项改成 `remove` 都判红。出路有三条：现在消掉，连登记一起删；或写 `keep`，说明为什么消不掉；只是改名的，同一次改动里删掉旧名的登记、新名照样写 `remove`，待消除总数不变即放行。后一种只按名字认：旧名在登记表里一处都不剩、同时多出一个待消除的新名就配成一对，所以换上来的是不是同一个变量要靠评审看。消掉或改名之后跑 `--update-baseline`。

判红的情形：代码里有而没登记；登记了而代码里没有，或文件对不上；头文件里定义、或被 `extern` 声明出去的全局，被 `users` 之外的文件引用（按链接关系找：`server/src` 与 `windows/src` 的全局只看各自目录，`engine` 的全局看 `engine`、`server/src`、`windows/src`，`ui` 的全局看 `ui`、`server/src`）；`users` 里列了不再引用它的文件；登记项缺字段或重复；同一个文件的不同命名空间里有两个同名全局。

## 规则

| 规则 | 查什么 |
|---|---|
| `config-key-not-in-template` | 代码读写的配置键都在出厂模板 `installer/default_config/config.default.toml` 里，缺了升级时用户的值会丢 |
| `config-template-dev-drift` | 出厂模板与 `server/assets/config/config.toml` 的键一致 |
| `config-table-enum-name` | 定义表里的枚举项按键名命名（下划线转大驼峰；出厂模板里多个分节同名的键前面加分节名），两行键名写反会判红 |
| `settings-snapshot-without-dispatch` | 设置窗口快照下发的字段，`ApplyConfigUpdate` 都处理 |
| `settings-dispatch-without-snapshot` | `ApplyConfigUpdate` 按完整路径处理的字段，快照都下发 |
| `settings-table-key-handwritten` | 已进定义表的键不再手写分发分支或快照字段：手写分支走不到，手写字段会被遍历覆盖 |
| `host-reads-config` | `windows/src` 不新增读 `config.toml` 的地方：AppContainer 宿主读不到它，设置应由 Server 下发 |
| `config-parsed-outside-module` | `server/src` 里只有 `config/` 解析配置文件（`skin/` 解析的是 `skin.toml`） |
| `outbound-bypasses-proxy` | `server/src`、`windows/src` 的出站请求经 `NetworkProxy`，用户配置的代理才生效 |
| `candidate-phase-write` | `candidate_presenter.cpp` 以外写候选窗阶段（`SetCandidateWindowPhase`、`SetPhase`）的地方只减不增，按「文件＋阶段值」计数（换个值也算新增）：窗口线程经 `CandidatePresenter`，`server/src/ipc` 经候选页模块 |
| `candidate-hide-post` | `server/src/ipc` 里直接投 `WM_HIDE_MAIN_WINDOW` 的地方只减不增（存量一处是候选页的投递层） |
| `ui-reads-engine-session` | `server/src/window`、`server/src/utils` 不引用 `typing::Session`（以及旧名 `GlobalIme`、`g_inputSession`、`candidate_ui`）：组合、候选列表与引擎会话只归任务线程 |
| `mutable-global` | 判红：产品代码里有没登记的文件级可变全局，或登记表与代码对不上。见下面〈可变全局登记〉，不记基线 |
| `global-pending-removal` | 可变全局登记里带 `remove` 的名字只减不增，见下面〈可变全局登记〉 |
| `tip-guid-copy` | TIP 的 CLSID 与 profile GUID 只写在 `windows/src/Global/Globals.cpp` 和约定的共享头 `engine/contracts/tip_identity.h`（要给别处用时新建）；其他文件里的二进制写法和字符串写法都算副本 |
| `tab-format-outside-contract` | `server/src/ipc`、`windows/src` 不新增含制表符的宽字符串：制表符分隔的消息格式（组字回复串见 `engine/contracts/creating_word_payload.h`）在 `engine/contracts/` 里定义拼解函数 |
| `candidate-source-list` | `server/src`、`engine` 里手列三种以上 `CandidateSource` 做分类的地方只减不增（一条语句里的比较或花括号列表、一个 `switch` 的 `case`）；分类问 `engine/core/candidate_traits.h`。存量是按来源分发的 `switch` 和只有一处在问的判断。分成几条语句的 `if` 链查不到 |
| `doc-link-broken` | 判红：仓内 Markdown 的相对链接指向存在的文件（大小写一致），指向 Markdown 的锚点对得上标题。不记基线 |
| `doc-not-indexed` | 判红：`docs/` 及子目录下的每份 `.md` 在同目录的 `README.md` 里有链接，子目录的 `README.md` 在上一层的 `README.md` 里有链接。不记基线 |
| `doc-at-docs-root` | 判红：`docs/` 第一层只许有 `docs_layout.py` 里 `AT_DOCS_ROOT` 列的文件，理由见 [docs/AGENTS.md](../../../docs/AGENTS.md#第一层)。不记基线 |
| `diagnostic-log-raw-key` | 判红：`server/src`、`windows/src` 不往诊断日志写虚拟键码、字符或扫描码，按键经 `engine/contracts/diagnostic_key_label.h` 的 `FanyImeDiagnosticKey::Label` 换成类别或功能键名再记。不记基线 |

有意的例外写在规则源码里并注明原因：改名前的旧键在 `config_keys.py` 的 `LEGACY_KEYS`，快照与分发的不对称在 `settings_bridge.py` 的 `SNAPSHOT_ONLY`、`DISPATCH_ONLY`。

另外只打提示、不会变红：出厂模板里在源码中找不到读它的地方的键；设置页面里出现、快照和分发里都没有的 `"节.字段"`（它也可能是别的标识）。

## 认得哪些写法

拿不准的写法一律放过，下面这些查不到，评审时要靠人看。

读写配置键认得：

- `tbl["节"]["键"]`；`server/src/config/` 下换别的变量名时，只认节名已在模板里的写法。
- `WriteConfiguredValue("节", "键", …)`，以及 `server/src/config/` 下 `WriteConfiguredValues`、`updates.push_back`、`writes.push_back` 里的 `{"节", "键", …}`。
- `server/src/config/` 下节名写死、键名由首个 `const char *` 形参传入的函数或 lambda：认同一文件里传字面量键名的调用，例如 `WriteDateTimeFormat("date_time_date_format", …)`。
- 手写的行扫描：文件里出现 `"[节]"` 字面量时，`key == "键"`、`substr(0, eq)) != "键"`、`values.find("键")`。键要在同一个函数里出现的某个节下；函数里没有节字面量时放过。
- 五张键表：`kFuzzyPinyinRuleKeys`、`FanyImeInputStateShortcuts::Definitions`、`kBoolConfigItems`、`kChoiceConfigItems`、`FANY_IME_HOST_SWITCHES`。

放过：节名或键名是其他变量、拼接出来的（例如 `"token_" + id`）；`tests`、`third_party` 目录；注释与原始字符串。

设置桥只在认全时判红。认得的写法：

- 快照：`nlohmann::json payload = {…}` 里的「节、字段」两层，`payload["data"]["节"]["字段"] =`，`payload.dump()`。
- 分发：`path == "…"`（正反两种写法，含字符串常量）、`path.rfind(前缀, 0) == 0`、`path.substr(…)`、`data.at("value")`，以及把整个 `path` 或 `data` 交给同一文件里、形参同名的函数（会跟进去）。
- 定义表：快照里遍历 `k<类型>ConfigItems` 的循环、分发里的 `Find<类型>ConfigItem(path)` 查表写回，只认现在这两句的写法；改了写法就退回「认不全」。

`path`、`data`、`payload` 出现任何别的用法，对应方向就只打提示，并写明是哪一行：分发认不全时「快照有、分发没有」不判红，快照认不全时「分发有、快照没有」不判红。例如在分发函数里加一行带 `path` 的日志，那个方向就只剩提示。看到这类提示就靠评审看，或把认得的写法补进 `settings_bridge.py`。单个分节认不出（分节由函数生成、引用赋值）只跳过那一节。

设置桥查不到：

- 按前缀分发的分节（语音、AI、同步、网络、模糊音、工具栏等）只查「快照有、分发没有」，而且只看字段名是否以字符串字面量出现在所调 `SetConfigured*` 的函数体里：这些分节里分发认、快照漏下发的字段查不到，类型不对也查不到。
- 加在前缀判断之后、走不到的 `path ==` 分支。

其他查不到：

- 宿主（`windows/`）没有读新键。宿主之后应改为由 Server 下发，不再自己读配置。
- `auto input = tbl["input"]; input["键"]`、`tbl.at_path(…)`。
- 经共用读取函数传节名和键名（例如 `ReadConfigBool("input", "键")`）。宿主侧的行扫描若收敛成这种函数，需要同时在 `config_keys.py` 里认它。
- 同一条规则里修掉一处存量、又在别处添一处。

边界规则认得：

- 宿主读配置：`SharedConfigPath()` 的调用，和它函数体之外的 `"config.toml"` 字面量。在已有的读取函数里多读一个键不算新增。
- 配置解析：`toml::parse`、`toml::parse_file`，和节名在出厂模板里的 `"[节]"` 窄字符串。`(void)toml::parse(…)`、`static_cast<void>(toml::parse(…))` 只校验不取值，不算；`surface_theme_config.cpp` 是面板程序的配置读取处，不算；解析别的 TOML 文件的登记进 `boundaries.py` 的 `OTHER_TOML`。
- 出站请求：`curl_easy_init` 的个数不多于同一文件里 `ApplyToCurl` 的个数；`WinHttpOpen` 只在 `network_proxy.cpp`；`InternetOpen`、`URLDownloadToFile` 一律不许。按个数比，分不出是哪一个请求漏了；代理设置藏在共用准备函数里时会误报，在发请求的文件里也直接调一次。原始套接字和 `engine/` 不查。
- 候选窗阶段：`SetCandidateWindowPhase(`、`SetPhase(` 的调用（紧跟 `void ` 的声明与定义不算）；`candidate_presenter.cpp` 与持有阶段的 `candidate_pages.h` 不查。
- 界面引用引擎会话：这三个名字的任何出现，注释与字符串不算。
- 可变全局：命名空间作用域上、没有 `const` / `constexpr` 的变量声明（指向常量的指针仍算可变）。圆括号初始化只认 `name(某个常量.size())` 这一种。结构体定义后直接带出的对象、圆括号里带花括号实参的初值、lambda 初始化、`struct Foo g_x`、`alignas`、`decltype`、带初值的 `extern "C"` 都认。互斥量、条件变量、`once_flag`、`thread_local`、运算符声明、单独一行的宏不算。
- 可变全局的引用：`命名空间::名字`；文件里开着同名命名空间或 `using namespace` 时也认裸名字。`.名字`、`->名字`、字符串、`extern` 声明行不算。没登记为使用方的文件里声明了同名的局部变量、参数或成员时，只认 `::名字` 与 `命名空间::名字`。
- 手写格式：只认 `L"…"`、`L'…'` 里的 `\t`、`\x09`、`\u0009`、`\011`。窄字符串拼好再转宽、`static_cast<wchar_t>(9)`、引用契约常量自己拼，都查不到。
- GUID：两个 GUID 的首段，不分大小写。安装脚本 `installer/` 不查。

文档链接认得：

- 行内链接与图片、引用式定义、`<a>` `<img>` `<source>` 的 `href` / `src`；代码块、行内代码、HTML 注释里的不算。
- 锚点按 GitHub 的规则从 `#` 标题生成（含重复标题的编号），加上 HTML 的 `id` / `name`。
- 第三方副本（`third_party`、`kenlm`、`utfcpp`、`googlepinyinime-rev`、`vendor`）和 `CHANGELOG.md` 不查；带协议的链接不查。
- 放过：`===` / `---` 下划线式标题生成的锚点（链过去会判红，改用 `#` 标题）。

链接的解析在 `markdown_links.py`，`scripts/move-doc.py` 用的是同一份。

诊断日志键值认得：

- 任何字符串字面量里的 `vk=`、`wch=`、`keycode=`、`scancode=`、`scan_code=`（`FANY_IPC_LOG*` 里的除外，这组宏编译后什么都不写）。
- 日志入口（`*DIAG_LOGF`、`DiagnosticLog::Write`、`WriteTsf`、`QueueTsf…Diagnostic…`、`DebugTsfKeyLatency`、`_DebugCompositionRecovery`）的实参里出现 `keycode`、`wch`、`_wch`、`translatedWch`、`vk`、`code`、`uCode`、`_uCode`、`virtualKey`、`scanCode`、`scan_code`、`keyText`，`FanyImeDiagnosticKey::Label(…)` 里面的不算。`DebugTsfIssue47` 本来就收键码、自己换算，不在入口名单里。
- 放过：键值换了别的名字（`event.wParam`、`pressed`）；先拼进字符串变量再交给日志入口、格式串里又没写上面那几个字段名；`DebugTsfIssue47` 函数体里新加的字段同样只靠字段名认。

## 已知限制

可变全局查不到：

- 函数内的 `static`，包括藏在取值函数后面的那种（例如 `typing::Session()`、候选页快照）。
- 类里直接写的 `static inline` 成员。类外定义（`int Probe::count = 0;`）查得到，报的名字是 `count`。
- `thread_local`：不论写在哪一层都不查，输入框端 DLL 里按线程放的管道、缓存和按键状态因此不在登记里。
- `server/src/config`，以及 `log/`、`installer/` 这些不在检查范围内的目录。
下面这几种写法查不到，评审时看：

- 类型里带圆括号的 `extern` 声明（`extern std::function<void()> g_x;`）：别的文件引用它时查不到。
- 不带分号的宏调用（`IMPLEMENT_THING(Foo)`）紧跟着的那一条定义。
- 别的圆括号初始化写法（`std::atomic<int> x(0);`）；一条语句声明多个变量时只认最后一个。
- `struct Foo g_x{…};`（带花括号初值的 `struct` 变量）；函数指针；宏里带出的定义；类名与 `class` 之间夹宏的类定义后面直接带出的对象。
- 同一个文件里声明了同名局部变量、参数或成员，又直接用裸名字访问这个全局。

还有：

- 谁在写：只记引用的文件，不查写入点的数据流；“谁能写”靠评审核对。取了地址或引用传出去之后的改动看不到。
- 经命名空间别名（`namespace G = Global;`）引用；经别的头文件带进来的 `using namespace`。
- 后缀不是 `.cpp`、`.h` 的源文件。
