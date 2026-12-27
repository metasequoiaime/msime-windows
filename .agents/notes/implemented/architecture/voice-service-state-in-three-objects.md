# 决策：语音主服务的状态收成会话、热键、系统资源三个对象

Status: implemented

## 决策

- 一次语音会话的状态在 `VoiceSession g_session` 里：录音与识别、光标处预编辑与上屏（`composition`，带自己的发送锁）、控制队列（`control`）、Space 锁定票号（`lock`，类型 `RecordingLock`）。
- 热键状态在 `HotkeyState g_hotkey`（`voice_hotkey_state.h`）。`OnKey` 只看传入的按键、配置、是否在录音、输入法是否激活，返回「做哪个动作、吞不吞这个键」；投递消息由服务做。一次按键最多一个动作。
- 浮层、结果卡、提示音、钩子句柄、消息窗口在 `VoiceHost g_host`。
- `recording`、`starting`、`abort_start` 仍是三个原子布尔：它们由不同线程读写，并且会同时成立（开录已提交、控制线程还没清 `starting`），合成一个阶段枚举会改变竞争时的行为。
- `VoiceSession` 成员的声明顺序决定析构顺序，与收拢前各全局的析构顺序一致。
- `server/tests/generate_voice_service_fixture.py` 从产品源码里抽 `InlineComposition`、`ControlQueue`、`VoiceSession` 的定义和一批函数体给生命周期夹具编译；改这些名字要同步它。

## 理由

原来是几十个文件级可变全局，谁能改、改一个影响哪些，从名字和签名上看不出来。

## 排除方案

- 全部并成一个对象：热键状态只和键盘钩子有关，混进会话里就看不出钩子能改什么。
- 给服务套一层类、函数改成成员：回调入口仍需要一个全局实例，只增加改动面。
