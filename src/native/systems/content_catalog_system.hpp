#pragma once

#include "native/domains/assets/preset_package_format.hpp"
#include "third_party/nlohmann/json.hpp"
#include <filesystem>
#include <string>

namespace hud {

// The only mutable catalog in one library worker. No catalog reference is
// exposed outside the private library implementation.
class ContentCatalogSystem {
protected:
    explicit ContentCatalogSystem(std::filesystem::path dataRoot);
    bool assignMissingAssetInstallOrdinals();
    void saveCatalog();
    nlohmann::json& findAsset(const std::string& id);
    nlohmann::json& findHudPack(const std::string& id);

    std::filesystem::path root,library,assets,hudPacks,staging;
    nlohmann::json catalog{{"version",preset_format::catalogVersion},{"assets",nlohmann::json::array()},
                           {"presets",nlohmann::json::array()}};
    bool writable{true};
    bool unsupportedVersion{};
    std::wstring loadError;
    nlohmann::json diagnostics=nlohmann::json::array();
};

} // namespace hud
