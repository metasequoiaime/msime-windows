// 候选窗外观配置：每页候选数、字体与字号、文字颜色、布局与跟随光标、
// 皮肤、预编辑样式和设置窗口保留时长。
#include "config/ime_config_internal.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

using namespace ime_config_detail;

int GetConfiguredCandidatePageSize()
{
    return g_candidate_page_size;
}

bool SetConfiguredCandidatePageSize(int page_size)
{
    if (page_size < 3 || page_size > 9)
        return false;
    if (!WriteConfiguredValue("appearance", "page_size", std::to_string(page_size)))
        return false;
    g_candidate_page_size = page_size;
    return true;
}

const std::string &GetConfiguredCandidateFont()
{
    return g_candidate_font;
}

bool SetConfiguredCandidateFont(const std::string &font)
{
    if (font.empty() || font.size() > 64)
        return false;
    if (!WriteConfiguredValue("appearance", "font", EscapeTomlBasicString(font)))
        return false;
    g_candidate_font = font;
    return true;
}

const std::string &GetConfiguredCandidateEnglishFont()
{
    return g_candidate_english_font;
}

bool SetConfiguredCandidateEnglishFont(const std::string &font)
{
    if (font.empty() || font.size() > 64)
        return false;
    if (!WriteConfiguredValue("appearance", "english_font", EscapeTomlBasicString(font)))
        return false;
    g_candidate_english_font = font;
    return true;
}

const std::string &GetConfiguredCandidateDefaultFont()
{
    return g_candidate_default_font;
}

bool SetConfiguredCandidateDefaultFont(const std::string &font)
{
    if (font.empty() || font.size() > 64)
        return false;
    if (!WriteConfiguredValue("appearance", "default_font", EscapeTomlBasicString(font)))
        return false;
    g_candidate_default_font = font;
    return true;
}

int GetConfiguredCandidateFontSize()
{
    return g_candidate_font_size;
}

const std::vector<std::string> &GetConfiguredCandidateFallbackFonts()
{
    return g_candidate_fallback_fonts;
}

std::vector<std::string> GetConfiguredCandidateFallbackFontFamilies()
{
    std::vector<std::string> families;
    for (const auto &font : g_candidate_fallback_fonts)
        families.push_back(ResolveSystemFontFamilyForCss(font));
    return families;
}

bool SetConfiguredCandidateFallbackFonts(const std::vector<std::string> &fonts)
{
    if (fonts.size() > 32)
        return false;
    std::vector<std::string> normalized;
    std::string value = "[";
    for (const auto &font : fonts)
    {
        if (font.empty() || font.size() > 256 ||
            std::any_of(font.begin(), font.end(), [](unsigned char ch) { return ch < 32 || ch == 127; }))
            return false;
        if (std::find(normalized.begin(), normalized.end(), font) != normalized.end())
            continue;
        if (!normalized.empty())
            value += ", ";
        value += EscapeTomlBasicString(font);
        normalized.push_back(font);
    }
    value += "]";
    if (!WriteConfiguredValue("appearance", "fallback_fonts", value))
        return false;
    g_candidate_fallback_fonts = std::move(normalized);
    return true;
}

bool SetConfiguredCandidateFontSize(int font_size)
{
    if (font_size < kCandidateFontSizeMin || font_size > kCandidateFontSizeMax)
        return false;
    if (!WriteConfiguredValue("appearance", "font_size", std::to_string(font_size)))
        return false;
    g_candidate_font_size = font_size;
    return true;
}

int GetConfiguredCandidateWindowPreeditFontSize()
{
    return g_candidate_window_preedit_font_size;
}

bool SetConfiguredCandidateWindowPreeditFontSize(int font_size)
{
    if (font_size < kCandidateFontSizeMin || font_size > kCandidateFontSizeMax)
        return false;
    if (!WriteConfiguredValue("appearance", "candidate_window_preedit_font_size", std::to_string(font_size)))
        return false;
    g_candidate_window_preedit_font_size = font_size;
    return true;
}

