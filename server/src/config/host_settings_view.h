#pragma once

#include "engine/contracts/host_settings.h"

#include <toml++/toml.h>

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>

struct HostSettingsPublication
{
    std::uint32_t revision = 0;
    FanyImeHostSettings::Settings settings;
};

// Its mutex is a leaf: nothing else is locked while holding it, so sending never waits for a configuration load.
class HostSettingsPublisher
{
  public:
    void Loaded(FanyImeHostSettings::Settings settings);
    void Changed(FanyImeHostSettings::Settings settings);
    std::optional<HostSettingsPublication> Current() const;
    std::optional<HostSettingsPublication> TakeToBroadcast();

  private:
    void StoreLocked(FanyImeHostSettings::Settings settings);

    mutable std::mutex mutex_;
    HostSettingsPublication publication_;
    std::uint32_t broadcast_ = 0;
};

void AcceptHostSpellings(toml::table &config);

FanyImeHostSettings::Settings BuildHostSettings();

void PublishLoadedHostSettings(const std::string &configText);

void RepublishHostSettings();

std::optional<HostSettingsPublication> CurrentHostSettings();

std::optional<HostSettingsPublication> TakeHostSettingsToBroadcast();
