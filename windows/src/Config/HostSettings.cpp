#include "HostSettings.h"

#include "../../../engine/contracts/vim_mode_apps.h"
#include "HostConfigFile.h"
#include "PunctuationLock.h"
#include "Ipc.h"
#include "Utils/FanyUtils.h"

#include <cstdint>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <vector>

namespace HostSettings
{
namespace
{
using FanyImeHostSettings::Settings;
using FanyImeHostSettings::Switches;
namespace Field = FanyImeHostSettings::Field;

thread_local const HostSettingsChannel::Link *boundLink = nullptr;

std::shared_mutex g_lastReceivedMutex;
std::optional<Settings> g_lastReceived;

const Settings *Current()
{
    return boundLink ? boundLink->Current() : nullptr;
}

void Remember(const Settings &settings)
{
    const std::unique_lock<std::shared_mutex> lock(g_lastReceivedMutex);
    g_lastReceived = settings;
}

bool CurrentProcessListed(const std::vector<std::string> &apps)
{
    try
    {
        return FanyImeVimModeApps::Lists(apps, FanyUtils::wstring_to_string(FanyUtils::GetCurrentProcessName()));
    }
    catch (...)
    {
        return false;
    }
}

template <typename Member, typename Value>
bool Take(const Settings &settings, std::uint32_t field, Member Settings::*member, Value &value)
{
    if ((settings.present & field) == 0)
        return false;
    value = settings.*member;
    return true;
}

constexpr std::uint32_t LanguageBarFields =
    Field::LanguageBar | Field::LanguageBarImeMode | Field::LanguageBarDoubleSingleByte | Field::LanguageBarPunctuation;
constexpr std::uint32_t KeyFields =
    Field::Switches & ~(LanguageBarFields | Field::CandidateTranslations | Field::EnglishCandidateTranslations);

bool OverlaySwitches(const Settings &settings, Switches &values, std::uint32_t wanted)
{
    constexpr std::uint32_t lookup = Field::DrDictEnabled | Field::DrDictLookupCandidate;
    const bool lookupCarried = (settings.present & lookup) == lookup;
    for (const auto &definition : FanyImeHostSettings::SwitchDefinitions)
        if ((settings.present & definition.field) != 0 && (lookupCarried || (definition.field & lookup) == 0))
            values.*definition.member = settings.*definition.member;
    return (settings.present & wanted) == wanted;
}

template <typename Overlay, typename ReadFile> auto Answer(Overlay overlay, ReadFile readFile)
{
    using Value = decltype(readFile().value);
    const Settings *current = Current();
    if (current)
    {
        Value value{};
        if (overlay(*current, value))
            return value;
    }
    auto file = readFile();
    if (!file.readable)
    {
        const std::shared_lock<std::shared_mutex> lock(g_lastReceivedMutex);
        if (g_lastReceived)
            overlay(*g_lastReceived, file.value);
    }
    if (current)
        overlay(*current, file.value);
    return file.value;
}
} // namespace

void Bind(const HostSettingsChannel::Link *link)
{
    boundLink = link;
}

bool Apply(HostSettingsChannel::Link &link)
{
    const Settings *settings = link.Apply();
    if (!settings)
        return false;
    Remember(*settings);
    return true;
}

bool ConfiguredDefaultImeModeIsChinese()
{
    return Answer(
               [](const Settings &settings, BOOL &value) {
                   bool english = false;
                   if (!Take(settings, Field::DefaultEnglish, &Settings::default_english, english))
                       return false;
                   value = !english;
                   return true;
               },
               ConfigFile::DefaultImeModeChinese) != FALSE;
}

bool JapaneseInputMode()
{
    return Answer([](const Settings &settings,
                     BOOL &value) { return Take(settings, Field::JapaneseMode, &Settings::japanese_mode, value); },
                  ConfigFile::JapaneseInputMode) != FALSE;
}

void RefreshPunctuationLock()
{
    if (PunctuationLock::HeldBySnapshot())
        return;
    const auto file = ConfigFile::PunctuationLock();
    if (file.readable && file.value)
        PunctuationLock::ReadFromFile(*file.value);
}

LanguageBarVisibility LanguageBar()
{
    const Switches switches = Answer(
        [](const Settings &settings, Switches &values) { return OverlaySwitches(settings, values, LanguageBarFields); },
        ConfigFile::LanguageBar);
    LanguageBarVisibility bar;
    bar.enabled = switches.language_bar;
    bar.ime_mode = switches.language_bar_ime_mode;
    bar.double_single_byte = switches.language_bar_double_single_byte;
    bar.punctuation = switches.language_bar_punctuation;
    return bar;
}

Hotkeys SwitchLanguageHotkeys()
{
    const ConfigFile::KeyFile answer = Answer(
        [](const Settings &settings, ConfigFile::KeyFile &keys) {
            bool all = OverlaySwitches(settings, keys.switches, KeyFields);
            for (std::size_t i = 0; i < settings.input_state_chords.size(); ++i)
                if ((settings.present & (Field::Chord0 << i)) != 0)
                    keys.input_state.bindings[i] = settings.input_state_chords[i];
                else
                    all = false;
            return all;
        },
        ConfigFile::SwitchLanguageHotkeys);
    const Switches &switches = answer.switches;
    Hotkeys hotkeys;
    hotkeys.shift = switches.switch_language_shift;
    hotkeys.ctrl = switches.switch_language_ctrl;
    hotkeys.ctrl_alt_space = switches.switch_language_ctrl_alt_space;
    hotkeys.character_set_ctrl_shift_f = switches.character_set_shortcut;
    hotkeys.japanese_ctrl_shift_r = switches.japanese_shortcut;
    hotkeys.commit_pinyin_shift_enter = switches.commit_pinyin_shift_enter;
    hotkeys.dr_dict_lookup_candidate = switches.dr_dict_enabled && switches.dr_dict_lookup_candidate;
    hotkeys.input_state = answer.input_state;
    hotkeys.switches = switches;
    return hotkeys;
}

bool CandidateTranslationsEnabled()
{
    return Answer(
        [](const Settings &settings, bool &enabled) {
            bool chinese = false;
            bool english = false;
            const bool hasChinese =
                Take(settings, Field::CandidateTranslations, &Settings::candidate_translations, chinese);
            const bool hasEnglish =
                Take(settings, Field::EnglishCandidateTranslations, &Settings::english_candidate_translations, english);
            if (!chinese && !english && !(hasChinese && hasEnglish))
                return false;
            enabled = chinese || english;
            return true;
        },
        ConfigFile::CandidateTranslationsEnabled);
}

bool VimModeEnabled()
{
    return Answer(
        [](const Settings &settings, bool &enabled) {
            if ((settings.present & Field::VimModeApps) == 0)
                return false;
            enabled = CurrentProcessListed(settings.vim_mode_apps);
            return true;
        },
        ConfigFile::VimModeEnabled);
}
} // namespace HostSettings
