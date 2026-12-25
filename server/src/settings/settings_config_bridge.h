#pragma once

#include "skin/candidate_skin_catalog.h"

#include <boost/json.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace settings_config_bridge
{
struct SkinCatalogView
{
    std::filesystem::path root;
    std::optional<CandidateSkinCatalog::ScanResult> scan;
    std::uint64_t revision = 0;
};

std::wstring BuildConfigMessage(const SkinCatalogView &skins);
bool IsInputStateShortcutPath(const std::string &path);
bool ApplyConfigUpdate(const boost::json::object &data);
} // namespace settings_config_bridge
