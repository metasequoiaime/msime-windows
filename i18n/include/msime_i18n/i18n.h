#pragma once

#include "msime_i18n/strings.h"

#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

namespace msime::i18n
{

enum class Locale : std::uint8_t
{
    ZhCn = 0,
    ZhTw = 1,
    EnUs = 2,
};

enum class ConfiguredLanguage : std::uint8_t
{
    Auto = 0,
    ZhCn = 1,
    ZhTw = 2,
    EnUs = 3,
};

bool IsValidConfiguredLanguage(std::string_view value) noexcept;
ConfiguredLanguage ParseConfiguredLanguage(std::string_view value) noexcept;
std::string_view ConfiguredLanguageToString(ConfiguredLanguage language) noexcept;

// Resolves a Windows LANGID (such as GetUserDefaultUILanguage()) into a supported UI locale.
Locale ResolveSystemLangId(std::uint16_t lang_id) noexcept;
Locale ResolveConfiguredLanguage(ConfiguredLanguage language) noexcept;
Locale ResolveConfiguredLanguage(std::string_view configured) noexcept;

// Thread-safe active locale state (lock-free atomic; safe under /Zc:threadSafeInit-).
void SetActiveLocale(Locale locale) noexcept;
Locale SetActiveConfiguredLanguage(std::string_view configured) noexcept;
Locale GetActiveLocale() noexcept;

// Optional test-only override for ResolveConfiguredLanguage(ConfiguredLanguage::Auto)
// so unit tests behave deterministically regardless of the host OS UI language.
void SetSystemLocaleOverrideForTests(Locale locale) noexcept;
void ClearSystemLocaleOverrideForTests() noexcept;

std::string_view LocaleTag(Locale locale) noexcept;
std::string_view ActiveLocaleTag() noexcept;
const wchar_t *LocaleTagW(Locale locale) noexcept;
const wchar_t *ActiveLocaleTagW() noexcept;

// DirectWrite locale name ("zh-CN", "zh-TW", "en-US") for proper CJK glyph variant selection.
const wchar_t *DirectWriteLocale(Locale locale) noexcept;
const wchar_t *ActiveDirectWriteLocale() noexcept;

// Locale-aware font family hints.
bool IsTraditionalChinese(Locale locale) noexcept;
bool IsTraditionalChinese() noexcept;
const wchar_t *PreferredUiFontFamily(Locale locale) noexcept;
const wchar_t *PreferredUiFontFamily() noexcept;
const wchar_t *PreferredSansFallbackFontFamily(Locale locale) noexcept;
const wchar_t *PreferredSansFallbackFontFamily() noexcept;

// IPC wire payload helpers ("0" = zh-CN, "1" = zh-TW, "2" = en-US).
wchar_t LocaleToIpcPayload(Locale locale) noexcept;
bool TryParseLocaleIpcPayload(wchar_t payload, Locale &out) noexcept;

// O(1) null-terminated string lookups.
const char *tr(StringId id) noexcept;
const char *tr(StringId id, Locale locale) noexcept;
const wchar_t *trw(StringId id) noexcept;
const wchar_t *trw(StringId id, Locale locale) noexcept;

std::string_view tr_sv(StringId id) noexcept;
std::wstring_view trw_sv(StringId id) noexcept;

// O(log N) lookup by dotted string key (returns nullptr when not found).
const char *tr_key(std::string_view key) noexcept;
const char *tr_key(std::string_view key, Locale locale) noexcept;
const wchar_t *trw_key(std::string_view key) noexcept;
const wchar_t *trw_key(std::string_view key, Locale locale) noexcept;

// Positional ({0}, {1}, ...) and named ({name}) placeholder formatting.
std::string format(StringId id, std::initializer_list<std::string_view> args);
std::wstring formatw(StringId id, std::initializer_list<std::wstring_view> args);
std::string format_named(StringId id, std::initializer_list<std::pair<std::string_view, std::string_view>> args);
std::wstring formatw_named(StringId id, std::initializer_list<std::pair<std::wstring_view, std::wstring_view>> args);

} // namespace msime::i18n
