#pragma once

#include "native/domains/persistence/probe_state.hpp"
#include "third_party/nlohmann/json.hpp"
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hud {
namespace content { class StagedPublicPackage; }
struct LibraryResult;
struct UserEditBindingPlan;
class SceneSnapshot;
class ProfileTransaction;

#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
// Compiled on the library worker, then owned by the native presentation thread.
// Updates only changed canonical fragments; no scene flattening, codec or IO.
class StudioWorkspaceDirtyProjection {
public:
    ~StudioWorkspaceDirtyProjection();
    const nlohmann::json& context() const;
    // A stale generation or changed structural/authoring context needs a fresh
    // worker result. It must not publish a dirty value for another target.
    std::optional<bool> dirty(const std::shared_ptr<const SceneSnapshot>& accepted);
private:
    friend class LibraryManager;
    StudioWorkspaceDirtyProjection(const ProbeState&,const nlohmann::json& workspace);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
#endif

// The catalog and domain policy stay on the existing single library worker.
class LibraryManager {
public:
    class PlacementPackages {
    public:
        explicit PlacementPackages(const ProfileTransaction& transaction) noexcept : transaction_(&transaction) {}
        PlacementPackages(const PlacementPackages&)=delete;
        PlacementPackages& operator=(const PlacementPackages&)=delete;
    private:
        friend class LibraryManager;
        const ProfileTransaction* const transaction_;
        std::map<std::filesystem::path,std::pair<ProbeState,nlohmann::json>> packages_;
    };

    explicit LibraryManager(std::filesystem::path dataRoot);
    ~LibraryManager();
    LibraryManager(const LibraryManager&) = delete;
    LibraryManager& operator=(const LibraryManager&) = delete;
    std::unique_ptr<LibraryManager> reopenCatalog() const;
    nlohmann::json model() const;
    nlohmann::json objectLibraryModel() const;
    bool catalogWritable() const noexcept;
    void initializeAssetResourceRepository();
    void initializeAssetInstallOrder();
    void initializeBuiltinAsset(std::string_view archive,std::string_view receipt);
#if defined(HUD_BUILTIN_ASSET_COMPILER) && HUD_BUILTIN_ASSET_COMPILER
    static void compileBuiltinAsset(const std::filesystem::path& source,const std::filesystem::path& archive,
        const std::filesystem::path& receipt);
#endif
    void normalizeAssetInstances(ProbeState& scene,LibraryResult& result);
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
    static void normalizeSavedAssetInstances(const std::filesystem::path& path,ProbeState& scene,std::stop_token stop);
#endif
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    nlohmann::json studioWorkspaceModel(const ProbeState& scene,bool panelDetails=true) const;
    std::shared_ptr<StudioWorkspaceDirtyProjection> compileStudioWorkspaceDirtyProjection(const ProbeState& scene) const;
#endif
    nlohmann::json userEditModel(const ProbeState& scene) const;
    // Also projects the validated current pack when it has no settings layout.
    nlohmann::json hudSettingsLayout(const ProbeState& scene,nlohmann::json* activePack=nullptr) const;
    std::shared_ptr<const UserEditBindingPlan> compileUserEditBindings(const ProbeState& scene,
        const nlohmann::json* verifiedActivePack=nullptr,const PlacementPackages* placementPackages=nullptr) const;
    static nlohmann::json canonicalUserControls(const ProbeState& scene,const nlohmann::json& controls);
    static nlohmann::json canonicalComponentControls(const nlohmann::json& controls);
    LibraryResult execute(const nlohmann::json& command, const ProbeState& current,
                          const std::vector<ObjectId>& selection,
                          const content::StagedPublicPackage* publishedAsset=nullptr,
                          const std::filesystem::path& sceneFile={},PlacementPackages* placementPackages=nullptr);
    std::vector<std::wstring> pinnedImages() const;
    std::vector<std::uint8_t> objectLibraryPreview(const std::string& id) const;
    std::vector<std::filesystem::path> resourceRoots(const ProbeState& state) const;
    std::vector<std::filesystem::path> resourceRoots(const ProbeState& state,
        const std::vector<std::wstring>& libraryPins) const;
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
    void resolveRecoveryPackages(ProbeState& state);
#endif
    void reload();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace hud
