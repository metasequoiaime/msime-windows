#include "config/host_settings_view.h"

#include "config/host_setting_keys.h"
#include "config/ime_config.h"
#include "engine/contracts/vim_mode_apps.h"

#include <algorithm>
#include <mutex>
#include <utility>
#include <vector>

namespace
{
std::mutex g_vimModeAppsMutex;
std::vector<std::string> g_vimModeApps;

HostSettingsPublisher g_publisher;

namespace Configured
{
constexpr auto language_bar = &GetConfiguredLanguageBarEnabled;
constexpr auto language_bar_ime_mode = &GetConfiguredLanguageBarShowImeMode;
constexpr auto language_bar_double_single_byte = &GetConfiguredLanguageBarShowDoubleSingleByte;
constexpr auto language_bar_punctuation = &GetConfiguredLanguageBarShowPunctuation;
constexpr auto switch_language_shift = &GetConfiguredSwitchLanguageShiftEnabled;
constexpr auto switch_language_ctrl = &GetConfiguredSwitchLanguageCtrlEnabled;
constexpr auto switch_language_ctrl_alt_space = &GetConfiguredSwitchLanguageCtrlAltSpaceEnabled;
constexpr auto character_set_shortcut = &GetConfiguredCharacterSetShortcutEnabled;
constexpr auto japanese_shortcut = &GetConfiguredJapaneseShortcutEnabled;
constexpr auto commit_pinyin_shift_enter = &GetConfiguredPinyinCommitShortcutEnabled;
constexpr auto dr_dict_enabled = &GetConfiguredDrDictEnabled;
constexpr auto dr_dict_lookup_candidate = &GetConfiguredDrDictLookupCandidateHotkeySwitch;
constexpr auto candidate_translations = &GetConfiguredCandidateTranslationsEnabled;
constexpr auto english_candidate_translations = &GetConfiguredEnglishCandidateTranslationsEnabled;
constexpr auto tab_jumps_out_of_pair = &GetConfiguredTabJumpsOutOfPairEnabled;
} // namespace Configured

int PunctuationLockValue(const std::string &name)
{
    if (name == "chinese")
        return 1;
    return name == "english" ? 2 : 0;
}

std::string AsciiLower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
        return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : static_cast<char>(ch);
    });
    return text;
}

void AcceptSendingSpelling(toml::table &section, std::string_view key, const toml::node &node)
{
    const auto *number = node.as_integer();
    if (!node.is_boolean() && !(number && number->get() == 1))
        section.insert_or_assign(key, false);
}

void AcceptFlagSpelling(toml::table &section, std::string_view key, const toml::node &node)
{
    if (const auto *text = node.as_string())
    {
        const std::string word = AsciiLower(text->get());
        if (word == "true" || word == "1")
            section.insert_or_assign(key, true);
        else if (word == "false" || word == "0")
            section.insert_or_assign(key, false);
        return;
    }
    const auto *number = node.as_integer();
    if (number && number->get() != 0 && number->get() != 1)
        section.erase(key);
}
} // namespace

void HostSettingsPublisher::StoreLocked(FanyImeHostSettings::Settings settings)
{
    if (publication_.revision != 0 && settings == publication_.settings)
        return;
    publication_.settings = std::move(settings);
    ++publication_.revision;
}

void HostSettingsPublisher::Loaded(FanyImeHostSettings::Settings settings)
{
    std::lock_guard lock(mutex_);
    StoreLocked(std::move(settings));
}

void HostSettingsPublisher::Changed(FanyImeHostSettings::Settings settings)
{
    std::lock_guard lock(mutex_);
    if (publication_.revision != 0)
        StoreLocked(std::move(settings));
}

std::optional<HostSettingsPublication> HostSettingsPublisher::Current() const
{
    std::lock_guard lock(mutex_);
    if (publication_.revision == 0)
        return std::nullopt;
    return publication_;
}

std::optional<HostSettingsPublication> HostSettingsPublisher::TakeToBroadcast()
{
    std::lock_guard lock(mutex_);
    if (publication_.revision == broadcast_)
        return std::nullopt;
    broadcast_ = publication_.revision;
    return publication_;
}

void AcceptHostSpellings(toml::table &config)
{
    for (const HostSettingKeys::ConfigKey &entry : HostSettingKeys::ConfigKeys)
    {
        toml::table *section = config[entry.section].as_table();
        toml::node *node = section ? section->get(entry.key) : nullptr;
        if (!node)
            continue;
        if (entry.spelling == HostSettingKeys::Spelling::Flag)
            AcceptFlagSpelling(*section, entry.key, *node);
        else if (entry.spelling == HostSettingKeys::Spelling::FlagThatSendsTextOut)
            AcceptSendingSpelling(*section, entry.key, *node);
        else if (auto *text = node->as_string())
            text->get() = AsciiLower(text->get());
    }
}

FanyImeHostSettings::Settings BuildHostSettings()
{
    FanyImeHostSettings::Settings settings;
    settings.default_english = GetConfiguredDefaultImeMode() == "english";
    settings.punctuation_lock = PunctuationLockValue(GetConfiguredPunctuationLock());
    settings.japanese_mode = GetConfiguredInputMode() == "japanese";
    {
        std::lock_guard lock(g_vimModeAppsMutex);
        settings.vim_mode_apps = g_vimModeApps;
    }
#define FANY_IME_READ(Name, member, wire, section, key, factory, spelling) settings.member = Configured::member();
    FANY_IME_HOST_SWITCHES(FANY_IME_READ)
#undef FANY_IME_READ
    settings.input_state_chords =
        FanyImeInputStateShortcuts::Resolve(InputStateShortcutViews(GetConfiguredInputStateShortcuts())).bindings;
    return settings;
}

void PublishLoadedHostSettings(const std::string &configText)
{
    std::vector<std::string> apps = FanyImeVimModeApps::Parse(configText);
    {
        std::lock_guard lock(g_vimModeAppsMutex);
        g_vimModeApps = std::move(apps);
    }
    g_publisher.Loaded(BuildHostSettings());
}

void RepublishHostSettings()
{
    ReadLoadedImeConfig([] { g_publisher.Changed(BuildHostSettings()); });
}

std::optional<HostSettingsPublication> CurrentHostSettings()
{
    return g_publisher.Current();
}

std::optional<HostSettingsPublication> TakeHostSettingsToBroadcast()
{
    return g_publisher.TakeToBroadcast();
}
