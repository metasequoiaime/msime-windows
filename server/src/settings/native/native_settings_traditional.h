#pragma once

#include <string>

namespace native_settings
{
// 设置窗口的繁体显示：把简体界面文字用 OpenCC（s2t 再 t2tw）转成台湾字形。结果按原文缓存；
// 纯 ASCII 原样返回；转换资源载入失败时原样返回。可从任意线程调用。
std::wstring ToTaiwanDisplayText(const std::wstring &text);

// 按配置 appearance.settings_traditional 打开或关闭 msimeui 的显示文字转换。要在建页面之前调用。
void ApplySettingsTraditionalDisplay(bool enabled);
} // namespace native_settings
