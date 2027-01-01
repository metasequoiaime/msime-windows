#include "config/bool_config_items.h"
#include "config/value_config_items.h"
#include "tests/includes/test_framework.h"
#include "tests/includes/test_utf8_path.h"

#include "config/credential_protection.h"
#include "utils/common_utils.h"
#include "config/ime_config.h"
#include "config/ime_config_change_tracker.h"
#include "config/ime_config_internal.h"
#include "global/globals.h"
#include "ai/ai_candidate_position.h"
#include "clipboard/clipboard_history.h"
#include "ipc/candidate_selection_policy.h"
#include "utils/safe_file.h"
#include "voice-input/voice_providers.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <ctime>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace
{
class ScopedEnv
{
  public:
    ScopedEnv(const wchar_t *name, const std::wstring &value) : name_(name)
    {
        wchar_t buffer[32768];
        const DWORD length = GetEnvironmentVariableW(name, buffer, 32768);
        had_previous_ = length != 0 || GetLastError() != ERROR_ENVVAR_NOT_FOUND;
        previous_.assign(buffer, length);
        SetEnvironmentVariableW(name, value.c_str());
    }
    ~ScopedEnv()
    {
        SetEnvironmentVariableW(name_.c_str(), had_previous_ ? previous_.c_str() : nullptr);
    }

    ScopedEnv(const ScopedEnv &) = delete;
    ScopedEnv &operator=(const ScopedEnv &) = delete;

  private:
    std::wstring name_;
    std::wstring previous_;
    bool had_previous_ = false;
};

// LOCALAPPDATA alone no longer decides where the config lives: an installed product records its
// data directory in HKLM, which outranks the profile. Pin the config directory explicitly so these
// cases stay isolated on a machine that has the IME installed. The provider registry store
// (ai_providers.json) resolves through METASEQUOIA_IME_DATA_DIR and needs the same pin.
class ScopedConfigLocation
{
  public:
    explicit ScopedConfigLocation(const std::filesystem::path &local_app_data)
        : local_app_data_(L"LOCALAPPDATA", local_app_data.wstring()),
          config_dir_(L"METASEQUOIA_IME_CONFIG_DIR", (local_app_data / L"metasequoiaime").wstring()),
          data_dir_(L"METASEQUOIA_IME_DATA_DIR", (local_app_data / L"metasequoiaime").wstring())
    {
    }

  private:
    ScopedEnv local_app_data_;
    ScopedEnv config_dir_;
    ScopedEnv data_dir_;
};

std::filesystem::path MakeProfileRoot()
{
    return test::TempRoot() / (L"msime-配置测试-" + std::to_wstring(GetCurrentProcessId()));
}

void SeedTemplate(const std::filesystem::path &data_dir)
{
    std::error_code ec;
    std::filesystem::create_directories(data_dir, ec);
    REQUIRE(!ec);
    std::filesystem::copy_file(MSIME_DEFAULT_CONFIG_PATH, data_dir / L"config.default.toml",
                               std::filesystem::copy_options::overwrite_existing, ec);
    REQUIRE(!ec);
}

void WriteText(const std::filesystem::path &path, const std::string &text)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    REQUIRE(static_cast<bool>(output));
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::string ReadText(const std::filesystem::path &path)
{
    std::ifstream input(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
}

bool ReloadsBeforeHangGuard()
{
    const ULONGLONG guard = GetTickCount64() + 30000;
    while (!ReloadImeConfigIfChanged())
    {
        if (GetTickCount64() >= guard)
            return false;
        Sleep(10);
    }
    return true;
}

toml::table Salvage(const std::filesystem::path &data_dir, const std::string &baseline, const std::string &user)
{
    WriteText(data_dir / L"config.base.toml", baseline);
    WriteText(data_dir / L"config.toml", user);
    ime_config_detail::SyncConfigWithInstalledTemplate();
    bool backed_up = false;
    for (const auto &entry : std::filesystem::directory_iterator(data_dir))
    {
        if (entry.path().filename().wstring().rfind(L"config.toml.corrupt-", 0) != 0)
            continue;
        backed_up = backed_up || ReadText(entry.path()) == user;
        std::filesystem::remove(entry.path());
    }
    REQUIRE(backed_up);
    return toml::parse(ReadText(data_dir / L"config.toml"));
}
} // namespace

TEST_CASE(first_candidate_appearance_round_trips_independently)
{
    const auto profile = MakeProfileRoot() / L"选中候选外观";
    const auto data = profile / L"metasequoiaime";
    SeedTemplate(data);
    ScopedConfigLocation config(profile);
    InitImeConfig();
    REQUIRE_EQ(GetConfiguredFirstCandidateTextColor(), std::string("auto"));
    REQUIRE(GetConfiguredFirstCandidateBackground());
    REQUIRE(SetConfiguredCandidateTextColor("#007AFF"));
    REQUIRE(SetConfiguredFirstCandidateTextColor("#FF3300"));
    REQUIRE(!SetConfiguredFirstCandidateTextColor("#FF33"));
    // 设置页取色器的半透明颜色：#RRGGBBAA 和 rgba() 都能存，越界或缺分量的不行。
    REQUIRE(SetConfiguredFirstCandidateTextColor("#FF330080"));
    REQUIRE(SetConfiguredFirstCandidateTextColor("rgba(255,51,0,0.5)"));
    REQUIRE(!SetConfiguredFirstCandidateTextColor("rgba(255,51,0)"));
    REQUIRE(!SetConfiguredFirstCandidateTextColor("rgba(256,51,0,0.5)"));
    REQUIRE(!SetConfiguredFirstCandidateTextColor("rgba(255,51,0,1.5)"));
    REQUIRE(!SetConfiguredFirstCandidateTextColor("rgb(255,51,0"));
    REQUIRE(SetConfiguredBool(BoolConfig::FirstCandidateBackground, false));
    InitImeConfig();
    REQUIRE_EQ(GetConfiguredCandidateTextColor(), std::string("#007AFF"));
    REQUIRE_EQ(GetConfiguredFirstCandidateTextColor(), std::string("rgba(255,51,0,0.5)"));
    REQUIRE(SetConfiguredFirstCandidateTextColor("#FF3300"));
    REQUIRE(!GetConfiguredFirstCandidateBackground());
    REQUIRE(SetConfiguredFirstCandidateTextColor("auto"));
    REQUIRE(SetConfiguredBool(BoolConfig::FirstCandidateBackground, true));
    REQUIRE(SetConfiguredCandidateTextColor("auto"));
}

// 五笔调频（frequency_adjustment.wubi_mode）独立于拼音调频，出厂关闭。这个键必须写在出厂模板里：
// 升级时按模板重建配置，模板里没有的键会被丢掉，用户改过的值就静默回到默认。
TEST_CASE(wubi_frequency_mode_is_separate_from_pinyin_and_off_by_default)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"五笔调频";
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);
    {
        ScopedConfigLocation local_app_data_env(local_app_data);
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredFrequencyAdjustment().wubi_mode, std::string("disabled"));
        REQUIRE_EQ(GetConfiguredFrequencyAdjustment().mode, std::string("promote"));
        REQUIRE(ReadText(data_dir / L"config.toml").find("wubi_mode = \"disabled\"") != std::string::npos);

        REQUIRE(SetConfiguredFrequencyAdjustmentString("wubi_mode", "pin"));
        REQUIRE(!SetConfiguredFrequencyAdjustmentString("wubi_mode", "sometimes"));
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredFrequencyAdjustment().wubi_mode, std::string("pin"));
        REQUIRE_EQ(GetConfiguredFrequencyAdjustment().mode, std::string("promote"));

        // 进程内的配置是全局的，留回出厂值，免得后面的用例读到这里改过的五笔调频。
        REQUIRE(SetConfiguredFrequencyAdjustmentString("wubi_mode", "disabled"));
    }
    fs::remove_all(unique_root, ec);
}

TEST_CASE(config_round_trips_under_non_ascii_profile_path)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot();
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE(fs::exists(data_dir / L"config.toml"));

        REQUIRE_EQ(std::string(GetConfiguredInputStateShortcuts()[2]), std::string("Ctrl+Period"));
        for (const std::string binding : {"Ctrl+Shift+Period", "Ctrl+Comma", ""})
        {
            REQUIRE(SetConfiguredInputStateShortcut(2, binding));
            InitImeConfig();
            REQUIRE_EQ(std::string(GetConfiguredInputStateShortcuts()[2]), binding);
        }
        const auto before_invalid_hotkey = ReadText(data_dir / L"config.toml");
        REQUIRE(!SetConfiguredInputStateShortcut(2, "Ctrl+Shift+KeyF"));
        REQUIRE(!SetConfiguredInputStateShortcut(2, "Ctrl+Alt+Period"));
        REQUIRE(!SetConfiguredInputStateShortcut(2, "Alt+KeyJ"));
        REQUIRE(!SetConfiguredInputStateShortcut(2, "Alt+Shift+KeyJ"));
        REQUIRE_EQ(ReadText(data_dir / L"config.toml"), before_invalid_hotkey);
        REQUIRE_EQ(std::string(GetConfiguredInputStateShortcuts()[2]), std::string());
        auto manual_config = before_invalid_hotkey;
        const std::string empty_binding = "toggle_punctuation = \"\"";
        const auto binding_position = manual_config.find(empty_binding);
        REQUIRE(binding_position != std::string::npos);
        manual_config.replace(binding_position, empty_binding.size(), "toggle_punctuation = true");
        WriteText(data_dir / L"config.toml", manual_config);
        InitImeConfig();
        REQUIRE_EQ(std::string(GetConfiguredInputStateShortcuts()[2]), std::string("!invalid"));
        REQUIRE(SetConfiguredInputStateShortcut(2, "Ctrl+Period"));
        for (const std::size_t index : {0u, 1u, 2u})
        {
            const std::string original = GetConfiguredInputStateShortcuts()[index];
            REQUIRE(SetConfiguredInputStateShortcut(index, ""));
            InitImeConfig();
            REQUIRE_EQ(std::string(GetConfiguredInputStateShortcuts()[index]), std::string());
            REQUIRE(!SetConfiguredInputStateShortcut(index, "Alt+KeyJ"));
            REQUIRE(!SetConfiguredInputStateShortcut(index, "Alt+Shift+KeyJ"));
            REQUIRE(SetConfiguredInputStateShortcut(index, "Ctrl+Shift+KeyG"));
            InitImeConfig();
            REQUIRE_EQ(std::string(GetConfiguredInputStateShortcuts()[index]), std::string("Ctrl+Shift+KeyG"));
            REQUIRE(SetConfiguredInputStateShortcut(index, original));
        }
        REQUIRE(!SetConfiguredInputStateShortcut(2, "Ctrl+Shift+Space"));
        REQUIRE(SetConfiguredInputStateShortcut(1, ""));
        REQUIRE(SetConfiguredInputStateShortcut(2, "Ctrl+Shift+Space"));
        REQUIRE(!SetConfiguredInputStateShortcut(1, "Ctrl+Shift+Space"));
        REQUIRE(SetConfiguredInputStateShortcut(2, "Ctrl+Period"));
        REQUIRE(SetConfiguredInputStateShortcut(1, "Ctrl+Shift+Space"));

        REQUIRE(SetConfiguredInputMode("japanese"));
        REQUIRE(SetConfiguredInputScheme("wubi"));
        for (const std::string &position : {"top-left", "top", "top-right", "bottom-left", "bottom", "bottom-right"})
        {
            REQUIRE(SetConfiguredCaretStateIndicatorPosition(position));
            InitImeConfig();
            REQUIRE_EQ(GetConfiguredCaretStateIndicatorPosition(), position);
        }
        for (const bool onFocus : {true, false})
        {
            REQUIRE(SetConfiguredBool(BoolConfig::CaretStateIndicatorOnFocus, onFocus));
            InitImeConfig();
            REQUIRE_EQ(GetConfiguredCaretStateIndicatorOnFocus(), onFocus);
        }
        // An unknown value is rejected and leaves the stored position alone.
        REQUIRE(!SetConfiguredCaretStateIndicatorPosition("left"));
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredCaretStateIndicatorPosition(), std::string("bottom-right"));

        InitImeConfig();
        REQUIRE_EQ(GetConfiguredInputMode(), std::string("japanese"));
        REQUIRE_EQ(GetConfiguredInputSchemeName(), std::string("wubi"));

        const std::vector<std::string> fonts = {"SimSun", "Font#1", "Font]2", "Font\\\"3", "微软雅黑"};
        REQUIRE(SetConfiguredCandidateFallbackFonts(fonts));
        InitImeConfig();
        REQUIRE(GetConfiguredCandidateFallbackFonts() == fonts);
        auto reordered = fonts;
        std::reverse(reordered.begin(), reordered.end());
        REQUIRE(SetConfiguredCandidateFallbackFonts(reordered));
        InitImeConfig();
        REQUIRE(GetConfiguredCandidateFallbackFonts() == reordered);
        REQUIRE(!SetConfiguredCandidateFallbackFonts({"bad\nfont"}));
        REQUIRE(GetConfiguredCandidateFallbackFonts() == reordered);
        REQUIRE(SetConfiguredCandidateFallbackFonts({}));
        InitImeConfig();
        REQUIRE(GetConfiguredCandidateFallbackFonts().empty());
    }

    fs::remove_all(unique_root, ec);
}

TEST_CASE(candidate_translation_show_pos_defaults_and_round_trips)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"translation-pos";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    const fs::path config_path = data_dir / L"config.toml";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    fs::create_directories(data_dir, ec);
    REQUIRE(!ec);

    {
        ScopedConfigLocation location(unique_root);
        // No template: exercise the reader's fallback independently of template merging.
        WriteText(config_path, "[general]\ncandidate_translations = true\n");
        InitImeConfig();
        REQUIRE(GetConfiguredCandidateTranslationShowPos());

        for (const bool show : {false, true, false})
        {
            REQUIRE(SetConfiguredBool(BoolConfig::CandidateTranslationShowPos, show));
            REQUIRE_EQ(GetConfiguredCandidateTranslationShowPos(), show);
            const auto stored = toml::parse(ReadText(config_path));
            REQUIRE_EQ(stored["general"]["candidate_translation_show_pos"].value_or(!show), show);
            InitImeConfig();
            REQUIRE_EQ(GetConfiguredCandidateTranslationShowPos(), show);
        }
        for (const bool enabled : {false, true})
        {
            REQUIRE(SetConfiguredCandidateTranslationsEnabled(enabled));
            InitImeConfig();
            REQUIRE_EQ(GetConfiguredCandidateTranslationsEnabled(), enabled);
            REQUIRE(!GetConfiguredCandidateTranslationShowPos());
        }

        for (const std::string value : {"\"false\"", "1", "[]"})
        {
            REQUIRE(SetConfiguredBool(BoolConfig::CandidateTranslationShowPos, false));
            WriteText(config_path, "[general]\ncandidate_translation_show_pos = " + value + "\n");
            InitImeConfig();
            REQUIRE(GetConfiguredCandidateTranslationShowPos());
        }
        REQUIRE(SetConfiguredBool(BoolConfig::CandidateTranslationShowPos, false));
        WriteText(config_path, "[general]\ncandidate_translations = false\n");
        InitImeConfig();
        REQUIRE(GetConfiguredCandidateTranslationShowPos());
    }

    fs::remove_all(unique_root, ec);
}

TEST_CASE(candidate_translation_single_sense_defaults_and_round_trips)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"translation-single-sense";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    const fs::path config_path = data_dir / L"config.toml";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    fs::create_directories(data_dir, ec);
    REQUIRE(!ec);

    {
        ScopedConfigLocation location(unique_root);
        WriteText(config_path, "[general]\ncandidate_translations = true\n");
        InitImeConfig();
        REQUIRE(!GetConfiguredCandidateTranslationSingleSense());

        for (const bool single : {true, false, true})
        {
            REQUIRE(SetConfiguredBool(BoolConfig::CandidateTranslationSingleSense, single));
            REQUIRE_EQ(GetConfiguredCandidateTranslationSingleSense(), single);
            const auto stored = toml::parse(ReadText(config_path));
            REQUIRE_EQ(stored["general"]["candidate_translation_single_sense"].value_or(!single), single);
            InitImeConfig();
            REQUIRE_EQ(GetConfiguredCandidateTranslationSingleSense(), single);
        }

        // toml++ reads a non-zero integer as true, so only non-numeric junk falls back to the default.
        for (const std::string value : {"\"true\"", "[]", "{}"})
        {
            REQUIRE(SetConfiguredBool(BoolConfig::CandidateTranslationSingleSense, true));
            WriteText(config_path, "[general]\ncandidate_translation_single_sense = " + value + "\n");
            InitImeConfig();
            REQUIRE(!GetConfiguredCandidateTranslationSingleSense());
        }
    }

    fs::remove_all(unique_root, ec);
}

TEST_CASE(english_first_page_count_defaults_validates_and_round_trips)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"english-first-page";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    const fs::path config_path = data_dir / L"config.toml";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    fs::create_directories(data_dir, ec);
    REQUIRE(!ec);

    {
        ScopedConfigLocation location(unique_root);
        // No template: check the parser's fallback independently of template merging.
        WriteText(config_path, "[general]\ncn_en_mixed_input = true\n");
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredEnglishMixedInputFirstPageCount(), 1);
        for (const int count : {1, 2, 3, 2})
        {
            REQUIRE(SetConfiguredEnglishMixedInputFirstPageCount(count));
            REQUIRE_EQ(GetConfiguredEnglishMixedInputFirstPageCount(), count);
            REQUIRE_EQ(toml::parse(ReadText(config_path))["general"]["cn_en_mixed_input_first_page_count"].value_or(0),
                       count);
            InitImeConfig();
            REQUIRE_EQ(GetConfiguredEnglishMixedInputFirstPageCount(), count);
        }
        const auto before = ReadText(config_path);
        for (const int invalid : {-1, 0, 4, 100})
        {
            REQUIRE(!SetConfiguredEnglishMixedInputFirstPageCount(invalid));
            REQUIRE_EQ(GetConfiguredEnglishMixedInputFirstPageCount(), 2);
            REQUIRE_EQ(ReadText(config_path), before);
        }
        for (const std::string value : {"0", "4", "-1", "1.5", "\"2\"", "true", "[]"})
        {
            WriteText(config_path, "[general]\ncn_en_mixed_input_first_page_count = " + value + "\n");
            InitImeConfig();
            REQUIRE_EQ(GetConfiguredEnglishMixedInputFirstPageCount(), 1);
        }
        REQUIRE(SetConfiguredEnglishMixedInputFirstPageCount(3));
        for (const bool enabled : {false, true})
        {
            REQUIRE(SetConfiguredBool(BoolConfig::CnEnMixedInput, enabled));
            InitImeConfig();
            REQUIRE_EQ(GetConfiguredEnglishMixedInputFirstPageCount(), 3);
        }
    }
    fs::remove_all(unique_root, ec);
}

TEST_CASE(config_reload_detects_a_change_that_keeps_the_same_timestamp)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"reload-same-timestamp";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    const fs::path config_path = data_dir / L"config.toml";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    fs::create_directories(data_dir, ec);
    REQUIRE(!ec);

    {
        ScopedConfigLocation location(unique_root);
        WriteText(config_path, "[input]\nschema = \"quanpin\"\n");
        InitImeConfig();
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::Quanpin);
        const auto stamp = fs::last_write_time(config_path);
        const auto original_size = fs::file_size(config_path);
        const std::string original_text = ReadText(config_path);
        std::string edited_text = original_text;
        const auto schema_position = edited_text.find("schema = \"quanpin\"");
        REQUIRE(schema_position != std::string::npos);
        edited_text.replace(schema_position, std::string("schema = \"quanpin\"").size(), "schema = \"zhuyin\" ");
        REQUIRE_EQ(edited_text.size(), original_text.size());

        // Keep the size and write time stable while changing the file in place.
        WriteText(config_path, edited_text);
        fs::last_write_time(config_path, stamp);
        REQUIRE(fs::last_write_time(config_path) == stamp);
        REQUIRE_EQ(fs::file_size(config_path), original_size);

        REQUIRE(ReloadsBeforeHangGuard());
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::Zhuyin);

        // An atomic replacement can keep both values while changing the file identity.
        const fs::path replacement = data_dir / L"config.next.toml";
        WriteText(replacement, original_text);
        fs::last_write_time(replacement, stamp);
        REQUIRE(
            MoveFileExW(replacement.c_str(), config_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
        REQUIRE(fs::last_write_time(config_path) == stamp);
        REQUIRE_EQ(fs::file_size(config_path), original_size);
        REQUIRE(ReloadImeConfigIfChanged());
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::Quanpin);

        // 内容确实没再变时不能每次都当成变了，否则轮询会退化成每次全量重载。
        REQUIRE(!ReloadImeConfigIfChanged());
        REQUIRE(!ReloadImeConfigIfChanged());
    }

    fs::remove_all(unique_root, ec);
}

