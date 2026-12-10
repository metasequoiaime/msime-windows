#include "settings/native/native_settings_traditional.h"

#include "conversion/chinese_converter.h"
#include "msimeui/Fonts.h"
#include "utils/common_utils.h"

#include <algorithm>
#include <mutex>
#include <unordered_map>

namespace native_settings
{
namespace
{
// 界面文字是有限的一组；列表里的用户数据会让它一直长，到上限就整体清掉重来。
constexpr size_t kMaxCachedTexts = 20000;
} // namespace

std::wstring ToTaiwanDisplayText(const std::wstring &text)
{
    if (std::all_of(text.begin(), text.end(), [](wchar_t ch) { return ch < 0x80; }))
        return text;
    static std::mutex mutex;
    static std::unordered_map<std::wstring, std::wstring> cache;
    std::lock_guard<std::mutex> lock(mutex);
    if (const auto found = cache.find(text); found != cache.end())
        return found->second;
    std::wstring converted = string_to_wstring(ChineseConverter::ToTraditionalForms(wstring_to_string(text)).taiwan);
    if (converted.empty())
        converted = text;
    if (cache.size() >= kMaxCachedTexts)
        cache.clear();
    cache.emplace(text, converted);
    return converted;
}

void ApplySettingsTraditionalDisplay(bool enabled)
{
    msimeui::SetDisplayTextTransform(enabled ? &ToTaiwanDisplayText : nullptr);
}
} // namespace native_settings