const std::string &GetConfiguredCandidateTranslationFont()
{
    return g_candidate_translation_font;
}

bool SetConfiguredCandidateTranslationFont(const std::string &font)
{
    // 空串表示跟随候选窗主字体。
    if (font.size() > 64)
        return false;
    if (!WriteConfiguredValue("appearance", "translation_font", EscapeTomlBasicString(font)))
        return false;
    g_candidate_translation_font = font;
    return true;
}

int GetConfiguredCandidateTranslationFontSize()
{
    return g_candidate_translation_font_size;
}

bool SetConfiguredCandidateTranslationFontSize(int font_size)
{
    // 0 表示自动。
    if (font_size != 0 && (font_size < kCandidateTranslationFontSizeMin || font_size > kCandidateFontSizeMax))
        return false;
    if (!WriteConfiguredValue("appearance", "translation_font_size", std::to_string(font_size)))
        return false;
    g_candidate_translation_font_size = font_size;
    return true;
}

namespace
{
// rgb(r,g,b) 或 rgba(r,g,b,a)：通道 0–255，不透明度 0–1，逗号分隔，允许空格。
bool IsValidRgbFunction(const std::string &color)
{
    const bool hasAlpha = color.rfind("rgba(", 0) == 0;
    if (!hasAlpha && color.rfind("rgb(", 0) != 0)
        return false;
    if (color.back() != ')')
        return false;
    const size_t open = color.find('(');
    std::string inner = color.substr(open + 1, color.size() - open - 2);
    std::vector<std::string> parts;
    size_t start = 0;
    while (true)
    {
        const size_t comma = inner.find(',', start);
        parts.push_back(inner.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
        if (comma == std::string::npos)
            break;
        start = comma + 1;
    }
    if (parts.size() != (hasAlpha ? 4u : 3u))
        return false;
    for (size_t i = 0; i < parts.size(); ++i)
    {
        std::string part = parts[i];
        part.erase(std::remove_if(part.begin(), part.end(), [](unsigned char c) { return std::isspace(c) != 0; }),
                   part.end());
        if (part.empty() ||
            !std::all_of(part.begin(), part.end(), [](unsigned char c) { return std::isdigit(c) != 0 || c == '.'; }))
            return false;
        char *end = nullptr;
        const double value = std::strtod(part.c_str(), &end);
        if (*end != '\0' || value > (i < 3 ? 255.0 : 1.0))
            return false;
    }
    return true;
}

// "auto"、#RRGGBB、#RRGGBBAA 或 rgb()/rgba()。外观页的取色器不透明时写 #rrggbb，半透明时写 rgba()。
bool IsValidCandidateTextColor(const std::string &color)
{
    if (color.empty() || color == "auto")
        return true;
    if (color[0] != '#')
        return IsValidRgbFunction(color);
    if (color.size() != 7 && color.size() != 9)
        return false;
    for (size_t i = 1; i < color.size(); ++i)
    {
        const unsigned char ch = static_cast<unsigned char>(color[i]);
        if (!std::isxdigit(ch))
            return false;
    }
    return true;
}
bool SetTextColor(const char *key, const std::string &color, std::string &configured)
{
    const std::string normalized = color.empty() ? "auto" : color;
    if (!IsValidCandidateTextColor(normalized))
        return false;
    if (!WriteConfiguredValue("appearance", key, EscapeTomlBasicString(normalized)))
        return false;
    configured = normalized;
    return true;
}
} // namespace

const std::string &GetConfiguredCandidateTextColor()
{
    return g_candidate_text_color;
}

bool SetConfiguredCandidateTextColor(const std::string &color)
{
    return SetTextColor("cand_text_color", color, g_candidate_text_color);
}

const std::string &GetConfiguredFirstCandidateTextColor()
{
    return g_first_candidate_text_color;
}

bool SetConfiguredFirstCandidateTextColor(const std::string &color)
{
    return SetTextColor("first_candidate_text_color", color, g_first_candidate_text_color);
}

bool GetConfiguredFirstCandidateBackground()
{
    return g_first_candidate_background;
}

bool SetConfiguredFirstCandidateBackground(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "first_candidate_background", enabled ? "true" : "false"))
        return false;
    g_first_candidate_background = enabled;
    return true;
}

