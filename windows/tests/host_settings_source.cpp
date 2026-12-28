#include <Windows.h>

#include "Config/HostSettings.h"
#include "Config/PunctuationLock.h"
#include "IPC/Ipc.h"
#include "Utils/FanyUtils.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <memory>

namespace
{
using FanyImeHostSettings::Settings;
using HostSettingsChannel::Link;
namespace Field = FanyImeHostSettings::Field;
namespace Lock = Global::PunctuationLock;

int failures = 0;

#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expr))                                                                                                   \
        {                                                                                                              \
            std::cerr << "line " << __LINE__ << ": " #expr "\n";                                                       \
            ++failures;                                                                                                \
        }                                                                                                              \
    } while (false)

std::filesystem::path config;

void Write(const char *text)
{
    std::ofstream(config, std::ios::trunc) << text;
}

struct Exclusive
{
    HANDLE handle = CreateFileW(config.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    ~Exclusive()
    {
        CloseHandle(handle);
    }
};

struct Instance
{
    std::atomic<void *> pipe{this};
    std::atomic<unsigned> connection{1};
    HostSettings::PunctuationLock::Connection lock{pipe, connection};
    Link link{pipe, connection, lock};
    std::uint32_t revision = 0;

    Instance()
    {
        HostSettings::Bind(&link);
    }
    ~Instance()
    {
        HostSettings::Bind(nullptr);
    }
    bool Receive(const Settings &settings)
    {
        return Deliver(settings) && HostSettings::Apply(link);
    }
    bool Deliver(const Settings &settings)
    {
        bool posted = false;
        for (const std::wstring &frame : FanyImeHostSettings::Encode(settings, ++revision))
        {
            wchar_t data[FanyImeHostSettings::PacketChars]{};
            frame.copy(data, frame.size());
            posted = link.Receive(data, connection.load());
        }
        return posted;
    }
};

constexpr const char *FileText = "[input]\ndefault_ime_mode = \"english\"\nmode = \"japanese\"\n"
                                 "punctuation_lock = \"chinese\"\n[language_bar]\nshow_punctuation = false\n";

Settings EverythingChanged()
{
    Settings settings;
    settings.default_english = true;
    settings.punctuation_lock = Lock::AlwaysEnglish;
    settings.japanese_mode = true;
    settings.vim_mode_apps = {FanyUtils::wstring_to_string(FanyUtils::GetCurrentProcessName())};
    settings.language_bar = false;
    settings.language_bar_ime_mode = false;
    settings.language_bar_double_single_byte = false;
    settings.language_bar_punctuation = false;
    settings.switch_language_shift = false;
    settings.switch_language_ctrl = true;
    settings.switch_language_ctrl_alt_space = false;
    settings.character_set_shortcut = false;
    settings.japanese_shortcut = true;
    settings.commit_pinyin_shift_enter = false;
    settings.input_state_chords = {{{'A', 3}, {'B', 3}, {0, 0}}};
    settings.dr_dict_enabled = true;
    settings.dr_dict_lookup_candidate = true;
    settings.english_candidate_translations = true;
    settings.tab_jumps_out_of_pair = true;
    settings.numpad_types_digits = true;
    return settings;
}

void NothingReceivedYet()
{
    Instance instance;
    Global::hostState.PunctuationLockMode.store(Lock::AlwaysEnglish);
    CHECK(HostSettings::ConfiguredDefaultImeModeIsChinese());
    HostSettings::RefreshPunctuationLock();
    CHECK(Global::hostState.PunctuationLockMode.load() == Lock::AlwaysEnglish);

    Write(FileText);
    CHECK(!HostSettings::ConfiguredDefaultImeModeIsChinese());
    CHECK(HostSettings::JapaneseInputMode());
    CHECK(!HostSettings::LanguageBar().punctuation);
    HostSettings::RefreshPunctuationLock();
    CHECK(Global::hostState.PunctuationLockMode.load() == Lock::AlwaysChinese);
}

void TheSnapshotAnswersEverything()
{
    Write("");
    Instance instance;
    CHECK(instance.Receive(EverythingChanged()));
    CHECK(!HostSettings::ConfiguredDefaultImeModeIsChinese());
    CHECK(HostSettings::JapaneseInputMode());
    CHECK(Global::hostState.PunctuationLockMode.load() == Lock::AlwaysEnglish);
    const auto bar = HostSettings::LanguageBar();
    CHECK(!bar.enabled && !bar.ime_mode && !bar.double_single_byte && !bar.punctuation);
    const auto keys = HostSettings::SwitchLanguageHotkeys();
    CHECK(!keys.shift && keys.ctrl && !keys.ctrl_alt_space);
    CHECK(!keys.character_set_ctrl_shift_f && keys.japanese_ctrl_shift_r && !keys.commit_pinyin_shift_enter);
    CHECK(keys.dr_dict_lookup_candidate);
    CHECK(keys.input_state.bindings[0].key == 'A' && keys.input_state.bindings[1].key == 'B' &&
          keys.input_state.bindings[2].key == 0);
    CHECK(keys.switches.tab_jumps_out_of_pair);
    CHECK(keys.switches.numpad_types_digits);
    CHECK(HostSettings::CandidateTranslationsEnabled());
    CHECK(HostSettings::VimModeEnabled());

    Settings partial = EverythingChanged();
    partial.dr_dict_enabled = false;
    partial.english_candidate_translations = false;
    partial.candidate_translations = true;
    partial.vim_mode_apps = {"other.exe"};
    CHECK(instance.Receive(partial));
    CHECK(!HostSettings::SwitchLanguageHotkeys().dr_dict_lookup_candidate);
    CHECK(HostSettings::CandidateTranslationsEnabled());
    CHECK(!HostSettings::VimModeEnabled());
}

void EachFieldComesFromItsOwnSource()
{
    Write("");
    Instance instance;
    Settings settings;
    settings.language_bar_ime_mode = false;
    settings.character_set_shortcut = false;
    CHECK(instance.Receive(settings));
    CHECK(!HostSettings::LanguageBar().ime_mode && HostSettings::LanguageBar().double_single_byte);
    CHECK(!HostSettings::SwitchLanguageHotkeys().character_set_ctrl_shift_f &&
          HostSettings::SwitchLanguageHotkeys().commit_pinyin_shift_enter);

    Write("[input]\ndefault_ime_mode = \"english\"\nmode = \"japanese\"\npunctuation_lock = \"chinese\"\n"
          "[language_bar]\nshow_punctuation = false\nshow_ime_mode = false\n");
    Settings older;
    older.present &= ~(Field::DefaultEnglish | Field::PunctuationLock | Field::LanguageBarPunctuation);
    Global::hostState.PunctuationLockMode.store(Lock::Follow);
    CHECK(instance.Receive(older));
    CHECK(!HostSettings::ConfiguredDefaultImeModeIsChinese());
    CHECK(!HostSettings::JapaneseInputMode());
    CHECK(!HostSettings::LanguageBar().punctuation && HostSettings::LanguageBar().ime_mode);
    HostSettings::RefreshPunctuationLock();
    CHECK(Global::hostState.PunctuationLockMode.load() == Lock::AlwaysChinese);
}

Settings Locked(int lock)
{
    Settings settings;
    settings.punctuation_lock = lock;
    return settings;
}

int StoredLock()
{
    return Global::hostState.PunctuationLockMode.load();
}

void TheFileCannotMoveTheLockFromTheMomentASnapshotArrives()
{
    Write("[input]\npunctuation_lock = \"chinese\"\n");
    Instance instance;
    CHECK(instance.Deliver(Locked(Lock::AlwaysEnglish)));
    HostSettings::RefreshPunctuationLock();
    CHECK(StoredLock() == Lock::AlwaysEnglish);
    CHECK(HostSettings::Apply(instance.link));
    HostSettings::RefreshPunctuationLock();
    CHECK(StoredLock() == Lock::AlwaysEnglish);
}

void OneConnectedSnapshotHoldsTheLockForEveryThread()
{
    Write("[input]\npunctuation_lock = \"chinese\"\n");
    Instance holder;
    CHECK(holder.Deliver(Locked(Lock::Follow)));
    std::thread([] {
        Instance newcomer;
        HostSettings::RefreshPunctuationLock();
        CHECK(StoredLock() == Lock::Follow);
    }).join();
}

void APushedValueIsOnlyHeardWithoutASnapshot()
{
    Write("");
    Instance instance;
    HostSettings::PunctuationLock::Pushed(Lock::AlwaysEnglish);
    CHECK(StoredLock() == Lock::AlwaysEnglish);

    CHECK(instance.Receive(Locked(Lock::AlwaysChinese)));
    HostSettings::PunctuationLock::Pushed(Lock::AlwaysEnglish);
    CHECK(StoredLock() == Lock::AlwaysChinese);
    CHECK(instance.Receive(Locked(Lock::Follow)));
    CHECK(StoredLock() == Lock::Follow);
}

void WhatDoesNotCarryTheLockDoesNotHoldIt()
{
    Write("[input]\npunctuation_lock = \"chinese\"\n");
    Instance instance;
    Settings older = Locked(Lock::AlwaysEnglish);
    older.present &= ~Field::PunctuationLock;
    Global::hostState.PunctuationLockMode.store(Lock::Follow);
    CHECK(instance.Receive(older));
    CHECK(StoredLock() == Lock::Follow);
    HostSettings::RefreshPunctuationLock();
    CHECK(StoredLock() == Lock::AlwaysChinese);

    CHECK(instance.Receive(Locked(Lock::AlwaysEnglish)));
    Settings oversized = Locked(Lock::AlwaysEnglish);
    oversized.vim_mode_apps.assign(400, "a-rather-long-program-name.exe");
    CHECK(!instance.Receive(oversized));
    HostSettings::RefreshPunctuationLock();
    CHECK(StoredLock() == Lock::AlwaysChinese);
}

void TheFileTakesTheLockBackOnceEveryHolderIsGone()
{
    Write("[input]\npunctuation_lock = \"chinese\"\n");
    {
        Instance first;
        CHECK(first.Receive(Locked(Lock::AlwaysEnglish)));
        first.pipe = nullptr;
        HostSettings::RefreshPunctuationLock();
        CHECK(StoredLock() == Lock::AlwaysChinese);
        first.pipe = &first;
        first.connection.store(2);
        HostSettings::PunctuationLock::Pushed(Lock::Follow);
        CHECK(StoredLock() == Lock::Follow);

        CHECK(first.Receive(Locked(Lock::AlwaysEnglish)));
    }
    Instance second;
    HostSettings::RefreshPunctuationLock();
    CHECK(StoredLock() == Lock::AlwaysChinese);

    CHECK(second.Receive(Locked(Lock::AlwaysEnglish)));
    second.pipe = nullptr;
    std::filesystem::remove(config);
    HostSettings::RefreshPunctuationLock();
    CHECK(StoredLock() == Lock::AlwaysEnglish);
}

void AFileReadThatLosesTheRaceWritesNothing()
{
    Instance instance;
    CHECK(instance.Receive(Locked(Lock::AlwaysEnglish)));
    HostSettings::PunctuationLock::ReadFromFile(Lock::AlwaysChinese);
    CHECK(StoredLock() == Lock::AlwaysEnglish);
}

void ALateSnapshotOfAReplacedConnectionDoesNotMoveTheLock()
{
    Instance instance;
    instance.connection.store(2);
    Global::hostState.PunctuationLockMode.store(Lock::Follow);
    instance.lock.Received(Locked(Lock::AlwaysEnglish), 1);
    CHECK(StoredLock() == Lock::Follow);
}

void ConnectionsEndInTheOrderTheyStarted()
{
    Write("[input]\npunctuation_lock = \"chinese\"\n");
    auto first = std::make_unique<Instance>();
    auto second = std::make_unique<Instance>();
    CHECK(second->Receive(Locked(Lock::AlwaysEnglish)));
    first.reset();
    HostSettings::RefreshPunctuationLock();
    CHECK(StoredLock() == Lock::AlwaysEnglish);
    second.reset();
    HostSettings::RefreshPunctuationLock();
    CHECK(StoredLock() == Lock::AlwaysChinese);
}

void DisconnectAndReconnect()
{
    Write("[input]\ndefault_ime_mode = \"english\"\n");
    Instance instance;
    CHECK(!HostSettings::ConfiguredDefaultImeModeIsChinese());
    Settings chinese;
    CHECK(instance.Receive(chinese));
    CHECK(HostSettings::ConfiguredDefaultImeModeIsChinese());

    instance.pipe = nullptr;
    CHECK(!HostSettings::ConfiguredDefaultImeModeIsChinese());
    CHECK(!instance.Receive(chinese));
    instance.pipe = &instance;

    instance.connection.store(2);
    CHECK(!HostSettings::ConfiguredDefaultImeModeIsChinese());
    CHECK(instance.Receive(chinese));
    CHECK(HostSettings::ConfiguredDefaultImeModeIsChinese());

    instance.connection.store(3);
    CHECK(!HostSettings::ConfiguredDefaultImeModeIsChinese());
}

void AnUnreadableFileFallsBackToTheLastSnapshotOfTheProcess()
{
    {
        Instance older;
        CHECK(older.Receive(EverythingChanged()));
        Settings oversized;
        oversized.vim_mode_apps.assign(400, "a-rather-long-program-name.exe");
        CHECK(!older.Receive(oversized));
    }
    std::filesystem::remove(config);
    std::thread([] {
        Instance newer;
        CHECK(!HostSettings::ConfiguredDefaultImeModeIsChinese());
        CHECK(HostSettings::JapaneseInputMode());
        Global::hostState.PunctuationLockMode.store(Lock::Follow);
        HostSettings::RefreshPunctuationLock();
        CHECK(Global::hostState.PunctuationLockMode.load() == Lock::Follow);
        CHECK(!HostSettings::LanguageBar().enabled);
        CHECK(HostSettings::SwitchLanguageHotkeys().ctrl);
        CHECK(HostSettings::CandidateTranslationsEnabled());
        CHECK(HostSettings::VimModeEnabled());
    }).join();

    Write("");
    Instance instance;
    CHECK(HostSettings::ConfiguredDefaultImeModeIsChinese());
    Exclusive lock;
    CHECK(!HostSettings::ConfiguredDefaultImeModeIsChinese());
}

void AReadableFileWinsOverTheLastSnapshot()
{
    Write("");
    Instance instance;
    CHECK(HostSettings::ConfiguredDefaultImeModeIsChinese());
    CHECK(!HostSettings::JapaneseInputMode());
    CHECK(HostSettings::LanguageBar().enabled);
}

void EverySwitchReachesTheHostFromTheSnapshotAndFromTheFile()
{
    using FanyImeHostSettings::SwitchDefinitions;
    using FanyImeHostSettings::Switches;
    constexpr Switches factory;
    Write("");
    {
        Instance instance;
        for (const auto &moved : SwitchDefinitions)
        {
            Settings settings;
            settings.*moved.member = !(factory.*moved.member);
            CHECK(instance.Receive(settings));
            const Switches seen = HostSettings::SwitchLanguageHotkeys().switches;
            for (const auto &other : SwitchDefinitions)
                CHECK(seen.*other.member == settings.*other.member);
        }
    }

    std::string everythingMoved;
    for (const auto &moved : SwitchDefinitions)
        everythingMoved += "[" + std::string(moved.section) + "]\n" + std::string(moved.key) +
                           (factory.*moved.member ? " = false\n" : " = true\n");
    Write(everythingMoved.c_str());
    Sleep(1100);
    Instance instance;
    const Switches seen = HostSettings::SwitchLanguageHotkeys().switches;
    for (const auto &moved : SwitchDefinitions)
        CHECK(seen.*moved.member != factory.*moved.member);
}

void TheHostReadsLineCommentsAndTheOldSwitchListFromTheFile()
{
    Write("[input]\ndefault_ime_mode = \"english\" # note\n[keybindings]\nswitch_language = [\"Shift\"]\n");
    Sleep(1100);
    Instance instance;
    CHECK(!HostSettings::ConfiguredDefaultImeModeIsChinese());
    const auto keys = HostSettings::SwitchLanguageHotkeys();
    CHECK(keys.shift && !keys.ctrl_alt_space);
}
} // namespace

