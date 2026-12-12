#pragma once

#include "native/domains/persistence/probe_state.hpp"
#include "third_party/nlohmann/json.hpp"
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hud {
constexpr bool isPublishedPackageInstallAction(std::string_view action) {
    return action=="asset.installPublished" || action=="preset.installPublished";
}
inline constexpr char planPermanentAssetDeleteAction[]="asset.planDeletePermanently";
inline constexpr char permanentAssetDeleteAction[]="asset.deletePermanently";
// Canonical scene/component projection shared by native compatibility cases.
nlohmann::json contentSceneProjection(const ProbeState& scene);
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
std::optional<std::filesystem::path> linkedAssetImageSource(const std::filesystem::path& project,
    const std::string& libraryMetadata,ObjectId objectId,const std::wstring& imagePath,DWORD sourceLockWaitMs=30000,
    const std::filesystem::path& galleryImages={});
std::filesystem::path assetResourceImagePath(const std::filesystem::path& project,const std::filesystem::path& path);
#endif

struct LibraryResult {
    HRESULT code{S_OK};
    std::wstring message;
    std::optional<ProbeState> scene;
    nlohmann::json conflicts=nlohmann::json::array();
    nlohmann::json diagnostics=nlohmann::json::array();
    std::string status{"completed"};
    std::string errorCode;
};

inline std::string fallbackLibraryErrorCode(HRESULT code) {
    if (SUCCEEDED(code)) return {};
    if (code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) return "OPERATION_CANCELLED";
    if (code==E_NOTIMPL) return "UNSUPPORTED_OPERATION";
    if (code==HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)) return "STATE_CHANGED";
    if (code==HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) || code==HRESULT_FROM_WIN32(ERROR_OLD_WIN_VERSION)) return "CONTENT_UNSUPPORTED";
    if (code==HRESULT_FROM_WIN32(ERROR_CRC)) return "CONTENT_HASH_MISMATCH";
    if (code==HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || code==HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND)) return "CONTENT_FILE_MISSING";
    if (code==HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA)) return "OPERATION_QUEUE_FULL";
    if (code==E_ACCESSDENIED || code==HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION)) return "PROFILE_UNAVAILABLE";
    if (code==E_INVALIDARG || code==HRESULT_FROM_WIN32(ERROR_INVALID_DATA)) return "INVALID_REQUEST_OR_CONTENT";
    return "OPERATION_FAILED";
}

class LibraryManager;
using AssetLibrary=LibraryManager;
} // namespace hud

#include "managers/library_manager.hpp"

namespace hud::edit_mode {
inline constexpr char placeInstalledPrefabAction[]="editMode.placeInstalledPrefab";
}