TEST_CASE(config_reload_uses_periodic_hash_after_a_missed_notification)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"reload-missed-notification";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    const fs::path config_path = data_dir / L"config.toml";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    fs::create_directories(data_dir, ec);
    REQUIRE(!ec);

    {
        ScopedConfigLocation location(unique_root);
        WriteText(config_path, "[input]\nschema = \"quanpin\"\n");
        InitImeConfig();
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::Quanpin);
        const std::string original_text = ReadText(config_path);
        std::string edited_text = original_text;
        const auto schema_position = edited_text.find("schema = \"quanpin\"");
        REQUIRE(schema_position != std::string::npos);
        edited_text.replace(schema_position, std::string("schema = \"quanpin\"").size(), "schema = \"zhuyin\" ");
        REQUIRE_EQ(edited_text.size(), original_text.size());
        WriteText(config_path, edited_text);

        // The test keeps the old hash and hides the changed file identity.
        ime_config_detail::SimulateMissedConfigNotificationForTesting();
        REQUIRE(ReloadImeConfigIfChanged());
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::Zhuyin);
        REQUIRE(!ReloadImeConfigIfChanged());
    }
    fs::remove_all(unique_root, ec);
}

TEST_CASE(config_reload_ignores_writes_to_other_files_in_the_data_directory)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"reload-ignores-neighbours";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    const fs::path config_path = data_dir / L"config.toml";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    fs::create_directories(data_dir, ec);
    REQUIRE(!ec);

    {
        ScopedConfigLocation location(unique_root);
        WriteText(config_path, "[input]\nschema = \"quanpin\"\n");
        InitImeConfig();
        // 初始化本身可能写过 config.toml，先把那次写入留下的通知消化掉再开始计数。
        Sleep(20);
        REQUIRE(!ReloadImeConfigIfChanged());

        // 配置目录就是数据目录：打字时用户词库、统计库的 -wal 一直在写。
        // 这些写入不能让轮询去整读 config.toml（#1689 的打字期变体）。
        const auto hash_reads = ime_config_detail::ConfigHashReadsForTesting();
        const auto load_reads = ime_config_detail::ConfigLoadReadsForTesting();
        for (int round = 0; round < 20; ++round)
        {
            {
                std::ofstream wal(data_dir / L"msime_user.db-wal", std::ios::binary | std::ios::app);
                wal << "page " << round << '\n';
            }
            WriteText(data_dir / L"clipboard_history.json", "[" + std::to_string(round) + "]");
            Sleep(5);
            REQUIRE(!ReloadImeConfigIfChanged());
        }
        REQUIRE_EQ(ime_config_detail::ConfigHashReadsForTesting(), hash_reads);
        REQUIRE_EQ(ime_config_detail::ConfigLoadReadsForTesting(), load_reads);

        // 过滤只滤掉别的文件：config.toml 自己变了照样立刻捡起来。
        WriteText(config_path, "[input]\nschema = \"shuangpin\"\n");
        REQUIRE(ReloadsBeforeHangGuard());
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::Shuangpin);
    }
    fs::remove_all(unique_root, ec);
}

TEST_CASE(config_reload_does_not_reread_a_broken_config_until_it_changes)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"reload-broken-config";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    const fs::path config_path = data_dir / L"config.toml";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    fs::create_directories(data_dir, ec);
    REQUIRE(!ec);

    {
        ScopedConfigLocation location(unique_root);
        WriteText(config_path, "[input]\nschema = \"quanpin\"\n");
        InitImeConfig();
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::Quanpin);

        // 手改出语法错误：第一次轮询会读一遍并解析失败，之后文件不动就不该再读。
        WriteText(config_path, "[input\nschema = \"shuangpin\"\n");
        const auto load_reads = ime_config_detail::ConfigLoadReadsForTesting();
        const ULONGLONG guard = GetTickCount64() + 30000;
        while (ime_config_detail::ConfigLoadReadsForTesting() == load_reads && GetTickCount64() < guard)
        {
            REQUIRE(!ReloadImeConfigIfChanged());
            Sleep(5);
        }
        for (int round = 0; round < 10; ++round)
        {
            REQUIRE(!ReloadImeConfigIfChanged());
            Sleep(5);
        }
        REQUIRE_EQ(ime_config_detail::ConfigLoadReadsForTesting(), load_reads + 1);
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::Quanpin);

        // 修好之后照常生效。
        WriteText(config_path, "[input]\nschema = \"shuangpin\"\n");
        REQUIRE(ReloadsBeforeHangGuard());
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::Shuangpin);
    }
    fs::remove_all(unique_root, ec);
}

TEST_CASE(config_reload_serializes_concurrent_pollers_during_replacement)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"reload-concurrent-pollers";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    const fs::path config_path = data_dir / L"config.toml";
    const fs::path replacement = data_dir / L"config.next.toml";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    fs::create_directories(data_dir, ec);
    REQUIRE(!ec);

    {
        ScopedConfigLocation location(unique_root);
        WriteText(config_path, "[input]\nschema = \"quanpin\"\n");
        InitImeConfig();
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::Quanpin);

        constexpr int rounds = 12;
        std::atomic<int> ready{0};
        std::atomic<int> reloads{0};
        std::atomic<int> writer_error{0};
        std::atomic<bool> start{false};
        std::atomic<bool> stop{false};
        auto poll = [&] {
            ready.fetch_add(1);
            while (!start.load())
                std::this_thread::yield();
            while (!stop.load())
            {
                if (ReloadImeConfigIfChanged())
                    reloads.fetch_add(1);
                else
                    Sleep(1);
            }
        };
        std::thread first(poll);
        std::thread second(poll);
        std::thread writer([&] {
            while (ready.load() != 2)
                std::this_thread::yield();
            start.store(true);
            for (int round = 0; round < rounds; ++round)
            {
                const char *schema = round % 2 == 0 ? "zhuyin" : "quanpin";
                {
                    std::ofstream output(replacement, std::ios::binary | std::ios::trunc);
                    output << "[input]\nschema = \"" << schema << "\"\n";
                    if (!output)
                    {
                        writer_error.store(1);
                        break;
                    }
                }
                bool replaced = false;
                for (int attempt = 0; attempt < 30000 && !replaced; ++attempt)
                {
                    replaced = MoveFileExW(replacement.c_str(), config_path.c_str(),
                                           MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
                    if (!replaced)
                        Sleep(1);
                }
                if (!replaced)
                {
                    writer_error.store(2);
                    break;
                }
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
                while (reloads.load() < round + 1 && std::chrono::steady_clock::now() < deadline)
                    Sleep(1);
                if (reloads.load() < round + 1)
                {
                    writer_error.store(3);
                    break;
                }
            }
            Sleep(50);
            stop.store(true);
        });
        writer.join();
        first.join();
        second.join();
        REQUIRE_EQ(writer_error.load(), 0);
        REQUIRE_EQ(reloads.load(), rounds);
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::Quanpin);
    }
    fs::remove_all(unique_root, ec);
}

TEST_CASE(language_switch_runtime_language_preserves_preferences_without_writing_config)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"language-switch-runtime";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation location(unique_root);
        InitImeConfig();
        REQUIRE(GetConfiguredLanguageSwitchTarget() == FanyImeMultilingualInput::Target::Follow);
        REQUIRE(SetConfiguredInputScheme("wubi"));
        REQUIRE(SetConfiguredLanguageSwitchTarget(FanyImeMultilingualInput::Target::ChineseJapanese));
        const fs::path config_path = GetImeConfigPath();
        const std::string before_cycle = ReadText(config_path);
        const auto before_cycle_write_time = fs::last_write_time(config_path);
        // Prevent replacement of the config file: language switching must not
        // need write access, even while another process holds the file open.
        const HANDLE config_guard =
            CreateFileW(config_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        REQUIRE(config_guard != INVALID_HANDLE_VALUE);
        const bool switched = SetActiveInputMode("japanese");
        CloseHandle(config_guard);
        REQUIRE(switched);
        REQUIRE(GetConfiguredLanguageSwitchTarget() == FanyImeMultilingualInput::Target::ChineseJapanese);
        REQUIRE_EQ(GetConfiguredInputMode(), std::string("chinese"));
        REQUIRE_EQ(GetActiveInputMode(), std::string("japanese"));
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::JapaneseRomaji);
        REQUIRE_EQ(GetConfiguredInputSchemeName(), std::string("wubi"));
        REQUIRE_EQ(ReadText(config_path), before_cycle);
        REQUIRE(fs::last_write_time(config_path) == before_cycle_write_time);

        // Generic settings/file-watcher reloads must preserve the runtime language.
        REQUIRE(SetConfiguredCandidateFontSize(18));
        InvalidateImeConfigWriteTime();
        REQUIRE(ReloadImeConfigIfChanged());
        REQUIRE_EQ(GetActiveInputMode(), std::string("japanese"));
        REQUIRE_EQ(GetConfiguredInputMode(), std::string("chinese"));
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::JapaneseRomaji);

        REQUIRE(SetActiveInputMode("chinese"));
        REQUIRE(GetConfiguredLanguageSwitchTarget() == FanyImeMultilingualInput::Target::ChineseJapanese);
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::Wubi);
        REQUIRE(!SetActiveInputMode("english"));
        REQUIRE_EQ(GetConfiguredInputMode(), std::string("chinese"));
        REQUIRE_EQ(GetActiveInputMode(), std::string("chinese"));

        // Choosing a language in settings restarts from it; the language-switch
        // target is a separate shortcut setting and stays on.
        REQUIRE(SetActiveInputMode("japanese"));
        REQUIRE(SetConfiguredInputMode("chinese"));
        REQUIRE(GetConfiguredLanguageSwitchTarget() == FanyImeMultilingualInput::Target::ChineseJapanese);
        REQUIRE_EQ(GetActiveInputMode(), std::string("chinese"));
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::Wubi);
        REQUIRE(SetConfiguredInputMode("japanese"));
        InitImeConfig();
        REQUIRE(GetConfiguredLanguageSwitchTarget() == FanyImeMultilingualInput::Target::ChineseJapanese);
        REQUIRE_EQ(GetConfiguredInputMode(), std::string("japanese"));
        REQUIRE_EQ(GetActiveInputMode(), std::string("japanese"));
        REQUIRE(SetActiveInputMode("chinese"));
        REQUIRE(SetConfiguredInputMode("chinese"));
        InitImeConfig();
        REQUIRE(GetConfiguredLanguageSwitchTarget() == FanyImeMultilingualInput::Target::ChineseJapanese);
        REQUIRE_EQ(GetActiveInputMode(), std::string("chinese"));
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::Wubi);
        // The switch is stored with the other language hotkeys, and only there.
        const std::string stored = ReadText(config_path);
        const auto keybindings_position = stored.find("\n[keybindings]");
        REQUIRE(keybindings_position != std::string::npos);
        REQUIRE(stored.find("language_switch_target") > keybindings_position);
        REQUIRE(stored.find("language_switch_target = \"chinese_japanese\"", keybindings_position) !=
                std::string::npos);

        REQUIRE(SetConfiguredLanguageSwitchTarget(FanyImeMultilingualInput::Target::ChineseJapanese));
        REQUIRE(SetActiveInputMode("japanese"));
        // Switching the target back to Follow also drops its runtime override.
        REQUIRE(SetConfiguredLanguageSwitchTarget(FanyImeMultilingualInput::Target::Follow));
        REQUIRE_EQ(GetActiveInputMode(), std::string("chinese"));
        REQUIRE(!SetActiveInputMode("japanese"));

        REQUIRE(SetConfiguredLanguageSwitchTarget(FanyImeMultilingualInput::Target::ChineseJapanese));
        REQUIRE(SetActiveInputMode("japanese"));
        // A process initialization starts from the stored preference.
        InitImeConfig();
        REQUIRE(GetConfiguredLanguageSwitchTarget() == FanyImeMultilingualInput::Target::ChineseJapanese);
        REQUIRE_EQ(GetActiveInputMode(), std::string("chinese"));
        REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::Wubi);

        // A preference edit made by another process resets the runtime language.
        REQUIRE(SetActiveInputMode("chinese"));
        std::string external_config = ReadText(config_path);
        const auto mode_position = external_config.find("\nmode = \"chinese\"");
        REQUIRE(mode_position != std::string::npos);
        external_config.replace(mode_position, std::string("\nmode = \"chinese\"").size(), "\nmode = \"japanese\"");
        WriteText(config_path, external_config);
        InvalidateImeConfigWriteTime();
        REQUIRE(ReloadImeConfigIfChanged());
        REQUIRE_EQ(GetActiveInputMode(), std::string("japanese"));
        REQUIRE(SetActiveInputMode("chinese"));
        external_config = ReadText(config_path);
        const auto target_position = external_config.find("language_switch_target = \"chinese_japanese\"");
        REQUIRE(target_position != std::string::npos);
        external_config.replace(target_position, std::string("language_switch_target = \"chinese_japanese\"").size(),
                                "language_switch_target = \"follow\"");
        WriteText(config_path, external_config);
        InvalidateImeConfigWriteTime();
        REQUIRE(ReloadImeConfigIfChanged());
        REQUIRE_EQ(GetActiveInputMode(), std::string("japanese"));
        REQUIRE(GetConfiguredLanguageSwitchTarget() == FanyImeMultilingualInput::Target::Follow);

        REQUIRE(SetConfiguredInputMode("chinese"));
        REQUIRE(SetConfiguredInputScheme("shuangpin"));
        REQUIRE(SetConfiguredTsfPreeditStyle("raw"));
        REQUIRE(SetConfiguredTsfPreeditShuangpinQuanpin(true));
        REQUIRE(SetConfiguredLanguageSwitchTarget(FanyImeMultilingualInput::Target::ChineseJapanese));
        REQUIRE_EQ(GlobalSettings::getTsfPreeditStyle(), std::string("pinyin"));
        REQUIRE(SetActiveInputMode("japanese"));
        REQUIRE_EQ(GlobalSettings::getTsfPreeditStyle(), std::string("raw"));
        REQUIRE(SetActiveInputMode("chinese"));
        REQUIRE_EQ(GlobalSettings::getTsfPreeditStyle(), std::string("pinyin"));

        // With the target back on Follow, Ctrl+Shift+R is the only way to switch to
        // Japanese: turning it off drops its runtime language.
        REQUIRE(SetConfiguredLanguageSwitchTarget(FanyImeMultilingualInput::Target::Follow));
        REQUIRE(SetConfiguredJapaneseShortcutEnabled(true));
        REQUIRE(SetActiveInputMode("japanese", true));
        REQUIRE(SetConfiguredCandidateFontSize(17));
        InvalidateImeConfigWriteTime();
        REQUIRE(ReloadImeConfigIfChanged());
        REQUIRE_EQ(GetActiveInputMode(), std::string("japanese"));
        REQUIRE(SetConfiguredJapaneseShortcutEnabled(false));
        REQUIRE_EQ(GetActiveInputMode(), std::string("chinese"));

        REQUIRE(SetConfiguredJapaneseShortcutEnabled(true));
        REQUIRE(SetActiveInputMode("japanese", true));
        external_config = ReadText(config_path);
        const auto shortcut_position = external_config.find("toggle_japanese_ctrl_shift_r = true");
        REQUIRE(shortcut_position != std::string::npos);
        external_config.replace(shortcut_position, std::string("toggle_japanese_ctrl_shift_r = true").size(),
                                "toggle_japanese_ctrl_shift_r = false");
        WriteText(config_path, external_config);
        InvalidateImeConfigWriteTime();
        REQUIRE(ReloadImeConfigIfChanged());
        REQUIRE(!GetConfiguredJapaneseShortcutEnabled());
        REQUIRE_EQ(GetActiveInputMode(), std::string("chinese"));
    }

    fs::remove_all(unique_root, ec);
}

TEST_CASE(language_switch_target_round_trips_with_two_options)
{
    namespace fs = std::filesystem;
    using Target = FanyImeMultilingualInput::Target;
    const fs::path unique_root = MakeProfileRoot() / L"language-switch-target";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);
    {
        ScopedConfigLocation location(unique_root);
        InitImeConfig();
        REQUIRE(GetConfiguredLanguageSwitchTarget() == Target::Follow);
        REQUIRE(SetConfiguredLanguageSwitchTarget(Target::ChineseJapanese));
        const fs::path config_path = GetImeConfigPath();
        const std::string stored = ReadText(config_path);
        REQUIRE(stored.find("language_switch_target = \"chinese_japanese\"") != std::string::npos);
        REQUIRE(SetActiveInputMode("japanese"));
        REQUIRE_EQ(GetActiveInputMode(), std::string("japanese"));
        InitImeConfig();
        REQUIRE(GetConfiguredLanguageSwitchTarget() == Target::ChineseJapanese);

        // Removed legacy values from an older config fall back to the default.
        std::string legacy = ReadText(config_path);
        const auto target_position = legacy.find("language_switch_target = \"chinese_japanese\"");
        REQUIRE(target_position != std::string::npos);
        legacy.replace(target_position, std::string("language_switch_target = \"chinese_japanese\"").size(),
                       "language_switch_target = \"cycle\"");
        WriteText(config_path, legacy);
        InvalidateImeConfigWriteTime();
        REQUIRE(ReloadImeConfigIfChanged());
        REQUIRE(GetConfiguredLanguageSwitchTarget() == Target::Follow);
        REQUIRE(!SetActiveInputMode("japanese"));
    }

    fs::remove_all(unique_root, ec);
}

TEST_CASE(ai_provider_configuration_round_trips_without_mixing_credentials)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"ai-providers";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);
    WriteText(data_dir / L"config.toml", "[ai_assistant]\nprovider = \"deepseek\"\n"
                                         "token = \"test-deepseek\"\ntoken_deepseek = \"test-deepseek\"\n"
                                         "token_openai = \"test-openai\"\n"
                                         "endpoint = \"https://deepseek.example.test/chat/completions\"\n"
                                         "model = \"custom-deepseek\"\n");
    {
        ScopedConfigLocation location(unique_root);
        InitImeConfig();
        REQUIRE_EQ(std::string(GetConfiguredAiAssistant().endpoints.at("deepseek")),
                   std::string("https://deepseek.example.test/chat/completions"));
        REQUIRE_EQ(std::string(GetConfiguredAiAssistant().models.at("deepseek")), std::string("custom-deepseek"));

        REQUIRE(SetConfiguredAiAssistantString("provider", "openai"));
        REQUIRE_EQ(GetConfiguredAiAssistant().token, std::string("test-openai"));
        REQUIRE_EQ(GetConfiguredAiAssistant().endpoint, std::string("https://api.openai.com/v1/chat/completions"));
        REQUIRE_EQ(GetConfiguredAiAssistant().model, std::string("gpt-4o-mini"));
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredAiAssistant().provider, std::string("openai"));
        REQUIRE_EQ(GetConfiguredAiAssistant().token, std::string("test-openai"));
        REQUIRE_EQ(GetConfiguredAiAssistant().endpoint, std::string("https://api.openai.com/v1/chat/completions"));

        REQUIRE(SetConfiguredAiAssistantString("endpoint", "https://openai.example.test/v1/chat/completions"));
        REQUIRE(SetConfiguredAiAssistantString("model", "custom-openai"));
        InitImeConfig();
        REQUIRE_EQ(std::string(GetConfiguredAiAssistant().endpoints.at("openai")),
                   std::string("https://openai.example.test/v1/chat/completions"));
        REQUIRE_EQ(std::string(GetConfiguredAiAssistant().models.at("openai")), std::string("custom-openai"));

        REQUIRE(SetConfiguredAiAssistantString("provider", "deepseek"));
        REQUIRE_EQ(GetConfiguredAiAssistant().token, std::string("test-deepseek"));
        REQUIRE_EQ(GetConfiguredAiAssistant().endpoint, std::string("https://deepseek.example.test/chat/completions"));
        REQUIRE_EQ(GetConfiguredAiAssistant().model, std::string("custom-deepseek"));
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredAiAssistant().endpoint, std::string("https://deepseek.example.test/chat/completions"));
        REQUIRE_EQ(GetConfiguredAiAssistant().model, std::string("custom-deepseek"));

        REQUIRE(SetConfiguredAiAssistantString("provider", "openai"));
        REQUIRE_EQ(GetConfiguredAiAssistant().endpoint, std::string("https://openai.example.test/v1/chat/completions"));
        REQUIRE_EQ(GetConfiguredAiAssistant().model, std::string("custom-openai"));

        // Custom 槽位的 base_url、API Key、模型独立落盘，切走再切回不串味。
        REQUIRE(SetConfiguredAiAssistantString("provider", "custom"));
        REQUIRE(SetConfiguredAiAssistantString("token_custom", "test-custom"));
        REQUIRE(SetConfiguredAiAssistantString("endpoint", "https://custom.example.test/v1/chat/completions"));
        REQUIRE(SetConfiguredAiAssistantString("model", "custom-model"));
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredAiAssistant().provider, std::string("custom"));
        REQUIRE_EQ(GetConfiguredAiAssistant().token, std::string("test-custom"));
        REQUIRE_EQ(GetConfiguredAiAssistant().endpoint, std::string("https://custom.example.test/v1/chat/completions"));
        REQUIRE_EQ(GetConfiguredAiAssistant().model, std::string("custom-model"));
        REQUIRE_EQ(std::string(GetConfiguredAiAssistant().endpoints.at("custom")),
                   std::string("https://custom.example.test/v1/chat/completions"));
        REQUIRE_EQ(std::string(GetConfiguredAiAssistant().models.at("custom")), std::string("custom-model"));

        REQUIRE(SetConfiguredAiAssistantString("provider", "openai"));
        REQUIRE_EQ(GetConfiguredAiAssistant().token, std::string("test-openai"));
        REQUIRE_EQ(GetConfiguredAiAssistant().endpoint, std::string("https://openai.example.test/v1/chat/completions"));
        REQUIRE_EQ(GetConfiguredAiAssistant().model, std::string("custom-openai"));
        REQUIRE(SetConfiguredAiAssistantString("provider", "custom"));
        REQUIRE_EQ(GetConfiguredAiAssistant().token, std::string("test-custom"));
        REQUIRE_EQ(GetConfiguredAiAssistant().endpoint, std::string("https://custom.example.test/v1/chat/completions"));
        REQUIRE_EQ(GetConfiguredAiAssistant().model, std::string("custom-model"));

        for (const std::string provider : {"siliconflow", "groq"})
        {
            const AiAssistantConfig defaults;
            REQUIRE(SetConfiguredAiAssistantString("provider", provider));
            InitImeConfig();
            REQUIRE_EQ(GetConfiguredAiAssistant().token, std::string());
            REQUIRE_EQ(GetConfiguredAiAssistant().endpoint, defaults.endpoints.at(provider));
            REQUIRE_EQ(GetConfiguredAiAssistant().model, defaults.models.at(provider));
        }
    }
    fs::remove_all(unique_root, ec);
}

