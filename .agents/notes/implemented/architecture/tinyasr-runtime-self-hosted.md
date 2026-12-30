# 决策：TinyASR 用自己编译、自己托管的运行库，不经 sherpa-onnx

Status: implemented

## 决策

- 本地语音识别增加 `tinyasr-zh`（TinyASR 简体中文，INT4）。它是可选项，默认仍是中英流式（X-ASR）。
- 运行库 `tinyasr.dll` 由 `scripts/package-tinyasr.py` 从固定的上游提交、不改源码编译，和中文模型一起放在 `metasequoiaime/chinese-ime-lm` 的 Release 里。大小与 SHA256 钉在 `local_asr_catalog.h`，下载、校验和载入走与 sherpa-onnx 相同的流程。
- 目录里的每个模型对应一套运行库（`RuntimePackage`）。TinyASR 的 DLL 在 `runtime-tinyasr/`，不和 sherpa-onnx 的混放。
- TinyASR 的 `silero_vad.onnx` 放在它自己的模型包里，不用共用的那份。
- 整段识别用文件接口（`tinyasr_file_*`），边录边识别用会话接口（`tinyasr_session_*`）。
- 识别结果末尾的「...」去掉。

## 理由

- 上游只发布源码和模型，没有 Windows 二进制。
- TinyASR 只认 Silero VAD v5 / v6；共用的那份是 sherpa-onnx 发布的旧版，载入时报「weights not found」。
- 文件接口只做一遍完整上下文的解码。10 秒录音约 0.25 秒，同一段逐块送进会话约 3.6 秒，两者文字相同。
- 「...」是模型判断「话没说完」时加的，按住说话松手早一点就会出现，用户并没有说。

## 排除方案

- 转成 ONNX 交给 sherpa-onnx：社区的英文转换版约 75 MB，只能整段识别，而且同样要自己转换和托管，丢掉了体积小和流式两个优点。
- 把 Rust 源码放进仓库随 Server 一起编译：所有人和 CI 都要装 Rust，而这只是一个按需下载的可选模型。
- 直接从上游仓库下载 `zh.tzf.gz`：要另加 gzip 解包，VAD 还得再下一份。

## 怎么套用

升级 TinyASR 时，改 `scripts/package-tinyasr.py` 的提交和模型哈希，重新生成两个压缩包并发到新的 tag，再同步 `local_asr_catalog.h` 和 `engine/voice/third_party/tinyasr/tinyasr.h`。已发布的 tag 不覆盖：旧版本的客户端还钉着它的哈希。
