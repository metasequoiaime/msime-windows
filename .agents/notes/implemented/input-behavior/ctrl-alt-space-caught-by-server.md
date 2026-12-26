# 决策：Ctrl+Alt+Space 由后台的键盘钩子认，再让输入框走自己的切换路径

Status: implemented

## 决策

Server 的低层键盘钩子认出 Ctrl+Alt+Space。开关勾选、当前活动的输入框客户端占着前台输入焦点、且它声明了
`ServerLanguageSwitchHotkey`、且别的程序没有用 `RegisterHotKey` 注册这个组合时，钩子吃掉这次按键，经 Worker 管道发 `SwitchLanguageByHotkey`；TSF 收到后走和
单按 Shift 相同的入队路径。其余情况钩子放行，TSF 原有的判定照旧。

## 理由

记事本、浏览器这类输入框不把按着 Alt 的按键交给 `ITfKeyEventSink`（Issue #955 的日志里一条 Alt 记录都没有），
焦点在桌面时才收得到。Ctrl+Alt+Enter 早先因为同样的原因放在钩子里认。

正在打的字怎么处理、中日英怎么轮换由 TSF 决定，所以 Server 只通知，不自己改中英状态。

钩子吃掉按键后 TSF 收不到同一下，不会切两次。TSF 收到通知时要解除单按 Ctrl / Shift 的判定：它没看到空格，
否则松开 Ctrl 会再切一次。

开关出厂为开，别的程序的全局快捷键（快速呼出窗口这类）常用这个组合，没动过设置的人不能因为升级丢掉它。
钩子先于热键匹配，吃掉按键会让对方收不到，所以吃之前试注册一次同一组合：返回
`ERROR_HOTKEY_ALREADY_REGISTERED` 就放行，注册成功立刻注销。只在组合键按下、开关勾选、目标客户端合格之后才试。
靠键盘钩子或 Raw Input 认快捷键的程序这样查不出来。

## 排除方案

- 在 TSF 里改用 `GetAsyncKeyState` 读 Alt：按键本身没有送到 TSF，改读法没有用。
- 用 `PreserveKey` 注册回系统保留键：同样依赖宿主把按键交给 TSF，没有实测能解决。
- Server 复用 `SwitchToEnglish` / `SwitchToChinese`：走的是工具栏那条路，没有语言轮换。
- 启动时查一次占用并记下结果：别的程序可以随时注册或注销。

## 怎么套用

新增带 Alt 的输入法组合键，默认放在钩子里认。要给 TSF 发新的通知时加能力位：旧 DLL 会丢掉不认识的消息，
没有能力位的话钩子会把按键吃掉却没人处理。

## 相关

Issue #955、#1621。