TEST_CASE(ai_provider_default_values_are_not_pinned_into_slots)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"ai-provider-defaults";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);
    WriteText(data_dir / L"config.toml", "[ai_assistant]\nprovider = \"openai\"\nendpoint = \"\"\n"
                                         "model = \"custom-openai\"\n");
    {
        ScopedConfigLocation location(unique_root);
        const AiAssistantConfig defaults;
        const auto stored = [&](const char *key) {
            return toml::parse(ReadText(data_dir / L"config.toml"))["ai_assistant"][key].value_or(std::string("?"));
        };
        InitImeConfig();
        // 空的旧版 endpoint 表示默认值，不能把请求地址读成空串。
        REQUIRE_EQ(GetConfiguredAiAssistant().endpoint, defaults.endpoints.at("openai"));
        REQUIRE_EQ(GetConfiguredAiAssistant().model, std::string("custom-openai"));

        // 来回切换：没改过的默认值写成空串，改过的值照常保留。
        REQUIRE(SetConfiguredAiAssistantString("provider", "deepseek"));
        REQUIRE_EQ(stored("endpoint_openai"), std::string());
        REQUIRE_EQ(stored("model_openai"), std::string("custom-openai"));
        REQUIRE_EQ(stored("endpoint"), std::string());
        REQUIRE_EQ(stored("model"), std::string());
        REQUIRE_EQ(GetConfiguredAiAssistant().endpoint, defaults.endpoints.at("deepseek"));
        REQUIRE(SetConfiguredAiAssistantString("provider", "openai"));
        REQUIRE_EQ(stored("endpoint_deepseek"), std::string());
        REQUIRE_EQ(stored("model_deepseek"), std::string());
        REQUIRE_EQ(stored("model"), std::string("custom-openai"));

        // 手动填回默认值或清空，都按默认值处理并且不落盘。
        REQUIRE(SetConfiguredAiAssistantString("model", defaults.models.at("openai")));
        REQUIRE_EQ(stored("model_openai"), std::string());
        REQUIRE(SetConfiguredAiAssistantString("endpoint", ""));
        REQUIRE_EQ(GetConfiguredAiAssistant().endpoint, defaults.endpoints.at("openai"));
        REQUIRE_EQ(std::string(GetConfiguredAiAssistant().endpoints.at("openai")), defaults.endpoints.at("openai"));
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredAiAssistant().endpoint, defaults.endpoints.at("openai"));
        REQUIRE_EQ(GetConfiguredAiAssistant().model, defaults.models.at("openai"));
    }
    fs::remove_all(unique_root, ec);
}

TEST_CASE(ai_provider_retired_default_model_follows_new_default)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"ai-provider-retired";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);
    // 早期版本把 Groq 当时的默认模型原样写进了旧版 model 和 model_groq。
    WriteText(data_dir / L"config.toml", "[ai_assistant]\nprovider = \"groq\"\n"
                                         "model = \"llama-3.3-70b-versatile\"\n"
                                         "model_groq = \"llama-3.3-70b-versatile\"\n"
                                         "model_moonshot = \"kimi-k2-0905-preview\"\n"
                                         "[voice_input]\npolish_provider = \"groq\"\n"
                                         "polish_model = \"llama-3.3-70b-versatile\"\n");
    {
        ScopedConfigLocation location(unique_root);
        const AiAssistantConfig defaults;
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredAiAssistant().model, defaults.models.at("groq"));
        REQUIRE_EQ(std::string(GetConfiguredAiAssistant().models.at("groq")), defaults.models.at("groq"));
        REQUIRE_EQ(std::string(GetConfiguredAiAssistant().models.at("moonshot")), std::string("kimi-k3"));
        REQUIRE_EQ(VoiceInput::ResolvePolishModel(GetConfiguredVoiceInput()), defaults.models.at("groq"));
    }
    fs::remove_all(unique_root, ec);
}

// [translation].provider 是候选词翻译的唯一来源；旧配置只有三个 enabled 布尔，升级时按
// niutrans > custom > tencent 推导，并把布尔按 provider 归一，降级回旧版时选择不丢。
TEST_CASE(translation_provider_migrates_from_legacy_enabled_flags)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"translation-provider";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);
    // 旧版配置：没有 [translation]，只有 niutrans.enabled。
    WriteText(data_dir / L"config.toml",
              "[niutrans]\nenabled = true\napp_id = \"legacy-app\"\napikey = \"legacy-key\"\n");
    {
        ScopedConfigLocation location(unique_root);
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredTranslation()->provider, std::string("niutrans"));
        REQUIRE(GetConfiguredNiuTrans().enabled);
        REQUIRE(!GetConfiguredCustomTranslation().enabled);
        REQUIRE_EQ(GetConfiguredTranslation()->niutrans.app_id, std::string("legacy-app"));

        // 非法值被拒绝，保持原值。
        REQUIRE(!SetConfiguredTranslationString("provider", "not-a-provider"));
        REQUIRE_EQ(GetConfiguredTranslation()->provider, std::string("niutrans"));

        // 切到 AI 辅助：provider 落盘，旧布尔同步写回 false。
        REQUIRE(SetConfiguredTranslationString("provider", "ai"));
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredTranslation()->provider, std::string("ai"));
        REQUIRE(!GetConfiguredNiuTrans().enabled);
        REQUIRE(!GetConfiguredCustomTranslation().enabled);
        REQUIRE(!GetConfiguredTencentTmt().enabled);

        // AI 辅助页改模型后，翻译快照立刻跟着变，不用等重载。
        REQUIRE(SetConfiguredAiAssistantString("model", "translation-model"));
        REQUIRE_EQ(GetConfiguredTranslation()->ai.model, std::string("translation-model"));

        // 输出格式策略与翻译快照共用一份：改一次两边都读到，落盘后重载仍是它。
        REQUIRE(SetConfiguredAiAssistantString("json_mode", "off"));
        REQUIRE_EQ(GetConfiguredTranslation()->ai.json_mode, std::string("off"));
        REQUIRE(!SetConfiguredAiAssistantString("json_mode", "not-a-mode"));
        REQUIRE_EQ(GetConfiguredTranslation()->ai.json_mode, std::string("off"));
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredTranslation()->ai.json_mode, std::string("off"));
        REQUIRE(SetConfiguredAiAssistantString("json_mode", "auto"));

        // 切到阿里云：provider 与快照里的凭据一起更新，旧布尔同步写回 false。
        REQUIRE(SetConfiguredAliyunMtString("secret_id", "LTAIlegacy"));
        REQUIRE(SetConfiguredTranslationString("provider", "aliyun"));
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredTranslation()->provider, std::string("aliyun"));
        REQUIRE(GetConfiguredAliyunMt().enabled);
        REQUIRE(!GetConfiguredNiuTrans().enabled);
        REQUIRE_EQ(GetConfiguredTranslation()->aliyun.secret_id, std::string("LTAIlegacy"));

        // 切到自定义 DeepLX：布尔随之更新。
        REQUIRE(SetConfiguredTranslationString("provider", "custom"));
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredTranslation()->provider, std::string("custom"));
        REQUIRE(GetConfiguredCustomTranslation().enabled);
        REQUIRE(!GetConfiguredNiuTrans().enabled);
        REQUIRE(!GetConfiguredAliyunMt().enabled);

        // 旧的 enabled 开关改为切换 provider；关掉当前服务回落到腾讯云，并显式打开腾讯云门禁。
        REQUIRE(SetConfiguredNiuTransBool("enabled", true));
        REQUIRE_EQ(GetConfiguredTranslation()->provider, std::string("niutrans"));
        REQUIRE(SetConfiguredCustomTranslationBool("enabled", false));
        REQUIRE_EQ(GetConfiguredTranslation()->provider, std::string("niutrans"));
        REQUIRE(SetConfiguredNiuTransBool("enabled", false));
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredTranslation()->provider, std::string("tencent"));
        REQUIRE(GetConfiguredTencentTmt().enabled);
    }
    fs::remove_all(unique_root, ec);
}

// 旧版只有 tencent_tmt.enabled = true 时才向腾讯云发请求。三个布尔都关的旧配置升级后推导为
// 腾讯云，但门禁保持关闭，不能因为升级就把候选词发出去。
TEST_CASE(translation_provider_migration_keeps_tencent_gate)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"translation-tencent-gate";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);
    WriteText(data_dir / L"config.toml", "[tencent_tmt]\nenabled = false\nsecret_id = \"AKIDreal\"\n"
                                         "secret_key = \"real-key\"\n[niutrans]\nenabled = false\n"
                                         "[custom_translation]\nenabled = false\n");
    {
        ScopedConfigLocation location(unique_root);
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredTranslation()->provider, std::string("tencent"));
        REQUIRE(!GetConfiguredTranslation()->tencent.enabled);

        // 用户在设置页明确选择腾讯云后才打开。
        REQUIRE(SetConfiguredTranslationString("provider", "tencent"));
        InitImeConfig();
        REQUIRE(GetConfiguredTranslation()->tencent.enabled);
    }
    fs::remove_all(unique_root, ec);
}

TEST_CASE(config_recovers_unparseable_file_and_saves)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"损坏";
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);
    WriteText(data_dir / L"config.toml", "this is not toml {{{");
    WriteText(data_dir / L"config.base.toml", ReadText(data_dir / L"config.default.toml"));

    {
        ScopedConfigLocation local_app_data_env(local_app_data);
        InitImeConfig();
        REQUIRE(SetConfiguredInputMode("japanese"));
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredInputMode(), std::string("japanese"));
    }

    fs::remove_all(unique_root, ec);
}

TEST_CASE(config_salvage_drops_only_what_does_not_parse)
{
    namespace fs = std::filesystem;
    const fs::path data_dir = MakeProfileRoot() / L"抢救" / L"metasequoiaime";
    SeedTemplate(data_dir);
    ScopedConfigLocation location(data_dir.parent_path());
    const std::string shipped = ReadText(data_dir / L"config.default.toml");
    const auto with = [](std::string text, const char *section, const char *key, const char *literal) {
        REQUIRE(ime_config_detail::ReplaceTomlValuePreservingFormatting(text, section, key, literal));
        return text;
    };
    const std::string baseline = with(shipped, "appearance", "page_size", "5");
    const std::string early = with(with(baseline, "tencent_tmt", "secret_key", "\"real-key\""), "general",
                                   "candidate_translation_show_pos", "false");
    const std::string chosen = with(early, "keybindings", "switch_language_ctrl", "true");
    const auto upgraded = [&](const std::string &user) { return Salvage(data_dir, baseline, user); };
    InitImeConfig();

    const auto fixed = toml::parse(MergeConfigIntoTemplate(shipped, chosen, baseline));
    REQUIRE(upgraded("\xEF\xBB\xBF" + with(chosen, "language_bar", "enabled", "False")) == fixed);
    REQUIRE(upgraded(with(chosen, "input", "default_ime_mode", "english")) == fixed);
    REQUIRE(upgraded(with(chosen, "input", "vim_mode_apps", "[\"code.exe\",")) == fixed);

    REQUIRE(upgraded(with(chosen, "input", "vim_mode_apps", "[\"code.exe\",") + "\n]\n") == fixed);
    REQUIRE(upgraded(with(chosen, "voice_input", "asr_token_openai", "\"sk-re\"al\"")) == fixed);
    const auto kept = toml::parse(
        MergeConfigIntoTemplate(shipped, with(chosen, "voice_input", "asr_token_openai", "\"sk-real\""), baseline));
    for (const char *written : {"\"sk-real\",", "\"sk-real\" // 备注", "\"sk-real\"\""})
        REQUIRE(upgraded(with(chosen, "voice_input", "asr_token_openai", written)) == kept);

    std::string cut =
        with(with(chosen, "general", "candidate_translations", "true"), "aliyun_mt", "secret_key", "\"half-real-key\"");
    cut.resize(cut.find("half-real-key") + 4);
    struct Destination
    {
        const char *section, *key, *flag_section, *flag;
    };
    const Destination destinations[] = {
        {"translation", "provider", "general", "candidate_translations"},
        {"translation", "english_provider", "general", "english_candidate_translations"},
        {"voice_input", "asr_endpoint", "voice_input", "voice_input"},
        {"voice_input", "polish_provider", "voice_input", "polish_text"},
        {"voice_input", "polish_endpoint", "voice_input", "polish_text"},
        {"ai_assistant", "provider", "ai_assistant", "enabled"},
        {"ai_assistant", "generate_provider", "ai_assistant", "enabled"},
        {"ai_assistant", "endpoint", "ai_assistant", "enabled"}};
    std::string expected = MergeConfigIntoTemplate(shipped, early, baseline);
    for (const Destination &lost : destinations)
        expected = with(expected, lost.section, lost.key, "\"\"");
    REQUIRE(upgraded(cut) == toml::parse(with(expected, "voice_input", "polish_text", "false")));

    const std::string listed = with(chosen, "input", "vim_mode_apps", "[ # 记事本\n \"a.exe\",\n]");
    const std::wstring wide =
        string_to_wstring(with(with(listed, "voice_input", "doubao_boosting_table_id", "\"a \\\"# 记\\\" b\""),
                               "tencent_tmt", "target_language", "\"记事本乗\""));
    std::string gbk(wide.size() * 2, '\0');
    gbk.resize(WideCharToMultiByte(936, 0, wide.data(), static_cast<int>(wide.size()), gbk.data(),
                                   static_cast<int>(gbk.size()), nullptr, nullptr));
    REQUIRE(upgraded(gbk) == toml::parse(MergeConfigIntoTemplate(shipped, listed, baseline)));

    using Edits = std::vector<std::array<const char *, 3>>;
    const auto edited = [&](std::string text, const Edits &edits) {
        for (const auto &[section, key, literal] : edits)
            text = with(text, section, key, literal);
        return text;
    };
    const std::string on = edited(shipped, {{"general", "candidate_translations", "true"},
                                            {"general", "english_candidate_translations", "true"},
                                            {"translation", "provider", "\"niutrans\""},
                                            {"translation", "english_provider", "\"aliyun\""},
                                            {"voice_input", "voice_input", "true"},
                                            {"voice_input", "asr_provider", "\"openai\""},
                                            {"ai_assistant", "enabled", "true"},
                                            {"ai_assistant", "provider", "\"custom\""}});
    const auto check = [&](const std::string &user, const char *section, const char *key, const Edits &outcome) {
        REQUIRE(Salvage(data_dir, shipped, with(user, section, key, "broken")) ==
                toml::parse(edited(MergeConfigIntoTemplate(shipped, user, shipped), outcome)));
    };
    for (const Destination &lost : destinations)
        check(on, lost.section, lost.key, {{lost.section, lost.key, "\"\""}, {lost.flag_section, lost.flag, "false"}});
    check(on, "ai_assistant", "endpoint_custom",
          {{"ai_assistant", "endpoint_custom", "\"\""},
           {"ai_assistant", "endpoint", "\"\""},
           {"ai_assistant", "enabled", "false"}});
    check(on, "voice_input", "asr_provider", {{"voice_input", "asr_provider", "\"local\""}});
    check(on, "voice_input", "polish_text", {{"voice_input", "polish_text", "false"}});
    check(on, "general", "cloud_candidates", {{"general", "cloud_candidates", "false"}});
    check(shipped, "ai_assistant", "endpoint", {{"ai_assistant", "endpoint", "\"\""}});
    check(with(on, "voice_input", "asr_provider", "\"local\""), "voice_input", "asr_endpoint",
          {{"voice_input", "asr_endpoint", "\"\""}});

    const std::string by_ai = edited(on, {{"ai_assistant", "enabled", "false"},
                                          {"translation", "provider", "\"ai\""},
                                          {"translation", "english_provider", "\"\""}});
    check(by_ai, "ai_assistant", "endpoint_custom",
          {{"ai_assistant", "endpoint_custom", "\"\""},
           {"ai_assistant", "endpoint", "\"\""},
           {"general", "candidate_translations", "false"},
           {"general", "english_candidate_translations", "false"}});
    check(edited(by_ai, {{"ai_assistant", "provider", "\"jev\""}, {"ai_assistant", "generate_provider", "\"custom\""}}),
          "ai_assistant", "endpoint_custom",
          {{"ai_assistant", "endpoint_custom", "\"\""},
           {"general", "candidate_translations", "false"},
           {"general", "english_candidate_translations", "false"}});
    check(with(on, "translation", "english_provider", "\"\""), "translation", "provider",
          {{"translation", "provider", "\"\""},
           {"general", "candidate_translations", "false"},
           {"general", "english_candidate_translations", "false"}});
    check(with(on, "ai_assistant", "provider", "\"OpenAI\""), "ai_assistant", "endpoint_openai",
          {{"ai_assistant", "endpoint_openai", "\"\""},
           {"ai_assistant", "endpoint", "\"\""},
           {"ai_assistant", "enabled", "false"}});
}

TEST_CASE(cleared_ai_provider_does_not_inherit_the_legacy_token)
{
    namespace fs = std::filesystem;
    const fs::path data_dir = MakeProfileRoot() / L"cleared-provider" / L"metasequoiaime";
    SeedTemplate(data_dir);
    ScopedConfigLocation location(data_dir.parent_path());
    std::string text = ReadText(data_dir / L"config.default.toml");
    REQUIRE(ime_config_detail::ReplaceTomlValuePreservingFormatting(text, "ai_assistant", "token", "\"old-key\""));
    REQUIRE(ime_config_detail::ReplaceTomlValuePreservingFormatting(text, "ai_assistant", "provider", "\"\""));
    WriteText(data_dir / L"config.toml", text);
    InitImeConfig();
    REQUIRE_EQ(GetConfiguredAiAssistant().token, std::string());

    const size_t line = text.find("\nprovider =", text.find("\n[ai_assistant]"));
    text.erase(line, text.find('\n', line + 1) - line);
    WriteText(data_dir / L"config.toml", text);
    InitImeConfig();
    REQUIRE_EQ(GetConfiguredAiAssistant().token, std::string("old-key"));
}

