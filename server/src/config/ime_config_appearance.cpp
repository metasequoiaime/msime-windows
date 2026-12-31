// 候选窗外观配置：每页候选数、字体与字号、文字颜色、布局与跟随光标、
// 皮肤、预编辑样式和设置窗口保留时长。
#include "config/bool_config_items.h"
#include "config/ime_config_internal.h"
#include "config/value_config_items.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

using namespace ime_config_detail;

int GetConfiguredCandidatePageSize()
{
    return CurrentImeSettings()->candidate_page_size;
}

bool SetConfiguredCandidatePageSize(int page_size)
{
    if (page_size < 3 || page_size > 9)
        return false;
    return StoreSetting("appearance", "page_size", std::to_string(page_size), &ImeSettings::candidate_page_size,
                        page_size);
}

std::string GetConfiguredCandidateFont()
{
    return CurrentImeSettings()->candidate_font;
}

bool SetConfiguredCandidateFont(const std::string &font)
{
    if (font.empty() || font.size() > 64)
        return false;
    return StoreSetting("appearance", "font", EscapeTomlBasicString(font), &ImeSettings::candidate_font, font);
}

std::string GetConfiguredCandidateJapaneseFont()
{
    return CurrentImeSettings()->candidate_japanese_font;
}

bool SetConfiguredCandidateJapaneseFont(const std::string &font)
{
    if (font.empty() || font.size() > 64)
        return false;
    return StoreSetting("appearance", "japanese_font", EscapeTomlBasicString(font),
                        &ImeSettings::candidate_japanese_font, font);
}

std::vector<std::string> GetConfiguredCandidateFontFallbacksForLanguage(const std::string &language)
{
    const auto settings = CurrentImeSettings();
    std::vector<std::string> fonts;
    const auto add = [&fonts](const std::string &font) {
        if (!font.empty() && std::find(fonts.begin(), fonts.end(), font) == fonts.end())
            fonts.push_back(font);
    };
    add(language == "japanese" ? settings->candidate_japanese_font : settings->candidate_font);
    for (const auto &font : settings->candidate_fallback_fonts)
        add(font);
    return fonts;
}

std::string GetConfiguredCandidateEnglishFont()
{
    return CurrentImeSettings()->candidate_english_font;
}

bool SetConfiguredCandidateEnglishFont(const std::string &font)
{
    if (font.empty() || font.size() > 64)
        return false;
    return StoreSetting("appearance", "english_font", EscapeTomlBasicString(font), &ImeSettings::candidate_english_font,
                        font);
}

std::string GetConfiguredCandidateDefaultFont()
{
    return CurrentImeSettings()->candidate_default_font;
}

bool SetConfiguredCandidateDefaultFont(const std::string &font)
{
    if (font.empty() || font.size() > 64)
        return false;
    return StoreSetting("appearance", "default_font", EscapeTomlBasicString(font), &ImeSettings::candidate_default_font,
                        font);
}

int GetConfiguredCandidateFontSize()
{
    return CurrentImeSettings()->candidate_font_size;
}

std::vector<std::string> GetConfiguredCandidateFallbackFonts()
{
    return CurrentImeSettings()->candidate_fallback_fonts;
}

std::vector<std::string> GetConfiguredCandidateFallbackFontFamilies()
{
    std::vector<std::string> families;
    const auto settings = CurrentImeSettings();
    for (const auto &font : settings->candidate_fallback_fonts)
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
    return StoreSetting("appearance", "fallback_fonts", value, &ImeSettings::candidate_fallback_fonts, normalized);
}

bool SetConfiguredCandidateFontSize(int font_size)
{
    if (font_size < kCandidateFontSizeMin || font_size > kCandidateFontSizeMax)
        return false;
    return StoreSetting("appearance", "font_size", std::to_string(font_size), &ImeSettings::candidate_font_size,
                        font_size);
}

int GetConfiguredCandidateWindowPreeditFontSize()
{
    return CurrentImeSettings()->candidate_window_preedit_font_size;
}

