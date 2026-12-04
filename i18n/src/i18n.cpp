#include "msime_i18n/i18n.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace msime::i18n
{
namespace detail
{
extern const char *const kStringKeys[];
extern const char *const *const kUtf8Tables[3];
extern const wchar_t *const *const kUtf16Tables[3];
} // namespace detail

namespace
{
constexpr std::size_t kLocaleCount = 3;
constexpr std::uint8_t kNoSystemLocaleOverride = 0xFFu;
std::atomic<std::uint8_t> g_active_locale{static_cast<std::uint8_t>(Locale::ZhCn)};
std::atomic<std::uint8_t> g_system_locale_override{kNoSystemLocaleOverride};

bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        const unsigned char ca = static_cast<unsigned char>(a[i]);
        const unsigned char cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb))
            return false;
    }
    return true;
}

std::size_t LocaleIndex(Locale locale) noexcept
{
    const auto idx = static_cast<std::size_t>(locale);
    return idx < kLocaleCount ? idx : 0;
}

bool FindKeyIndex(std::string_view key, std::size_t &out_index) noexcept
{
    if (kStringCount == 0 || key.empty())
        return false;
    std::size_t low = 0;
    std::size_t high = kStringCount;
    while (low < high)
    {
        const std::size_t mid = low + (high - low) / 2;
        const std::string_view candidate(detail::kStringKeys[mid]);
        const int cmp = candidate.compare(key);
        if (cmp == 0)
        {
            out_index = mid;
            return true;
        }
        if (cmp < 0)
            low = mid + 1;
        else
            high = mid;
    }
    return false;
}

template <typename CharT>
std::basic_string<CharT> FormatPositionalImpl(std::basic_string_view<CharT> tmpl,
                                              std::initializer_list<std::basic_string_view<CharT>> args)
{
    std::basic_string<CharT> out;
    out.reserve(tmpl.size() + 16);
    const std::size_t n = tmpl.size();
    std::size_t i = 0;
    while (i < n)
    {
        const CharT ch = tmpl[i];
        if (ch == static_cast<CharT>('{'))
        {
            if (i + 1 < n && tmpl[i + 1] == static_cast<CharT>('{'))
            {
                out.push_back(static_cast<CharT>('{'));
                i += 2;
                continue;
            }
            const std::size_t close = tmpl.find(static_cast<CharT>('}'), i + 1);
            if (close != std::basic_string_view<CharT>::npos && close > i + 1)
            {
                std::size_t idx = 0;
                bool valid = true;
                for (std::size_t j = i + 1; j < close; ++j)
                {
                    const CharT d = tmpl[j];
                    if (d < static_cast<CharT>('0') || d > static_cast<CharT>('9'))
                    {
                        valid = false;
                        break;
                    }
                    idx = idx * 10 + static_cast<std::size_t>(d - static_cast<CharT>('0'));
                }
                if (valid && idx < args.size())
                {
                    out.append(*(args.begin() + static_cast<std::ptrdiff_t>(idx)));
                    i = close + 1;
                    continue;
                }
            }
        }
        else if (ch == static_cast<CharT>('}'))
        {
            if (i + 1 < n && tmpl[i + 1] == static_cast<CharT>('}'))
            {
                out.push_back(static_cast<CharT>('}'));
                i += 2;
                continue;
            }
        }
        out.push_back(ch);
        ++i;
    }
    return out;
}

template <typename CharT>
std::basic_string<CharT> FormatNamedImpl(
    std::basic_string_view<CharT> tmpl,
    std::initializer_list<std::pair<std::basic_string_view<CharT>, std::basic_string_view<CharT>>> args)
{
    std::basic_string<CharT> out;
    out.reserve(tmpl.size() + 16);
    const std::size_t n = tmpl.size();
    std::size_t i = 0;
    while (i < n)
    {
        const CharT ch = tmpl[i];
        if (ch == static_cast<CharT>('{'))
        {
            if (i + 1 < n && tmpl[i + 1] == static_cast<CharT>('{'))
            {
                out.push_back(static_cast<CharT>('{'));
                i += 2;
                continue;
            }
            const std::size_t close = tmpl.find(static_cast<CharT>('}'), i + 1);
            if (close != std::basic_string_view<CharT>::npos && close > i + 1)
            {
                const std::basic_string_view<CharT> name = tmpl.substr(i + 1, close - i - 1);
                bool replaced = false;
                for (const auto &entry : args)
                {
                    if (entry.first == name)
                    {
                        out.append(entry.second);
                        replaced = true;
                        break;
                    }
                }
                if (replaced)
                {
                    i = close + 1;
                    continue;
                }
            }
        }
        else if (ch == static_cast<CharT>('}'))
        {
            if (i + 1 < n && tmpl[i + 1] == static_cast<CharT>('}'))
            {
                out.push_back(static_cast<CharT>('}'));
                i += 2;
                continue;
            }
        }
        out.push_back(ch);
        ++i;
    }
    return out;
}
} // namespace

