# 决策：实测时经 Aux 管道读候选，不看截图

Status: implemented

## 决策

Aux 管道增加只读请求 `CandidateState`，Server 用一条 JSON 回答当前候选、高亮、页码、输入串和中英文状态。`tests/app/ime.py` 是客户端，`scripts/test-apps.py` 和 agent 都用它判断候选对不对。

请求一直可用，不设开关。Server 只回答同一用户、中完整性以上、不在应用容器里的进程，与 `ConfigChanged` 同一道检查。

自动测试让已安装的 Server 改用临时数据目录，靠临时写入用户环境变量 `METASEQUOIA_IME_DATA_DIR` 并重启 Server，启动后核对它确实打开了临时词库，核对不过就停。

## 理由

- 截图认字慢，也认不出「候选对、高亮错」「屏幕上还是上一页」这类问题。只看上屏文字则分不清是候选错了还是选错了。
- 数据取自发布候选页的同一份快照，另带已绘制的页号，能分辨候选窗有没有跟上。
- 测的必须是发给用户的那个构建，加开关或编译选项就变成另一个东西。同一用户的进程本来就能从共享内存 `Local\FanyImeSharedMemory` 读到候选文字，这个请求没有放宽谁能看到输入内容。
- DLL 只接受 `HKLM` 里 `ServerPath` 指向的 Server，所以不能另起一份开发构建。Server 带 uiAccess，由系统服务拉起，不保证继承调用者的环境变量，所以写用户环境变量。

## 排除方案

- 读现有的共享内存：只有拼好的候选文字，没有高亮、页码和输入串，候选窗隐藏后也不清空。
- 把候选写进诊断日志：会把输入内容落到磁盘，诊断日志承诺不记录这些。
- 给候选窗加 UI Automation：要维护一整套控件树，读到的仍是绘制用的文字。
- 直接改用户的 `config.toml` 再还原：中断后会留下测试配置，学词和删词也会进用户词库。

## 相关

- [engine/contracts/README.md](../../../../engine/contracts/README.md#reading-the-current-candidates)
- [docs/development/release-testing.md](../../../../docs/development/release-testing.md)
