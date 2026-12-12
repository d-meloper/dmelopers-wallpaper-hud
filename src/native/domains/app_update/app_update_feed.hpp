#pragma once

#include <chrono>
#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace hud::app_update {

inline constexpr std::uint64_t maxFeedBytes = 64 * 1024;
inline constexpr std::uint64_t maxReleaseMetadataBytes = 1024 * 1024;
inline constexpr std::uint64_t maxInstallerBytes = 512 * 1024 * 1024;
inline constexpr auto feedTransferTimeout = std::chrono::seconds(30);
inline constexpr auto installerTransferTimeout = std::chrono::minutes(10);
inline constexpr std::string_view officialRepository = "d-meloper/dmelopers-wallpaper-hud";
inline constexpr std::uint64_t officialRepositoryId = 1488742530;

enum class Channel { stable, test };
enum class Error {
    disabled, transport, canceled, invalidFeed, replay,
    stateUnavailable, unchanged, candidateChanged, staging, integrity,
    notInstalled, handoff, busy
};

enum class HandoffFailure { none, launch, readyTimeout, setupExited, waitError };
struct Failure {
    Error error;
    HandoffFailure handoff{HandoffFailure::none};
    std::optional<std::uint32_t> nativeCode{};
};

struct Version {
    std::uint16_t major{}, minor{}, patch{};
    auto operator<=>(const Version&) const = default;
};

// This policy is provided by the compiled native host. A missing repository ID
// disables the service. Never populate it from settings or IPC.
struct Policy {
    Channel channel{Channel::stable};
    std::string repository{officialRepository};
    std::uint64_t repositoryId{};
    std::string bundleUpgradeCode;
    std::string msiUpgradeCode;
};

struct Asset {
    std::string name;
    std::uint64_t sizeBytes{};
    std::string sha256;
    std::string bundleUpgradeCode;
    std::string msiUpgradeCode;
    std::string msiProductCode;
    bool operator==(const Asset&) const = default;
};

struct Feed {
    Version version;
    std::uint64_t sequence{};
    bool withdrawn{};
    std::string tag;
    Asset asset;
    bool operator==(const Feed&) const = default;
};

// Persist the exact accepted feed bytes to enforce the sequence and version floor.
struct Watermark {
    Feed feed;
    std::string payload;
};

std::optional<Version> parseVersion(std::string_view value) noexcept;
std::string versionText(Version version);
bool configured(const Policy& policy) noexcept;
std::string candidateUrl(const Policy& policy, const Feed& feed);

// Caller must authenticate the exact payload before consuming the result.
Feed parseFeed(std::string_view payload, const Policy& policy);
void verifyGitHubRelease(std::string_view metadata, const Policy& policy, const Feed& feed);

// Returns true only when the accepted watermark must advance. Throws on a
// replay, version regression, or replacement of an already accepted asset.
bool advanceWatermark(const Watermark* current, const Watermark& proposed);

} // namespace hud::app_update
