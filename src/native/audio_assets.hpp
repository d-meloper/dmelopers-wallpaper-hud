#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>

namespace hud {
bool supportedAudioExtension(const std::filesystem::path&);
std::wstring canonicalAudioExtension(const std::filesystem::path&);
bool validAudioResourceFileName(std::wstring_view);
// profileRoot is the profile directory; managed files live in its audio child.
std::optional<std::string> managedAudioKey(const std::filesystem::path& profileRoot,const std::filesystem::path&);
std::string audioFileHash(const std::filesystem::path&,std::stop_token stop={});
std::filesystem::path importAudioAsset(const std::filesystem::path& profileRoot,const std::filesystem::path& source,
    std::stop_token stop={});
// Integrity only: deliberately independent of Media Foundation availability so
// a missing optional media stack cannot prevent loading a saved scene/package.
bool verifyAudioAsset(const std::filesystem::path&,std::string_view expectedHash={});
std::shared_ptr<void> leaseAudioAsset(const std::filesystem::path&);
void collectAudioAssets(const std::filesystem::path& profileRoot,std::span<const std::wstring> pinnedPaths);
} // namespace hud
