# 决策：COM-less 激活时跳过两处 TSF COM 对象创建

Status: implemented

## 决策

实测《流放之路2》（Path of Exile 2）以 `TF_TMAE_COMLESS` 激活本 TIP 时，`dwFlags` 为 `0x8`：

- `_InitDisplayAttributeGuidAtom()` 直接返回 `TRUE`，三个显示属性 atom 保持 0；`_SetCompositionDisplayAttributesForRange()` 对 `gaDisplayAttribute == 0` 返回 `FALSE`。
- `_AddTextProcessorEngine()` 跳过 `CTfInputProcessorProfile` 的创建和查询，直接使用本 TIP 的 `TEXTSERVICE_LANGID`、`Global::MetasequoiaIMECLSID`、`Global::MetasequoiaIMEGuidProfile`（与 `RegisterProfile` 注册值一致）。

`_InitDisplayAttributeGuidAtom()` 与 `_AddTextProcessorEngine()` 的 COM-less 分支只由 `_IsComLess()` 进入；非 COM-less 宿主仍走原来的显示属性注册与 profile 查询。`gaDisplayAttribute == 0` 守卫在正常注册的 atom 上不会命中。

## 理由

- 实测《流放之路2》激活水杉时，`CoCreateInstance(CLSID_TF_CategoryMgr)` 返回 `E_NOINTERFACE (0x80004002)`，使 `_InitDisplayAttributeGuidAtom()` 返回 `FALSE`，`ActivateEx()` 经 `ExitError` 返回 `E_FAIL`。输入法未激活，游戏只能输入英文。
- 显示属性只影响组字文字的呈现，不应让整个激活失败。

## 排除方案

- 要求宿主改用带 COM 的激活方式：激活标志由宿主传入，输入法侧无法改变。
- 只修显示属性：`_AddTextProcessorEngine()` 仍会通过 `CTfInputProcessorProfile::CreateInstance()` 调用 `CoCreateInstance(CLSID_TF_InputProcessorProfiles)`，第二处 TSF COM 创建未被跳过。

## 相关

#1610
