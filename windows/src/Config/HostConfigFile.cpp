#include "HostConfigFile.h"

#include "../../../engine/contracts/input_state_shortcuts.h"
#include "../../../engine/contracts/key_chord.h"
#include "Ipc.h"
#include "Utils/FanyUtils.h"
#include "VimMode.h"

#include <algorithm>
#include <array>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace HostSettings
{
namespace ConfigFile
{
namespace
{
std::string TrimAscii(const std::string &value)
{
    size_t begin = 0;
    while (begin < value.size() && (value[begin] == ' ' || value[begin] == '\t' || value[begin] == '\r'))
    {
        ++begin;
    }
    size_t end = value.size();
    while (end > begin && (value[end - 1] == ' ' || value[end - 1] == '\t' || value[end - 1] == '\r'))
    {
        --end;
    }
    return value.substr(begin, end - begin);
}

std::string UnquoteTomlBasicString(const std::string &value)
{
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
    {
        return value.substr(1, value.size() - 2);
    }
    return value;
}

bool ParseTomlBool(const std::string &raw, bool fallback)
{
    const std::string value = FanyUtils::to_lower_copy(UnquoteTomlBasicString(TrimAscii(raw)));
    if (value == "true" || value == "1")
    {
        return true;
    }
    if (value == "false" || value == "0")
    {
        return false;
    }
    return fallback;
}

bool FanyImeHostSettings::Switches::*TakeSwitch(const std::string &section, const std::string &key,
                                                const std::string &raw, FanyImeHostSettings::Switches &values)
{
    for (const auto &definition : FanyImeHostSettings::SwitchDefinitions)
    {
        if (section == definition.section && key == definition.key)
        {
            values.*definition.member = ParseTomlBool(raw, FanyImeHostSettings::Switches{}.*definition.member);
            return definition.member;
        }
    }
    return nullptr;
}

// Build a wide path and open it as such. A narrow std::string path would be opened through the
// ANSI code page, which cannot round-trip a non-ASCII (e.g. Chinese) user profile path on a
// non-UTF-8 system, so the TSF would read the wrong file or fail to find the config.
// GetEnvironmentVariableW rather than _wgetenv: the CRT variant is deprecated (C4996) because
// it hands out a pointer into a buffer another thread can invalidate, and this DLL runs inside
// arbitrary hosts.
std::wstring EnvironmentValue(const wchar_t *name)
{
    std::wstring value(MAX_PATH, L'\0');
    DWORD length = GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size()));
    if (length > value.size())
    {
        // The variable is longer than MAX_PATH; length is now the required size including the NUL.
        value.resize(length);
        length = GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size()));
    }
    if (length == 0 || length > value.size())
    {
        return {};
    }
    value.resize(length);
    return value;
}

// The data directory recorded for the current account under HKCU (other accounts fall back to
// their own %LOCALAPPDATA%\metasequoiaime). This DLL is also built 32-bit and loads into 32-bit
// hosts, so KEY_WOW64_64KEY is mandatory: without it the read is redirected to Wow6432Node,
// where the 64-bit setup never wrote anything.
std::wstring InstalledDataDir()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Metasequoia\\MetasequoiaIME", 0,
                      KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
    {
        return {};
    }

    DWORD type = 0;
    DWORD bytes = 0;
    if (RegQueryValueExW(key, L"DataDir", nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS || type != REG_SZ ||
        bytes < sizeof(wchar_t))
    {
        RegCloseKey(key);
        return {};
    }

    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    const LSTATUS status =
        RegQueryValueExW(key, L"DataDir", nullptr, &type, reinterpret_cast<LPBYTE>(value.data()), &bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS)
    {
        return {};
    }
    // REG_SZ carries no guaranteed terminator and the stored length may or may not include one.
    value.resize(std::wcslen(value.c_str()));
    return value;
}