int main()
{
    const auto directory =
        std::filesystem::temp_directory_path() / (L"msime-host-settings-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    SetEnvironmentVariableW(L"METASEQUOIA_IME_DATA_DIR", directory.c_str());
    config = directory / L"config.toml";

    NothingReceivedYet();
    TheSnapshotAnswersEverything();
    EachFieldComesFromItsOwnSource();
    TheFileCannotMoveTheLockFromTheMomentASnapshotArrives();
    OneConnectedSnapshotHoldsTheLockForEveryThread();
    APushedValueIsOnlyHeardWithoutASnapshot();
    WhatDoesNotCarryTheLockDoesNotHoldIt();
    TheFileTakesTheLockBackOnceEveryHolderIsGone();
    AFileReadThatLosesTheRaceWritesNothing();
    ALateSnapshotOfAReplacedConnectionDoesNotMoveTheLock();
    ConnectionsEndInTheOrderTheyStarted();
    DisconnectAndReconnect();
    AnUnreadableFileFallsBackToTheLastSnapshotOfTheProcess();
    AReadableFileWinsOverTheLastSnapshot();
    EverySwitchReachesTheHostFromTheSnapshotAndFromTheFile();
    TheHostReadsLineCommentsAndTheOldSwitchListFromTheFile();

    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    return failures == 0 ? 0 : 1;
}
