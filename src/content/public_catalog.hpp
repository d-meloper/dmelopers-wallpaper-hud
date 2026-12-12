#pragma once

#include "content_contract.hpp"
#include <cstddef>
#include <map>

namespace hud::content {
inline constexpr std::string_view publicCatalogRepository = "d-meloper/dmelopers-wallpaper-hud-assets";
inline constexpr std::string_view publicCatalogPublisher = "dmeloper";
inline constexpr std::string_view publicCatalogUrl =
    "https://raw.githubusercontent.com/d-meloper/dmelopers-wallpaper-hud-assets/main/catalog/v1/signed-index.json";
inline constexpr std::size_t publicCatalogMaxPayloadBytes = 4 * 1024 * 1024;
inline constexpr std::uint64_t publicCatalogMaxGeneration = 9007199254740991ULL;
inline constexpr unsigned firstPublicRevision = 500001;
inline constexpr unsigned lastPublicRevision = 1000000;

enum class PublicCatalogStatus { Active, Deprecated, Withdrawn };

using LocalizedContentText = std::map<std::string, std::string>;

struct PublicPackagePin {
    std::string id;
    unsigned revision{};
    std::string devRevision;
    std::string hash;
    bool operator==(const PublicPackagePin&) const = default;
};

struct PublicCatalogDependency {
    PublicationIdentity identity;
    PublicPackagePin pin;
    bool operator==(const PublicCatalogDependency&) const = default;
};

struct PublicCatalogVersion {
    std::string packageVersion;
    RuntimeRequirements requirements;
    PublicCatalogStatus status{PublicCatalogStatus::Active};
    std::string releaseTag;
    std::optional<std::string> sourceCommit;
    std::optional<std::string> publishedAt;
    PublicPackagePin pin;
    std::vector<PublicCatalogDependency> dependencies;
    std::vector<DistributionArtifact> artifacts;
};

struct PublicCatalogItem {
    std::string publisherId, packageId;
    ArtifactKind kind{ArtifactKind::Asset};
    LocalizedContentText displayName, summary;
    std::optional<std::string> readmePath;
    std::vector<std::string> previewPaths;
    std::vector<PublicCatalogVersion> versions;
};

struct PublicCatalog {
    std::uint64_t generation{};
    std::string generatedAt;
    std::vector<PublicCatalogItem> items;
};

// Authenticate the exact input bytes with the pinned publisher key before
// parsing. Throws std::invalid_argument for invalid catalogs.
PublicCatalog parsePublicCatalog(std::string_view authenticatedUtf8);
const DistributionArtifact* primaryArtifact(const PublicCatalogVersion& version) noexcept;
const PublicCatalogItem* findPublicCatalogItem(const PublicCatalog& catalog,
    std::string_view publisherId, std::string_view packageId) noexcept;
bool revisionedPublicAsset(std::string_view publisherId, std::string_view packageId) noexcept;
const PublicCatalogVersion* findPublicCatalogVersion(const PublicCatalog& catalog,
    const PublicationIdentity& identity, std::optional<unsigned> revision = {}) noexcept;
CompatibilityResult checkPublicVersionCompatibility(const PublicCatalog& catalog, const PublicCatalogVersion& version,
    const HostRuntime& host);
const PublicCatalogVersion* latestCompatiblePublicVersion(const PublicCatalog& catalog, const PublicCatalogItem& item,
    const HostRuntime& host);
std::string_view publicCatalogStatusName(PublicCatalogStatus status) noexcept;

// The cache owner handles exact-byte equality for the same generation. A newer
// generation must retain publication identities, pins and artifact bytes.
void validatePublicCatalogAdvance(const PublicCatalog& current, const PublicCatalog& candidate);
} // namespace hud::content