TEST_CASE(config_overwrites_readonly_file)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"只读";
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);
        InitImeConfig();
        const fs::path config_path = data_dir / L"config.toml";
        REQUIRE(SetFileAttributesW(config_path.c_str(), FILE_ATTRIBUTE_READONLY));
        REQUIRE(SetConfiguredInputMode("japanese"));
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredInputMode(), std::string("japanese"));
    }

    fs::remove_all(unique_root, ec);
}

TEST_CASE(config_migrates_legacy_acp_mangled_path)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"遗留";
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    fs::path mangled_dir;
    try
    {
        mangled_dir = fs::path(data_dir.u8string());
    }
    catch (...)
    {
        mangled_dir.clear();
    }
    if (mangled_dir.empty() || mangled_dir == data_dir)
    {
        fs::remove_all(unique_root, ec);
        return;
    }

    fs::create_directories(mangled_dir, ec);
    REQUIRE(!ec);
    const std::string stock = ReadText(data_dir / L"config.default.toml");
    // 锚定行首：default_ime_mode = "chinese" 也包含这个子串，且在模板里排在 [input] mode 之前。
    const std::string from = "\nmode = \"chinese\"";
    const auto pos = stock.find(from);
    REQUIRE(pos != std::string::npos);
    WriteText(data_dir / L"config.toml", stock + "\n# leftover-installer-marker\n");
    std::string leftover = stock;
    leftover.replace(pos, from.size(), "\nmode = \"japanese\"");
    WriteText(mangled_dir / L"config.toml", leftover);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredInputMode(), std::string("japanese"));
        REQUIRE(SetConfiguredInputScheme("wubi"));
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredInputMode(), std::string("japanese"));
        REQUIRE_EQ(GetConfiguredInputSchemeName(), std::string("wubi"));
    }

    fs::remove_all(unique_root, ec);
}

// 全拼纠错的两个开关必须能在全新安装上落盘（出厂模板没有 [quanpin] 段，首次写入要能创建它），
// 重启（重新 InitImeConfig）后保持；旧的单一 autocorrect 键已废弃，即使配置文件里还留着它、
// 甚至只有它，纠错也必须保持默认关闭（R2：废弃不迁移）。
TEST_CASE(quanpin_autocorrect_keys_persist_and_legacy_key_stays_ignored)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = test::TempRoot() / (L"msime-纠错配置测试-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    fs::create_directories(data_dir, ec);
    REQUIRE(!ec);
    // 出厂模板没有 [quanpin] 段：这正是全新安装后第一次开开关的真实起点。
    fs::copy_file(MSIME_DEFAULT_CONFIG_PATH, data_dir / L"config.default.toml", fs::copy_options::overwrite_existing,
                  ec);
    REQUIRE(!ec);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE(fs::exists(data_dir / L"config.toml"));
        // 纠错标记默认显示。
        REQUIRE(GetConfiguredQuanpinAutocorrectMarker());

        // 缺失段上的首次写入不能失败；重读磁盘后各开关独立保持。
        REQUIRE(SetConfiguredBool(BoolConfig::AutocorrectTransposition, true));
        REQUIRE(SetConfiguredBool(BoolConfig::AutocorrectNeighbor, false));
        REQUIRE(SetConfiguredBool(BoolConfig::AutocorrectMarker, false));
        InitImeConfig();
        REQUIRE(GetConfiguredQuanpinAutocorrectTransposition());
        REQUIRE(!GetConfiguredQuanpinAutocorrectNeighbor());
        REQUIRE(!GetConfiguredQuanpinAutocorrectMarker());

        // 旧键（哪怕显式 true）不得再影响纠错状态：清掉新键、只留旧键后重读，两者都必须默认关。
        auto config_text = std::string("[quanpin]\nautocorrect = true\n");
        {
            std::ofstream config(data_dir / L"config.toml", std::ios::binary | std::ios::trunc);
            REQUIRE(static_cast<bool>(config));
            config.write(config_text.data(), static_cast<std::streamsize>(config_text.size()));
        }
        InitImeConfig();
        REQUIRE(!GetConfiguredQuanpinAutocorrectTransposition());
        REQUIRE(!GetConfiguredQuanpinAutocorrectNeighbor());
        // 缺少 autocorrect_marker 键时回到默认显示。
        REQUIRE(GetConfiguredQuanpinAutocorrectMarker());
    }

    fs::remove_all(unique_root, ec);
}

// 四个纠错开关各自落盘、各自跨 InitImeConfig 存活。老配置只有两个 legacy 键时，
// 漏字 / 多字两个新键按关闭处理（升级策略：不继承、默认关）。
TEST_CASE(quanpin_autocorrect_deletion_and_insertion_keys_persist_independently)
{
    namespace fs = std::filesystem;
    const fs::path unique_root =
        test::TempRoot() / (L"msime-纠错拆分开关测试-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    fs::create_directories(data_dir, ec);
    REQUIRE(!ec);
    fs::copy_file(MSIME_DEFAULT_CONFIG_PATH, data_dir / L"config.default.toml", fs::copy_options::overwrite_existing,
                  ec);
    REQUIRE(!ec);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE(fs::exists(data_dir / L"config.toml"));
        // 四个开关出厂全关。
        REQUIRE(!GetConfiguredQuanpinAutocorrectTransposition());
        REQUIRE(!GetConfiguredQuanpinAutocorrectNeighbor());
        REQUIRE(!GetConfiguredQuanpinAutocorrectDeletion());
        REQUIRE(!GetConfiguredQuanpinAutocorrectInsertion());

        // 落盘写入在本机沙箱里可能被拒绝（拒绝的是「替换已存在文件」那一步），与其它
        // SetConfigured* 用例同类。写入失败时跳过 reload 断言，写入成功时四个键必须各自保持。
        const bool wrote = SetConfiguredBool(BoolConfig::AutocorrectDeletion, true) &&
                           SetConfiguredBool(BoolConfig::AutocorrectInsertion, true);
        if (wrote)
        {
            InitImeConfig();
            REQUIRE(!GetConfiguredQuanpinAutocorrectTransposition());
            REQUIRE(!GetConfiguredQuanpinAutocorrectNeighbor());
            REQUIRE(GetConfiguredQuanpinAutocorrectDeletion());
            REQUIRE(GetConfiguredQuanpinAutocorrectInsertion());

            // 反向：关掉其中一个，另一个不受影响。
            if (SetConfiguredBool(BoolConfig::AutocorrectDeletion, false))
            {
                InitImeConfig();
                REQUIRE(!GetConfiguredQuanpinAutocorrectDeletion());
                REQUIRE(GetConfiguredQuanpinAutocorrectInsertion());
            }
        }

        // 落盘 / 重读的等价覆盖不依赖 SetConfigured*：直接写四键组合再 InitImeConfig，
        // 证明四个键各自被读到、互不联动。这一段在本机沙箱下始终可跑。
        {
            const std::string four_keys = std::string("[quanpin]\nautocorrect_transposition = false\n"
                                                      "autocorrect_neighbor = false\n"
                                                      "autocorrect_deletion = true\n"
                                                      "autocorrect_insertion = true\n");
            std::ofstream config(data_dir / L"config.toml", std::ios::binary | std::ios::trunc);
            REQUIRE(static_cast<bool>(config));
            config.write(four_keys.data(), static_cast<std::streamsize>(four_keys.size()));
            config.close();
            InitImeConfig();
            REQUIRE(!GetConfiguredQuanpinAutocorrectTransposition());
            REQUIRE(!GetConfiguredQuanpinAutocorrectNeighbor());
            REQUIRE(GetConfiguredQuanpinAutocorrectDeletion());
            REQUIRE(GetConfiguredQuanpinAutocorrectInsertion());
        }

        // 升级路径：磁盘上只有两个 legacy 键，新键必须回到关闭，且不从 legacy 继承。
        // 这一段只靠直接写文件 + InitImeConfig，不经 SetConfigured*，与沙箱无关。
        const std::string legacy_only =
            std::string("[quanpin]\nautocorrect_transposition = true\nautocorrect_neighbor = true\n");
        {
            std::ofstream config(data_dir / L"config.toml", std::ios::binary | std::ios::trunc);
            REQUIRE(static_cast<bool>(config));
            config.write(legacy_only.data(), static_cast<std::streamsize>(legacy_only.size()));
        }
        InitImeConfig();
        REQUIRE(GetConfiguredQuanpinAutocorrectTransposition());
        REQUIRE(GetConfiguredQuanpinAutocorrectNeighbor());
        REQUIRE(!GetConfiguredQuanpinAutocorrectDeletion());
        REQUIRE(!GetConfiguredQuanpinAutocorrectInsertion());
    }

    fs::remove_all(unique_root, ec);
}

namespace
{
// 与 ime_config_internal.h 的 kFuzzyPinyinRuleKeys 同一映射；这里是钉住它的测试副本。
struct FuzzyRuleKeyFixture
{
    const char *key;
    metasequoia::FuzzyPinyinRule rule;
};
constexpr FuzzyRuleKeyFixture kFuzzyRuleKeyFixtures[] = {
    {"fuzzy_z_zh", metasequoia::FuzzyPinyinRule::Z_ZH},
    {"fuzzy_c_ch", metasequoia::FuzzyPinyinRule::C_CH},
    {"fuzzy_s_sh", metasequoia::FuzzyPinyinRule::S_SH},
    {"fuzzy_n_l", metasequoia::FuzzyPinyinRule::N_L},
    {"fuzzy_f_h", metasequoia::FuzzyPinyinRule::F_H},
    {"fuzzy_r_l", metasequoia::FuzzyPinyinRule::R_L},
    {"fuzzy_an_ang", metasequoia::FuzzyPinyinRule::AN_ANG},
    {"fuzzy_en_eng", metasequoia::FuzzyPinyinRule::EN_ENG},
    {"fuzzy_in_ing", metasequoia::FuzzyPinyinRule::IN_ING},
    {"fuzzy_ian_iang", metasequoia::FuzzyPinyinRule::IAN_IANG},
    {"fuzzy_uan_uang", metasequoia::FuzzyPinyinRule::UAN_UANG},
};
} // namespace

// 模糊音默认值：无配置文件（首次初始化从模板创建）、模板缺键、全显式 false 三种形态下
// 总开关为 false 且 rules 都必须是 0（AC2b/AC3：全新安装与升级用户零行为变化）。
TEST_CASE(fuzzy_pinyin_rules_default_to_all_off)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = test::TempRoot() / (L"msime-模糊音默认测试-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE(fs::exists(data_dir / L"config.toml"));
        REQUIRE(!GetConfiguredFuzzyPinyinEnabled());
        REQUIRE_EQ(GetConfiguredFuzzyPinyinOptions().rules, 0u);
        REQUIRE(ReadText(data_dir / L"config.toml").find("fuzzy_seeded = false") != std::string::npos);

        // 模板缺键：手写一份没有任何 fuzzy 键的配置，重读后仍为关；播种标记同样缺键，
        // 与总开关一样按 value_or(false) 处理。标记没有公开 getter，缺省值用行为兜底：
        // 缺键即出厂态，开总开关必须播种；若有人把缺省改成 true，这次开启会静默跳过
        // 播种，下面的位图与文件断言立刻红。
        WriteText(data_dir / L"config.toml", "[input]\nschema = \"quanpin\"\n");
        InitImeConfig();
        REQUIRE(!GetConfiguredFuzzyPinyinEnabled());
        REQUIRE_EQ(GetConfiguredFuzzyPinyinOptions().rules, 0u);
        REQUIRE(ReadText(data_dir / L"config.toml").find("fuzzy_seeded") == std::string::npos);
        REQUIRE(SetConfiguredFuzzyPinyinEnabled(true));
        REQUIRE_EQ(GetConfiguredFuzzyPinyinOptions().rules, 0x7ffu);
        {
            const std::string text = ReadText(data_dir / L"config.toml");
            REQUIRE(text.find("fuzzy_seeded = true") != std::string::npos);
            for (const auto &fixture : kFuzzyRuleKeyFixtures)
                REQUIRE(text.find(std::string(fixture.key) + " = true") != std::string::npos);
        }

        // 全部显式 false（含播种标记共 13 键）：与默认逐位一致。
        std::string explicit_false = "[input]\nschema = \"quanpin\"\nfuzzy_pinyin = false\nfuzzy_seeded = false\n";
        for (const auto &fixture : kFuzzyRuleKeyFixtures)
            explicit_false += std::string(fixture.key) + " = false\n";
        WriteText(data_dir / L"config.toml", explicit_false);
        InitImeConfig();
        REQUIRE(!GetConfiguredFuzzyPinyinEnabled());
        REQUIRE_EQ(GetConfiguredFuzzyPinyinOptions().rules, 0u);
    }

    fs::remove_all(unique_root, ec);
}

// 逐键开：对应位翻转、其余位不动；全开合成 0x7ff；重启后保持；未知键拒绝且不碰位图。
// 全程断言不门控视图、不碰总开关：首次开总开关会触发播种把位图整个置满，混进来会破坏
// 「逐键增量」的语义；总开关门控与首次播种各有专门用例。
TEST_CASE(fuzzy_pinyin_rule_keys_round_trip)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = test::TempRoot() / (L"msime-模糊音往返测试-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules, 0u);

        std::uint32_t expected = 0;
        for (const auto &fixture : kFuzzyRuleKeyFixtures)
        {
            REQUIRE(SetConfiguredFuzzyPinyinRule(fixture.key, true));
            expected |= static_cast<std::uint32_t>(fixture.rule);
            REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules, expected);
        }
        REQUIRE_EQ(expected, 0x7ffu); // 11 条规则全开

        InitImeConfig();
        REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules, 0x7ffu);

        for (const auto &fixture : kFuzzyRuleKeyFixtures)
        {
            REQUIRE(SetConfiguredFuzzyPinyinRule(fixture.key, false));
            expected &= ~static_cast<std::uint32_t>(fixture.rule);
            REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules, expected);
        }

        // 未知键（拼写错误、别的段的键）不得落盘，也不得碰位图。
        REQUIRE(!SetConfiguredFuzzyPinyinRule("fuzzy_zh_z", true));
        REQUIRE(!SetConfiguredFuzzyPinyinRule("autocorrect_transposition", true));
        REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules, 0u);
    }

    fs::remove_all(unique_root, ec);
}

// 总开关门控只在聚合 getter：关 → 全零、规则位缓存保留；开 → 位图立即恢复（AC2b）。
// 规则位走真实用户路径建立：出厂首次启用播种全开，再修剪成子集。
TEST_CASE(fuzzy_pinyin_master_switch_gates_aggregate_only)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = test::TempRoot() / (L"msime-模糊音门控测试-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE(SetConfiguredFuzzyPinyinEnabled(true)); // 首次启用：播种全部规则
        REQUIRE_EQ(GetConfiguredFuzzyPinyinOptions().rules, 0x7ffu);

        // 修剪为子集，之后的翻动不得动它。
        REQUIRE(SetConfiguredFuzzyPinyinRule("fuzzy_c_ch", false));
        REQUIRE(SetConfiguredFuzzyPinyinRule("fuzzy_n_l", false));
        const std::uint32_t pruned = 0x7ffu & ~static_cast<std::uint32_t>(metasequoia::FuzzyPinyinRule::C_CH) &
                                     ~static_cast<std::uint32_t>(metasequoia::FuzzyPinyinRule::N_L);
        REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules, pruned);

        // 关总开关：会话拿到的 options 全零，规则位缓存保留。
        REQUIRE(SetConfiguredFuzzyPinyinEnabled(false));
        REQUIRE_EQ(GetConfiguredFuzzyPinyinOptions().rules, 0u);
        REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules, pruned);

        // 重开：既有选择立即生效（标记已置位，不重播种）；翻动不破坏规则位。
        REQUIRE(SetConfiguredFuzzyPinyinEnabled(true));
        REQUIRE_EQ(GetConfiguredFuzzyPinyinOptions().rules, pruned);
        REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules, pruned);

        // 收尾归零。
        REQUIRE(SetConfiguredFuzzyPinyinEnabled(false));
        for (const auto &fixture : kFuzzyRuleKeyFixtures)
            REQUIRE(SetConfiguredFuzzyPinyinRule(fixture.key, false));
        REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules, 0u);
    }

    fs::remove_all(unique_root, ec);
}

// 首次启用播种（AC2c）：出厂态开总开关 → 11 规则键全 true + 播种标记 true + 位图 0x7ff；
// 修剪为子集后反复开关总开关，规则键逐键不变、重启保持；用户故意全部取消后位图归零，
// 再开总开关也不得重播种——这正是需要持久化标记而不是拿「位图全零」当首次信号的原因。
TEST_CASE(fuzzy_pinyin_first_enable_seeds_rules_once)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = test::TempRoot() / (L"msime-模糊音播种测试-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE(!GetConfiguredFuzzyPinyinEnabled());

        // 出厂态首次启用：一次批量写 13 键，内存位图置满、标记置位。
        REQUIRE(SetConfiguredFuzzyPinyinEnabled(true));
        REQUIRE_EQ(GetConfiguredFuzzyPinyinOptions().rules, 0x7ffu);
        REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules, 0x7ffu);
        {
            const std::string text = ReadText(data_dir / L"config.toml");
            REQUIRE(text.find("fuzzy_pinyin = true") != std::string::npos);
            REQUIRE(text.find("fuzzy_seeded = true") != std::string::npos);
            for (const auto &fixture : kFuzzyRuleKeyFixtures)
                REQUIRE(text.find(std::string(fixture.key) + " = true") != std::string::npos);
        }

        // 重启：播种结果与标记都保持。
        InitImeConfig();
        REQUIRE(GetConfiguredFuzzyPinyinEnabled());
        REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules, 0x7ffu);

        // 修剪为子集：只留 z/zh 和 an/ang。
        constexpr std::uint32_t kPruned = static_cast<std::uint32_t>(metasequoia::FuzzyPinyinRule::Z_ZH) |
                                          static_cast<std::uint32_t>(metasequoia::FuzzyPinyinRule::AN_ANG);
        for (const auto &fixture : kFuzzyRuleKeyFixtures)
        {
            const bool want = (static_cast<std::uint32_t>(fixture.rule) & kPruned) != 0;
            REQUIRE(SetConfiguredFuzzyPinyinRule(fixture.key, want));
        }
        REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules, kPruned);

        // 反复开关总开关：规则键逐键不变，重开不重播种。
        for (int round = 0; round < 3; ++round)
        {
            REQUIRE(SetConfiguredFuzzyPinyinEnabled(false));
            REQUIRE_EQ(GetConfiguredFuzzyPinyinOptions().rules, 0u);
            REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules, kPruned);
            REQUIRE(SetConfiguredFuzzyPinyinEnabled(true));
            REQUIRE_EQ(GetConfiguredFuzzyPinyinOptions().rules, kPruned);
            REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules, kPruned);
        }

        // 重启保持：修剪过的选择跨进程存活。
        InitImeConfig();
        REQUIRE(GetConfiguredFuzzyPinyinEnabled());
        REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules, kPruned);

        // 用户故意全部取消勾选：位图归零后再开总开关，不得重新播种——标记是唯一的首次信号。
        for (const auto &fixture : kFuzzyRuleKeyFixtures)
            REQUIRE(SetConfiguredFuzzyPinyinRule(fixture.key, false));
        REQUIRE(SetConfiguredFuzzyPinyinEnabled(false));
        REQUIRE(SetConfiguredFuzzyPinyinEnabled(true));
        REQUIRE_EQ(GetConfiguredFuzzyPinyinOptions().rules, 0u);
        REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules, 0u);
        {
            const std::string text = ReadText(data_dir / L"config.toml");
            REQUIRE(text.find("fuzzy_seeded = true") != std::string::npos);
            for (const auto &fixture : kFuzzyRuleKeyFixtures)
                REQUIRE(text.find(std::string(fixture.key) + " = false") != std::string::npos);
        }

        // 收尾归零，不留脏状态给进程内后续用例。
        REQUIRE(SetConfiguredFuzzyPinyinEnabled(false));
        REQUIRE(!GetConfiguredFuzzyPinyinEnabled());
    }

    fs::remove_all(unique_root, ec);
}

