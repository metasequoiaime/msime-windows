#pragma once

#include "HostSettings.h"

namespace HostSettings
{
namespace ConfigFile
{
template <typename T> struct Read
{
    T value;
    bool readable;
};

struct KeyFile
{
    FanyImeHostSettings::Switches switches;
    FanyImeInputStateShortcuts::Snapshot input_state;
};

Read<BOOL> DefaultImeModeChinese();
Read<BOOL> JapaneseInputMode();
Read<std::optional<int>> PunctuationLock();
Read<FanyImeHostSettings::Switches> LanguageBar();
Read<KeyFile> SwitchLanguageHotkeys();
Read<bool> CandidateTranslationsEnabled();
Read<bool> VimModeEnabled();
} // namespace ConfigFile
} // namespace HostSettings
