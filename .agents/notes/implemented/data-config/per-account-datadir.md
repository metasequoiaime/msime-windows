# 数据目录按账户隔离（HKCU + 共享只读种子）

## 原因

旧版安装程序把 `DataDir` 写入机器级 `HKLM\Software\Metasequoia\MetasequoiaIME`，默认指向安装者的 `%LOCALAPPDATA%\metasequoiaime`。同机其他 Windows 账户启动时也会读取安装者的目录，因此依赖 `BUILTIN\Users` 写权限，无法按账户收紧数据目录 ACL（#1890）。

## 做法

1. **三处运行期路径解析改读 `HKCU`**：
   - `server/src/utils/ime_paths.cpp`（`QueryInstalledDataDir`）
   - `windows/src/Config/HostConfigFile.cpp`（`InstalledDataDir`）
   - `engine/core/data_path.h`（`read_installed_data_directory`）
   - 顺序统一为 `METASEQUOIA_IME_DATA_DIR` → `HKCU\Software\Metasequoia\MetasequoiaIME\DataDir`（`KEY_WOW64_64KEY`）→ 当前账户的 `%LOCALAPPDATA%\metasequoiaime`。

2. **安装器与卸载器经会话用户 SID 直接访问 `HKEY_USERS\<SID>`**：
   - 标准账户输入管理员密码提权安装时，安装/卸载进程的 `HKCU` 和 `{localappdata}` 指向管理员账户；而 Inno Setup 禁止在卸载阶段调用 `ShellExecAsOriginalUser`。
   - `installer/msime_setup.iss` 通过 `WTSQuerySessionInformationW` + `LookupAccountNameW` + `ConvertSidToStringSidW` 解析当前交互会话登录用户的 SID，在安装、升级和卸载阶段统一读写 `HKU\<SID>\Software\Metasequoia\MetasequoiaIME\DataDir`，默认目录也解析该用户的 `Local AppData`。
   - 升级时若 `HKU\<SID>` 无记录，才兼容读取旧版 `HKLM` `DataDir`；若旧值落在其他账户的 Profile 目录下，则跳过它，避免第二个账户执行首次升级时接管原安装者的目录。

3. **多账户首次初始化与随升级刷新**：
   - 安装器在 `{commonpf64}\metasequoiaime\seed\` 保留一份所有本地账户可读的只读出厂种子（`app_data`、`skins`、`dictionary_source` 及 `seed-version.txt`，其中词库文本源约占 270 MB）。
   - Server 与 Settings 在 `InitImeConfig()` 之前调用 `dictionary_recovery::EnsureUserDataSeeded()`；当 `seed-version.txt` 与数据目录下的 `.seed-version` 不一致时，刷新出厂只读资源与内置皮肤（不覆盖用户 `config.toml` 与外部皮肤），随后 `RecoverMainDictionary()` 用共享 `seed\dictionary_source` 重建词库并回放 `msime_user.db`，成功后写入 `.seed-version`。
   - 二级账户未经过安装器的联网功能说明页，首次生成的 `config.toml` 默认将 `cloud_candidates` 设为 `false`，用户可随时在设置页开启。
