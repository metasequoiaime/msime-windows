#include "tests/includes/test_framework.h"
#include "tests/includes/test_utf8_path.h"

#include "config/host_settings_view.h"
#include "config/ime_config.h"

#include <atomic>
#include <chrono>
#include <thread>
#include <iterator>
#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace
{
namespace fs = std::filesystem;

class ScopedConfigDirectory
{
  public:
    ScopedConfigDirectory() : root_(test::TempRoot() / (L"msime-host-view-" + std::to_wstring(GetCurrentProcessId())))
    {
        wchar_t buffer[32768];
        const DWORD length = GetEnvironmentVariableW(Name, buffer, 32768);
        previous_.assign(buffer, length);
        fs::create_directories(root_);
        SetEnvironmentVariableW(Name, root_.c_str());
    }
    ~ScopedConfigDirectory()
    {
        Load("");
        SetEnvironmentVariableW(Name, previous_.empty() ? nullptr : previous_.c_str());
        std::error_code ignored;
        fs::remove_all(root_, ignored);
    }
    ScopedConfigDirectory(const ScopedConfigDirectory &) = delete;
    ScopedConfigDirectory &operator=(const ScopedConfigDirectory &) = delete;

    fs::path Path() const
    {
        return root_ / L"config.toml";
    }
    void Load(std::string_view text) const
    {
        std::ofstream(Path(), std::ios::binary | std::ios::trunc) << text;
        InitImeConfig();
    }

  private:
    static constexpr const wchar_t *Name = L"METASEQUOIA_IME_CONFIG_DIR";
    fs::path root_;
    std::wstring previous_;
};

constexpr std::string_view Changed =
    "[input]\ndefault_ime_mode = \"english\"\npunctuation_lock = \"english\"\nmode = \"japanese\"\n"
    "vim_mode_apps = [\n  'code.exe', # editor\n]\n[language_bar]\nshow_punctuation = false\n[keybindings]\n"
    "switch_language_ctrl = true\ntoggle_punctuation = \"Ctrl+Comma\"\n[general]\ncandidate_translations = true\n";
} // namespace

TEST_CASE(host_settings_are_built_from_the_loaded_config)
{
    ScopedConfigDirectory directory;
    directory.Load(Changed);
    const FanyImeHostSettings::Settings settings = BuildHostSettings();

    REQUIRE(settings.default_english);
    REQUIRE_EQ(settings.punctuation_lock, 2);
    REQUIRE(settings.japanese_mode);
    REQUIRE_EQ(settings.vim_mode_apps.size(), static_cast<std::size_t>(1));
    REQUIRE_EQ(settings.vim_mode_apps.front(), std::string("code.exe"));
    REQUIRE(settings.language_bar);
    REQUIRE(!settings.language_bar_punctuation);
    REQUIRE(settings.switch_language_ctrl);
    REQUIRE_EQ(settings.input_state_chords[2].key, 0xBCu);
    REQUIRE(settings.candidate_translations);
}

