#include "config/value_config_items.h"
#include "settings/settings_config_bridge.h"
#include "tests/includes/test_config_fixture.h"
#include "tests/includes/test_framework.h"

#include <boost/json.hpp>

#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>

namespace
{
namespace json = boost::json;

const std::set<std::string> kShownButNotWritable = {
    "ai_assistant.endpoints",
    "ai_assistant.models",
    "ai_assistant.providers",
    "ai_assistant.tokens",
    "appearance.candidate_skin_catalog_revision",
    "appearance.candidate_skin_catalog_scanned",
    "appearance.candidate_skin_directory",
    "appearance.candidate_skin_scan_issues",
    "appearance.default_font",
    "appearance.default_font_css_family",
    "appearance.english_font_css_family",
    "appearance.external_candidate_skins",
    "appearance.fallback_font_css_families",
    "appearance.font_css_family",
    "appearance.japanese_font_css_family",
    "appearance.system_fonts",
    "association.sentence_collocation_catalog",
    "association.sentence_collocation_model_status",
    "association.sentence_neural_desktop_model_status",
    "association.sentence_neural_desktop_model_url",
    "association.sentence_wordlattice_model_status",
    "association.sentence_wordlattice_model_url",
    "helpcode.custom_directory",
    "helpcode.custom_schemas",
    "input.custom_shuangpin_directory",
    "input.custom_shuangpin_schemas",
    "keybindings.input_state_shortcuts",
    "sync.s3_secret_key_set",
    "sync.webdav_password_set",
    "voice_input.asr_tokens",
    "voice_input.local_asr_catalog",
    "voice_input.local_asr_runtime_url",
    "voice_input.local_asr_status",
    "voice_input.local_asr_vad_url",
    "voice_input.polish_presets",
    "voice_input.polish_tokens",
};

json::object SnapshotData(const test::IsolatedConfig &config)
{
    const settings_config_bridge::SkinCatalogView skins{config.DataDir() / L"skins"};
    const std::wstring message = settings_config_bridge::BuildConfigMessage(skins);
    std::string utf8(static_cast<std::size_t>(WideCharToMultiByte(
                         CP_UTF8, 0, message.data(), static_cast<int>(message.size()), nullptr, 0, nullptr, nullptr)),
                     '\0');
    WideCharToMultiByte(CP_UTF8, 0, message.data(), static_cast<int>(message.size()), utf8.data(),
                        static_cast<int>(utf8.size()), nullptr, nullptr);
    return json::parse(utf8).as_object().at("data").as_object();
}

const std::map<std::string, std::set<std::string>> kChangedTogether = {
    {"aliyun_mt.enabled", {"translation.provider"}},
    {"custom_translation.enabled", {"translation.provider"}},
    {"niutrans.enabled", {"translation.provider"}},
    {"general.candidate_window_diagnostic_log", {"general.diagnostic_log"}},
    {"general.diagnostic_log", {"general.candidate_window_diagnostic_log"}},
    {"general.paging_brackets", {"input.word_to_character"}},
    {"helpcode.shuangpin_helpcode_trigger_backtick", {"helpcode.shuangpin_mid_sentence_helpcode_backtick"}},
    {"helpcode.shuangpin_mid_sentence_helpcode_semicolon", {"helpcode.shuangpin_helpcode_trigger_semicolon"}},
    {"input.fuzzy_pinyin",
     {"input.fuzzy_an_ang", "input.fuzzy_c_ch", "input.fuzzy_en_eng", "input.fuzzy_f_h", "input.fuzzy_ian_iang",
      "input.fuzzy_in_ing", "input.fuzzy_n_l", "input.fuzzy_r_l", "input.fuzzy_s_sh", "input.fuzzy_uan_uang",
      "input.fuzzy_z_zh"}},
    {"voice_input.start_sound", {"voice_input.notification_sound"}},
    {"voice_input.end_sound", {"voice_input.notification_sound"}},
    {"voice_input.notification_sound", {"voice_input.start_sound", "voice_input.end_sound"}},
};

const std::map<std::string, std::string> kTurnedOnFirst = {
    {"helpcode.shuangpin_direct_helpcode_slash", "helpcode.shuangpin_direct_helpcode_uppercase"},
    {"helpcode.shuangpin_helpcode_trigger_semicolon", "helpcode.shuangpin_helpcode_trigger_uppercase"},
};

const std::set<std::string> kNotFlippedInTests = {
    "utility.clipboard_history",
};

std::set<std::string> ChangedPaths(const json::object &before, const json::object &after)
{
    std::set<std::string> changed;
    for (const auto &[section, fields] : before)
    {
        for (const auto &[key, value] : fields.as_object())
        {
            if (after.at(section).as_object().at(key) != value)
                changed.insert(std::string(section) + "." + std::string(key));
        }
    }
    return changed;
}

json::value DifferentValue(const std::string &path, const json::value &shown)
{
    if (kNotFlippedInTests.count(path) != 0)
        return shown;
    if (shown.is_bool())
        return !shown.as_bool();
    if (const ChoiceConfigItem *item = FindChoiceConfigItem(path))
    {
        const std::string current(shown.as_string());
        return json::value(
            std::string(current == item->choices.fallback ? item->choices.others.front() : item->choices.fallback));
    }
    return shown;
}

std::string Joined(const std::set<std::string> &paths)
{
    std::string joined;
    for (const auto &path : paths)
        joined += " " + path;
    return joined;
}
} // namespace

