#include "tests/includes/test_framework.h"

#include "settings/native/native_page_voice_fields.h"
#include "settings/native/native_settings_model.h"

#include <string>

using native_settings::Json;

namespace
{
constexpr const char *kCustomEndpoint = "http://127.0.0.1:1234/v1/chat/completions";

void ReceiveAiSnapshot(native_settings::SettingsModel &model, const std::string &provider, const std::string &token)
{
    Json tokens = Json::object();
    tokens[provider] = token;
    model.Receive(Json{{"type", "configSnapshot"},
                       {"data",
                        {{"ai_assistant",
                          {{"provider", provider},
                           {"endpoint", kCustomEndpoint},
                           {"model", "m1"},
                           {"token", ""},
                           {"tokens", tokens}}}}}}
                      .dump());
}
} // namespace

TEST_CASE(translation_source_is_usable_with_custom_provider_and_no_token)
{
    native_settings::SettingsModel model([](const std::string &) {});
    ReceiveAiSnapshot(model, "custom", "");
    const auto custom = native_settings::voice_fields::ReadActiveAiConfig(model);
    REQUIRE_EQ(custom.provider, std::string("custom"));
    REQUIRE(custom.usable);

    ReceiveAiSnapshot(model, "deepseek", "");
    const auto deepseek = native_settings::voice_fields::ReadActiveAiConfig(model);
    REQUIRE_EQ(deepseek.provider, std::string("deepseek"));
    REQUIRE(!deepseek.usable);
}

TEST_CASE(ai_token_placeholder_says_optional_only_for_custom_provider)
{
    REQUIRE_EQ(native_settings::voice_fields::AiTokenPlaceholder("custom"), std::wstring(L"可留空"));
    REQUIRE_EQ(native_settings::voice_fields::AiTokenPlaceholder("deepseek"), std::wstring());
    REQUIRE_EQ(native_settings::voice_fields::AiTokenPlaceholder("ollama"), std::wstring());
    REQUIRE_EQ(native_settings::voice_fields::AiTokenPlaceholder("my-relay"), std::wstring());
}