// 模糊音正确拼写提示：模板默认开启、关闭后落盘并跨重读保持；旧配置缺键时按默认开启处理。
TEST_CASE(fuzzy_pinyin_hint_defaults_on_and_round_trips)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = test::TempRoot() / (L"msime-模糊音提示测试-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE(ReadText(data_dir / L"config.toml").find("fuzzy_pinyin_hint = true") != std::string::npos);
        REQUIRE(GetConfiguredBool(BoolConfig::FuzzyPinyinHint));

        REQUIRE(SetConfiguredBool(BoolConfig::FuzzyPinyinHint, false));
        REQUIRE(!GetConfiguredBool(BoolConfig::FuzzyPinyinHint));
        REQUIRE(ReadText(data_dir / L"config.toml").find("fuzzy_pinyin_hint = false") != std::string::npos);
        InitImeConfig();
        REQUIRE(!GetConfiguredBool(BoolConfig::FuzzyPinyinHint));

        // 旧配置缺键：回落到默认开启，升级用户保持现有表现。
        WriteText(data_dir / L"config.toml", "[input]\nschema = \"quanpin\"\n");
        InitImeConfig();
        REQUIRE(GetConfiguredBool(BoolConfig::FuzzyPinyinHint));
    }

    fs::remove_all(unique_root, ec);
}

// 智能标点的五个键：默认值三形态（无文件 / 模板缺键 / 出厂模板）、逐键往返、重读保持。
// 默认组合是「全部关闭」：整个智能标点家族需要用户显式开启，升级用户不改配置保持零回归。
TEST_CASE(smart_punctuation_conversion_keys_default_and_round_trip)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = test::TempRoot() / (L"msime-智能标点测试-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);

    // 无文件形态：配置目录里既没有 config.toml 也没有模板，InitImeConfig 读不到文件，
    // 全局量保持静态默认——五个键全部为关，不依赖任何模板内容。
    {
        ScopedConfigLocation local_app_data_env(local_app_data);
        InitImeConfig();
        REQUIRE(!GetConfiguredSmartPunctuationEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationSpaceConvertEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationDirectDigitEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationDirectLetterEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationRepeatToChineseEnabled());
    }

    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        // 出厂模板形态：五个键都从模板读出，缺键时 value_or 与模板一致（全关）。
        InitImeConfig();
        REQUIRE(!GetConfiguredSmartPunctuationEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationSpaceConvertEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationDirectDigitEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationDirectLetterEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationRepeatToChineseEnabled());

        // 模板缺键：手写一份没有任何 smart_punctuation_* 键的配置，重读回落到默认值（全关）。
        WriteText(data_dir / L"config.toml", "[input]\nschema = \"quanpin\"\n");
        InitImeConfig();
        REQUIRE(!GetConfiguredSmartPunctuationEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationSpaceConvertEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationDirectDigitEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationDirectLetterEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationRepeatToChineseEnabled());

        // 逐键往返：只翻目标键，另外两个直出键与相邻键不被动。
        REQUIRE(SetConfiguredBool(BoolConfig::SmartPunctuationSpaceConvert, true));
        REQUIRE(GetConfiguredSmartPunctuationSpaceConvertEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationDirectDigitEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationDirectLetterEnabled());
        REQUIRE(SetConfiguredBool(BoolConfig::SmartPunctuationDirectDigit, true));
        REQUIRE(GetConfiguredSmartPunctuationDirectDigitEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationDirectLetterEnabled());
        REQUIRE(SetConfiguredBool(BoolConfig::SmartPunctuationDirectLetter, true));
        REQUIRE(GetConfiguredSmartPunctuationDirectLetterEnabled());
        REQUIRE(GetConfiguredSmartPunctuationSpaceConvertEnabled());

        // 重读保持：三个键都真实落盘且跨 InitImeConfig 存活。
        InitImeConfig();
        REQUIRE(GetConfiguredSmartPunctuationSpaceConvertEnabled());
        REQUIRE(GetConfiguredSmartPunctuationDirectDigitEnabled());
        REQUIRE(GetConfiguredSmartPunctuationDirectLetterEnabled());
        {
            const std::string text = ReadText(data_dir / L"config.toml");
            REQUIRE(text.find("smart_punctuation_space_convert = true") != std::string::npos);
            REQUIRE(text.find("smart_punctuation_direct_digit = true") != std::string::npos);
            REQUIRE(text.find("smart_punctuation_direct_letter = true") != std::string::npos);
        }

        // 显式切换回默认：逐键可逆，总开关与撤销键不动（默认全关）。
        REQUIRE(SetConfiguredBool(BoolConfig::SmartPunctuationSpaceConvert, false));
        REQUIRE(SetConfiguredBool(BoolConfig::SmartPunctuationDirectDigit, false));
        REQUIRE(SetConfiguredBool(BoolConfig::SmartPunctuationDirectLetter, false));
        REQUIRE(!GetConfiguredSmartPunctuationSpaceConvertEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationDirectDigitEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationDirectLetterEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationEnabled());
        REQUIRE(!GetConfiguredSmartPunctuationRepeatToChineseEnabled());
    }

    fs::remove_all(unique_root, ec);
}

// 出厂模板（安装包真正分发的那份）必须携带五个键：模板缺键会在升级合并时被静默丢弃，
// 用户改过的值下次升级消失且无任何报错。默认全部关闭，整个智能标点家族需要显式开启。
TEST_CASE(shipped_template_carries_smart_punctuation_conversion_keys)
{
    std::ifstream input(MSIME_DEFAULT_CONFIG_PATH, std::ios::binary);
    REQUIRE(static_cast<bool>(input));
    const std::string installed((std::istreambuf_iterator<char>(input)), {});
    const auto parsed = toml::parse(installed);
    REQUIRE(!parsed["input"]["smart_punctuation"].value_or(true));
    REQUIRE(!parsed["input"]["smart_punctuation_space_convert"].value_or(true));
    REQUIRE(!parsed["input"]["smart_punctuation_direct_digit"].value_or(true));
    REQUIRE(!parsed["input"]["smart_punctuation_direct_letter"].value_or(true));
    REQUIRE(!parsed["input"]["smart_punctuation_repeat_to_chinese"].value_or(true));
}

// 中英文数字间自动加空格：默认关（显式开启），模板缺键回落默认，逐键往返落盘，
// 出厂模板（安装包分发的那份）必须携带这个键，否则升级合并会静默丢弃用户改过的值。
TEST_CASE(chinese_ascii_spacing_default_round_trip_and_template)
{
    namespace fs = std::filesystem;
    const fs::path unique_root =
        test::TempRoot() / (L"msime-中英文加空格测试-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);
        InitImeConfig();
        REQUIRE(!GetConfiguredChineseAsciiSpacing());

        SeedTemplate(data_dir);
        InitImeConfig();
        REQUIRE(!GetConfiguredChineseAsciiSpacing());

        WriteText(data_dir / L"config.toml", "[input]\nschema = \"quanpin\"\n");
        InitImeConfig();
        REQUIRE(!GetConfiguredChineseAsciiSpacing());

        REQUIRE(SetConfiguredBool(BoolConfig::ChineseAsciiSpacing, true));
        REQUIRE(GetConfiguredChineseAsciiSpacing());
        InitImeConfig();
        REQUIRE(GetConfiguredChineseAsciiSpacing());
        REQUIRE(ReadText(data_dir / L"config.toml").find("chinese_ascii_spacing = true") != std::string::npos);

        REQUIRE(SetConfiguredBool(BoolConfig::ChineseAsciiSpacing, false));
        REQUIRE(!GetConfiguredChineseAsciiSpacing());

        // 词条内部也加空格：独立的键，同样默认关、往返落盘。
        REQUIRE(!GetConfiguredChineseAsciiSpacingWithinWord());
        REQUIRE(SetConfiguredBool(BoolConfig::ChineseAsciiSpacingWithinWord, true));
        InitImeConfig();
        REQUIRE(GetConfiguredChineseAsciiSpacingWithinWord());
        REQUIRE(ReadText(data_dir / L"config.toml").find("chinese_ascii_spacing_within_word = true") !=
                std::string::npos);
        REQUIRE(SetConfiguredBool(BoolConfig::ChineseAsciiSpacingWithinWord, false));
        REQUIRE(!GetConfiguredChineseAsciiSpacingWithinWord());

        // 发给 TSF 的开关只跟主开关走。
        REQUIRE(FormatChineseAsciiSpacingWorkerPayload() == L"0");
        REQUIRE(SetConfiguredBool(BoolConfig::ChineseAsciiSpacing, true));
        REQUIRE(FormatChineseAsciiSpacingWorkerPayload() == L"1");
        REQUIRE(SetConfiguredBool(BoolConfig::ChineseAsciiSpacing, false));
    }

    fs::remove_all(unique_root, ec);

    std::ifstream input(MSIME_DEFAULT_CONFIG_PATH, std::ios::binary);
    REQUIRE(static_cast<bool>(input));
    const std::string installed((std::istreambuf_iterator<char>(input)), {});
    const auto parsed = toml::parse(installed);
    REQUIRE(!parsed["input"]["chinese_ascii_spacing"].value_or(true));
    REQUIRE(!parsed["input"]["chinese_ascii_spacing_within_word"].value_or(true));
}

// 二三候选键：三组默认都关、可以同时开、往返落盘；发给 TSF 的载荷按方案算（全拼的单引号要另开，日语和注音一律关）；
// 出厂模板必须带着这些键，否则升级合并会静默丢弃用户改过的值。
TEST_CASE(second_third_candidate_keys_default_round_trip_payload_and_template)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = test::TempRoot() / (L"msime-二三候选键测试-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);
        InitImeConfig();
        REQUIRE(!GetConfiguredSecondThirdSemicolonQuote());
        REQUIRE(!GetConfiguredBool(BoolConfig::SecondThirdShift));
        REQUIRE(!GetConfiguredBool(BoolConfig::SecondThirdCtrl));
        REQUIRE(!GetConfiguredBool(BoolConfig::QuanpinQuoteSelectsThird));
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"0");

        SeedTemplate(data_dir);
        InitImeConfig();
        REQUIRE(!GetConfiguredSecondThirdSemicolonQuote());
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"0");

        WriteText(data_dir / L"config.toml", "[input]\nschema = \"quanpin\"\n");
        InitImeConfig();

        // 全拼：分号选第二，单引号仍是隔音符，另开开关后才选第三。
        REQUIRE(SetConfiguredSecondThirdSemicolonQuote(true));
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"1");
        REQUIRE(SetConfiguredBool(BoolConfig::QuanpinQuoteSelectsThird, true));
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"3");

        // 多选：三组同时开，载荷是各位之和；关掉其中一组只去掉那一组。
        REQUIRE(SetConfiguredBool(BoolConfig::SecondThirdShift, true));
        REQUIRE(SetConfiguredBool(BoolConfig::SecondThirdCtrl, true));
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"?");
        InitImeConfig();
        REQUIRE(GetConfiguredSecondThirdSemicolonQuote());
        REQUIRE(GetConfiguredBool(BoolConfig::SecondThirdShift));
        REQUIRE(GetConfiguredBool(BoolConfig::SecondThirdCtrl));
        REQUIRE(GetConfiguredBool(BoolConfig::QuanpinQuoteSelectsThird));
        const std::string saved = ReadText(data_dir / L"config.toml");
        REQUIRE(saved.find("second_third_semicolon_quote = true") != std::string::npos);
        REQUIRE(saved.find("second_third_shift = true") != std::string::npos);
        REQUIRE(saved.find("second_third_ctrl = true") != std::string::npos);
        REQUIRE(saved.find("quanpin_quote_selects_third = true") != std::string::npos);

        REQUIRE(SetConfiguredBool(BoolConfig::QuanpinQuoteSelectsThird, false));
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"=");
        REQUIRE(SetConfiguredSecondThirdSemicolonQuote(false));
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"<");
        REQUIRE(SetConfiguredBool(BoolConfig::SecondThirdShift, false));
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"8");
        REQUIRE(SetConfiguredBool(BoolConfig::SecondThirdShift, true));
        REQUIRE(SetConfiguredBool(BoolConfig::SecondThirdCtrl, false));
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"4");
        REQUIRE(SetConfiguredBool(BoolConfig::SecondThirdShift, false));
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"0");

        // 双拼、五笔的单引号不是隔音符，分号单引号两个都生效，也能和 Shift 一起开。
        WriteText(data_dir / L"config.toml",
                  "[input]\nschema = \"shuangpin\"\nsecond_third_semicolon_quote = true\nsecond_third_shift = true\n");
        InitImeConfig();
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"7");
        WriteText(data_dir / L"config.toml", "[input]\nschema = \"wubi\"\nsecond_third_semicolon_quote = true\n");
        InitImeConfig();
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"3");

        // 注音有自己的选字表；日语模式有自己的候选键：都不发。
        WriteText(data_dir / L"config.toml",
                  "[input]\nschema = \"zhuyin\"\nsecond_third_shift = true\nsecond_third_ctrl = true\n");
        InitImeConfig();
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"0");
        WriteText(data_dir / L"config.toml", "[input]\nmode = \"japanese\"\nschema = \"quanpin\"\n"
                                             "second_third_semicolon_quote = true\nsecond_third_ctrl = true\n");
        InitImeConfig();
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"0");
    }

    fs::remove_all(unique_root, ec);

    std::ifstream input(MSIME_DEFAULT_CONFIG_PATH, std::ios::binary);
    REQUIRE(static_cast<bool>(input));
    const std::string installed((std::istreambuf_iterator<char>(input)), {});
    const auto parsed = toml::parse(installed);
    REQUIRE(!parsed["input"]["second_third_semicolon_quote"].value_or(true));
    REQUIRE(!parsed["input"]["second_third_shift"].value_or(true));
    REQUIRE(!parsed["input"]["second_third_ctrl"].value_or(true));
    REQUIRE(!parsed["input"]["quanpin_quote_selects_third"].value_or(true));
}

// 「; 与 '」与分号辅助码引导键互斥：只在分号真的是生效的引导键时才算冲突；后改的一方赢；手改配置两边都开时
// 双拼下分号归引导键。
TEST_CASE(second_third_semicolon_excludes_semicolon_helpcode_leader)
{
    namespace fs = std::filesystem;
    const fs::path unique_root =
        test::TempRoot() / (L"msime-二三候选分号互斥测试-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);
        InitImeConfig();
        // 双拼，末尾辅助码紧跟式（默认）：分号勾着末尾引导键但不生效，不算冲突，两边都留着。
        WriteText(data_dir / L"config.toml", "[input]\nschema = \"shuangpin\"\n[helpcode]\nshuangpin_helpcode = true\n"
                                             "shuangpin_helpcode_direct = true\n"
                                             "shuangpin_helpcode_trigger_semicolon = true\n");
        InitImeConfig();
        REQUIRE(!IsConfiguredSemicolonHelpcodeLeaderInUse());
        REQUIRE(SetConfiguredSecondThirdSemicolonQuote(true));
        REQUIRE(GetConfiguredShuangpinHelpcodeTriggerSemicolon());
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"3");

        // 末尾辅助码切成引导键式，分号成了生效的引导键：「; 与 '」被取消。
        REQUIRE(SetConfiguredShuangpinHelpcodeDirect(false));
        REQUIRE(IsConfiguredSemicolonHelpcodeLeaderInUse());
        REQUIRE(!GetConfiguredSecondThirdSemicolonQuote());
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"0");

        // 反过来勾上「; 与 '」：撤下分号引导键，哪怕它是末尾唯一的引导键。
        REQUIRE(SetConfiguredSecondThirdSemicolonQuote(true));
        REQUIRE(!GetConfiguredShuangpinHelpcodeTriggerSemicolon());
        REQUIRE(!IsConfiguredSemicolonHelpcodeLeaderInUse());
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"3");
        InitImeConfig();
        REQUIRE(GetConfiguredSecondThirdSemicolonQuote());
        REQUIRE(!GetConfiguredShuangpinHelpcodeTriggerSemicolon());

        // 把分号重新分给末尾引导键：又轮到「; 与 '」让位；反引号不受影响。
        REQUIRE(SetConfiguredShuangpinHelpcodeTriggerBacktick(true));
        REQUIRE(GetConfiguredSecondThirdSemicolonQuote());
        REQUIRE(SetConfiguredShuangpinHelpcodeTriggerSemicolon(true));
        REQUIRE(!GetConfiguredSecondThirdSemicolonQuote());

        // 句中引导键式：分号分给句中一侧同样互斥，勾「; 与 '」只撤句中那一边。
        REQUIRE(SetConfiguredShuangpinHelpcodeDirect(true));
        REQUIRE(SetConfiguredSecondThirdSemicolonQuote(true));
        REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeEnabled(true));
        REQUIRE(GetConfiguredSecondThirdSemicolonQuote());
        REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeSemicolon(true));
        REQUIRE(!GetConfiguredSecondThirdSemicolonQuote());
        REQUIRE(SetConfiguredSecondThirdSemicolonQuote(true));
        REQUIRE(!GetConfiguredShuangpinMidSentenceHelpcodeSemicolon());

        // 手改配置两边都开：双拼下分号归引导键，单引号照旧；全拼不受双拼辅助码影响。
        WriteText(data_dir / L"config.toml",
                  "[input]\nschema = \"shuangpin\"\nsecond_third_semicolon_quote = true\n[helpcode]\n"
                  "shuangpin_helpcode = true\nshuangpin_helpcode_direct = false\n"
                  "shuangpin_helpcode_trigger_semicolon = true\n");
        InitImeConfig();
        REQUIRE(GetConfiguredSecondThirdSemicolonQuote());
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"2");
        WriteText(data_dir / L"config.toml",
                  "[input]\nschema = \"wubi\"\nsecond_third_semicolon_quote = true\n[helpcode]\n"
                  "shuangpin_helpcode = true\nshuangpin_helpcode_direct = false\n"
                  "shuangpin_helpcode_trigger_semicolon = true\n");
        InitImeConfig();
        REQUIRE(FormatCandidateSelectKeysWorkerPayload() == L"3");
    }

    fs::remove_all(unique_root, ec);
}

// 顿号自定义：\ 和 / 默认都出顿号，至少留一个（setter 拒绝关掉最后一个，手改成两个都关时按默认读），
// 往返落盘，出厂模板带着两个键。
TEST_CASE(enumeration_comma_keys_default_and_keep_at_least_one)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = test::TempRoot() / (L"msime-顿号键测试-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);

    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE(GetConfiguredEnumerationCommaBackslashEnabled());
        REQUIRE(GetConfiguredEnumerationCommaSlashEnabled());
        REQUIRE(FormatEnumerationCommaWorkerPayload() == L"3");

        REQUIRE(SetConfiguredEnumerationCommaSlashEnabled(false));
        REQUIRE(FormatEnumerationCommaWorkerPayload() == L"1");
        // 只剩 \ 时关不掉它。
        REQUIRE(!SetConfiguredEnumerationCommaBackslashEnabled(false));
        REQUIRE(GetConfiguredEnumerationCommaBackslashEnabled());

        InitImeConfig();
        REQUIRE(GetConfiguredEnumerationCommaBackslashEnabled());
        REQUIRE(!GetConfiguredEnumerationCommaSlashEnabled());
        REQUIRE(ReadText(data_dir / L"config.toml").find("enumeration_comma_slash = false") != std::string::npos);

        REQUIRE(SetConfiguredEnumerationCommaSlashEnabled(true));
        REQUIRE(SetConfiguredEnumerationCommaBackslashEnabled(false));
        REQUIRE(FormatEnumerationCommaWorkerPayload() == L"2");

        // 手改成两个都关：按默认（两个都开）读。
        WriteText(data_dir / L"config.toml",
                  "[input]\nenumeration_comma_backslash = false\nenumeration_comma_slash = false\n");
        InitImeConfig();
        REQUIRE(GetConfiguredEnumerationCommaBackslashEnabled());
        REQUIRE(GetConfiguredEnumerationCommaSlashEnabled());
    }

    fs::remove_all(unique_root, ec);

    std::ifstream input(MSIME_DEFAULT_CONFIG_PATH, std::ios::binary);
    REQUIRE(static_cast<bool>(input));
    const std::string installed((std::istreambuf_iterator<char>(input)), {});
    const auto parsed = toml::parse(installed);
    REQUIRE(parsed["input"]["enumeration_comma_backslash"].value_or(false));
    REQUIRE(parsed["input"]["enumeration_comma_slash"].value_or(false));
}