bool SetConfiguredCandidateWindowPreeditFontSize(int font_size)
{
    if (font_size < kCandidateFontSizeMin || font_size > kCandidateFontSizeMax)
        return false;
    return StoreSetting("appearance", "candidate_window_preedit_font_size", std::to_string(font_size),
                        &ImeSettings::candidate_window_preedit_font_size, font_size);
}

std::string GetConfiguredCandidateTranslationFont()
{
    return CurrentImeSettings()->candidate_translation_font;
}

bool SetConfiguredCandidateTranslationFont(const std::string &font)
{
    // 空串表示跟随候选窗主字体。
    if (font.size() > 64)
        return false;
    return StoreSetting("appearance", "translation_font", EscapeTomlBasicString(font),
                        &ImeSettings::candidate_translation_font, font);
}

int GetConfiguredCandidateTranslationFontSize()
{
    return CurrentImeSettings()->candidate_translation_font_size;
}

bool SetConfiguredCandidateTranslationFontSize(int font_size)
{
    // 0 表示自动。
    if (font_size != 0 && (font_size < kCandidateTranslationFontSizeMin || font_size > kCandidateFontSizeMax))
        return false;
    return StoreSetting("appearance", "translation_font_size", std::to_string(font_size),
                        &ImeSettings::candidate_translation_font_size, font_size);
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
bool SetTextColor(const char *key, const std::string &color, std::string ImeSettings::*configured)
{
    const std::string normalized = color.empty() ? "auto" : color;
    if (!IsValidCandidateTextColor(normalized))
        return false;
    return StoreSetting("appearance", key, EscapeTomlBasicString(normalized), configured, normalized);
}
} // namespace

std::string GetConfiguredCandidateTextColor()
{
    return CurrentImeSettings()->candidate_text_color;
}

bool SetConfiguredCandidateTextColor(const std::string &color)
{
    return SetTextColor("cand_text_color", color, &ImeSettings::candidate_text_color);
}

std::string GetConfiguredFirstCandidateTextColor()
{
    return CurrentImeSettings()->first_candidate_text_color;
}

bool SetConfiguredFirstCandidateTextColor(const std::string &color)
{
    return SetTextColor("first_candidate_text_color", color, &ImeSettings::first_candidate_text_color);
}

bool GetConfiguredFirstCandidateBackground()
{
    return GetConfiguredBool(BoolConfig::FirstCandidateBackground);
}

const std::string &GetConfiguredCandidateWindowLayout()
{
    return GetConfiguredChoice(ChoiceConfig::CandidateWindowLayout);
}

bool GetConfiguredCandidateWindowFollowCursor()
{
    return GetConfiguredBool(BoolConfig::CandidateWindowFollowCursor);
}

bool GetConfiguredCandidateWindowFitContent()
{
    return GetConfiguredBool(BoolConfig::CandidateWindowFitContent);
}

bool GetConfiguredCandidateWindowSingleLine()
{
    return GetConfiguredBool(BoolConfig::CandidateWindowSingleLine);
}

bool GetConfiguredCandidateWindowFixedWidth()
{
    return GetConfiguredBool(BoolConfig::CandidateWindowFixedWidth);
}

double GetConfiguredCandidateWindowFixedWidthRatio()
{
    return CurrentImeSettings()->candidate_window_fixed_width_ratio;
}

namespace
{
// 屏幕比例存千分之一精度，滑块拖出来的浮点尾巴不进配置文件。写成功后 stored 是存进去的那个值。
bool WriteScreenRatio(const char *key, double ratio, double ImeSettings::*stored)
{
    const int permille = static_cast<int>(ratio * 1000.0 + 0.5);
    std::string text = std::to_string(permille / 1000) + "." + std::to_string(1000 + permille % 1000).substr(1);
    while (text.size() > 3 && text.back() == '0')
        text.pop_back();
    return StoreSetting("appearance", key, text, stored, permille / 1000.0);
}
} // namespace