// Same resolution order as the Server (server/src/utils/ime_paths.cpp) and the engine
// (engine/core/data_path.h): environment override, then the location chosen during setup, then
// the default under LocalAppData. All three must agree or the TSF reads a different config than
// the one the Server writes.
std::filesystem::path SharedDataDirectory()
{
    const std::wstring fromEnv = EnvironmentValue(L"METASEQUOIA_IME_DATA_DIR");
    if (!fromEnv.empty() && std::filesystem::path(fromEnv).is_absolute())
    {
        return fromEnv;
    }

    const std::wstring installed = InstalledDataDir();
    if (!installed.empty() && std::filesystem::path(installed).is_absolute())
    {
        return installed;
    }

    const std::wstring localAppData = EnvironmentValue(L"LOCALAPPDATA");
    if (localAppData.empty())
    {
        return {};
    }
    return std::filesystem::path(localAppData) / L"metasequoiaime";
}

std::filesystem::path SharedConfigPath()
{
    const std::filesystem::path directory = SharedDataDirectory();
    if (directory.empty())
    {
        return {};
    }
    return directory / L"config.toml";
}

bool OpenConfig(std::ifstream &input)
{
    const std::filesystem::path configPath = SharedConfigPath();
    if (configPath.empty())
    {
        return false;
    }
    input.open(configPath);
    return static_cast<bool>(input);
}

std::filesystem::path StampConfig(WIN32_FILE_ATTRIBUTE_DATA &attributes)
{
    std::filesystem::path path = SharedConfigPath();
    if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes))
    {
        return {};
    }
    return path;
}
} // namespace