const std::string &GetConfiguredCandidateWindowLayout()
{
    return g_candidate_window_layout;
}

bool SetConfiguredCandidateWindowLayout(const std::string &layout)
{
    if (layout != "vertical" && layout != "horizontal")
    {
        return false;
    }

    if (!WriteConfiguredValue("appearance", "candidate_window_layout", EscapeTomlBasicString(layout)))
    {
        return false;
    }
    g_candidate_window_layout = layout;
    return true;
}

bool GetConfiguredCandidateWindowFollowCursor()
{
    return g_candidate_window_follow_cursor;
}

bool SetConfiguredCandidateWindowFollowCursor(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "candidate_window_follow_cursor", enabled ? "true" : "false"))
    {
        return false;
    }
    g_candidate_window_follow_cursor = enabled;
    return true;
}

bool GetConfiguredCandidateWindowFitContent()
{
    return g_candidate_window_fit_content;
}

bool SetConfiguredCandidateWindowFitContent(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "candidate_window_fit_content", enabled ? "true" : "false"))
    {
        return false;
    }
    g_candidate_window_fit_content = enabled;
    return true;
}

bool GetConfiguredCandidateWindowSingleLine()
{
    return g_candidate_window_single_line;
}

bool SetConfiguredCandidateWindowSingleLine(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "candidate_window_single_line", enabled ? "true" : "false"))
    {
        return false;
    }
    g_candidate_window_single_line = enabled;
    return true;
}

bool GetConfiguredCandidateWindowFixedWidth()
{
    return g_candidate_window_fixed_width;
}

bool SetConfiguredCandidateWindowFixedWidth(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "candidate_window_fixed_width", enabled ? "true" : "false"))
    {
        return false;
    }
    g_candidate_window_fixed_width = enabled;
    return true;
}

double GetConfiguredCandidateWindowFixedWidthRatio()
{
    return g_candidate_window_fixed_width_ratio;
}

namespace
{
// 屏幕比例存千分之一精度，滑块拖出来的浮点尾巴不进配置文件。写成功后 stored 是存进去的那个值。
bool WriteScreenRatio(const char *key, double ratio, double &stored)
{
    const int permille = static_cast<int>(ratio * 1000.0 + 0.5);
    std::string text = std::to_string(permille / 1000) + "." + std::to_string(1000 + permille % 1000).substr(1);
    while (text.size() > 3 && text.back() == '0')
        text.pop_back();
    if (!WriteConfiguredValue("appearance", key, text))
        return false;
    stored = permille / 1000.0;
    return true;
}
} // namespace

bool SetConfiguredCandidateWindowFixedWidthRatio(double ratio)
{
    if (!(ratio >= kCandidateWindowFixedWidthRatioMin && ratio <= kCandidateWindowFixedWidthRatioMax))
    {
        return false;
    }
    return WriteScreenRatio("candidate_window_fixed_width_ratio", ratio, g_candidate_window_fixed_width_ratio);
}

bool CandidateWindowFixedWidthActive()
{
    return g_candidate_window_fixed_width && g_candidate_window_layout == "horizontal";
}

bool GetConfiguredCandidateWindowFixedHeight()
{
    return g_candidate_window_fixed_height;
}

bool SetConfiguredCandidateWindowFixedHeight(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "candidate_window_fixed_height", enabled ? "true" : "false"))
    {
        return false;
    }
    g_candidate_window_fixed_height = enabled;
    return true;
}

