#pragma once

#include "content/public_catalog.hpp"
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <stdexcept>

namespace hud::content {

class PublicCatalogFailure final : public std::runtime_error {
public:
    explicit PublicCatalogFailure(const char* code) : std::runtime_error(code) {}
};

// The archive remains read-only and pinned until the native installer releases
// this lease. A UI command cannot create or supply this object.
class StagedPublicPackage final {
public:
    ~StagedPublicPackage();
    const std::filesystem::path& path() const noexcept;
    const PublicationIdentity& identity() const noexcept { return identity_; }
    ArtifactKind kind() const noexcept { return kind_; }
    const PublicPackagePin& pin() const noexcept { return pin_; }
    const ContentContract& contentContract() const noexcept { return contract_; }
    const std::string& releaseTag() const noexcept { return releaseTag_; }
    std::uint64_t sizeBytes() const noexcept { return artifact_.sizeBytes; }
    const std::string& archiveSha256() const noexcept { return artifact_.archiveSha256; }
    const std::vector<PublicCatalogDependency>& dependencies() const noexcept { return dependencies_; }

private:
    friend class PublicCatalogService;
    struct Storage;
    StagedPublicPackage(PublicationIdentity identity, ArtifactKind kind, PublicPackagePin pin,
        ContentContract contract, std::string releaseTag, DistributionArtifact artifact,
        std::vector<PublicCatalogDependency> dependencies, std::unique_ptr<Storage> storage);

    PublicationIdentity identity_;
    ArtifactKind kind_;
    PublicPackagePin pin_;
    ContentContract contract_;
    std::string releaseTag_;
    DistributionArtifact artifact_;
    std::vector<PublicCatalogDependency> dependencies_;
    std::unique_ptr<Storage> storage_;
};

struct PublicCatalogServiceConfig {
    std::filesystem::path cacheRoot;
    std::filesystem::path stateRoot;
};

// One service per USER profile. Use on the native worker that precedes the
// profile transaction. Construction and cached reads never request the network.
class PublicCatalogService final {
public:
    explicit PublicCatalogService(PublicCatalogServiceConfig config);
    ~PublicCatalogService();
    bool enabled() const noexcept;
    nlohmann::json snapshot();
    nlohmann::json refresh(std::stop_token stop = {});
    std::string fetchPreview(std::string_view publisherId, std::string_view packageId,
        std::uint64_t generation, std::stop_token stop);
    // A percentage is reported during transfer. nullopt marks archive verification.
    std::shared_ptr<const StagedPublicPackage> prepare(const PublicationIdentity& identity,
        std::stop_token stop = {}, const std::function<void(std::optional<int>)>& progress = {},
        std::optional<unsigned> revision = {});
    std::shared_ptr<const StagedPublicPackage> prepareRecommendedAsset(std::stop_token stop,
        const std::function<void(std::optional<int>)>& progress);
    std::shared_ptr<const StagedPublicPackage> prepareRecommendedStarter(std::stop_token stop,
        const std::function<void(std::optional<int>)>& progress,
        const std::function<void(ArtifactKind)>& selected = {});
    void recheckPrepared(const StagedPublicPackage& package, std::stop_token stop = {});

#if defined(HUD_PUBLIC_CONTENT_TESTING) && HUD_PUBLIC_CONTENT_TESTING
    PublicCatalogService(PublicCatalogServiceConfig config, std::string fixturePublicKey);
    void acceptFixture(std::string_view envelope);
    static std::shared_ptr<const StagedPublicPackage> prepareFixture(
        std::string_view envelope, std::string_view fixturePublicKey, const PublicationIdentity& identity,
        const std::filesystem::path& input, const std::filesystem::path& stagingRoot,
        std::stop_token stop = {}, std::optional<unsigned> revision = {});
    void recheckPreparedFixture(const StagedPublicPackage& package, std::string_view envelope,
        std::stop_token stop = {});
#endif

private:
    std::shared_ptr<const StagedPublicPackage> prepareSelection(const PublicationIdentity* selection,
        std::optional<unsigned> revision, std::stop_token stop,
        const std::function<void(std::optional<int>)>& progress, bool preferStarter = false,
        const std::function<void(ArtifactKind)>& selected = {});
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

bool publicContentConfigured() noexcept;

} // namespace hud::content
