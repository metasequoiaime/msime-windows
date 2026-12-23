# 结构检查

本地一条命令跑完全部结构规则，git hook、agent hook、CI 用同一份：

```bash
scripts/check-structure.sh      # 或 scripts/check-structure.ps1
python -B -m unittest discover -s scripts/ci -p "test_*.py"   # 规则的自测
```

只用 Python 3.11 以上的标准库。

## 基线

`baseline.json` 记存量违反：按规则、文件列出每处那一行的内容。判红只比每条规则的总数，搬文件、改名、拆文件不算新增。超出时只列基线里没有的行。

`scripts/check-structure.sh --update-baseline` 按当前分布重写基线，判红的规则总数只能持平或减少（基线里整条规则还没有记录时写入当前数量）。总数没超但分布变了，检查会提示跑它。

基线文件能手工改大，检查拦不住。每次输出末尾打一行各规则的存量总数，评审时看它和 `baseline.json` 有没有变大。

## 规则

| 规则 | 查什么 |
|---|---|
| `config-key-not-in-template` | 代码读写的配置键都在出厂模板 `installer/default_config/config.default.toml` 里，缺了升级时用户的值会丢 |
| `config-template-dev-drift` | 出厂模板与 `server/assets/config/config.toml` 的键一致 |
| `settings-snapshot-without-dispatch` | 设置窗口快照下发的字段，`ApplyConfigUpdate` 都处理 |
| `settings-dispatch-without-snapshot` | `ApplyConfigUpdate` 按完整路径处理的字段，快照都下发 |

有意的例外写在规则源码里并注明原因：改名前的旧键在 `config_keys.py` 的 `LEGACY_KEYS`，快照与分发的不对称在 `settings_bridge.py` 的 `SNAPSHOT_ONLY`、`DISPATCH_ONLY`。

另外只打提示、不会变红：出厂模板里在源码中找不到读它的地方的键；设置页面里出现、快照和分发里都没有的 `"节.字段"`（它也可能是别的标识）。

## 认得哪些写法

拿不准的写法一律放过，下面这些查不到，评审时要靠人看。

读写配置键认得：

- `tbl["节"]["键"]`；`server/src/config/` 下换别的变量名时，只认节名已在模板里的写法。
- `WriteConfiguredValue("节", "键", …)`，以及 `server/src/config/` 下 `WriteConfiguredValues`、`updates.push_back`、`writes.push_back` 里的 `{"节", "键", …}`。
- 手写的行扫描：文件里出现 `"[节]"` 字面量时，`key == "键"`、`substr(0, eq)) != "键"`、`values.find("键")`。键要在同一个函数里出现的某个节下；函数里没有节字面量时放过。
- 两张键表：`kFuzzyPinyinRuleKeys`、`FanyImeInputStateShortcuts::Definitions`。

放过：节名或键名是变量、拼接出来的（例如 `"token_" + id`）；`tests`、`third_party` 目录；注释与原始字符串。

设置桥只在认全时判红。认得的写法：

- 快照：`nlohmann::json payload = {…}` 里的「节、字段」两层，`payload["data"]["节"]["字段"] =`，`payload.dump()`。
- 分发：`path == "…"`（正反两种写法，含字符串常量）、`path.rfind(前缀, 0) == 0`、`path.substr(…)`、`data.at("value")`，以及把整个 `path` 或 `data` 交给同一文件里、形参同名的函数（会跟进去）。

`path`、`data`、`payload` 出现任何别的用法，对应方向就只打提示，并写明是哪一行：分发认不全时「快照有、分发没有」不判红，快照认不全时「分发有、快照没有」不判红。例如在分发函数里加一行带 `path` 的日志，那个方向就只剩提示。看到这类提示就靠评审看，或把认得的写法补进 `settings_bridge.py`。单个分节认不出（分节由函数生成、引用赋值）只跳过那一节。

设置桥查不到：

- 按前缀分发的分节（语音、AI、同步、网络、模糊音、工具栏等）只查「快照有、分发没有」，而且只看字段名是否以字符串字面量出现在所调 `SetConfigured*` 的函数体里：这些分节里分发认、快照漏下发的字段查不到，类型不对也查不到。
- 加在前缀判断之后、走不到的 `path ==` 分支。

其他查不到：

- 宿主（`windows/`）没有读新键。宿主之后应改为由 Server 下发，不再自己读配置。
- `auto input = tbl["input"]; input["键"]`、`tbl.at_path(…)`。
- 经共用读取函数传节名和键名（例如 `ReadConfigBool("input", "键")`）。宿主侧的行扫描若收敛成这种函数，需要同时在 `config_keys.py` 里认它。
- 同一条规则里修掉一处存量、又在别处添一处。
