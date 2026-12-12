#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace hud::content::release {

enum class ErrorCode {
    InvalidRequest,
    InvalidResponse,
    UntrustedRedirect,
    Network,
    HttpStatus,
    Timeout,
    Cancelled,
    TooLarge,
    Integrity,
    InvalidSignature,
    FileSystem,
};

class Error final : public std::runtime_error {
public:
    Error(ErrorCode code, const char* message, std::uint32_t nativeCode = 0);
    [[nodiscard]] ErrorCode code() const noexcept { return code_; }
    [[nodiscard]] std::uint32_t nativeCode() const noexcept { return nativeCode_; }

private:
    ErrorCode code_;
    std::uint32_t nativeCode_;
};

enum class GitHubEndpoint { RawRepository, ReleaseAsset, AppUpdateMetadata };

struct TransferOptions {
    std::uint64_t maxBytes{};
    std::chrono::milliseconds timeout{60000};
    std::function<bool()> cancelled;
    std::function<void(std::uint64_t)> progress;
};

// Keep a local directory and all its ancestors open against rename/deletion.
// Callers still own authorization of the directory and any child names.
class PinnedDirectory {
public:
    explicit PinnedDirectory(const std::filesystem::path& directory, bool createMissing = false);
    ~PinnedDirectory();
    PinnedDirectory(PinnedDirectory&&) noexcept;
    PinnedDirectory& operator=(PinnedDirectory&&) noexcept;

    [[nodiscard]] const std::filesystem::path& path() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// A successful download retains the precise file and prevents replacement or
// modification until the consumer finishes. Destruction removes the stage file.
class VerifiedDownload {
public:
    ~VerifiedDownload();
    VerifiedDownload(VerifiedDownload&&) noexcept;
    VerifiedDownload& operator=(VerifiedDownload&&) noexcept;

    [[nodiscard]] const std::filesystem::path& path() const noexcept;
    [[nodiscard]] std::uint64_t size() const noexcept;

private:
    struct Impl;
    explicit VerifiedDownload(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;

    friend VerifiedDownload downloadGitHubRelease(std::string_view, std::string_view,
        const std::filesystem::path&, std::string_view, std::uint64_t, std::string_view, const TransferOptions&);
#if defined(HUD_PUBLIC_CONTENT_TESTING) && HUD_PUBLIC_CONTENT_TESTING == 1
    friend VerifiedDownload stageLocalReleaseFixture(const std::filesystem::path&, const std::filesystem::path&,
        std::string_view, std::uint64_t, std::string_view, const TransferOptions&);
#endif
    friend bool verifyMinisign(std::string_view, std::string_view, const VerifiedDownload&, const std::function<bool()>&);
};

// Use only with an application-owned repository and a URL selected by native policy.
[[nodiscard]] std::string fetchGitHub(std::string_view repository, GitHubEndpoint endpoint,
    std::string_view url, const TransferOptions& options);
// An empty tag reads the app feed on main. A tag reads the exact GitHub Release.
[[nodiscard]] std::string fetchGitHubAppUpdate(std::uint64_t repositoryId, std::string_view tag,
    const TransferOptions& options);
[[nodiscard]] VerifiedDownload downloadGitHubRelease(std::string_view repository, std::string_view url,
    const std::filesystem::path& stagingDirectory, std::string_view extension,
    std::uint64_t expectedBytes, std::string_view expectedSha256, const TransferOptions& options);
#if defined(HUD_PUBLIC_CONTENT_TESTING) && HUD_PUBLIC_CONTENT_TESTING == 1
// Signed isolated USER fixtures use the same protected artifact stage.
[[nodiscard]] VerifiedDownload stageLocalReleaseFixture(const std::filesystem::path& source,
    const std::filesystem::path& stagingDirectory, std::string_view extension,
    std::uint64_t expectedBytes, std::string_view expectedSha256, const TransferOptions& options);
#endif

[[nodiscard]] bool verifyMinisign(std::string_view pinnedPublicKey, std::string_view signature, std::string_view payload);
[[nodiscard]] bool verifyMinisign(std::string_view pinnedPublicKey, std::string_view signature,
    const VerifiedDownload& file, const std::function<bool()>& cancelled = {});
[[nodiscard]] std::string verifySignedEnvelope(std::string_view envelope, std::string_view pinnedPublicKey);

} // namespace hud::content::release