TEST_CASE(host_settings_revision_moves_only_when_the_content_does)
{
    ScopedConfigDirectory directory;
    directory.Load(Changed);
    REQUIRE(CurrentHostSettings().has_value());
    const HostSettingsPublication first = *CurrentHostSettings();
    REQUIRE(TakeHostSettingsToBroadcast().has_value());
    REQUIRE(!TakeHostSettingsToBroadcast().has_value());

    directory.Load(std::string(Changed) + "[appearance]\npage_size = 5\n");
    REQUIRE_EQ(CurrentHostSettings()->revision, first.revision);
    REQUIRE(!TakeHostSettingsToBroadcast().has_value());

    directory.Load("broken = [\n");
    REQUIRE_EQ(CurrentHostSettings()->revision, first.revision);

    directory.Load("[input]\nvim_mode_apps = [\"a.exe\"]\n");
    directory.Load("[input]\nvim_mode_apps = [\"b.exe\"]\n");
    const auto latest = TakeHostSettingsToBroadcast();
    REQUIRE(latest.has_value());
    REQUIRE(latest->revision > first.revision);
    REQUIRE_EQ(latest->settings.vim_mode_apps.size(), static_cast<std::size_t>(1));
    REQUIRE_EQ(latest->settings.vim_mode_apps.front(), std::string("b.exe"));

    const HANDLE lock =
        CreateFileW(directory.Path().c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(lock != INVALID_HANDLE_VALUE);
    InitImeConfig();
    CloseHandle(lock);
    REQUIRE_EQ(CurrentHostSettings()->revision, latest->revision);
}

TEST_CASE(host_settings_are_not_published_before_a_configuration_was_read)
{
    HostSettingsPublisher publisher;
    FanyImeHostSettings::Settings defaults;
    publisher.Changed(defaults);
    REQUIRE(!publisher.Current().has_value());
    REQUIRE(!publisher.TakeToBroadcast().has_value());

    publisher.Loaded(defaults);
    REQUIRE(publisher.Current().has_value());
    REQUIRE(publisher.TakeToBroadcast().has_value());
    publisher.Changed(defaults);
    REQUIRE(!publisher.TakeToBroadcast().has_value());
    defaults.language_bar = false;
    publisher.Changed(defaults);
    REQUIRE(publisher.TakeToBroadcast().has_value());
}

// Activation is acknowledged behind this call, and a load can hold the configuration lock for seconds.
TEST_CASE(host_settings_are_read_without_waiting_for_the_configuration_lock)
{
    ScopedConfigDirectory directory;
    directory.Load(Changed);
    std::atomic<bool> answered{false};
    std::thread reader;
    bool inTime = false;
    ReadLoadedImeConfig([&] {
        reader = std::thread([&] {
            const bool present = CurrentHostSettings().has_value();
            answered = present;
        });
        for (int i = 0; i < 3000 && !answered; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        inTime = answered;
    });
    reader.join();
    REQUIRE(inTime);
}

namespace
{
FanyImeHostSettings::Settings LoadedFresh(const ScopedConfigDirectory &directory, const std::string &config)
{
    directory.Load("");
    directory.Load(config);
    return CurrentHostSettings().value().settings;
}

std::string Line(std::string_view section, std::string_view key, std::string_view literal)
{
    return "[" + std::string(section) + "]\n" + std::string(key) + " = " + std::string(literal) + "\n";
}
} // namespace

TEST_CASE(host_settings_each_switch_moves_only_its_own_field_in_every_accepted_spelling)
{
    using FanyImeHostSettings::Settings;
    const struct
    {
        const char *section;
        const char *key;
        const char *literal;
        bool Settings::*field;
        bool value;
    } switches[] = {
        {"language_bar", "enabled", "\"False\"", &Settings::language_bar, false},
        {"language_bar", "show_ime_mode", "\"false\"", &Settings::language_bar_ime_mode, false},
        {"language_bar", "show_double_single_byte", "\"FALSE\"", &Settings::language_bar_double_single_byte, false},
        {"language_bar", "show_punctuation", "\"0\"", &Settings::language_bar_punctuation, false},
        {"keybindings", "switch_language_shift", "\"false\"", &Settings::switch_language_shift, false},
        {"keybindings", "switch_language_ctrl", "\"TRUE\"", &Settings::switch_language_ctrl, true},
        {"keybindings", "switch_language_ctrl_alt_space", "\"false\"", &Settings::switch_language_ctrl_alt_space,
         false},
        {"keybindings", "toggle_character_set_ctrl_shift_f", "\"false\"", &Settings::character_set_shortcut, false},
        {"keybindings", "toggle_japanese_ctrl_shift_r", "\"1\"", &Settings::japanese_shortcut, true},
        {"keybindings", "commit_pinyin_shift_enter", "\"False\"", &Settings::commit_pinyin_shift_enter, false},
        {"dr_dict", "enabled", "true", &Settings::dr_dict_enabled, true},
        {"dr_dict", "lookup_candidate_ctrl_shift_enter", "1", &Settings::dr_dict_lookup_candidate, true},
        {"general", "english_candidate_translations", "true", &Settings::english_candidate_translations, true},
        {"input", "tab_jumps_out_of_pair", "\"True\"", &Settings::tab_jumps_out_of_pair, true},
        {"input", "numpad_types_digits", "\"True\"", &Settings::numpad_types_digits, true},
        {"input", "default_ime_mode", "\"English\"", &Settings::default_english, true},
    };
    ScopedConfigDirectory directory;
    const Settings untouched = LoadedFresh(directory, "");
    for (const auto &entry : switches)
    {
        Settings expected = untouched;
        expected.*entry.field = entry.value;
        if (!(LoadedFresh(directory, Line(entry.section, entry.key, entry.literal)) == expected))
            throw std::runtime_error(std::string(entry.section) + "." + entry.key + " = " + entry.literal);
    }
    Settings both = untouched;
    both.candidate_translations = true;
    both.english_candidate_translations = true;
    REQUIRE(LoadedFresh(directory, Line("general", "candidate_translations", "true")) == both);
    Settings locked = untouched;
    locked.punctuation_lock = 1;
    REQUIRE(LoadedFresh(directory, Line("input", "punctuation_lock", "\"CHINESE\"")) == locked);
    REQUIRE(LoadedFresh(directory, Line("input", "mode", "\"Japanese\"")) == untouched);

    const std::string written = Line("language_bar", "enabled", "\"FALSE\"");
    directory.Load(written);
    std::ifstream input(directory.Path(), std::ios::binary);
    REQUIRE_EQ(std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()), written);
}

TEST_CASE(host_settings_only_true_and_one_turn_on_what_sends_text_out)
{
    ScopedConfigDirectory directory;
    const FanyImeHostSettings::Settings untouched = LoadedFresh(directory, "");
    for (const char *literal : {"\"true\"", "\"True\"", "\"1\"", "\"yes\"", "2", "-1", "1.0", "[true]"})
    {
        const std::string config = "[general]\ncandidate_translations = " + std::string(literal) +
                                   "\nenglish_candidate_translations = " + literal +
                                   "\n[dr_dict]\nenabled = " + literal +
                                   "\nlookup_candidate_ctrl_shift_enter = " + literal + "\n";
        if (!(LoadedFresh(directory, config) == untouched) || GetConfiguredCandidateTranslationsEnabled() ||
            GetConfiguredEnglishCandidateTranslationsEnabled() || GetConfiguredDrDictEnabled() ||
            GetConfiguredDrDictLookupCandidateHotkey())
            throw std::runtime_error(std::string("turned on by ") + literal);
    }
    const std::string chinese_on = "[general]\ncandidate_translations = true\n";
    for (const char *literal :
         {"\"true\"", "\"1\"", "\"false\"", "\"False\"", "\"no\"", "\"off\"", "\"\"", "0", "2", "0.0", "1.0", "[true]"})
    {
        LoadedFresh(directory, chinese_on + "english_candidate_translations = " + literal + "\n");
        if (!GetConfiguredCandidateTranslationsEnabled() || GetConfiguredEnglishCandidateTranslationsEnabled())
            throw std::runtime_error(std::string("english follows the Chinese switch with ") + literal);
    }
    for (const char *on : {"", "english_candidate_translations = true\n", "english_candidate_translations = 1\n"})
    {
        LoadedFresh(directory, chinese_on + on);
        REQUIRE(GetConfiguredEnglishCandidateTranslationsEnabled());
    }
}