TEST_CASE(EverySettingsSnapshotValueWritesBackToItsOwnSetting)
{
    const test::IsolatedConfig config(L"settings-bridge");
    std::ifstream shipped(std::filesystem::u8path(MSIME_DEFAULT_CONFIG_PATH), std::ios::binary);
    test::Check(static_cast<bool>(shipped), "cannot open config.default.toml");
    const std::string file{std::istreambuf_iterator<char>(shipped), std::istreambuf_iterator<char>()};
    config.Load(file);
    const json::object shown_settings = SnapshotData(config);

    std::string problems;
    for (const auto &[section, fields] : shown_settings)
    {
        for (const auto &[key, value] : fields.as_object())
        {
            const std::string shown = std::string(section) + "." + std::string(key);
            const std::string path = shown == "voice_input.enabled" ? "voice_input.voice_input" : shown;
            const auto wire = [&](const json::value &content) {
                return path == "appearance.fallback_fonts" ? json::value(json::serialize(content)) : content;
            };
            const json::value different = DifferentValue(shown, value);
            const bool writable = kShownButNotWritable.count(shown) == 0;
            config.Load(file);
            if (const auto first = kTurnedOnFirst.find(shown); first != kTurnedOnFirst.end())
                test::Check(settings_config_bridge::ApplyConfigUpdate({{"path", first->second}, {"value", true}}),
                            "cannot turn on " + first->second);
            const json::object before = SnapshotData(config);
            try
            {
                const bool accepted =
                    settings_config_bridge::ApplyConfigUpdate({{"path", path}, {"value", wire(different)}});
                if (accepted != writable)
                    problems += (accepted ? "\n  writable: " : "\n  rejected: ") + shown;
                if (!accepted || !writable)
                    continue;
                std::set<std::string> expected;
                if (different != value)
                {
                    expected.insert(shown);
                    if (const auto found = kChangedTogether.find(shown); found != kChangedTogether.end())
                        expected.insert(found->second.begin(), found->second.end());
                }
                const std::set<std::string> changed = ChangedPaths(before, SnapshotData(config));
                if (changed != expected)
                    problems += "\n  writing " + shown + " changed:" + Joined(changed);
                if (!settings_config_bridge::ApplyConfigUpdate({{"path", path}, {"value", wire(value)}}) ||
                    SnapshotData(config).at(section).as_object().at(key) != value)
                    problems += "\n  cannot be written back: " + shown;
            }
            catch (const std::exception &)
            {
                if (writable)
                    problems += "\n  threw: " + shown;
            }
        }
    }
    test::Check(problems.empty(), problems);
}

