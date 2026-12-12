#include "content_contract.hpp"
#include "content_schema_source.hpp"
#include <algorithm>
#include <array>
#include <initializer_list>
#include <limits>
#include <stdexcept>

#ifndef HUD_CONTENT_HOST_VERSION
#error HUD_CONTENT_HOST_VERSION must be supplied by the host build.
#endif

namespace hud::content {
namespace {
using Json = nlohmann::json;
[[noreturn]] void invalid(const char* message) { throw std::invalid_argument(message); }
void object(const Json& value, std::initializer_list<std::string_view> allowed,
            std::initializer_list<std::string_view> required) {
    if (!value.is_object()) invalid("Content metadata must be an object.");
    for (const auto& [key, ignored] : value.items()) {
        (void)ignored;
        if (std::find(allowed.begin(), allowed.end(), key) == allowed.end()) invalid("Unknown content metadata field.");
    }
    for (const auto key : required) if (!value.contains(std::string(key))) invalid("Missing content metadata field.");
}
std::string text(const Json& value, const char* key, std::size_t limit = 256) {
    const auto& entry = value.at(key);
    if (!entry.is_string()) invalid("Content metadata text has the wrong type.");
    auto result = entry.get<std::string>();
    if (result.empty() || result.size() > limit || result.find('\0') != result.npos) invalid("Invalid content metadata text.");
    return result;
}
bool numeric(std::string_view value) {
    return !value.empty() && std::all_of(value.begin(), value.end(), [](char c) { return c >= '0' && c <= '9'; });
}
bool identifier(std::string_view value) {
    const auto alphaNumeric = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    return !value.empty() && value.size() <= 128 && alphaNumeric(value.front()) &&
        std::all_of(value.begin(), value.end(), [&](char c) { return alphaNumeric(c) || c == '-'; });
}
std::string id(const Json& value, const char* key) {
    auto result = text(value, key, 128); if (!identifier(result)) invalid("Invalid public content identifier."); return result;
}
std::uint64_t positive(const Json& value, const char* key, std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max()) {
    const auto& entry = value.at(key);
    if (!entry.is_number_integer() || (entry.is_number_integer() && !entry.is_number_unsigned() && entry.get<std::int64_t>() <= 0))
        invalid("Content metadata requires a positive integer.");
    const auto result = entry.get<std::uint64_t>();
    if (!result || result > maximum) invalid("Content metadata integer is out of range.");
    return result;
}
std::vector<std::string_view> split(std::string_view value, char delimiter) {
    std::vector<std::string_view> result;
    for (;;) {
        const auto at = value.find(delimiter); result.push_back(value.substr(0, at));
        if (at == value.npos) return result;
        value.remove_prefix(at + 1);
    }
}
struct Version {
    std::array<std::string_view, 3> numbers;
    std::vector<std::string_view> prerelease;
};
bool readVersion(std::string_view value, Version& result) {
    if (value.empty() || value.size() > 256) return false;
    const auto validParts = [](std::string_view input, bool prerelease) {
        if (input.empty()) return false;
        for (const auto part : split(input, '.')) {
            if (part.empty() || !std::all_of(part.begin(), part.end(), [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
            })) return false;
            if (prerelease && numeric(part) && part.size() > 1 && part.front() == '0') return false;
        }
        return true;
    };
    if (const auto at = value.find('+'); at != value.npos) {
        if (!validParts(value.substr(at + 1), false)) return false;
        value = value.substr(0, at);
    }
    if (const auto at = value.find('-'); at != value.npos) {
        const auto prerelease = value.substr(at + 1); if (!validParts(prerelease, true)) return false;
        result.prerelease = split(prerelease, '.'); value = value.substr(0, at);
    }
    const auto parts = split(value, '.'); if (parts.size() != 3) return false;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (!numeric(parts[i]) || (parts[i].size() > 1 && parts[i].front() == '0')) return false;
        result.numbers[i] = parts[i];
    }
    return true;
}
std::string version(const Json& value, const char* key) {
    auto result = text(value, key); if (!validSemVer(result)) invalid("Invalid semantic version."); return result;
}
int lexical(std::string_view left, std::string_view right) { return left < right ? -1 : left > right ? 1 : 0; }
int numberOrder(std::string_view left, std::string_view right) {
    return left.size() < right.size() ? -1 : left.size() > right.size() ? 1 : lexical(left, right);
}
bool hex(std::string_view value) {
    return std::all_of(value.begin(), value.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}
std::string https(const Json& value, const char* key) {
    auto result = text(value, key, 4096);
    if (!result.starts_with("https://") || result.size() <= 8 || result[8] == '/' || result[8] == '?' || result[8] == '#' ||
        std::any_of(result.begin(), result.end(), [](unsigned char c) { return c <= 32 || c == 127 || c == '\\'; }))
        invalid("Content URLs require an absolute HTTPS URL.");
    return result;
}
PublicationIdentity parseIdentity(const Json& value) {
    object(value, {"publisherId", "packageId", "packageVersion"}, {"publisherId", "packageId", "packageVersion"});
    return {id(value, "publisherId"), id(value, "packageId"), version(value, "packageVersion")};
}
Json identityJson(const PublicationIdentity& value) {
    return {{"publisherId", value.publisherId}, {"packageId", value.packageId}, {"packageVersion", value.packageVersion}};
}
ContentOrigin parseOrigin(const Json& value) {
    object(value, {"kind", "identity", "sourceRepository", "sourceCommit", "releaseTag", "additionalSources"}, {"kind"});
    ContentOrigin result;
    const auto kind = text(value, "kind");
    if (kind == "local") { if (value.size() != 1) invalid("A local origin cannot claim a publication."); return result; }
    if (kind == "published") result.kind = OriginKind::Published;
    else if (kind == "derived") result.kind = OriginKind::Derived;
    else invalid("Unsupported content origin kind.");
    if (!value.contains("identity")) invalid("An upstream publication identity is required.");
    result.identity = parseIdentity(value.at("identity"));
    if (value.contains("sourceRepository")) result.sourceRepository = https(value, "sourceRepository");
    if (value.contains("sourceCommit")) {
        const auto commit = text(value, "sourceCommit", 64);
        if ((commit.size() != 40 && commit.size() != 64) || !hex(commit)) invalid("Invalid source commit.");
        result.sourceCommit = commit;
    }
    if (value.contains("releaseTag")) result.releaseTag = text(value, "releaseTag");
    if (value.contains("additionalSources")) {
        const auto& sources = value.at("additionalSources");
        if (result.kind != OriginKind::Derived || !sources.is_array() || sources.empty() || sources.size() > 128)
            invalid("Additional sources are only supported for derivatives.");
        for (const auto& entry : sources) {
            auto source = parseIdentity(entry);
            if (source == *result.identity || std::find(result.additionalSources.begin(), result.additionalSources.end(), source) != result.additionalSources.end())
                invalid("Duplicate content origin source.");
            result.additionalSources.push_back(std::move(source));
        }
    }
    return result;
}
RuntimeRequirements parseRequirements(const Json& value) {
    object(value, {"engine", "apiVersion", "minHudVersion", "requiredCapabilities"}, {"engine", "apiVersion", "requiredCapabilities"});
    RuntimeRequirements result; result.engine = id(value, "engine");
    result.apiVersion = static_cast<unsigned>(positive(value, "apiVersion", std::numeric_limits<unsigned>::max()));
    if (value.contains("minHudVersion")) result.minHudVersion = version(value, "minHudVersion");
    const auto& capabilities = value.at("requiredCapabilities");
    if (!capabilities.is_array() || capabilities.size() > 128) invalid("Invalid required capabilities.");
    for (const auto& entry : capabilities) {
        if (!entry.is_string()) invalid("Invalid required capability.");
        auto capability = entry.get<std::string>();
        if (!identifier(capability) || std::find(result.requiredCapabilities.begin(), result.requiredCapabilities.end(), capability) != result.requiredCapabilities.end())
            invalid("Invalid or duplicate required capability.");
        result.requiredCapabilities.push_back(std::move(capability));
    }
    return result;
}
Json requirementsJson(const RuntimeRequirements& value) {
    Json result{{"engine", value.engine}, {"apiVersion", value.apiVersion}, {"requiredCapabilities", value.requiredCapabilities}};
    if (value.minHudVersion) result["minHudVersion"] = *value.minHudVersion;
    return result;
}
} // namespace

bool validSemVer(std::string_view value) { Version result; return readVersion(value, result); }
int compareSemVer(std::string_view left, std::string_view right) {
    Version a, b;
    if (!readVersion(left, a) || !readVersion(right, b)) invalid("Invalid semantic version comparison.");
    for (std::size_t i = 0; i < a.numbers.size(); ++i) if (const auto order = numberOrder(a.numbers[i], b.numbers[i])) return order;
    if (a.prerelease.empty() || b.prerelease.empty()) return a.prerelease.empty() ? (b.prerelease.empty() ? 0 : 1) : -1;
    for (std::size_t i = 0; i < std::min(a.prerelease.size(), b.prerelease.size()); ++i) {
        const auto an = numeric(a.prerelease[i]), bn = numeric(b.prerelease[i]);
        const auto order = an && bn ? numberOrder(a.prerelease[i], b.prerelease[i]) : an != bn ? (an ? -1 : 1) : lexical(a.prerelease[i], b.prerelease[i]);
        if (order) return order;
    }
    return a.prerelease.size() < b.prerelease.size() ? -1 : a.prerelease.size() > b.prerelease.size() ? 1 : 0;
}
ContentContract parseContract(const Json& value) {
    object(value, {"schemaVersion", "origin", "requirements"}, {"schemaVersion", "origin", "requirements"});
    if (positive(value, "schemaVersion", schemaVersion) != schemaVersion) invalid("Unsupported content contract schema.");
    return {parseOrigin(value.at("origin")), parseRequirements(value.at("requirements"))};
}
Json toJson(const ContentContract& value) {
    Json origin{{"kind", value.origin.kind == OriginKind::Local ? "local" : value.origin.kind == OriginKind::Published ? "published" : "derived"}};
    if (value.origin.identity) origin["identity"] = identityJson(*value.origin.identity);
    if (value.origin.sourceRepository) origin["sourceRepository"] = *value.origin.sourceRepository;
    if (value.origin.sourceCommit) origin["sourceCommit"] = *value.origin.sourceCommit;
    if (value.origin.releaseTag) origin["releaseTag"] = *value.origin.releaseTag;
    if (!value.origin.additionalSources.empty()) {
        origin["additionalSources"] = Json::array();
        for (const auto& source : value.origin.additionalSources) origin["additionalSources"].push_back(identityJson(source));
    }
    return {{"schemaVersion", schemaVersion}, {"origin", std::move(origin)}, {"requirements", requirementsJson(value.requirements)}};
}
DistributionArtifact parseArtifact(const Json& value) {
    object(value, {"kind", "url", "sizeBytes", "archiveSha256", "platform", "runnerVersion", "bundleRevision"},
           {"kind", "url", "sizeBytes", "archiveSha256"});
    DistributionArtifact result; const auto kind = text(value, "kind");
    if (kind == "asset") result.kind = ArtifactKind::Asset;
    else if (kind == "preset") result.kind = ArtifactKind::Preset;
    else if (kind == "standalone") result.kind = ArtifactKind::Standalone;
    else invalid("Unsupported artifact kind.");
    result.url = https(value, "url"); result.sizeBytes = positive(value, "sizeBytes");
    result.archiveSha256 = text(value, "archiveSha256", 64);
    if (result.archiveSha256.size() != 64 || !hex(result.archiveSha256)) invalid("Invalid archive SHA-256.");
    if (value.contains("platform")) { result.platform = text(value, "platform"); if (*result.platform != "win-x64") invalid("Unsupported artifact platform."); }
    if (value.contains("runnerVersion")) result.runnerVersion = version(value, "runnerVersion");
    if (value.contains("bundleRevision")) result.bundleRevision = static_cast<unsigned>(positive(value, "bundleRevision", std::numeric_limits<unsigned>::max()));
    if (result.kind == ArtifactKind::Standalone && (!result.platform || !result.runnerVersion || !result.bundleRevision))
        invalid("A standalone artifact requires a platform, runner version and bundle revision.");
    if (result.kind != ArtifactKind::Standalone && (result.platform || result.runnerVersion || result.bundleRevision))
        invalid("Runner metadata is only valid for a standalone artifact.");
    return result;
}
Json toJson(const DistributionArtifact& value) {
    Json result{{"kind", value.kind == ArtifactKind::Asset ? "asset" : value.kind == ArtifactKind::Preset ? "preset" : "standalone"},
        {"url", value.url}, {"sizeBytes", value.sizeBytes}, {"archiveSha256", value.archiveSha256}};
    if (value.platform) result["platform"] = *value.platform;
    if (value.runnerVersion) result["runnerVersion"] = *value.runnerVersion;
    if (value.bundleRevision) result["bundleRevision"] = *value.bundleRevision;
    return result;
}
CompatibilityResult checkCompatibility(const RuntimeRequirements& requirements, const HostRuntime& host) {
    if (host.compatibilityPolicy == CompatibilityPolicy::Development) return {};
    CompatibilityResult result;
    const auto issue = [&](const char* code, std::string required, std::string available, std::string reason) {
        result.issues.push_back({code, std::move(required), std::move(available), std::move(reason)});
    };
    if (requirements.engine != host.engine)
        issue("CONTENT_ENGINE_UNSUPPORTED", requirements.engine, host.engine, "This content requires an unsupported runtime engine.");
    const bool apiSupported = host.supportedApiVersions.empty() ? requirements.apiVersion == host.apiVersion :
        std::find(host.supportedApiVersions.begin(), host.supportedApiVersions.end(), requirements.apiVersion) != host.supportedApiVersions.end();
    if (!apiSupported) {
        std::string available;
        for (const auto api : host.supportedApiVersions) {
            if (!available.empty()) available += ",";
            available += std::to_string(api);
        }
        if (available.empty()) available = std::to_string(host.apiVersion);
        issue("CONTENT_API_UNSUPPORTED", std::to_string(requirements.apiVersion), std::move(available),
            "This content requires an unsupported runtime API version.");
    }
    if (requirements.minHudVersion && compareSemVer(host.hudVersion, *requirements.minHudVersion) < 0)
        issue("CONTENT_HOST_VERSION_TOO_OLD", *requirements.minHudVersion, host.hudVersion, "This content requires a newer DMeloper's Wallpaper HUD version.");
    for (const auto& capability : requirements.requiredCapabilities)
        if (std::find(host.supportedCapabilities.begin(), host.supportedCapabilities.end(), capability) == host.supportedCapabilities.end())
            issue("CONTENT_CAPABILITY_UNSUPPORTED", capability, {}, "This content requires an unsupported capability: " + capability);
    if (!result.issues.empty()) {
        result.reason = result.issues.front().reason;
        result.compatible = false;
    }
    return result;
}
Json compatibilityJson(const CompatibilityResult& result) {
    Json issues = Json::array();
    for (const auto& issue : result.issues)
        issues.push_back({{"code", issue.code}, {"required", issue.required}, {"available", issue.available}, {"reason", issue.reason}});
    return {{"compatible", result.compatible}, {"reason", result.reason}, {"issues", std::move(issues)}};
}
RuntimeRequirements mergeRequirements(const RuntimeRequirements& left, const RuntimeRequirements& right) {
    if ((left.engine != right.engine || left.apiVersion != right.apiVersion) &&
        wallpaperHudRuntime().compatibilityPolicy == CompatibilityPolicy::StrictRelease)
        invalid("Cannot combine incompatible runtime contracts.");
    auto result = left;
    if (right.minHudVersion && (!result.minHudVersion || compareSemVer(*result.minHudVersion, *right.minHudVersion) < 0)) result.minHudVersion = right.minHudVersion;
    for (const auto& capability : right.requiredCapabilities)
        if (std::find(result.requiredCapabilities.begin(), result.requiredCapabilities.end(), capability) == result.requiredCapabilities.end())
            result.requiredCapabilities.push_back(capability);
    if (result.requiredCapabilities.size() > 128) invalid("Too many required capabilities.");
    return result;
}
ContentOrigin deriveOrigin(const std::vector<ContentOrigin>& sources) {
    ContentOrigin result;
    std::vector<PublicationIdentity> identities;
    for (const auto& source : sources) {
        const auto append = [&](const PublicationIdentity& identity) {
            if (std::find(identities.begin(), identities.end(), identity) == identities.end()) identities.push_back(identity);
        };
        if (source.identity) {
            if (identities.empty()) {
                result.sourceRepository = source.sourceRepository; result.sourceCommit = source.sourceCommit; result.releaseTag = source.releaseTag;
            }
            append(*source.identity);
        }
        for (const auto& identity : source.additionalSources) append(identity);
    }
    if (!identities.empty()) {
        if (identities.size() > 129) invalid("Too many content origin sources.");
        result.kind = OriginKind::Derived; result.identity = identities.front();
        result.additionalSources.assign(identities.begin() + 1, identities.end());
    }
    return result;
}
const HostRuntime& wallpaperHudRuntime() {
    static const HostRuntime value{"wallpaper-hud", 1, HUD_CONTENT_HOST_VERSION,
        {"native-objects", "relative-outline", "static-images", "gif-animation", "image-crop", "image-shadow", "image-floor-shadow", "image-flip", "image-color-fill", "image-filter-nearest", "image-nine-slice", "image-visual-transform-shared", "object-rotation", "object-resize-pivot", "object-update-ms", "child-size-binding", "indicator-bars", "animation-component", "component-activation", "fixed-pixel-grid", "wall-clock-face", "wall-clock-text", "launch-items", "slot-groups", "slot-components", "object-groups",
        "slot-presentation", slotHoverLayoutCapability, slotItemSizeRatiosCapability, slotItemPositionRatiosCapability, hoverFollowXCapability, hoverFeedbackCapability, mouseEmphasisPressCapability, itemTooltipCapability, animationShowScaleCapability, animationReleaseScaleCapability, animationBackEasingCapability, animationCompositionCapability, assetParticlesCapability, assetImageGalleryCapability, assetSlotSkinsCapability, assetObjectEditorLayoutsCapability, assetSpecialActionsCapability, assetItemTooltipTargetsCapability, sharedSlotItemPrefabCapability, "object-input-regions", "shared-object-size", "asset-layouts", "asset-object-order", "asset-script-ascrt", "asset-script-user-controls", "asset-public-definitions", "edit-exposure-component", "asset-script-component-controls", "asset-script-item-name", "asset-script-launch-target", "asset-common-options", "hud-pack-settings", "sorting-layers", "solid-rectangles", "object-click-actions", "text-components", "font-resources", "audio-playback", "audio-playlists", "desktop-icon-order", "hover-calls", "input-group", "paint-order-input", transparentClickThroughCapability, objectEditGroupsCapability, presetV6Capability, presetObjectLibraryCapability, editInputBlockingCapability, publicDefinitionTransformCapability, publicObjectGroupPrefabCapability,
        slotItemIndependentPositionCapability, slotGridHoverLayoutCapability, fixedObjectGroupCellsCapability, directSlotItemEditSelectionCapability,
        authoredSlotEditorBindingsCapability, detailScenesCapability, detailSceneAutomaticEntranceCapability,
        localPresetSceneCapability, presetAppearanceOverridesCapability,
        detailSceneOpenEffectsCapability, detailSceneOpenEffectSettingsCapability, itemStretchImageCapability}, {1},
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD && defined(HUD_DISTRIBUTION_BUILD) && HUD_DISTRIBUTION_BUILD
        CompatibilityPolicy::StrictRelease
#else
        CompatibilityPolicy::Development
#endif
    };
    return value;
}
const RepositoryConfiguration& repositories() {
#if defined(HUD_RELEASE_TRANSPORT_AVAILABLE) && HUD_RELEASE_TRANSPORT_AVAILABLE && defined(HUD_PUBLIC_CONTENT_KEY)
    constexpr bool enabled = std::string_view(HUD_PUBLIC_CONTENT_KEY).size() == 56;
#else
    constexpr bool enabled = false;
#endif
    static const RepositoryConfiguration value{"d-meloper", "dmelopers-wallpaper-hud-assets",
        "dmelopers-wallpaper-hud-assets", "public", enabled, false};
    return value;
}
Json platformInfo() {
    const auto& host = wallpaperHudRuntime(); const auto& repo = repositories();
    static const auto source = Json::parse(detail::schemaSource);
    return {{"contentSchemaVersion", schemaVersion},
        {"schemaSource", source},
        {"runtime", {{"engine", host.engine}, {"apiVersion", host.apiVersion}, {"hudVersion", host.hudVersion}, {"supportedCapabilities", host.supportedCapabilities},
            {"supportedApiVersions", host.supportedApiVersions.empty() ? std::vector<unsigned>{host.apiVersion} : host.supportedApiVersions},
            {"compatibilityPolicy", host.compatibilityPolicy == CompatibilityPolicy::Development ? "development" : "strict-release"}}},
        {"repositories", {{"owner", repo.owner}, {"assetsRepository", repo.assetsRepository}, {"downloadsRepository", repo.downloadsRepository},
            {"assetsUrl", "https://github.com/" + repo.owner + "/" + repo.assetsRepository},
            {"downloadsUrl", "https://github.com/" + repo.owner + "/" + repo.downloadsRepository},
            {"visibility", repo.visibility}, {"onlineEnabled", repo.onlineEnabled}, {"automaticRequestsEnabled", repo.automaticRequestsEnabled}}},
        {"operations", {{"publicAssetImport", false}, {"publicAssetExport", false}, {"publicationSanitizer", false},
            {"onlineInstall", repo.onlineEnabled}, {"standaloneRunner", false}}}};
}
} // namespace hud::content
