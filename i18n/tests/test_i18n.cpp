#include "msime_i18n/i18n.h"

#include <cstring>
#include <iostream>
#include <string>

#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expr))                                                                                                   \
        {                                                                                                              \
            std::cerr << "CHECK failed: " << #expr << " at line " << __LINE__ << '\n';                                 \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (false)

int main()
{
    using namespace msime::i18n;

    CHECK(kStringCount > 0);

    // ConfiguredLanguage parsing & roundtrip
    CHECK(IsValidConfiguredLanguage("auto"));
    CHECK(IsValidConfiguredLanguage("zh-CN"));
    CHECK(IsValidConfiguredLanguage("zh-TW"));
    // 界面只做简繁两种：en-US 不是有效值，旧配置里留下的 en-US 按 auto 处理。
    CHECK(!IsValidConfiguredLanguage("en-US"));
    CHECK(!IsValidConfiguredLanguage("fr-FR"));

    CHECK(ParseConfiguredLanguage("auto") == ConfiguredLanguage::Auto);
    CHECK(ParseConfiguredLanguage("zh-CN") == ConfiguredLanguage::ZhCn);
    CHECK(ParseConfiguredLanguage("zh-tw") == ConfiguredLanguage::ZhTw);
    CHECK(ParseConfiguredLanguage("en-us") == ConfiguredLanguage::Auto);
    CHECK(ParseConfiguredLanguage("invalid") == ConfiguredLanguage::Auto);

    CHECK(ConfiguredLanguageToString(ConfiguredLanguage::Auto) == "auto");
    CHECK(ConfiguredLanguageToString(ConfiguredLanguage::ZhCn) == "zh-CN");
    CHECK(ConfiguredLanguageToString(ConfiguredLanguage::ZhTw) == "zh-TW");

    // Windows LANGID resolution
    CHECK(ResolveSystemLangId(0x0404) == Locale::ZhTw); // Taiwan
    CHECK(ResolveSystemLangId(0x0C04) == Locale::ZhTw); // Hong Kong
    CHECK(ResolveSystemLangId(0x1404) == Locale::ZhTw); // Macau
    CHECK(ResolveSystemLangId(0x7C04) == Locale::ZhTw); // zh-Hant
    CHECK(ResolveSystemLangId(0x0804) == Locale::ZhCn); // PRC
    CHECK(ResolveSystemLangId(0x1004) == Locale::ZhCn); // Singapore
    CHECK(ResolveSystemLangId(0x0409) == Locale::ZhCn); // en-US falls back to zh-CN
    CHECK(ResolveSystemLangId(0x0411) == Locale::ZhCn); // ja-JP falls back to zh-CN

    // Active locale, DirectWrite locale, font preferences, IPC payload roundtrip
    SetActiveLocale(Locale::ZhTw);
    CHECK(GetActiveLocale() == Locale::ZhTw);
    CHECK(ActiveLocaleTag() == "zh-TW");
    CHECK(std::wstring(ActiveDirectWriteLocale()) == L"zh-TW");
    CHECK(IsTraditionalChinese());
    CHECK(std::wstring(PreferredUiFontFamily()) == L"Microsoft JhengHei UI");
    CHECK(std::wstring(PreferredSansFallbackFontFamily()) == L"Noto Sans TC");

    Locale parsed = Locale::ZhCn;
    CHECK(TryParseLocaleIpcPayload(LocaleToIpcPayload(Locale::ZhCn), parsed) && parsed == Locale::ZhCn);
    CHECK(TryParseLocaleIpcPayload(LocaleToIpcPayload(Locale::ZhTw), parsed) && parsed == Locale::ZhTw);
    CHECK(!TryParseLocaleIpcPayload(L'2', parsed)); // the retired en-US payload
    CHECK(!TryParseLocaleIpcPayload(L'9', parsed));

    // tr() / trw() / tr_key() / trw_key()
    SetActiveLocale(Locale::ZhCn);
    CHECK(std::strlen(tr(StringId::common_confirm)) > 0);
    CHECK(std::wcslen(trw(StringId::common_confirm)) > 0);
    CHECK(tr_key("common.confirm") != nullptr);
    CHECK(std::string(tr_key("common.confirm")) == tr(StringId::common_confirm));
    CHECK(trw_key("common.confirm") != nullptr);
    CHECK(std::wstring(trw_key("common.confirm")) == trw(StringId::common_confirm));
    CHECK(tr_key("nonexistent.key") == nullptr);
    CHECK(trw_key("nonexistent.key") == nullptr);

    // Distinct zh-CN vs zh-TW translations
    CHECK(std::wstring(trw(StringId::tray_settings, Locale::ZhCn)) == L"\x8bbe\x7f6e"); // 设置
    CHECK(std::wstring(trw(StringId::tray_settings, Locale::ZhTw)) == L"\x8a2d\x5b9a"); // 設定

    // Placeholder formatting
    SetActiveLocale(Locale::ZhTw);
    const std::string formatted = format(StringId::i18n_test_format, {"A", "42"});
    CHECK(formatted.find("A") != std::string::npos);
    CHECK(formatted.find("42") != std::string::npos);
    const std::wstring wformatted = formatw(StringId::i18n_test_format, {L"A", L"42"});
    CHECK(wformatted.find(L"A") != std::wstring::npos);
    CHECK(wformatted.find(L"42") != std::wstring::npos);

    // System locale test override
    SetSystemLocaleOverrideForTests(Locale::ZhTw);
    CHECK(ResolveConfiguredLanguage("auto") == Locale::ZhTw);
    SetSystemLocaleOverrideForTests(Locale::ZhCn);
    CHECK(ResolveConfiguredLanguage("auto") == Locale::ZhCn);
    SetSystemLocaleOverrideForTests(Locale::ZhTw);
    CHECK(ResolveConfiguredLanguage("en-US") == Locale::ZhTw); // stale en-US follows the system like auto
    CHECK(ResolveConfiguredLanguage("zh-CN") == Locale::ZhCn);
    ClearSystemLocaleOverrideForTests();

    return 0;
}