TEST_CASE(SettingsBridgeRoundTripsPolishTimeout)
{
    const test::IsolatedConfig config(L"settings-bridge-polish-timeout");
    std::ifstream shipped(std::filesystem::u8path(MSIME_DEFAULT_CONFIG_PATH), std::ios::binary);
    test::Check(static_cast<bool>(shipped), "cannot open config.default.toml");
    const std::string file{std::istreambuf_iterator<char>(shipped), std::istreambuf_iterator<char>()};
    config.Load(file);

    test::Check(
        settings_config_bridge::ApplyConfigUpdate({{"path", "voice_input.polish_timeout_ms"}, {"value", 10000}}),
        "cannot set polish timeout");
    test::Check(GetConfiguredVoiceInput().polish_timeout_ms == 10000, "polish timeout was not stored");
    const json::object shown = SnapshotData(config);
    test::Check(shown.at("voice_input").as_object().at("polish_timeout_ms").as_int64() == 10000,
                "snapshot did not expose polish timeout");

    test::Check(!settings_config_bridge::ApplyConfigUpdate({{"path", "voice_input.polish_timeout_ms"}, {"value", 999}}),
                "out-of-range polish timeout must be rejected");
    test::Check(GetConfiguredVoiceInput().polish_timeout_ms == 10000, "rejected update changed the setting");
}

TEST_CASE(SettingsSnapshotNeverExposesSyncSecrets)
{
    const test::IsolatedConfig config(L"settings-bridge-sync-secrets");
    std::ifstream shipped(std::filesystem::u8path(MSIME_DEFAULT_CONFIG_PATH), std::ios::binary);
    test::Check(static_cast<bool>(shipped), "cannot open config.default.toml");
    const std::string file{std::istreambuf_iterator<char>(shipped), std::istreambuf_iterator<char>()};
    config.Load(file);
    test::Check(
        settings_config_bridge::ApplyConfigUpdate({{"path", "sync.webdav_password"}, {"value", "webdav-secret"}}),
        "cannot set webdav password");
    test::Check(settings_config_bridge::ApplyConfigUpdate({{"path", "sync.s3_secret_key"}, {"value", "s3-secret"}}),
                "cannot set s3 secret key");

    const json::object shown = SnapshotData(config);
    const json::object &sync = shown.at("sync").as_object();
    test::Check(sync.at("webdav_password").as_string().empty(),
                "webdav password must not be sent to the settings page");
    test::Check(sync.at("s3_secret_key").as_string().empty(), "s3 secret key must not be sent to the settings page");
    test::Check(sync.at("webdav_password_set").as_bool(), "webdav password presence is missing");
    test::Check(sync.at("s3_secret_key_set").as_bool(), "s3 secret key presence is missing");
    test::Check(GetConfiguredSync().webdav_password == "webdav-secret", "webdav password was not stored");
    test::Check(GetConfiguredSync().s3_secret_key == "s3-secret", "s3 secret key was not stored");

    // 写别的同步字段不能顺带把密码弄丢。
    test::Check(settings_config_bridge::ApplyConfigUpdate(
                    {{"path", "sync.webdav_url"}, {"value", "https://dav.example.com/dav"}}),
                "cannot set webdav url");
    test::Check(GetConfiguredSync().webdav_password == "webdav-secret", "writing another field dropped the password");

    // 清空后“已保存”标志要跟着变，不影响另一项密钥。
    test::Check(settings_config_bridge::ApplyConfigUpdate({{"path", "sync.webdav_password"}, {"value", ""}}),
                "cannot clear webdav password");
    const json::object cleared_snapshot = SnapshotData(config);
    const json::object &cleared = cleared_snapshot.at("sync").as_object();
    test::Check(!cleared.at("webdav_password_set").as_bool(), "cleared password still reported as saved");
    test::Check(cleared.at("s3_secret_key_set").as_bool(), "s3 secret key presence changed unexpectedly");
    test::Check(cleared.at("s3_secret_key").as_string().empty(),
                "s3 secret key must stay out of the snapshot after clearing the webdav password");
}