bool SetConfiguredCandidateWindowFixedWidthRatio(double ratio)
{
    if (!(ratio >= kCandidateWindowFixedWidthRatioMin && ratio <= kCandidateWindowFixedWidthRatioMax))
    {
        return false;
    }
    return WriteScreenRatio("candidate_window_fixed_width_ratio", ratio,
                            &ImeSettings::candidate_window_fixed_width_ratio);
}

bool CandidateWindowFixedWidthActive()
{
    return GetConfiguredBool(BoolConfig::CandidateWindowFixedWidth) &&
           GetConfiguredChoice(ChoiceConfig::CandidateWindowLayout) == "horizontal";
}

bool GetConfiguredCandidateWindowFixedHeight()
{
    return GetConfiguredBool(BoolConfig::CandidateWindowFixedHeight);
}

double GetConfiguredCandidateWindowFixedHeightRatio()
{
    return CurrentImeSettings()->candidate_window_fixed_height_ratio;
}

bool SetConfiguredCandidateWindowFixedHeightRatio(double ratio)
{
    if (!(ratio >= kCandidateWindowFixedHeightRatioMin && ratio <= kCandidateWindowFixedHeightRatioMax))
    {
        return false;
    }
    return WriteScreenRatio("candidate_window_fixed_height_ratio", ratio,
                            &ImeSettings::candidate_window_fixed_height_ratio);
}

std::string GetConfiguredCandidateSkin()
{
    return CurrentImeSettings()->candidate_skin;
}

bool SetConfiguredCandidateSkin(const std::string &skin)
{
    if (!IsValidCandidateSkinId(skin))
    {
        return false;
    }
    return StoreSetting("appearance", "candidate_skin", EscapeTomlBasicString(skin), &ImeSettings::candidate_skin,
                        skin);
}

const std::string &GetConfiguredCandidateWindowPreeditStyle()
{
    return GetConfiguredChoice(ChoiceConfig::CandidateWindowPreeditStyle);
}

bool GetConfiguredCandidateWindowPreeditShuangpinQuanpin()
{
    return GetConfiguredBool(BoolConfig::CandidateWindowPreeditShuangpinQuanpin);
}

std::string GetConfiguredCandidateAiBadgeStyle()
{
    return CurrentImeSettings()->candidate_ai_badge_style;
}

bool SetConfiguredCandidateAiBadgeStyle(const std::string &style)
{
    if (!IsValidCandidateAiBadgeStyle(style))
    {
        return false;
    }
    return StoreSetting("appearance", "candidate_ai_badge_style", EscapeTomlBasicString(style),
                        &ImeSettings::candidate_ai_badge_style, style);
}

const std::string &GetConfiguredSettingsWindowLinger()
{
    return GetConfiguredChoice(ChoiceConfig::SettingsWindowLinger);
}

bool GetConfiguredSettingsLaunchAnimation()
{
    return GetConfiguredBool(BoolConfig::SettingsLaunchAnimation);
}

std::optional<SettingsWindowSize> GetConfiguredSettingsWindowSize()
{
    return CurrentImeSettings()->settings_window_size;
}

bool SetConfiguredSettingsWindowSize(const std::optional<SettingsWindowSize> &size)
{
    if (CurrentImeSettings()->settings_window_size == size)
        return true;
    std::string value = "[]";
    if (size)
    {
        value = "[" + std::to_string(size->width) + ", " + std::to_string(size->height) + ", " +
                std::to_string(size->dpi) + ", " + (size->maximized ? "1" : "0") + "]";
    }
    return StoreSetting("appearance", "settings_window_size", value, &ImeSettings::settings_window_size, size);
}

bool GetConfiguredSettingsTraditional()
{
    return GetConfiguredBool(BoolConfig::SettingsTraditional);
}

bool GetConfiguredAutoDownloadUpdate()
{
    return GetConfiguredBool(BoolConfig::AutoDownloadUpdate);
}