// 统计总开关：默认关闭（无文件 / 出厂模板 / 模板缺段三形态），能落盘并在重读后保持。
// 出厂模板若不给 [statistics] 段，首次打开开关也必须成功——setter 不能假设段存在，
// 否则设置页会报「保存失败」（先例：全拼纠错的 [quanpin] 段）。
TEST_CASE(statistics_enabled_defaults_off_and_round_trips)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = test::TempRoot() / (L"msime-统计开关测试-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);

    // 无文件形态：配置目录里什么都没有，全局量保持静态默认 false。
    {
        ScopedConfigLocation local_app_data_env(local_app_data);
        InitImeConfig();
        REQUIRE(!GetConfiguredStatisticsEnabled());
    }

    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        // 出厂模板形态：键存在且为 false。
        InitImeConfig();
        REQUIRE(!GetConfiguredStatisticsEnabled());

        // 缺段写入：手写一份没有 [statistics] 的配置，首次打开开关必须自己把段补出来。
        WriteText(data_dir / L"config.toml", "[input]\nschema = \"quanpin\"\n");
        REQUIRE(SetConfiguredBool(BoolConfig::StatisticsEnabled, true));
        REQUIRE(GetConfiguredStatisticsEnabled());
        {
            const std::string text = ReadText(data_dir / L"config.toml");
            REQUIRE(text.find("[statistics]") != std::string::npos);
            REQUIRE(text.find("enabled = true") != std::string::npos);
        }

        // 缺键回落：抹掉段后重读，模板缺键时默认必须是 false。
        WriteText(data_dir / L"config.toml", "[input]\nschema = \"quanpin\"\n");
        InitImeConfig();
        REQUIRE(!GetConfiguredStatisticsEnabled());

        // 重读保持：开关真实落盘、跨 InitImeConfig 存活，关闭同样可逆。
        REQUIRE(SetConfiguredBool(BoolConfig::StatisticsEnabled, true));
        InitImeConfig();
        REQUIRE(GetConfiguredStatisticsEnabled());
        REQUIRE(SetConfiguredBool(BoolConfig::StatisticsEnabled, false));
        REQUIRE(!GetConfiguredStatisticsEnabled());
        InitImeConfig();
        REQUIRE(!GetConfiguredStatisticsEnabled());
        {
            const std::string text = ReadText(data_dir / L"config.toml");
            REQUIRE(text.find("enabled = false") != std::string::npos);
        }
    }

    fs::remove_all(unique_root, ec);
}

// 出厂模板（安装包真正分发的那份）必须携带 statistics.enabled 且默认 false；缺键会在
// 升级合并时被静默丢弃，用户改过的值下次升级消失且无任何报错。
TEST_CASE(shipped_template_carries_statistics_switch)
{
    std::ifstream input(MSIME_DEFAULT_CONFIG_PATH, std::ios::binary);
    REQUIRE(static_cast<bool>(input));
    const std::string installed((std::istreambuf_iterator<char>(input)), {});
    const auto parsed = toml::parse(installed);
    REQUIRE(!parsed["statistics"]["enabled"].value_or(true));
    REQUIRE_EQ(parsed["statistics"]["retention"].value_or(std::string()), std::string("forever"));
}

// 统计保留策略：默认 forever（无文件 / 出厂模板 / 缺键 / 非法值四种形态），
// 合法值能落盘并在重读后保持，非法 setter 被拒绝且不污染文件。
TEST_CASE(statistics_retention_defaults_forever_and_round_trips)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot();
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);

    // 无文件形态：全局量保持静态默认 forever。
    {
        ScopedConfigLocation local_app_data_env(local_app_data);
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredStatisticsRetention(), std::string("forever"));
    }

    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        // 出厂模板形态：显式携带 forever。
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredStatisticsRetention(), std::string("forever"));

        // 缺键形态：手写一份没有 retention 的配置 → forever。
        WriteText(data_dir / L"config.toml", "[statistics]\nenabled = true\n");
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredStatisticsRetention(), std::string("forever"));

        // 非法值形态：手写坏值 → forever。坏配置绝不能触发自动清理误删数据。
        WriteText(data_dir / L"config.toml", "[statistics]\nretention = \"2d\"\n");
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredStatisticsRetention(), std::string("forever"));

        // setter 拒绝非法枚举：不写文件、内存值不动。
        const std::string before_invalid_set = ReadText(data_dir / L"config.toml");
        REQUIRE(!SetConfiguredStatisticsRetention("2d"));
        REQUIRE_EQ(GetConfiguredStatisticsRetention(), std::string("forever"));
        REQUIRE_EQ(ReadText(data_dir / L"config.toml"), before_invalid_set);

        // 逐值落盘重读：每个合法枚举都能往返。
        for (const char *value : {"30d", "90d", "180d", "365d", "forever"})
        {
            REQUIRE(SetConfiguredStatisticsRetention(value));
            REQUIRE_EQ(GetConfiguredStatisticsRetention(), std::string(value));
            InitImeConfig();
            REQUIRE_EQ(GetConfiguredStatisticsRetention(), std::string(value));
        }

        // 缺段写入：段不存在时 setter 必须自己补出 [statistics]。
        WriteText(data_dir / L"config.toml", "[input]\nschema = \"quanpin\"\n");
        REQUIRE(SetConfiguredStatisticsRetention("90d"));
        {
            const std::string text = ReadText(data_dir / L"config.toml");
            REQUIRE(text.find("[statistics]") != std::string::npos);
            REQUIRE(text.find("retention = \"90d\"") != std::string::npos);
        }
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredStatisticsRetention(), std::string("90d"));
    }

    fs::remove_all(unique_root, ec);
}

// 竖排固定高度的屏幕比例：两份模板都带这个键（否则升级合并时用户调过的高度会被丢弃），
// 缺键和越界回退到默认，setter 拒绝越界、按千分之一精度落盘并在重读后保持。
TEST_CASE(candidate_window_fixed_height_ratio_defaults_validates_and_round_trips)
{
    namespace fs = std::filesystem;
    const fs::path installed_path(MSIME_DEFAULT_CONFIG_PATH);
    const fs::path working_path =
        installed_path.parent_path().parent_path().parent_path() / "server/assets/config/config.toml";
    for (const fs::path &path : {installed_path, working_path})
    {
        std::ifstream input(path, std::ios::binary);
        REQUIRE(static_cast<bool>(input));
        const std::string text((std::istreambuf_iterator<char>(input)), {});
        const auto parsed = toml::parse(text);
        REQUIRE(parsed["appearance"]["candidate_window_fixed_height_ratio"].value<double>().has_value());
        REQUIRE(parsed["appearance"]["candidate_window_fixed_height_ratio"].value_or(0.0) ==
                kCandidateWindowFixedHeightRatioDefault);
    }

    const fs::path unique_root = MakeProfileRoot();
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);
    {
        ScopedConfigLocation local_app_data_env(local_app_data);
        InitImeConfig();
        REQUIRE(GetConfiguredCandidateWindowFixedHeightRatio() == kCandidateWindowFixedHeightRatioDefault);

        WriteText(data_dir / L"config.toml", "[appearance]\ncandidate_window_fixed_height = true\n");
        InitImeConfig();
        REQUIRE(GetConfiguredCandidateWindowFixedHeightRatio() == kCandidateWindowFixedHeightRatioDefault);

        WriteText(data_dir / L"config.toml", "[appearance]\ncandidate_window_fixed_height_ratio = 0.9\n");
        InitImeConfig();
        REQUIRE(GetConfiguredCandidateWindowFixedHeightRatio() == kCandidateWindowFixedHeightRatioDefault);

        const std::string before_invalid_set = ReadText(data_dir / L"config.toml");
        REQUIRE(!SetConfiguredCandidateWindowFixedHeightRatio(0.1));
        REQUIRE(!SetConfiguredCandidateWindowFixedHeightRatio(0.8));
        REQUIRE_EQ(ReadText(data_dir / L"config.toml"), before_invalid_set);

        // 滑块拖出来的浮点尾巴只存千分之一精度。
        REQUIRE(SetConfiguredCandidateWindowFixedHeightRatio(0.4251));
        REQUIRE(ReadText(data_dir / L"config.toml").find("candidate_window_fixed_height_ratio = 0.425") !=
                std::string::npos);
        InitImeConfig();
        REQUIRE(GetConfiguredCandidateWindowFixedHeightRatio() == 0.425);
    }
    fs::remove_all(unique_root, ec);
}

// 设置窗口驻留时长：出厂模板必须带这个键（否则升级合并时用户的选择会被丢弃），
// 缺键和非法值回退到 off（关闭即退出），合法值能落盘并在重读后保持。
TEST_CASE(settings_window_linger_defaults_off_and_round_trips)
{
    {
        std::ifstream input(MSIME_DEFAULT_CONFIG_PATH, std::ios::binary);
        REQUIRE(static_cast<bool>(input));
        const std::string installed((std::istreambuf_iterator<char>(input)), {});
        const auto parsed = toml::parse(installed);
        REQUIRE_EQ(parsed["appearance"]["settings_window_linger"].value_or(std::string()), std::string("off"));
    }

    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot();
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE_EQ(GetConfiguredSettingsWindowLinger(), std::string("off"));

        WriteText(data_dir / L"config.toml", "[appearance]\ntheme_mode = \"dark\"\n");
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredSettingsWindowLinger(), std::string("off"));

        WriteText(data_dir / L"config.toml", "[appearance]\nsettings_window_linger = \"2h\"\n");
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredSettingsWindowLinger(), std::string("off"));

        const std::string before_invalid_set = ReadText(data_dir / L"config.toml");
        REQUIRE(!SetConfiguredChoice(ChoiceConfig::SettingsWindowLinger, "2h"));
        REQUIRE_EQ(GetConfiguredSettingsWindowLinger(), std::string("off"));
        REQUIRE_EQ(ReadText(data_dir / L"config.toml"), before_invalid_set);

        for (const char *value : {"off", "1m", "5m", "10m", "30m", "60m", "forever"})
        {
            REQUIRE(SetConfiguredChoice(ChoiceConfig::SettingsWindowLinger, value));
            REQUIRE_EQ(GetConfiguredSettingsWindowLinger(), std::string(value));
            InitImeConfig();
            REQUIRE_EQ(GetConfiguredSettingsWindowLinger(), std::string(value));
        }
    }

    fs::remove_all(unique_root, ec);
}

// 设置窗口启动动画：出厂模板必须带这个键（否则升级合并时用户的选择会被丢弃），
// 设置窗口繁体显示：出厂模板里有这个键且默认关闭，打开后能落盘并在重读后保持。
TEST_CASE(settings_traditional_defaults_off_and_round_trips)
{
    {
        std::ifstream input(MSIME_DEFAULT_CONFIG_PATH, std::ios::binary);
        REQUIRE(static_cast<bool>(input));
        const std::string installed((std::istreambuf_iterator<char>(input)), {});
        const auto parsed = toml::parse(installed);
        REQUIRE(parsed["appearance"]["settings_traditional"].is_boolean());
        REQUIRE(!parsed["appearance"]["settings_traditional"].value_or(true));
    }

    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot();
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE(!GetConfiguredSettingsTraditional());

        REQUIRE(SetConfiguredBool(BoolConfig::SettingsTraditional, true));
        REQUIRE(GetConfiguredSettingsTraditional());
        InitImeConfig();
        REQUIRE(GetConfiguredSettingsTraditional());

        REQUIRE(SetConfiguredBool(BoolConfig::SettingsTraditional, false));
        InitImeConfig();
        REQUIRE(!GetConfiguredSettingsTraditional());
    }

    fs::remove_all(unique_root, ec);
}

// 缺键时默认开启，关闭后能落盘并在重读后保持。
TEST_CASE(settings_launch_animation_defaults_on_and_round_trips)
{
    {
        std::ifstream input(MSIME_DEFAULT_CONFIG_PATH, std::ios::binary);
        REQUIRE(static_cast<bool>(input));
        const std::string installed((std::istreambuf_iterator<char>(input)), {});
        const auto parsed = toml::parse(installed);
        REQUIRE(parsed["appearance"]["settings_launch_animation"].value_or(false));
    }

    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot();
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE(GetConfiguredSettingsLaunchAnimation());

        WriteText(data_dir / L"config.toml", "[appearance]\ntheme_mode = \"dark\"\n");
        InitImeConfig();
        REQUIRE(GetConfiguredSettingsLaunchAnimation());

        REQUIRE(SetConfiguredBool(BoolConfig::SettingsLaunchAnimation, false));
        REQUIRE(!GetConfiguredSettingsLaunchAnimation());
        InitImeConfig();
        REQUIRE(!GetConfiguredSettingsLaunchAnimation());

        REQUIRE(SetConfiguredBool(BoolConfig::SettingsLaunchAnimation, true));
        InitImeConfig();
        REQUIRE(GetConfiguredSettingsLaunchAnimation());
    }

    fs::remove_all(unique_root, ec);
}

// 悬浮工具栏自动隐藏：两个模板都必须带键（否则升级合并会丢掉用户的选择），
// 默认关闭、延时 5 秒；延时越界的读值回退到 5，越界的写入被拒且不落盘。
TEST_CASE(floating_toolbar_auto_hide_defaults_and_round_trips)
{
    {
        std::ifstream input(MSIME_DEFAULT_CONFIG_PATH, std::ios::binary);
        REQUIRE(static_cast<bool>(input));
        const std::string installed((std::istreambuf_iterator<char>(input)), {});
        const auto working_path =
            std::filesystem::path(MSIME_DEFAULT_CONFIG_PATH).parent_path().parent_path().parent_path() /
            "server/assets/config/config.toml";
        std::ifstream development(working_path, std::ios::binary);
        REQUIRE(static_cast<bool>(development));
        const std::string working((std::istreambuf_iterator<char>(development)), {});
        for (const std::string *text : {&installed, &working})
        {
            const auto parsed = toml::parse(*text);
            REQUIRE(!parsed["general"]["floating_toolbar_auto_hide"].value_or(true));
            REQUIRE_EQ(parsed["general"]["floating_toolbar_auto_hide_delay"].value_or(0), 5);
        }
    }

    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot();
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE(!GetConfiguredFloatingToolbarAutoHide());
        REQUIRE_EQ(GetConfiguredFloatingToolbarAutoHideDelay(), 5);

        WriteText(data_dir / L"config.toml", "[general]\nfloating_toolbar_auto_hide_delay = 0\n");
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredFloatingToolbarAutoHideDelay(), 5);
        WriteText(data_dir / L"config.toml", "[general]\nfloating_toolbar_auto_hide_delay = 61\n");
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredFloatingToolbarAutoHideDelay(), 5);

        const std::string before_invalid_set = ReadText(data_dir / L"config.toml");
        REQUIRE(!SetConfiguredFloatingToolbarAutoHideDelay(0));
        REQUIRE(!SetConfiguredFloatingToolbarAutoHideDelay(61));
        REQUIRE_EQ(GetConfiguredFloatingToolbarAutoHideDelay(), 5);
        REQUIRE_EQ(ReadText(data_dir / L"config.toml"), before_invalid_set);

        REQUIRE(SetConfiguredBool(BoolConfig::FloatingToolbarAutoHide, true));
        for (const int seconds : {1, 12, 60})
        {
            REQUIRE(SetConfiguredFloatingToolbarAutoHideDelay(seconds));
            InitImeConfig();
            REQUIRE(GetConfiguredFloatingToolbarAutoHide());
            REQUIRE_EQ(GetConfiguredFloatingToolbarAutoHideDelay(), seconds);
        }
    }

    fs::remove_all(unique_root, ec);
}

// 悬浮工具栏位置（#1418）：两个模板都带空数组（没有记录 = 右下角默认位置），拖动后写入的
// [x, y] 重启能读回来，负坐标（主屏左侧或上方的副屏）也照样保存；格式不对的值一律当作没有记录。
TEST_CASE(floating_toolbar_position_defaults_empty_and_round_trips)
{
    {
        std::ifstream input(MSIME_DEFAULT_CONFIG_PATH, std::ios::binary);
        REQUIRE(static_cast<bool>(input));
        const std::string installed((std::istreambuf_iterator<char>(input)), {});
        const auto working_path =
            std::filesystem::path(MSIME_DEFAULT_CONFIG_PATH).parent_path().parent_path().parent_path() /
            "server/assets/config/config.toml";
        std::ifstream development(working_path, std::ios::binary);
        REQUIRE(static_cast<bool>(development));
        const std::string working((std::istreambuf_iterator<char>(development)), {});
        for (const std::string *text : {&installed, &working})
        {
            const auto parsed = toml::parse(*text);
            const toml::array *position = parsed["general"]["floating_toolbar_position"].as_array();
            REQUIRE(position != nullptr);
            REQUIRE(position->empty());
        }
    }

    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot();
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        int x = 0;
        int y = 0;
        InitImeConfig();
        REQUIRE(!GetConfiguredFloatingToolbarPosition(x, y));

        for (const auto &[saved_x, saved_y] : {std::pair{1650, 980}, std::pair{-1720, -300}})
        {
            REQUIRE(SetConfiguredFloatingToolbarPosition(saved_x, saved_y));
            InitImeConfig();
            REQUIRE(GetConfiguredFloatingToolbarPosition(x, y));
            REQUIRE_EQ(x, saved_x);
            REQUIRE_EQ(y, saved_y);
        }

        for (const char *malformed :
             {"[]", "[1]", "[1, 2, 3]", "[1, \"2\"]", "[1.5, 2]", "\"1,2\"", "[99999999999, 2]"})
        {
            WriteText(data_dir / L"config.toml",
                      std::string("[general]\nfloating_toolbar_position = ") + malformed + "\n");
            InitImeConfig();
            REQUIRE(!GetConfiguredFloatingToolbarPosition(x, y));
        }
    }

    fs::remove_all(unique_root, ec);
}

// 设置窗口大小（#1865）：两个模板都默认记住、没有记录；写入后重读一致，写空值清掉记录，
// 格式不对的值当作没有记录。
TEST_CASE(settings_window_size_defaults_empty_and_round_trips)
{
    {
        const std::filesystem::path installed_path = MSIME_DEFAULT_CONFIG_PATH;
        const auto working_path =
            installed_path.parent_path().parent_path().parent_path() / "server/assets/config/config.toml";
        for (const auto &path : {installed_path, working_path})
        {
            const auto parsed = toml::parse(ReadText(path));
            REQUIRE(parsed["appearance"]["settings_remember_window_size"].value_or(false));
            const toml::array *size = parsed["appearance"]["settings_window_size"].as_array();
            REQUIRE(size != nullptr);
            REQUIRE(size->empty());
        }
    }

    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot();
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE(GetConfiguredBool(BoolConfig::SettingsRememberWindowSize));
        REQUIRE(!GetConfiguredSettingsWindowSize());

        for (const SettingsWindowSize &saved :
             {SettingsWindowSize{1500, 1200, 144, false}, SettingsWindowSize{900, 710, 96, true}})
        {
            REQUIRE(SetConfiguredSettingsWindowSize(saved));
            InitImeConfig();
            REQUIRE(GetConfiguredSettingsWindowSize() == saved);
        }

        REQUIRE(SetConfiguredSettingsWindowSize(std::nullopt));
        InitImeConfig();
        REQUIRE(!GetConfiguredSettingsWindowSize());

        for (const char *malformed : {"[900, 710, 96]", "[900, 710, 96, 2]", "[0, 710, 96, 0]", "[900, -1, 96, 0]",
                                      "[900, 710, 0, 0]", "[900.5, 710, 96, 0]", "[99999999999, 710, 96, 0]", "\"x\""})
        {
            WriteText(data_dir / L"config.toml",
                      std::string("[appearance]\nsettings_window_size = ") + malformed + "\n");
            InitImeConfig();
            REQUIRE(!GetConfiguredSettingsWindowSize());
        }
    }

    fs::remove_all(unique_root, ec);
}

TEST_CASE(floating_toolbar_handwriting_defaults_off_in_both_templates)
{
    std::ifstream input(MSIME_DEFAULT_CONFIG_PATH, std::ios::binary);
    REQUIRE(static_cast<bool>(input));
    const std::string installed((std::istreambuf_iterator<char>(input)), {});
    const auto working_path =
        std::filesystem::path(MSIME_DEFAULT_CONFIG_PATH).parent_path().parent_path().parent_path() /
        "server/assets/config/config.toml";
    std::ifstream development(working_path, std::ios::binary);
    REQUIRE(static_cast<bool>(development));
    const std::string working((std::istreambuf_iterator<char>(development)), {});
    for (const std::string *text : {&installed, &working})
    {
        const auto parsed = toml::parse(*text);
        REQUIRE(!parsed["general"]["floating_toolbar_handwriting"].value_or(true));
    }
}