bool IsValidConfiguredLanguage(std::string_view value) noexcept
{
    return EqualsIgnoreCaseAscii(value, "auto") || EqualsIgnoreCaseAscii(value, "zh-CN") ||
           EqualsIgnoreCaseAscii(value, "zh-TW") || EqualsIgnoreCaseAscii(value, "en-US");
}

ConfiguredLanguage ParseConfiguredLanguage(std::string_view value) noexcept
{
    if (EqualsIgnoreCaseAscii(value, "zh-CN") || EqualsIgnoreCaseAscii(value, "zh_CN") ||
        EqualsIgnoreCaseAscii(value, "zh-Hans"))
    {
        return ConfiguredLanguage::ZhCn;
    }
    if (EqualsIgnoreCaseAscii(value, "zh-TW") || EqualsIgnoreCaseAscii(value, "zh_TW") ||
        EqualsIgnoreCaseAscii(value, "zh-Hant") || EqualsIgnoreCaseAscii(value, "zh-HK"))
    {
        return ConfiguredLanguage::ZhTw;
    }
    if (EqualsIgnoreCaseAscii(value, "en-US") || EqualsIgnoreCaseAscii(value, "en_US") ||
        EqualsIgnoreCaseAscii(value, "en"))
    {
        return ConfiguredLanguage::EnUs;
    }
    return ConfiguredLanguage::Auto;
}

std::string_view ConfiguredLanguageToString(ConfiguredLanguage language) noexcept
{
    switch (language)
    {
    case ConfiguredLanguage::ZhCn:
        return "zh-CN";
    case ConfiguredLanguage::ZhTw:
        return "zh-TW";
    case ConfiguredLanguage::EnUs:
        return "en-US";
    case ConfiguredLanguage::Auto:
    default:
        return "auto";
    }
}

Locale ResolveSystemLangId(std::uint16_t lang_id) noexcept
{
    // Traditional Chinese regions & neutral zh-Hant: Taiwan (0x0404), Hong Kong
    // (0x0C04), Macau (0x1404), zh-Hant (0x7C04).
    if (lang_id == 0x0404u || lang_id == 0x0C04u || lang_id == 0x1404u || lang_id == 0x7C04u)
        return Locale::ZhTw;
    // Simplified Chinese regions and any other OS language fall back to zh-CN so
    // existing users on English/Japanese Windows keep Chinese UI unless they
    // explicitly pick en-US.
    return Locale::ZhCn;
}

Locale ResolveConfiguredLanguage(ConfiguredLanguage language) noexcept
{
    switch (language)
    {
    case ConfiguredLanguage::ZhCn:
        return Locale::ZhCn;
    case ConfiguredLanguage::ZhTw:
        return Locale::ZhTw;
    case ConfiguredLanguage::EnUs:
        return Locale::EnUs;
    case ConfiguredLanguage::Auto:
    default: {
        const auto overridden = g_system_locale_override.load(std::memory_order_relaxed);
        if (overridden < kLocaleCount)
            return static_cast<Locale>(overridden);
#ifdef _WIN32
        return ResolveSystemLangId(static_cast<std::uint16_t>(::GetUserDefaultUILanguage()));
#else
        return Locale::ZhCn;
#endif
    }
    }
}

Locale ResolveConfiguredLanguage(std::string_view configured) noexcept
{
    return ResolveConfiguredLanguage(ParseConfiguredLanguage(configured));
}

void SetActiveLocale(Locale locale) noexcept
{
    g_active_locale.store(static_cast<std::uint8_t>(LocaleIndex(locale)), std::memory_order_relaxed);
}

Locale SetActiveConfiguredLanguage(std::string_view configured) noexcept
{
    const Locale resolved = ResolveConfiguredLanguage(configured);
    SetActiveLocale(resolved);
    return resolved;
}

Locale GetActiveLocale() noexcept
{
    const auto raw = g_active_locale.load(std::memory_order_relaxed);
    return raw < kLocaleCount ? static_cast<Locale>(raw) : Locale::ZhCn;
}

void SetSystemLocaleOverrideForTests(Locale locale) noexcept
{
    g_system_locale_override.store(static_cast<std::uint8_t>(LocaleIndex(locale)), std::memory_order_relaxed);
}

void ClearSystemLocaleOverrideForTests() noexcept
{
    g_system_locale_override.store(kNoSystemLocaleOverride, std::memory_order_relaxed);
}

std::string_view LocaleTag(Locale locale) noexcept
{
    switch (locale)
    {
    case Locale::ZhTw:
        return "zh-TW";
    case Locale::EnUs:
        return "en-US";
    case Locale::ZhCn:
    default:
        return "zh-CN";
    }
}

std::string_view ActiveLocaleTag() noexcept
{
    return LocaleTag(GetActiveLocale());
}

