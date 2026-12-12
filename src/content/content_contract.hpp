#pragma once

#include "third_party/nlohmann/json.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Portable metadata only. No renderer, filesystem, Windows, UI or network state
// belongs here; the HUD and a future standalone host share this contract.
namespace hud::content {
inline constexpr unsigned schemaVersion = 1;
inline constexpr char slotHoverLayoutCapability[] = "slot-hover-layout";
inline constexpr char slotGridHoverLayoutCapability[] = "slot-grid-hover-layout";
inline constexpr char fixedObjectGroupCellsCapability[] = "fixed-object-group-cells";
inline constexpr char directSlotItemEditSelectionCapability[] = "direct-slot-item-edit-selection";
inline constexpr char authoredSlotEditorBindingsCapability[] = "authored-slot-editor-bindings";
inline constexpr char slotItemSizeRatiosCapability[] = "slot-item-size-ratios";
inline constexpr char slotItemPositionRatiosCapability[] = "slot-item-position-ratios";
inline constexpr char slotItemIndependentPositionCapability[] = "slot-item-independent-position";
inline constexpr char hoverFollowXCapability[] = "hover-follow-x";
inline constexpr char hoverFeedbackCapability[] = "hover-feedback";
inline constexpr char mouseEmphasisPressCapability[] = "mouse-emphasis-press";
inline constexpr char itemTooltipCapability[] = "item-tooltips";
inline constexpr char itemStretchImageCapability[] = "item-stretch-image";
inline constexpr char transparentClickThroughCapability[] = "object-transparent-click-through";
inline constexpr char objectEditGroupsCapability[] = "object-edit-groups";
inline constexpr char presetV6Capability[] = "preset-v6";
inline constexpr char presetObjectLibraryCapability[] = "preset-object-library";
inline constexpr char presetAppearanceOverridesCapability[] = "preset-appearance-overrides";
inline constexpr char editInputBlockingCapability[] = "edit-input-blocking";
inline constexpr char animationShowScaleCapability[] = "animation-show-scale";
inline constexpr char animationReleaseScaleCapability[] = "animation-release-scale";
inline constexpr char animationBackEasingCapability[] = "animation-back-easing";
inline constexpr char animationCompositionCapability[] = "animation-composition";
inline constexpr char assetParticlesCapability[] = "asset-particles";
inline constexpr char assetImageGalleryCapability[] = "asset-image-gallery";
inline constexpr char assetSlotSkinsCapability[] = "asset-slot-skins";
inline constexpr char assetObjectEditorLayoutsCapability[] = "asset-object-editor-layouts";
inline constexpr char assetSpecialActionsCapability[] = "asset-special-actions";
inline constexpr char assetItemTooltipTargetsCapability[] = "asset-item-tooltip-targets";
inline constexpr char sharedSlotItemPrefabCapability[] = "shared-slot-item-prefab";
inline constexpr char detailScenesCapability[] = "detail-scenes";
inline constexpr char localPresetSceneCapability[] = "local-preset-scene";
inline constexpr char detailSceneAutomaticEntranceCapability[] = "detail-scene-automatic-entrance";
inline constexpr char detailSceneOpenEffectsCapability[] = "detail-scene-open-effects";
inline constexpr char detailSceneOpenEffectSettingsCapability[] = "detail-scene-open-effect-settings";
inline constexpr char publicDefinitionTransformCapability[] = "public-definition-transform-source";
inline constexpr char publicObjectGroupPrefabCapability[] = "public-object-group-prefab";

struct PublicationIdentity {
    std::string publisherId, packageId, packageVersion;
    bool operator==(const PublicationIdentity&) const = default;
};
enum class OriginKind { Local, Published, Derived };
struct ContentOrigin {
    OriginKind kind{OriginKind::Local};
    // In a derivative this identifies the upstream, never the derivative's own
    // official version. Provenance is a claim, not signature verification.
    std::optional<PublicationIdentity> identity;
    std::optional<std::string> sourceRepository, sourceCommit, releaseTag;
    std::vector<PublicationIdentity> additionalSources;
};
struct RuntimeRequirements {
    std::string engine{"wallpaper-hud"};
    unsigned apiVersion{1};
    std::optional<std::string> minHudVersion;
    std::vector<std::string> requiredCapabilities;
};
struct ContentContract {
    ContentOrigin origin;
    RuntimeRequirements requirements;
};
enum class ArtifactKind { Asset, Preset, Standalone };
struct DistributionArtifact {
    ArtifactKind kind{ArtifactKind::Asset};
    std::string url;
    std::uint64_t sizeBytes{};
    // The entire download file; unrelated to the local logical content hash.
    std::string archiveSha256;
    std::optional<std::string> platform, runnerVersion;
    std::optional<unsigned> bundleRevision;
};
enum class CompatibilityPolicy { StrictRelease, Development };
struct HostRuntime {
    std::string engine;
    unsigned apiVersion{};
    std::string hudVersion;
    std::vector<std::string> supportedCapabilities;
    // Enumerate verified readers; an omitted list retains the original exact API check.
    std::vector<unsigned> supportedApiVersions;
    CompatibilityPolicy compatibilityPolicy{CompatibilityPolicy::StrictRelease};
};
struct RepositoryConfiguration {
    std::string owner, assetsRepository, downloadsRepository;
    std::string visibility;
    bool onlineEnabled{}, automaticRequestsEnabled{};
};
struct CompatibilityIssue {
    std::string code, required, available, reason;
};
struct CompatibilityResult {
    bool compatible{true};
    std::string reason;
    std::vector<CompatibilityIssue> issues;
};

// Strict v1 readers throw std::invalid_argument for malformed/unknown fields.
// A missing optional contentContract is handled by its native owner as {}.
ContentContract parseContract(const nlohmann::json& value);
nlohmann::json toJson(const ContentContract& value);
DistributionArtifact parseArtifact(const nlohmann::json& value);
nlohmann::json toJson(const DistributionArtifact& value);
bool validSemVer(std::string_view value);
// SemVer precedence (build metadata has no precedence). Throws on invalid input.
int compareSemVer(std::string_view left, std::string_view right);
// Development skips metadata comparison entirely. Parsing and actual payload
// validation remain the native owners' responsibility in either policy.
CompatibilityResult checkCompatibility(const RuntimeRequirements& requirements, const HostRuntime& host);
nlohmann::json compatibilityJson(const CompatibilityResult& result);
RuntimeRequirements mergeRequirements(const RuntimeRequirements& left, const RuntimeRequirements& right);
ContentOrigin deriveOrigin(const std::vector<ContentOrigin>& sources);
const HostRuntime& wallpaperHudRuntime();
const RepositoryConfiguration& repositories();
// Read-only host information; consulting it never starts a network request.
nlohmann::json platformInfo();
} // namespace hud::content