TEST_CASE(floating_toolbar_handwriting_item_defaults_off_and_round_trips)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot();
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        WriteText(data_dir / L"config.toml", "[general]\n");
        InitImeConfig();
        REQUIRE(!GetConfiguredFloatingToolbarItems().handwriting);

        REQUIRE(SetConfiguredFloatingToolbarItemEnabled("screen_keyboard", true));
        REQUIRE(SetConfiguredFloatingToolbarItemEnabled("settings", false));
        REQUIRE(SetConfiguredFloatingToolbarItemEnabled("handwriting", true));
        REQUIRE(GetConfiguredFloatingToolbarItems().handwriting);
        REQUIRE(toml::parse(ReadText(data_dir / L"config.toml"))["general"]["floating_toolbar_handwriting"].value_or(
            false));

        InitImeConfig();
        REQUIRE(GetConfiguredFloatingToolbarItems().handwriting);
        REQUIRE(GetConfiguredFloatingToolbarItems().screen_keyboard);
        REQUIRE(!GetConfiguredFloatingToolbarItems().settings);
        REQUIRE(GetConfiguredFloatingToolbarItems().fullwidth);
        REQUIRE(GetConfiguredFloatingToolbarItems().punctuation);
        REQUIRE(GetConfiguredFloatingToolbarItems().character_set);
        REQUIRE(GetConfiguredFloatingToolbarItems().emoji);

        REQUIRE(SetConfiguredFloatingToolbarItemEnabled("handwriting", false));
        REQUIRE(!toml::parse(ReadText(data_dir / L"config.toml"))["general"]["floating_toolbar_handwriting"].value_or(
            true));
        InitImeConfig();
        REQUIRE(!GetConfiguredFloatingToolbarItems().handwriting);
        REQUIRE(GetConfiguredFloatingToolbarItems().screen_keyboard);
        REQUIRE(!GetConfiguredFloatingToolbarItems().settings);

        WriteText(data_dir / L"config.toml", "[general]\nfloating_toolbar_handwriting = true\n");
        InitImeConfig();
        REQUIRE(GetConfiguredFloatingToolbarItems().handwriting);

        WriteText(data_dir / L"config.toml", "[general]\n");
        InitImeConfig();
        REQUIRE(!GetConfiguredFloatingToolbarItems().handwriting);
    }

    fs::remove_all(unique_root, ec);
}

// DeepSeek 思考强度：两个出厂模板都带键且默认 disabled（缺键会在升级合并时丢掉用户的选择），
// 缺键和非法值回退到 disabled，非法写入被拒且不落盘，合法值能往返。
TEST_CASE(deepseek_thinking_levels_default_disabled_and_round_trip)
{
    {
        std::ifstream input(MSIME_DEFAULT_CONFIG_PATH, std::ios::binary);
        REQUIRE(static_cast<bool>(input));
        const std::string installed((std::istreambuf_iterator<char>(input)), {});
        const auto parsed = toml::parse(installed);
        REQUIRE_EQ(parsed["ai_assistant"]["thinking"].value_or(std::string()), std::string("disabled"));
        REQUIRE_EQ(parsed["voice_input"]["polish_thinking"].value_or(std::string()), std::string("disabled"));
    }

    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot();
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE_EQ(GetConfiguredAiAssistant().thinking, std::string("disabled"));
        REQUIRE_EQ(GetConfiguredVoiceInput().polish_thinking, std::string("disabled"));

        WriteText(data_dir / L"config.toml",
                  "[ai_assistant]\nthinking = \"medium\"\n[voice_input]\npolish_thinking = \"ultra\"\n");
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredAiAssistant().thinking, std::string("disabled"));
        REQUIRE_EQ(GetConfiguredVoiceInput().polish_thinking, std::string("disabled"));

        const std::string before_invalid_set = ReadText(data_dir / L"config.toml");
        REQUIRE(!SetConfiguredAiAssistantString("thinking", "medium"));
        REQUIRE(!SetConfiguredVoiceInputString("polish_thinking", "ultra"));
        REQUIRE_EQ(GetConfiguredAiAssistant().thinking, std::string("disabled"));
        REQUIRE_EQ(GetConfiguredVoiceInput().polish_thinking, std::string("disabled"));
        REQUIRE_EQ(ReadText(data_dir / L"config.toml"), before_invalid_set);

        for (const char *value : {"low", "high", "max", "disabled"})
        {
            REQUIRE(SetConfiguredAiAssistantString("thinking", value));
            REQUIRE(SetConfiguredVoiceInputString("polish_thinking", value));
            InitImeConfig();
            REQUIRE_EQ(GetConfiguredAiAssistant().thinking, std::string(value));
            REQUIRE_EQ(GetConfiguredVoiceInput().polish_thinking, std::string(value));
        }
    }

    fs::remove_all(unique_root, ec);
}

// 语音润色超时：出厂模板带键且默认 3000，范围外的值在读取时收敛，写入越界被拒且不落盘。
TEST_CASE(voice_polish_timeout_defaults_clamps_and_round_trips)
{
    {
        std::ifstream input(MSIME_DEFAULT_CONFIG_PATH, std::ios::binary);
        REQUIRE(static_cast<bool>(input));
        const std::string installed((std::istreambuf_iterator<char>(input)), {});
        const auto parsed = toml::parse(installed);
        REQUIRE_EQ(parsed["voice_input"]["polish_timeout_ms"].value_or(0), 3000);
    }

    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot();
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE_EQ(GetConfiguredVoiceInput().polish_timeout_ms, 3000);

        WriteText(data_dir / L"config.toml", "[voice_input]\npolish_timeout_ms = 10000\n");
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredVoiceInput().polish_timeout_ms, 10000);

        WriteText(data_dir / L"config.toml", "[voice_input]\npolish_timeout_ms = 500\n");
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredVoiceInput().polish_timeout_ms, 1000);

        WriteText(data_dir / L"config.toml", "[voice_input]\npolish_timeout_ms = 999999\n");
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredVoiceInput().polish_timeout_ms, 120000);

        REQUIRE(SetConfiguredVoiceInputInt("polish_timeout_ms", 2500));
        REQUIRE_EQ(toml::parse(ReadText(data_dir / L"config.toml"))["voice_input"]["polish_timeout_ms"].value_or(0),
                   2500);
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredVoiceInput().polish_timeout_ms, 2500);

        const std::string before_invalid_set = ReadText(data_dir / L"config.toml");
        REQUIRE(!SetConfiguredVoiceInputInt("polish_timeout_ms", 999));
        REQUIRE(!SetConfiguredVoiceInputInt("polish_timeout_ms", 120001));
        REQUIRE_EQ(GetConfiguredVoiceInput().polish_timeout_ms, 2500);
        REQUIRE_EQ(ReadText(data_dir / L"config.toml"), before_invalid_set);
    }

    fs::remove_all(unique_root, ec);
}

TEST_CASE(credential_protection_round_trips_and_rejects_foreign_ciphertext)
{
    const std::string secret = "sk-测试-0123456789";
    const auto cipher = CredentialProtection::Protect(secret);
    REQUIRE(cipher.has_value());
    REQUIRE(CredentialProtection::IsProtected(*cipher));
    REQUIRE(cipher->find(secret) == std::string::npos);
    REQUIRE_EQ(CredentialProtection::Unprotect(*cipher).value_or(""), secret);

    REQUIRE_EQ(CredentialProtection::Unprotect("plain-token").value_or(""), std::string("plain-token"));
    REQUIRE(!CredentialProtection::Unprotect("dpapi:AAAA").has_value());
    REQUIRE(!CredentialProtection::Unprotect("dpapi:not base64!").has_value());
}

TEST_CASE(credentials_are_stored_encrypted_and_plaintext_is_migrated)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"凭证";
    const fs::path local_app_data = unique_root / L"本地";
    const fs::path data_dir = local_app_data / L"metasequoiaime";
    const fs::path config_path = data_dir / L"config.toml";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        // 出厂占位符保持明文，模板合并要靠它们识别「用户没填」。
        InitImeConfig();
        REQUIRE(ReadText(config_path).find("dpapi:") == std::string::npos);
        REQUIRE(ReadText(config_path).find("FAKESECRET_") != std::string::npos);

        // 设置页写入的凭证以密文落盘，重新加载后还原。
        REQUIRE(SetConfiguredAiAssistantString("token", "sk-ai-明文-token"));
        REQUIRE(ReadText(config_path).find("sk-ai-明文-token") == std::string::npos);
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredAiAssistant().token, std::string("sk-ai-明文-token"));

        // 旧版本留下的明文凭证在启动时被换成密文，值不变。
        std::string text = ReadText(config_path);
        const std::string placeholder = "secret_key = \"<YOUR_TENCENT_SECRET_KEY>\"";
        const size_t at = text.find(placeholder);
        REQUIRE(at != std::string::npos);
        text.replace(at, placeholder.size(), "secret_key = \"legacy-plain-secret\"");
        WriteText(config_path, text);
        InitImeConfig();
        REQUIRE(ReadText(config_path).find("legacy-plain-secret") == std::string::npos);
        REQUIRE_EQ(GetConfiguredTencentTmt().secret_key, std::string("legacy-plain-secret"));
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredTencentTmt().secret_key, std::string("legacy-plain-secret"));

        // 解不开的密文（别的账户或机器写的）当作没填，不能把密文本身当 token 用。
        text = ReadText(config_path);
        const size_t key_at = text.find("secret_key = \"dpapi:");
        REQUIRE(key_at != std::string::npos);
        const size_t line_end = text.find('\n', key_at);
        text.replace(key_at, line_end - key_at, "secret_key = \"dpapi:AAAA\"");
        WriteText(config_path, text);
        InitImeConfig();
        REQUIRE(GetConfiguredTencentTmt().secret_key.empty());
    }

    fs::remove_all(unique_root, ec);
}

TEST_CASE(ai_candidate_position_defaults_validates_and_round_trips)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"ai-candidate-position";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    const fs::path config_path = data_dir / L"config.toml";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    fs::create_directories(data_dir, ec);
    REQUIRE(!ec);

    {
        ScopedConfigLocation location(unique_root);
        WriteText(config_path, "[ai_assistant]\nenabled = true\n");
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredAiAssistant().candidate_position, std::string("page_end"));
        for (const std::string value : {"\"bogus\"", "\"Second\"", "\"\"", "3"})
        {
            WriteText(config_path, "[ai_assistant]\ncandidate_position = " + value + "\n");
            InitImeConfig();
            REQUIRE_EQ(GetConfiguredAiAssistant().candidate_position, std::string("page_end"));
        }
        const auto before_invalid_set = ReadText(config_path);
        REQUIRE(!SetConfiguredAiAssistantString("candidate_position", "bogus"));
        REQUIRE_EQ(GetConfiguredAiAssistant().candidate_position, std::string("page_end"));
        REQUIRE_EQ(ReadText(config_path), before_invalid_set);
        for (const char *value : {"second", "page_end"})
        {
            REQUIRE(SetConfiguredAiAssistantString("candidate_position", value));
            REQUIRE_EQ(GetConfiguredAiAssistant().candidate_position, std::string(value));
            REQUIRE_EQ(toml::parse(ReadText(config_path))["ai_assistant"]["candidate_position"].value_or(std::string()),
                       std::string(value));
            InitImeConfig();
            REQUIRE_EQ(GetConfiguredAiAssistant().candidate_position, std::string(value));
        }
    }

    fs::remove_all(unique_root, ec);
}

TEST_CASE(english_placement_takes_the_ai_position_and_page_settings_from_config)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"english-placement-settings";
    const fs::path data_dir = unique_root / L"metasequoiaime";
    const fs::path config_path = data_dir / L"config.toml";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    fs::create_directories(data_dir, ec);
    REQUIRE(!ec);

    {
        ScopedConfigLocation location(unique_root);
        for (const std::string value : {"page_end", "second"})
        {
            WriteText(config_path, "[ai_assistant]\ncandidate_position = \"" + value +
                                       "\"\n[general]\ncn_en_mixed_input_first_page_count = 2\n");
            InitImeConfig();
            const auto placement = FanyImeIpc::EnglishPlacementFromSettings(
                GetConfiguredAiAssistant().candidate_position, GetConfiguredCandidatePageSize(),
                GetConfiguredEnglishMixedInputFirstPageCount());
            const auto expected =
                value == "page_end" ? AiAssistant::CandidatePosition::PageEnd : AiAssistant::CandidatePosition::Second;
            REQUIRE(placement.ai_position == expected);
            REQUIRE_EQ(placement.first_page_count, size_t{2});
            REQUIRE_EQ(placement.page_size,
                       static_cast<size_t>((std::max)(GetConfiguredCandidatePageSize() - 1, 1)) + 1);
        }
    }

    fs::remove_all(unique_root, ec);
}

// 离开时清除未选词的拼音：出厂模板里有这个键且默认关（拼音留在原处）；设置页打开后写进文件，重读仍是开；
// 手写的配置缺这个键时按关处理。
TEST_CASE(discard_spelling_on_blur_defaults_off_and_persists)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = test::TempRoot() / (L"msime-离开清拼音测试-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE(!GetConfiguredDiscardSpellingOnBlurEnabled());
        REQUIRE(ReadText(data_dir / L"config.toml").find("discard_spelling_on_blur = false") != std::string::npos);

        REQUIRE(SetConfiguredBool(BoolConfig::DiscardSpellingOnBlur, true));
        REQUIRE(GetConfiguredDiscardSpellingOnBlurEnabled());
        REQUIRE(ReadText(data_dir / L"config.toml").find("discard_spelling_on_blur = true") != std::string::npos);
        InitImeConfig();
        REQUIRE(GetConfiguredDiscardSpellingOnBlurEnabled());

        WriteText(data_dir / L"config.toml", "[input]\nschema = \"quanpin\"\n");
        InitImeConfig();
        REQUIRE(!GetConfiguredDiscardSpellingOnBlurEnabled());
    }

    fs::remove_all(unique_root, ec);
}

TEST_CASE(a_config_change_reloaded_by_another_thread_is_still_reported_exactly_once)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = MakeProfileRoot() / L"reload-preempted";
    const fs::path config_path = unique_root / L"metasequoiaime" / L"config.toml";
    std::error_code ec;
    fs::remove_all(unique_root, ec);
    fs::create_directories(config_path.parent_path(), ec);
    REQUIRE(!ec);

    {
        ScopedConfigLocation location(unique_root);
        const auto write_lock = [&](const char *lock) {
            WriteText(config_path, std::string("[input]\npunctuation_lock = \"") + lock + "\"\n");
        };
        write_lock("follow");
        InitImeConfig();
        ImeConfigChangeTracker<std::string> tracker;
        const auto poll = [&] { return tracker.Poll([] { return GetConfiguredPunctuationLock(); }); };
        REQUIRE(!poll());

        write_lock("english");
        REQUIRE(ReloadImeConfigIfChanged());
        const auto preempted = poll();
        REQUIRE(preempted.has_value());
        REQUIRE_EQ(*preempted, std::string("follow"));
        REQUIRE(!poll());

        WriteText(config_path, "[input]\npunctuation_lock = \"chin");
        REQUIRE(!ReloadImeConfigIfChanged());
        REQUIRE(poll().value_or("english") == "english");
        write_lock("chinese");
        REQUIRE(ReloadImeConfigIfChanged());
        const auto repaired = poll();
        REQUIRE(repaired.has_value());
        REQUIRE_EQ(*repaired, std::string("english"));

        // Changed twice and back between two polls: nothing differs from what was last seen.
        write_lock("follow");
        REQUIRE(ReloadImeConfigIfChanged());
        write_lock("chinese");
        REQUIRE(ReloadImeConfigIfChanged());
        REQUIRE(poll().value_or("chinese") == "chinese");
        REQUIRE_EQ(GetConfiguredPunctuationLock(), std::string("chinese"));
    }

    fs::remove_all(unique_root, ec);
}

TEST_CASE(japanese_comma_period_paging_defaults_off_and_needs_the_common_switch)
{
    namespace fs = std::filesystem;
    const fs::path unique_root =
        test::TempRoot() / (L"msime-japanese-comma-paging-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        // The shipped template turns on the common comma/period paging keys. Japanese must still
        // commit with a mark until the user opts in.
        InitImeConfig();
        REQUIRE(SetConfiguredPagingCommaPeriodEnabled(true));
        REQUIRE(!GetConfiguredBool(BoolConfig::JapaneseCommaPeriodPaging));
        REQUIRE(!JapaneseCommaPeriodPagingActive());

        REQUIRE(SetConfiguredBool(BoolConfig::JapaneseCommaPeriodPaging, true));
        REQUIRE(JapaneseCommaPeriodPagingActive());
        InitImeConfig();
        REQUIRE(GetConfiguredBool(BoolConfig::JapaneseCommaPeriodPaging));

        REQUIRE(SetConfiguredPagingCommaPeriodEnabled(false));
        REQUIRE(!JapaneseCommaPeriodPagingActive());
    }

    fs::remove_all(unique_root, ec);
}

TEST_CASE(fullwidth_follows_language_defaults_off_and_persists)
{
    namespace fs = std::filesystem;
    const fs::path unique_root =
        test::TempRoot() / (L"msime-fullwidth-follows-language-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE(!GetConfiguredFullwidthFollowsLanguage());
        REQUIRE(!GetConfiguredChineseFullwidth());
        REQUIRE(!GetConfiguredJapaneseFullwidth());
        REQUIRE(ReadText(data_dir / L"config.toml").find("fullwidth_follows_language = false") != std::string::npos);
        REQUIRE(ReadText(data_dir / L"config.toml").find("fullwidth_chinese = false") != std::string::npos);
        REQUIRE(ReadText(data_dir / L"config.toml").find("fullwidth_japanese = false") != std::string::npos);
        REQUIRE_EQ(FormatFullwidthFollowsLanguageWorkerPayload(), std::wstring(L"000"));

        REQUIRE(SetConfiguredBool(BoolConfig::FullwidthFollowsLanguage, true));
        REQUIRE(GetConfiguredFullwidthFollowsLanguage());
        REQUIRE(SetConfiguredChineseFullwidth(true));
        REQUIRE(GetConfiguredChineseFullwidth());
        REQUIRE(SetConfiguredJapaneseFullwidth(false));
        REQUIRE(!GetConfiguredJapaneseFullwidth());
        REQUIRE(ReadText(data_dir / L"config.toml").find("fullwidth_follows_language = true") != std::string::npos);
        REQUIRE(ReadText(data_dir / L"config.toml").find("fullwidth_chinese = true") != std::string::npos);
        REQUIRE_EQ(FormatFullwidthFollowsLanguageWorkerPayload(), std::wstring(L"110"));
        InitImeConfig();
        REQUIRE(GetConfiguredFullwidthFollowsLanguage());
        REQUIRE(GetConfiguredChineseFullwidth());
        REQUIRE(!GetConfiguredJapaneseFullwidth());

        WriteText(data_dir / L"config.toml", "[input]\nschema = \"quanpin\"\n");
        InitImeConfig();
        REQUIRE(!GetConfiguredFullwidthFollowsLanguage());
        REQUIRE(!GetConfiguredChineseFullwidth());
        REQUIRE(!GetConfiguredJapaneseFullwidth());
    }

    fs::remove_all(unique_root, ec);
}

TEST_CASE(japanese_bracket_candidates_default_off_and_persists)
{
    namespace fs = std::filesystem;
    const fs::path unique_root =
        test::TempRoot() / (L"msime-japanese-bracket-candidates-" + std::to_wstring(GetCurrentProcessId()));
    const fs::path local_app_data = unique_root / L"profile";
    const fs::path data_dir = local_app_data / L"metasequoiaime";

    std::error_code ec;
    fs::remove_all(unique_root, ec);
    SeedTemplate(data_dir);

    {
        ScopedConfigLocation local_app_data_env(local_app_data);

        InitImeConfig();
        REQUIRE(!GetConfiguredJapaneseBracketCandidates());
        REQUIRE(ReadText(data_dir / L"config.toml").find("japanese_bracket_candidates = false") != std::string::npos);

        REQUIRE(SetConfiguredBool(BoolConfig::JapaneseBracketCandidates, true));
        REQUIRE(GetConfiguredJapaneseBracketCandidates());
        REQUIRE(ReadText(data_dir / L"config.toml").find("japanese_bracket_candidates = true") != std::string::npos);
        InitImeConfig();
        REQUIRE(GetConfiguredJapaneseBracketCandidates());

        WriteText(data_dir / L"config.toml", "[input]\nschema = \"quanpin\"\n");
        InitImeConfig();
        REQUIRE(!GetConfiguredJapaneseBracketCandidates());
    }

    fs::remove_all(unique_root, ec);
}