const wchar_t *LocaleTagW(Locale locale) noexcept
{
    switch (locale)
    {
    case Locale::ZhTw:
        return L"zh-TW";
    case Locale::EnUs:
        return L"en-US";
    case Locale::ZhCn:
    default:
        return L"zh-CN";
    }
}

const wchar_t *ActiveLocaleTagW() noexcept
{
    return LocaleTagW(GetActiveLocale());
}

const wchar_t *DirectWriteLocale(Locale locale) noexcept
{
    return LocaleTagW(locale);
}

const wchar_t *ActiveDirectWriteLocale() noexcept
{
    return DirectWriteLocale(GetActiveLocale());
}

bool IsTraditionalChinese(Locale locale) noexcept
{
    return locale == Locale::ZhTw;
}

bool IsTraditionalChinese() noexcept
{
    return IsTraditionalChinese(GetActiveLocale());
}

const wchar_t *PreferredUiFontFamily(Locale locale) noexcept
{
    switch (locale)
    {
    case Locale::ZhTw:
        return L"Microsoft JhengHei UI";
    case Locale::EnUs:
        return L"Segoe UI";
    case Locale::ZhCn:
    default:
        return L"Microsoft YaHei UI";
    }
}

const wchar_t *PreferredUiFontFamily() noexcept
{
    return PreferredUiFontFamily(GetActiveLocale());
}

const wchar_t *PreferredSansFallbackFontFamily(Locale locale) noexcept
{
    switch (locale)
    {
    case Locale::ZhTw:
        return L"Noto Sans TC";
    case Locale::EnUs:
        return L"Segoe UI";
    case Locale::ZhCn:
    default:
        return L"Noto Sans SC";
    }
}

const wchar_t *PreferredSansFallbackFontFamily() noexcept
{
    return PreferredSansFallbackFontFamily(GetActiveLocale());
}

wchar_t LocaleToIpcPayload(Locale locale) noexcept
{
    switch (locale)
    {
    case Locale::ZhTw:
        return L'1';
    case Locale::EnUs:
        return L'2';
    case Locale::ZhCn:
    default:
        return L'0';
    }
}

bool TryParseLocaleIpcPayload(wchar_t payload, Locale &out) noexcept
{
    switch (payload)
    {
    case L'0':
        out = Locale::ZhCn;
        return true;
    case L'1':
        out = Locale::ZhTw;
        return true;
    case L'2':
        out = Locale::EnUs;
        return true;
    default:
        return false;
    }
}

const char *tr(StringId id, Locale locale) noexcept
{
    const auto idx = static_cast<std::size_t>(id);
    if (idx >= kStringCount)
        return "";
    return detail::kUtf8Tables[LocaleIndex(locale)][idx];
}

const char *tr(StringId id) noexcept
{
    return tr(id, GetActiveLocale());
}

const wchar_t *trw(StringId id, Locale locale) noexcept
{
    const auto idx = static_cast<std::size_t>(id);
    if (idx >= kStringCount)
        return L"";
    return detail::kUtf16Tables[LocaleIndex(locale)][idx];
}

const wchar_t *trw(StringId id) noexcept
{
    return trw(id, GetActiveLocale());
}

std::string_view tr_sv(StringId id) noexcept
{
    return tr(id);
}

std::wstring_view trw_sv(StringId id) noexcept
{
    return trw(id);
}

const char *tr_key(std::string_view key, Locale locale) noexcept
{
    std::size_t idx = 0;
    if (!FindKeyIndex(key, idx))
        return nullptr;
    return detail::kUtf8Tables[LocaleIndex(locale)][idx];
}

const char *tr_key(std::string_view key) noexcept
{
    return tr_key(key, GetActiveLocale());
}

const wchar_t *trw_key(std::string_view key, Locale locale) noexcept
{
    std::size_t idx = 0;
    if (!FindKeyIndex(key, idx))
        return nullptr;
    return detail::kUtf16Tables[LocaleIndex(locale)][idx];
}

const wchar_t *trw_key(std::string_view key) noexcept
{
    return trw_key(key, GetActiveLocale());
}

std::string format(StringId id, std::initializer_list<std::string_view> args)
{
    return FormatPositionalImpl<char>(tr_sv(id), args);
}

std::wstring formatw(StringId id, std::initializer_list<std::wstring_view> args)
{
    return FormatPositionalImpl<wchar_t>(trw_sv(id), args);
}

std::string format_named(StringId id, std::initializer_list<std::pair<std::string_view, std::string_view>> args)
{
    return FormatNamedImpl<char>(tr_sv(id), args);
}

std::wstring formatw_named(StringId id, std::initializer_list<std::pair<std::wstring_view, std::wstring_view>> args)
{
    return FormatNamedImpl<wchar_t>(trw_sv(id), args);
}

} // namespace msime::i18n