double GetConfiguredCandidateWindowFixedHeightRatio()
{
    return g_candidate_window_fixed_height_ratio;
}

bool SetConfiguredCandidateWindowFixedHeightRatio(double ratio)
{
    if (!(ratio >= kCandidateWindowFixedHeightRatioMin && ratio <= kCandidateWindowFixedHeightRatioMax))
    {
        return false;
    }
    return WriteScreenRatio("candidate_window_fixed_height_ratio", ratio, g_candidate_window_fixed_height_ratio);
}

const std::string &GetConfiguredCandidateSkin()
{
    return g_candidate_skin;
}

bool SetConfiguredCandidateSkin(const std::string &skin)
{
    if (!IsValidCandidateSkinId(skin))
    {
        return false;
    }
    if (!WriteConfiguredValue("appearance", "candidate_skin", EscapeTomlBasicString(skin)))
    {
        return false;
    }
    g_candidate_skin = skin;
    return true;
}

const std::string &GetConfiguredCandidateWindowPreeditStyle()
{
    return g_candidate_window_preedit_style;
}

bool SetConfiguredCandidateWindowPreeditStyle(const std::string &style)
{
    if (style != "pinyin" && style != "empty")
    {
        return false;
    }
    if (!WriteConfiguredValue("appearance", "candidate_window_preedit_style", EscapeTomlBasicString(style)))
    {
        return false;
    }
    g_candidate_window_preedit_style = style;
    return true;
}

bool GetConfiguredCandidateWindowPreeditShuangpinQuanpin()
{
    return g_candidate_window_preedit_shuangpin_quanpin;
}

bool SetConfiguredCandidateWindowPreeditShuangpinQuanpin(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "candidate_window_preedit_shuangpin_quanpin", enabled ? "true" : "false"))
    {
        return false;
    }
    g_candidate_window_preedit_shuangpin_quanpin = enabled;
    return true;
}

const std::string &GetConfiguredCandidateAiBadgeStyle()
{
    return g_candidate_ai_badge_style;
}

bool SetConfiguredCandidateAiBadgeStyle(const std::string &style)
{
    if (!IsValidCandidateAiBadgeStyle(style))
    {
        return false;
    }
    if (!WriteConfiguredValue("appearance", "candidate_ai_badge_style", EscapeTomlBasicString(style)))
    {
        return false;
    }
    g_candidate_ai_badge_style = style;
    return true;
}

const std::string &GetConfiguredSettingsWindowLinger()
{
    return g_settings_window_linger;
}

bool SetConfiguredSettingsWindowLinger(const std::string &linger)
{
    if (!IsValidSettingsWindowLinger(linger))
    {
        return false;
    }
    if (!WriteConfiguredValue("appearance", "settings_window_linger", EscapeTomlBasicString(linger)))
    {
        return false;
    }
    g_settings_window_linger = linger;
    return true;
}

bool GetConfiguredSettingsLaunchAnimation()
{
    return g_settings_launch_animation;
}

bool SetConfiguredSettingsLaunchAnimation(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "settings_launch_animation", enabled ? "true" : "false"))
    {
        return false;
    }
    g_settings_launch_animation = enabled;
    return true;
}

bool GetConfiguredSettingsTraditional()
{
    return g_settings_traditional;
}

bool SetConfiguredSettingsTraditional(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "settings_traditional", enabled ? "true" : "false"))
    {
        return false;
    }
    g_settings_traditional = enabled;
    return true;
}

bool GetConfiguredAutoDownloadUpdate()
{
    return g_auto_download_update;
}

bool SetConfiguredAutoDownloadUpdate(bool enabled)
{
    if (!WriteConfiguredValue("appearance", "auto_download_update", enabled ? "true" : "false"))
    {
        return false;
    }
    g_auto_download_update = enabled;
    return true;
}