namespace
{
std::vector<std::string> CorruptBackups(const std::filesystem::path &data_dir)
{
    std::vector<std::string> contents;
    for (const auto &entry : std::filesystem::directory_iterator(data_dir))
        if (entry.is_regular_file() && entry.path().filename().wstring().rfind(L"config.toml.corrupt-", 0) == 0)
            contents.push_back(ReadText(entry.path()));
    std::sort(contents.begin(), contents.end());
    return contents;
}

struct HeldFile
{
    explicit HeldFile(const std::filesystem::path &path, DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE)
        : handle(CreateFileW(path.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr))
    {
    }
    ~HeldFile()
    {
        CloseHandle(handle);
    }
    HeldFile(const HeldFile &) = delete;
    HeldFile &operator=(const HeldFile &) = delete;
    HANDLE handle;
};

std::filesystem::path FreshDataDir(const wchar_t *name, const std::string &config)
{
    const std::filesystem::path data_dir = MakeProfileRoot() / name / L"本地" / L"metasequoiaime";
    SeedTemplate(data_dir);
    WriteText(data_dir / L"config.toml", config);
    return data_dir;
}
} // namespace

TEST_CASE(config_write_over_a_file_with_one_typo_keeps_the_other_settings)
{
    const std::string good = "[appearance]\npage_size = 9\n[translation]\ntoken_deepl = \"secret-1\"\n";
    const std::string broken = good + "font_size = \n";
    const std::filesystem::path data_dir = FreshDataDir(L"手改写坏", good);

    ScopedConfigLocation local_app_data_env(data_dir.parent_path());
    InitImeConfig();
    WriteText(data_dir / L"config.toml", broken);
    REQUIRE(SetConfiguredInputMode("japanese"));
    REQUIRE(ReloadImeConfigIfChanged());
    REQUIRE_EQ(GetConfiguredCandidatePageSize(), 9);
    const auto repaired = toml::parse(ReadText(data_dir / L"config.toml"));
    REQUIRE(!repaired["translation"]["token_deepl"].value_or(std::string()).empty());
    const std::string again = good + "page_size = \n";
    WriteText(data_dir / L"config.toml", again);
    REQUIRE(SetConfiguredInputMode("japanese"));
    REQUIRE((CorruptBackups(data_dir) == std::vector<std::string>{broken, again}));

    const std::string garbage = "this is not toml {{{\n";
    WriteText(data_dir / L"config.toml", garbage);
    REQUIRE(SetConfiguredInputMode("japanese"));
    const auto rebuilt = toml::parse(ReadText(data_dir / L"config.toml"));
    REQUIRE(!rebuilt["general"]["cloud_candidates"].value_or(true));
    REQUIRE((CorruptBackups(data_dir) == std::vector<std::string>{broken, again, garbage}));
}

TEST_CASE(config_write_leaves_a_file_it_cannot_read_alone)
{
    const std::string config = "[appearance]\npage_size = 9\n";
    const std::filesystem::path data_dir = FreshDataDir(L"读不开", config);

    ScopedConfigLocation local_app_data_env(data_dir.parent_path());
    InitImeConfig();
    WriteText(data_dir / L"config.toml", config);
    const HANDLE holder = CreateFileW((data_dir / L"config.toml").c_str(), GENERIC_READ, FILE_SHARE_WRITE, nullptr,
                                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(holder != INVALID_HANDLE_VALUE);
    const bool setting_written = SetConfiguredInputMode("japanese");
    const bool clipboard_written = ClipboardHistory::SetEnabled(false);
    CloseHandle(holder);
    REQUIRE(!setting_written);
    REQUIRE(!clipboard_written);
    REQUIRE_EQ(ReadText(data_dir / L"config.toml"), config);
}

TEST_CASE(config_write_finds_the_utility_section_behind_a_header_comment)
{
    const std::string before = "[utility] # 工具\nclipboard_history = true\n";
    const std::filesystem::path data_dir = FreshDataDir(L"段头注释", before);

    ScopedConfigLocation local_app_data_env(data_dir.parent_path());
    REQUIRE(ClipboardHistory::IsEnabled());
    REQUIRE(ClipboardHistory::SetEnabled(false));
    REQUIRE_EQ(ReadText(data_dir / L"config.toml"), std::string("[utility] # 工具\nclipboard_history = false\n"));
}

TEST_CASE(config_write_never_empties_a_file_another_program_holds)
{
    const std::string config = "[input]\nmode = \"japanese\"\n[utility]\nclipboard_history = true\n";
    const std::filesystem::path data_dir = FreshDataDir(L"被锁住", config);
    const std::filesystem::path path = data_dir / L"config.toml";

    ScopedConfigLocation local_app_data_env(data_dir.parent_path());
    InitImeConfig();
    WriteText(path, config);
    {
        const HeldFile reader(path);
        OVERLAPPED whole{};
        REQUIRE(LockFileEx(reader.handle, LOCKFILE_FAIL_IMMEDIATELY, 0, 1000, 0, &whole));
        REQUIRE(!SetConfiguredInputMode("chinese"));
        REQUIRE(!ClipboardHistory::SetEnabled(false));
    }
    REQUIRE_EQ(ReadText(path), config);

    const HeldFile editor(path);
    REQUIRE(SetConfiguredInputMode("chinese"));
    std::string expected = config;
    expected.replace(expected.find("\"japanese\""), 10, "\"chinese\"");
    REQUIRE_EQ(ReadText(path), expected);
}

TEST_CASE(a_file_that_can_only_be_read_in_part_is_left_alone)
{
    const std::string config = "[utility]\nclipboard_history = true\n" + std::string(40000, '#') + "\n";
    const std::filesystem::path data_dir = FreshDataDir(L"读一半", config);
    const std::filesystem::path path = data_dir / L"config.toml";

    ScopedConfigLocation local_app_data_env(data_dir.parent_path());
    InitImeConfig();
    WriteText(path, config);
    {
        const HeldFile holder(path, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
        OVERLAPPED tail{};
        tail.Offset = 20000;
        REQUIRE(LockFileEx(holder.handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 100000, 0, &tail));
        REQUIRE(!SafeFile::ReadWholeFile(path).has_value());
        REQUIRE(!SetConfiguredInputMode("japanese"));
        REQUIRE(!ClipboardHistory::SetEnabled(false));
        ime_config_detail::SyncConfigWithInstalledTemplate();
    }
    REQUIRE_EQ(ReadText(path), config);
    REQUIRE(CorruptBackups(data_dir).empty());
}

TEST_CASE(a_broken_section_header_neither_turns_a_feature_on_nor_moves_a_key_to_another_provider)
{
    const std::filesystem::path data_dir = FreshDataDir(L"段头坏", "");

    ScopedConfigLocation local_app_data_env(data_dir.parent_path());
    InitImeConfig();
    WriteText(data_dir / L"config.toml",
              "[ai_assistant]\nprovider = \"openai\"\nendpoint = \"https://example.invalid\"\n"
              "generate_provider = \"openai\"\nendpoint_openai = \"\"\nstatistics]\nenabled = true\n"
              "[tencent_tmt]\nsecret_id = \"tencent-id\"\n"
              "# [aliyun_mt]\nsecret_id = \"aliyun-id\"\n");
    REQUIRE(SetConfiguredInputMode("japanese"));
    InitImeConfig();
    REQUIRE(!GetConfiguredAiAssistant().enabled);
    REQUIRE(GetConfiguredTencentTmt().secret_id != "aliyun-id");
}

TEST_CASE(a_broken_line_inside_a_section_costs_only_that_line)
{
    const std::filesystem::path data_dir = FreshDataDir(L"段内写坏", "");
    ScopedConfigLocation local_app_data_env(data_dir.parent_path());
    InitImeConfig();

    const auto salvaged = Salvage(data_dir, ReadText(data_dir / L"config.default.toml"),
                                  "[ai_assistant]\nenabled false\ntoken_openai = \"sk-kept\"\n");
    REQUIRE_EQ(salvaged["ai_assistant"]["token_openai"].value_or(std::string()), std::string("sk-kept"));
}

TEST_CASE(a_credential_written_again_on_the_next_line_takes_the_later_value)
{
    const std::filesystem::path data_dir = FreshDataDir(L"连写两行", "");
    ScopedConfigLocation local_app_data_env(data_dir.parent_path());
    InitImeConfig();

    const auto salvaged = Salvage(data_dir, ReadText(data_dir / L"config.default.toml"),
                                  "[ai_assistant]\ntoken_openai = \"sk-old\"\ntoken_openai = \"sk-new\"\n");
    REQUIRE_EQ(salvaged["ai_assistant"]["token_openai"].value_or(std::string()), std::string("sk-new"));
}

TEST_CASE(a_config_that_cannot_be_replaced_is_backed_up_only_once)
{
    const std::string broken = "[appearance]\nfont_size = \n";
    const std::filesystem::path data_dir = FreshDataDir(L"只备份一次", "");

    ScopedConfigLocation local_app_data_env(data_dir.parent_path());
    InitImeConfig();
    WriteText(data_dir / L"config.toml", broken);
    const HANDLE holder = CreateFileW((data_dir / L"config.toml").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    const bool first = SetConfiguredInputMode("japanese");
    Sleep(1100);
    const bool second = SetConfiguredInputMode("japanese");
    CloseHandle(holder);
    REQUIRE(!first);
    REQUIRE(!second);
    REQUIRE(CorruptBackups(data_dir) == std::vector<std::string>{broken});
}

TEST_CASE(an_emptied_config_of_an_installed_profile_does_not_reopen_online_features)
{
    const std::filesystem::path data_dir = FreshDataDir(L"清空", "");

    ScopedConfigLocation local_app_data_env(data_dir.parent_path());
    InitImeConfig();
    std::filesystem::remove(data_dir / L"config.base.toml");
    WriteText(data_dir / L"config.toml", "");
    REQUIRE(SetConfiguredInputMode("japanese"));
    REQUIRE(toml::parse(ReadText(data_dir / L"config.toml"))["general"]["cloud_candidates"].value_or(false));

    WriteText(data_dir / L"config.base.toml", ReadText(data_dir / L"config.default.toml"));
    WriteText(data_dir / L"config.toml", "");
    REQUIRE(SetConfiguredInputMode("japanese"));
    REQUIRE(!toml::parse(ReadText(data_dir / L"config.toml"))["general"]["cloud_candidates"].value_or(true));
    REQUIRE(CorruptBackups(data_dir).empty());
}

TEST_CASE(clipboard_switch_leaves_every_spelling_of_a_config_parseable)
{
    const std::filesystem::path data_dir = FreshDataDir(L"剪贴板写法", "");
    const std::filesystem::path path = data_dir / L"config.toml";
    ScopedConfigLocation local_app_data_env(data_dir.parent_path());

    for (const std::string before : {"\xEF\xBB\xBF[utility]\nclipboard_history = true\n", "[utility]"})
    {
        WriteText(path, before);
        REQUIRE(ClipboardHistory::SetEnabled(false));
        REQUIRE(!toml::parse(ReadText(path))["utility"]["clipboard_history"].value_or(true));
    }
    for (const std::string before : {"[\"utility\"]\nclipboard_history = true\n", "utility.clipboard_history = true\n"})
    {
        WriteText(path, before);
        REQUIRE(!ClipboardHistory::SetEnabled(false));
        REQUIRE_EQ(ReadText(path), before);
    }

    WriteText(path, "\xEF\xBB\xBF[input]\nmode = \"chinese\"\n");
    InitImeConfig();
    WriteText(path, "\xEF\xBB\xBF[input]\nmode = \"chinese\"\n");
    REQUIRE(SetConfiguredInputMode("japanese"));
    REQUIRE_EQ(ReadText(path), std::string("\xEF\xBB\xBF[input]\nmode = \"japanese\"\n"));
}

TEST_CASE(config_write_changes_no_byte_outside_the_value_it_sets)
{
    const std::string before = "\xEF\xBB\xBF# 手写注释\r\n\r\n[appearance]\r\npage_size = 9   # 九个\r\n\r\n"
                               "[input]\r\nmode = \"chinese\"\r\ncharacter_set = \"simplified\"";
    const std::filesystem::path data_dir = FreshDataDir(L"逐字节", before);

    ScopedConfigLocation local_app_data_env(data_dir.parent_path());
    InitImeConfig();
    WriteText(data_dir / L"config.toml", before);
    REQUIRE(SetConfiguredInputMode("japanese"));
    std::string after = before;
    after.replace(after.find("\"chinese\""), 9, "\"japanese\"");
    REQUIRE_EQ(ReadText(data_dir / L"config.toml"), after);
}

TEST_CASE(config_write_is_refused_when_no_backup_can_be_written)
{
    const std::filesystem::path data_dir = FreshDataDir(L"备份写不成", "[appearance]\npage_size = 9\n");

    ScopedConfigLocation local_app_data_env(data_dir.parent_path());
    InitImeConfig();
    const std::time_t now = std::time(nullptr);
    for (std::time_t at = now; at < now + 60; ++at)
    {
        std::tm local{};
        localtime_s(&local, &at);
        wchar_t name[64];
        std::wcsftime(name, 64, L"config.toml.corrupt-%Y%m%d-%H%M%S", &local);
        std::filesystem::create_directory(data_dir / name);
        for (int suffix = 1; suffix < 10; ++suffix)
            std::filesystem::create_directory(data_dir / (name + (L"-" + std::to_wstring(suffix))));
    }
    const std::string third = "[appearance]\npage_size = 7\nfont_size = \n";
    WriteText(data_dir / L"config.toml", third);
    REQUIRE(!SetConfiguredInputMode("japanese"));
    REQUIRE_EQ(ReadText(data_dir / L"config.toml"), third);
}

TEST_CASE(config_write_still_picks_up_an_external_edit_made_just_before_it)
{
    const std::filesystem::path data_dir = FreshDataDir(L"手改", "[appearance]\npage_size = 6\n");

    ScopedConfigLocation local_app_data_env(data_dir.parent_path());
    InitImeConfig();
    REQUIRE(SetConfiguredInputMode("japanese"));
    REQUIRE(!ReloadImeConfigIfChanged());

    WriteText(data_dir / L"config.toml", "[appearance]\npage_size = 9\n");
    REQUIRE(SetConfiguredInputMode("chinese"));
    REQUIRE(ReloadImeConfigIfChanged());
    REQUIRE_EQ(GetConfiguredCandidatePageSize(), 9);
}

TEST_CASE(config_watcher_reports_config_and_provider_store_changes_but_not_other_data_files)
{
    using namespace std::chrono_literals;
    const std::filesystem::path data_dir = FreshDataDir(L"监视", "[appearance]\npage_size = 6\n");
    ScopedConfigLocation location(data_dir.parent_path());
    // data_directory() reads the CRT environment, which ScopedEnv does not update once another case has used it.
    const wchar_t *previous = _wgetenv(L"METASEQUOIA_IME_DATA_DIR");
    const std::wstring previous_data_dir = previous ? previous : L"";
    _wputenv_s(L"METASEQUOIA_IME_DATA_DIR", data_dir.c_str());
    REQUIRE_EQ(AiAssistant::ProviderStore::StorePath(), data_dir / L"ai_providers.json");
    InitImeConfig();
    REQUIRE(!ImeConfigReloadPending());

    const HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<int> reports{0};
    std::thread watcher([&] { WatchImeConfigFiles(stop, [&] { ++reports; }); });
    enum class Expect
    {
        Report,
        Silence
    };
    const auto settled = [&](Expect expected) {
        const auto guard = std::chrono::steady_clock::now() + 10s;
        while (expected == Expect::Report && reports.load() == 0 && std::chrono::steady_clock::now() < guard)
            std::this_thread::sleep_for(10ms);
        std::this_thread::sleep_for(500ms);
        return reports.exchange(0);
    };
    const int on_start = settled(Expect::Report);
    WriteText(data_dir / L"msime_user.db-wal", "typing");
    const int on_other_file = settled(Expect::Silence);
    WriteText(data_dir / L"config.toml", "[appearance]\npage_size = 9\n");
    const bool pending = ImeConfigReloadPending();
    const int on_config = settled(Expect::Report);
    WriteText(data_dir / L"ai_providers.json", "{}");
    const int on_provider_store = settled(Expect::Report);
    SetEvent(stop);
    watcher.join();
    CloseHandle(stop);
    _wputenv_s(L"METASEQUOIA_IME_DATA_DIR", previous_data_dir.c_str());

    REQUIRE_EQ(on_start, 1);
    REQUIRE_EQ(on_other_file, 0);
    REQUIRE(pending);
    REQUIRE(on_config >= 1);
    REQUIRE(on_provider_store >= 1);
    REQUIRE(ReloadImeConfigIfChanged());
    REQUIRE(!ImeConfigReloadPending());
}

TEST_CASE(config_watcher_still_runs_the_due_content_check_while_the_data_directory_keeps_changing)
{
    using namespace std::chrono_literals;
    const std::filesystem::path data_dir = FreshDataDir(L"监视忙", "[appearance]\npage_size = 6\n");
    ScopedConfigLocation location(data_dir.parent_path());
    const wchar_t *previous = _wgetenv(L"METASEQUOIA_IME_DATA_DIR");
    const std::wstring previous_data_dir = previous ? previous : L"";
    _wputenv_s(L"METASEQUOIA_IME_DATA_DIR", data_dir.c_str());
    InitImeConfig();

    const HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<int> reports{0};
    std::thread watcher([&] { WatchImeConfigFiles(stop, [&] { ++reports; }); });
    const auto keep_writing = [&](std::chrono::milliseconds duration) {
        const auto deadline = std::chrono::steady_clock::now() + duration;
        while (std::chrono::steady_clock::now() < deadline)
        {
            WriteText(data_dir / L"msime_user.db-wal", "typing");
            std::this_thread::sleep_for(60ms);
        }
        return reports.exchange(0);
    };
    keep_writing(500ms);
    const int before_due = keep_writing(2000ms);
    InvalidateImeConfigWriteTime();
    const int while_due = keep_writing(3000ms);
    SetEvent(stop);
    watcher.join();
    CloseHandle(stop);
    _wputenv_s(L"METASEQUOIA_IME_DATA_DIR", previous_data_dir.c_str());

    REQUIRE_EQ(before_due, 0);
    REQUIRE(while_due >= 1);
    REQUIRE(while_due <= 4);
}

TEST_CASE(a_retired_helpcode_schema_is_kept_as_stored_and_never_replaced)
{
    const std::filesystem::path root = MakeProfileRoot();
    const std::filesystem::path data_dir = root / L"metasequoiaime";
    const ScopedConfigLocation location(root);
    SeedTemplate(data_dir);
    for (const std::string schema : {"lantian", "shouyouplus", "jiajia"})
    {
        WriteText(data_dir / L"config.toml", "[helpcode]\nshuangpin_helpcode_schema = \"" + schema +
                                                 "\"\nquanpin_helpcode_schema = \"" + schema + "\"\n");
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredShuangpinHelpcodeSchema(), schema);
        REQUIRE_EQ(GetConfiguredQuanpinHelpcodeSchema(), schema);
        const toml::table stored = toml::parse(ReadText(data_dir / L"config.toml"));
        REQUIRE_EQ(stored["helpcode"]["shuangpin_helpcode_schema"].value_or(std::string()), schema);
        REQUIRE_EQ(stored["helpcode"]["quanpin_helpcode_schema"].value_or(std::string()), schema);
    }

    for (const std::string config : {"[helpcode]\n", "[helpcode]\nshuangpin_helpcode_schema = \"nonsense\"\n"
                                                     "quanpin_helpcode_schema = \"custom/missing\"\n"})
    {
        WriteText(data_dir / L"config.toml", config);
        InitImeConfig();
        REQUIRE_EQ(GetConfiguredShuangpinHelpcodeSchema(), std::string("ziranma"));
        REQUIRE_EQ(GetConfiguredQuanpinHelpcodeSchema(), std::string("ziranma"));
    }

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

TEST_CASE(a_stored_lantian_helpcode_schema_survives_the_template_default_changing)
{
    const std::string baseline = "[helpcode]\nshuangpin_helpcode_schema = \"lantian\"\n"
                                 "quanpin_helpcode_schema = \"lantian\"\n";
    const std::string shipped = "[helpcode]\nshuangpin_helpcode_schema = \"ziranma\"\n"
                                "quanpin_helpcode_schema = \"ziranma\"\n";
    const toml::table merged = toml::parse(MergeConfigIntoTemplate(shipped, baseline, baseline));
    REQUIRE_EQ(merged["helpcode"]["shuangpin_helpcode_schema"].value_or(std::string()), std::string("lantian"));
    REQUIRE_EQ(merged["helpcode"]["quanpin_helpcode_schema"].value_or(std::string()), std::string("lantian"));
}