Read<BOOL> DefaultImeModeChinese()
{
    std::ifstream input;
    if (!OpenConfig(input))
    {
        return {TRUE, false};
    }

    bool inInputSection = false;
    std::string line;
    while (std::getline(input, line))
    {
        const size_t comment = line.find('#');
        if (comment != std::string::npos)
        {
            line = line.substr(0, comment);
        }
        line = TrimAscii(line);
        if (line.empty())
        {
            continue;
        }
        if (line.front() == '[' && line.back() == ']')
        {
            inInputSection = (line == "[input]");
            continue;
        }
        if (!inInputSection)
        {
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
        {
            continue;
        }
        const std::string key = TrimAscii(line.substr(0, eq));
        if (key != "default_ime_mode")
        {
            continue;
        }
        const std::string value = FanyUtils::to_lower_copy(UnquoteTomlBasicString(TrimAscii(line.substr(eq + 1))));
        return {value != "english", true};
    }
    return {TRUE, true};
}

Read<std::optional<int>> PunctuationLock()
{
    std::ifstream input;
    if (!OpenConfig(input))
    {
        return {std::nullopt, false};
    }

    bool inInputSection = false;
    std::string line;
    while (std::getline(input, line))
    {
        const size_t comment = line.find('#');
        if (comment != std::string::npos)
        {
            line = line.substr(0, comment);
        }
        line = TrimAscii(line);
        if (line.empty())
        {
            continue;
        }
        if (line.front() == '[' && line.back() == ']')
        {
            inInputSection = (line == "[input]");
            continue;
        }
        if (!inInputSection)
        {
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
        {
            continue;
        }
        const std::string key = TrimAscii(line.substr(0, eq));
        if (key != "punctuation_lock")
        {
            continue;
        }
        const std::string value = FanyUtils::to_lower_copy(UnquoteTomlBasicString(TrimAscii(line.substr(eq + 1))));
        if (value == "chinese")
        {
            return {Global::PunctuationLock::AlwaysChinese, true};
        }
        if (value == "english")
        {
            return {Global::PunctuationLock::AlwaysEnglish, true};
        }
        return {Global::PunctuationLock::Follow, true};
    }
    if (input.bad())
    {
        return {std::nullopt, false};
    }
    return {Global::PunctuationLock::Follow, true};
}

Read<BOOL> JapaneseInputMode()
{
    std::ifstream input;
    if (!OpenConfig(input))
    {
        return {FALSE, false};
    }

    bool inInputSection = false;
    std::string line;
    while (std::getline(input, line))
    {
        const size_t comment = line.find('#');
        if (comment != std::string::npos)
        {
            line = line.substr(0, comment);
        }
        line = TrimAscii(line);
        if (line.empty())
        {
            continue;
        }
        if (line.front() == '[' && line.back() == ']')
        {
            inInputSection = (line == "[input]");
            continue;
        }
        if (!inInputSection)
        {
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
        {
            continue;
        }
        const std::string key = TrimAscii(line.substr(0, eq));
        if (key != "mode")
        {
            continue;
        }
        const std::string value = FanyUtils::to_lower_copy(UnquoteTomlBasicString(TrimAscii(line.substr(eq + 1))));
        return {value == "japanese", true};
    }
    return {FALSE, true};
}

Read<FanyImeHostSettings::Switches> LanguageBar()
{
    FanyImeHostSettings::Switches result;

    std::ifstream input;
    if (!OpenConfig(input))
    {
        return {result, false};
    }

    std::string section;
    std::string line;
    while (std::getline(input, line))
    {
        const size_t comment = line.find('#');
        if (comment != std::string::npos)
        {
            line = line.substr(0, comment);
        }
        line = TrimAscii(line);
        if (line.empty())
        {
            continue;
        }
        if (line.front() == '[' && line.back() == ']')
        {
            section = line.substr(1, line.size() - 2);
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
        {
            continue;
        }
        TakeSwitch(section, TrimAscii(line.substr(0, eq)), line.substr(eq + 1), result);
    }

    return {result, true};
}

namespace
{
Read<KeyFile> ParseSwitchLanguageHotkeys(const std::filesystem::path &configPath)
{
    KeyFile result;
    std::array<std::string, FanyImeInputStateShortcuts::Definitions.size()> shortcutValues;
    auto values = FanyImeInputStateShortcuts::Defaults();
    std::ifstream input(configPath);
    if (!input)
    {
        return {result, false};
    }

    std::string section;
    bool sawShift = false;
    bool sawCtrlAltSpace = false;
    std::string line;
    while (std::getline(input, line))
    {
        const size_t comment = line.find('#');
        if (comment != std::string::npos)
        {
            line = line.substr(0, comment);
        }
        line = TrimAscii(line);
        if (line.empty())
        {
            continue;
        }
        if (line.front() == '[' && line.back() == ']')
        {
            section = line.substr(1, line.size() - 2);
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
        {
            continue;
        }
        const std::string key = TrimAscii(line.substr(0, eq));
        const std::string raw = line.substr(eq + 1);
        const auto taken = TakeSwitch(section, key, raw, result.switches);
        sawShift = sawShift || taken == &FanyImeHostSettings::Switches::switch_language_shift;
        sawCtrlAltSpace = sawCtrlAltSpace || taken == &FanyImeHostSettings::Switches::switch_language_ctrl_alt_space;
        if (section != "keybindings")
        {
            continue;
        }
        if (key == "switch_language" && !sawShift && !sawCtrlAltSpace)
        {
            // Legacy array: switch_language = ["Ctrl+Space", "Shift"]
            result.switches.switch_language_shift = raw.find("Shift") != std::string::npos;
            result.switches.switch_language_ctrl_alt_space =
                raw.find("Ctrl+Alt+Space") != std::string::npos || raw.find("Ctrl+Space") != std::string::npos;
        }
        for (std::size_t i = 0; i < values.size(); ++i)
            if (key == FanyImeInputStateShortcuts::Definitions[i].key)
            {
                shortcutValues[i] = FanyImeKeyChord::TomlString(raw);
                values[i] = shortcutValues[i];
            }
    }
    result.input_state = FanyImeInputStateShortcuts::Resolve(values);
    return {result, true};
}

// The key sink asks for these hotkeys on every key down and key up, on the host's UI thread.
// Resolving the path (environment + registry) and parsing the whole config.toml each time cost
// up to four file reads per keystroke. The path cannot change for the life of the host process
// (the environment is fixed and DataDir only changes on reinstall), so it is resolved once; the
// file is re-parsed only when its timestamp or size changes, checked at most once per interval
// so a settings change still lands within a second. Everything here is constant-initialized:
// this DLL avoids global constructors and is built with /Zc:threadSafeInit-.
constexpr ULONGLONG kHotkeyConfigRecheckMs = 1000;

struct HotkeyConfigCache
{
    bool pathResolved = false;
    bool haveStamp = false;
    ULONGLONG checkedTick = 0;
    FILETIME lastWrite = {};
    DWORD sizeLow = 0;
    DWORD sizeHigh = 0;
    bool readable = false;
    KeyFile value;
};

SRWLOCK g_hotkeyConfigLock = SRWLOCK_INIT;
HotkeyConfigCache g_hotkeyConfig;
// Heap-allocated on first use and intentionally never freed, so it needs no global destructor.
std::filesystem::path *g_hotkeyConfigPath = nullptr;
} // namespace

Read<KeyFile> SwitchLanguageHotkeys()
{
    AcquireSRWLockExclusive(&g_hotkeyConfigLock);
    Read<KeyFile> result{g_hotkeyConfig.value, g_hotkeyConfig.readable};
    try
    {
        if (!g_hotkeyConfig.pathResolved)
        {
            g_hotkeyConfig.pathResolved = true;
            const std::filesystem::path configPath = SharedConfigPath();
            if (!configPath.empty())
            {
                g_hotkeyConfigPath = new std::filesystem::path(configPath);
            }
        }

        const ULONGLONG now = GetTickCount64();
        const bool due = !g_hotkeyConfig.haveStamp || now - g_hotkeyConfig.checkedTick >= kHotkeyConfigRecheckMs;
        if (g_hotkeyConfigPath != nullptr && due)
        {
            g_hotkeyConfig.checkedTick = now;
            WIN32_FILE_ATTRIBUTE_DATA attributes{};
            if (GetFileAttributesExW(g_hotkeyConfigPath->c_str(), GetFileExInfoStandard, &attributes))
            {
                const bool changed = !g_hotkeyConfig.haveStamp ||
                                     CompareFileTime(&attributes.ftLastWriteTime, &g_hotkeyConfig.lastWrite) != 0 ||
                                     attributes.nFileSizeLow != g_hotkeyConfig.sizeLow ||
                                     attributes.nFileSizeHigh != g_hotkeyConfig.sizeHigh;
                if (changed)
                {
                    const Read<KeyFile> parsed = ParseSwitchLanguageHotkeys(*g_hotkeyConfigPath);
                    g_hotkeyConfig.value = parsed.value;
                    g_hotkeyConfig.readable = parsed.readable;
                    g_hotkeyConfig.lastWrite = attributes.ftLastWriteTime;
                    g_hotkeyConfig.sizeLow = attributes.nFileSizeLow;
                    g_hotkeyConfig.sizeHigh = attributes.nFileSizeHigh;
                    g_hotkeyConfig.haveStamp = true;
                }
            }
            else
            {
                // A missing config means defaults, as the uncached read returned; the stamp
                // stays unset so the file is picked up as soon as the Server writes it.
                g_hotkeyConfig.value = KeyFile{};
                g_hotkeyConfig.readable = false;
                g_hotkeyConfig.haveStamp = false;
            }
        }
        result = {g_hotkeyConfig.value, g_hotkeyConfig.readable};
    }
    catch (...)
    {
        // Keep the last known hotkeys; a read failure must not take the key path down.
    }
    ReleaseSRWLockExclusive(&g_hotkeyConfigLock);
    return result;
}

// Same one-second stamp cache as the hotkeys above: the key sink asks for this on every
// translation chord while the settings page writes the file underneath it. Constant-initialized,
// so the local statics carry no guard variable and no destructor even with /Zc:threadSafeInit-.
Read<bool> CandidateTranslationsEnabled()
{
    struct Cache
    {
        ULONGLONG checkedTick = 0;
        FILETIME lastWrite{};
        DWORD sizeLow = 0;
        DWORD sizeHigh = 0;
        bool checked = false;
        bool haveStamp = false;
        bool readable = false;
        bool value = false;
    };
    static Cache cache;
    static SRWLOCK lock = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&lock);
    const ULONGLONG now = GetTickCount64();
    if (!cache.checked || now - cache.checkedTick >= kHotkeyConfigRecheckMs)
    {
        cache.checked = true;
        cache.checkedTick = now;
        try
        {
            WIN32_FILE_ATTRIBUTE_DATA attributes{};
            const std::filesystem::path path = StampConfig(attributes);
            if (path.empty())
            {
                cache.readable = false;
                cache.value = false;
                cache.haveStamp = false;
            }
            else if (!cache.haveStamp || CompareFileTime(&attributes.ftLastWriteTime, &cache.lastWrite) != 0 ||
                     attributes.nFileSizeLow != cache.sizeLow || attributes.nFileSizeHigh != cache.sizeHigh)
            {
                cache.haveStamp = true;
                cache.lastWrite = attributes.ftLastWriteTime;
                cache.sizeLow = attributes.nFileSizeLow;
                cache.sizeHigh = attributes.nFileSizeHigh;
                bool parsed = false;
                std::ifstream input(path, std::ios::binary);
                if (!input)
                {
                    cache.haveStamp = false;
                    cache.readable = false;
                }
                else
                {
                    std::string section;
                    std::string line;
                    while (std::getline(input, line))
                    {
                        const size_t comment = line.find('#');
                        if (comment != std::string::npos)
                        {
                            line = line.substr(0, comment);
                        }
                        line = TrimAscii(line);
                        if (line.empty())
                        {
                            continue;
                        }
                        if (line.front() == '[' && line.back() == ']')
                        {
                            section = line.substr(1, line.size() - 2);
                            continue;
                        }
                        const size_t eq = line.find('=');
                        if (eq == std::string::npos)
                        {
                            continue;
                        }
                        FanyImeHostSettings::Switches seen;
                        TakeSwitch(section, TrimAscii(line.substr(0, eq)), line.substr(eq + 1), seen);
                        parsed = seen.candidate_translations || seen.english_candidate_translations || parsed;
                    }
                    cache.value = parsed;
                    cache.readable = true;
                }
            }
        }
        catch (...)
        {
            cache.readable = false;
            cache.value = false;
            cache.haveStamp = false;
        }
    }
    const Read<bool> result{cache.value, cache.readable};
    ReleaseSRWLockExclusive(&lock);
    return result;
}

Read<bool> VimModeEnabled()
{
    struct Cache
    {
        ULONGLONG checkedTick = 0;
        FILETIME lastWrite{};
        DWORD sizeLow = 0;
        DWORD sizeHigh = 0;
        bool checked = false;
        bool haveStamp = false;
        bool readable = false;
        bool enabled = false;
    };
    static Cache cache;
    static SRWLOCK lock = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&lock);
    const ULONGLONG now = GetTickCount64();
    if (!cache.checked || now - cache.checkedTick >= 1000)
    {
        cache.checked = true;
        cache.checkedTick = now;
        try
        {
            WIN32_FILE_ATTRIBUTE_DATA attributes{};
            const std::filesystem::path path = StampConfig(attributes);
            if (path.empty())
            {
                cache.readable = false;
                cache.enabled = false;
                cache.haveStamp = false;
            }
            else if (!cache.haveStamp || CompareFileTime(&attributes.ftLastWriteTime, &cache.lastWrite) != 0 ||
                     attributes.nFileSizeLow != cache.sizeLow || attributes.nFileSizeHigh != cache.sizeHigh)
            {
                cache.enabled = false;
                cache.haveStamp = true;
                cache.lastWrite = attributes.ftLastWriteTime;
                cache.sizeLow = attributes.nFileSizeLow;
                cache.sizeHigh = attributes.nFileSizeHigh;
                std::ifstream input(path, std::ios::binary);
                const std::string config((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
                if (!input.is_open() || input.bad())
                {
                    // A temporary sharing/read failure must be retried even if the file stamp is unchanged.
                    cache.haveStamp = false;
                    cache.readable = false;
                }
                else
                {
                    cache.enabled = VimMode::EnabledForProcess(
                        config, FanyUtils::wstring_to_string(FanyUtils::GetCurrentProcessName()));
                    cache.readable = true;
                }
            }
        }
        catch (...)
        {
            cache.readable = false;
            cache.enabled = false;
            cache.haveStamp = false;
        }
    }
    const Read<bool> result{cache.enabled, cache.readable};
    ReleaseSRWLockExclusive(&lock);
    return result;
}
} // namespace ConfigFile
} // namespace HostSettings
