#include "content/public_catalog_service.hpp"

#include <mutex>
#include <utility>

#if defined(HUD_RELEASE_TRANSPORT_AVAILABLE) && HUD_RELEASE_TRANSPORT_AVAILABLE
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "content/release_transport.hpp"
#include "native/domains/persistence/profile_paths.hpp"
#include "native/domains/assets/preset_package_format.hpp"
#include "native/launch.hpp"
#include "native/package_zip.hpp"
#include <objbase.h>
#include <algorithm>
#include <map>
#endif

namespace hud::content {
namespace {
using Json = nlohmann::json;
using Path = std::filesystem::path;

#if defined(HUD_PUBLIC_CONTENT_KEY) && defined(HUD_RELEASE_TRANSPORT_AVAILABLE) && HUD_RELEASE_TRANSPORT_AVAILABLE
constexpr std::string_view publicKey = HUD_PUBLIC_CONTENT_KEY;
#else
constexpr std::string_view publicKey;
#endif

#if defined(HUD_RELEASE_TRANSPORT_AVAILABLE) && HUD_RELEASE_TRANSPORT_AVAILABLE
constexpr std::size_t envelopeLimit = publicCatalogMaxPayloadBytes * 2 + 8192;
constexpr std::uint64_t archiveLimit = 512ull * 1024 * 1024;
constexpr std::size_t manifestLimit = 8 * 1024 * 1024;
constexpr std::size_t memberCountLimit = 4096;

class FileHandle {
public:
    explicit FileHandle(HANDLE value) noexcept : value_(value) {}
    ~FileHandle() { if (value_ != INVALID_HANDLE_VALUE) CloseHandle(value_); }
    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;
    HANDLE get() const noexcept { return value_; }
    explicit operator bool() const noexcept { return value_ != INVALID_HANDLE_VALUE; }
private:
    HANDLE value_;
};

[[noreturn]] void fail(const char* code) { throw PublicCatalogFailure(code); }

void checkStop(std::stop_token stop) {
    if (stop.stop_requested()) fail("PUBLIC_CONTENT_CANCELLED");
}

void requireRegular(HANDLE file, const char* code) {
    FILE_ATTRIBUTE_TAG_INFO attributes{};
    if (GetFileType(file) != FILE_TYPE_DISK ||
        !GetFileInformationByHandleEx(file, FileAttributeTagInfo, &attributes, sizeof(attributes)) ||
        (attributes.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
        fail(code);
}

struct AcceptedIndexBusy {};

std::optional<std::string> readAcceptedIndex(const Path& path) {
    FileHandle file(CreateFileW(profile_detail::ioPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND) return std::nullopt;
        if (error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION) throw AcceptedIndexBusy{};
        fail("PUBLIC_CATALOG_CACHE_UNREADABLE");
    }
    requireRegular(file.get(), "PUBLIC_CATALOG_CACHE_UNREADABLE");
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(file.get(), &length) || length.QuadPart <= 0 ||
        static_cast<std::uint64_t>(length.QuadPart) > envelopeLimit)
        fail("PUBLIC_CATALOG_CACHE_INVALID");
    std::string bytes(static_cast<std::size_t>(length.QuadPart), '\0');
    DWORD read{};
    if (!ReadFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr)) {
        if (GetLastError() == ERROR_LOCK_VIOLATION) throw AcceptedIndexBusy{};
        fail("PUBLIC_CATALOG_CACHE_UNREADABLE");
    }
    if (read != bytes.size()) fail("PUBLIC_CATALOG_CACHE_UNREADABLE");
    return bytes;
}

void saveAcceptedIndex(const Path& directory, const Path& destination, std::string_view bytes) {
    GUID id{};
    wchar_t token[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, token, 40))
        fail("PUBLIC_CATALOG_CACHE_WRITE_FAILED");
    const auto temporary = profile_detail::ioPath(directory / (std::wstring(token) + L".catalog-tmp"));
    bool durable{};
    {
        FileHandle file(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!file) fail("PUBLIC_CATALOG_CACHE_WRITE_FAILED");
        DWORD written{};
        durable = WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
            written == bytes.size() && FlushFileBuffers(file.get());
    }
    if (!durable || !MoveFileExW(temporary.c_str(), profile_detail::ioPath(destination).c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        fail("PUBLIC_CATALOG_CACHE_WRITE_FAILED");
    }
}

bool equivalentRequirements(const RuntimeRequirements& left, const RuntimeRequirements& right) {
    return left.engine == right.engine && left.apiVersion == right.apiVersion &&
        left.minHudVersion == right.minHudVersion &&
        std::is_permutation(left.requiredCapabilities.begin(), left.requiredCapabilities.end(),
            right.requiredCapabilities.begin(), right.requiredCapabilities.end());
}

ContentContract expectedContract(const PublicationIdentity& identity, const PublicCatalogVersion& version) {
    ContentOrigin origin;
    origin.kind = OriginKind::Published;
    origin.identity = identity;
    origin.sourceRepository = "https://github.com/" + std::string(publicCatalogRepository);
    origin.sourceCommit = version.sourceCommit;
    origin.releaseTag = version.releaseTag;
    return {std::move(origin), version.requirements};
}

void validatePathPart(std::wstring_view part) {
    if (part.empty() || part.size() > 255 || part.find_first_of(L"<>\"|?*") != part.npos ||
        std::any_of(part.begin(), part.end(), [](wchar_t unit) { return unit < 32; }))
        fail("PUBLIC_CONTENT_ARCHIVE_PATH");
    auto stem = part.substr(0, part.find(L'.'));
    while (!stem.empty() && stem.back() == L' ') stem.remove_suffix(1);
    auto reserved = [&](std::wstring_view value) {
        return CompareStringOrdinal(stem.data(), static_cast<int>(stem.size()),
            value.data(), static_cast<int>(value.size()), TRUE) == CSTR_EQUAL;
    };
    if (reserved(L"CON") || reserved(L"PRN") || reserved(L"AUX") || reserved(L"NUL") ||
        reserved(L"CONIN$") || reserved(L"CONOUT$"))
        fail("PUBLIC_CONTENT_ARCHIVE_PATH");
    if (stem.size() == 4) {
        const auto digit = stem.back();
        if ((digit >= L'1' && digit <= L'9') || digit == L'\u00b9' || digit == L'\u00b2' ||
            digit == L'\u00b3') {
            const auto prefix = stem.substr(0, 3);
            if (CompareStringOrdinal(prefix.data(), 3, L"COM", 3, TRUE) == CSTR_EQUAL ||
                CompareStringOrdinal(prefix.data(), 3, L"LPT", 3, TRUE) == CSTR_EQUAL)
                fail("PUBLIC_CONTENT_ARCHIVE_PATH");
        }
    }
}

// Directory prefixes participate as well as file leaves. Two spellings may
// otherwise collapse into one destination even when the member names differ.
struct PathKeyLess {
    bool operator()(const std::wstring& left, const std::wstring& right) const noexcept {
        return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
            right.data(), static_cast<int>(right.size()), TRUE) == CSTR_LESS_THAN;
    }
};
struct ArchivePath { std::wstring spelling; bool directory; };

std::wstring normalizedPath(std::string_view name) {
    const auto size = static_cast<int>(name.size());
    const auto wideSize = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), size, nullptr, 0);
    if (!wideSize) fail("PUBLIC_CONTENT_ARCHIVE_PATH");
    std::wstring wideName(wideSize, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), size, wideName.data(), wideSize))
        fail("PUBLIC_CONTENT_ARCHIVE_PATH");
    const auto normalizedSize = NormalizeString(NormalizationC, wideName.data(), wideSize, nullptr, 0);
    if (normalizedSize <= 0) fail("PUBLIC_CONTENT_ARCHIVE_PATH");
    std::wstring nfc(normalizedSize, L'\0');
    const auto used = NormalizeString(NormalizationC, wideName.data(), wideSize, nfc.data(), normalizedSize);
    if (used <= 0) fail("PUBLIC_CONTENT_ARCHIVE_PATH");
    nfc.resize(used);
    if (nfc != wideName) fail("PUBLIC_CONTENT_ARCHIVE_PATH");
    return nfc;
}

void validateArchivePaths(const hud::library_detail::ZipReader& zip, std::stop_token stop) {
    if (zip.entries().empty() || zip.entries().size() > memberCountLimit)
        fail("PUBLIC_CONTENT_ARCHIVE_LIMIT");
    std::map<std::wstring, ArchivePath, PathKeyLess> paths;
    std::uint64_t membersBytes{};
    for (const auto& [name, entry] : zip.entries()) {
        checkStop(stop);
        membersBytes += entry.size;
        if (membersBytes > archiveLimit) fail("PUBLIC_CONTENT_ARCHIVE_LIMIT");
        const auto full = normalizedPath(name);
        std::size_t start{};
        for (;;) {
            const auto slash = full.find(L'/', start);
            const bool directory = slash != full.npos;
            const auto end = directory ? slash : full.size();
            validatePathPart(std::wstring_view(full).substr(start, end - start));
            const auto prefix = full.substr(0, end);
            const auto [previous, added] = paths.emplace(prefix, ArchivePath{prefix, directory});
            if (!added && (!directory || !previous->second.directory || previous->second.spelling != prefix))
                fail("PUBLIC_CONTENT_ARCHIVE_PATH");
            if (!directory) break;
            start = slash + 1;
        }
    }
}

void validateLaunchTargets(const Json& document, unsigned depth = 0) {
    if (depth > 80) fail("PUBLIC_CONTENT_ARCHIVE_LIMIT");
    if (document.is_object()) {
        if (document.contains("shellId") || document.contains("pidl"))
            fail("PUBLIC_CONTENT_EXTERNAL_TARGET");
        if (document.contains("type") && document.contains("path") && document.contains("confirmBeforeRun")) {
            const auto type = document.at("type");
            const bool unbound = type == static_cast<unsigned>(LaunchType::Text) &&
                document.at("path") == "" && document.at("confirmBeforeRun") == false;
            if (!unbound && (!type.is_number_unsigned() ||
                (type != static_cast<unsigned>(LaunchType::Object) &&
                 type != static_cast<unsigned>(LaunchType::DetailScene))))
                fail("PUBLIC_CONTENT_EXTERNAL_TARGET");
        }
    }
    if (document.is_structured()) {
        for (const auto& child : document) validateLaunchTargets(child, depth + 1);
    }
}

void validatePresetPlacementLaunchTargets(const Json& placements, bool allowDetail) {
    if (!placements.is_array()) fail("PUBLIC_CONTENT_ARCHIVE_INVALID");
    for (const auto& placement : placements) {
        const auto& values = placement.at("publicValues");
        if (!values.is_object()) fail("PUBLIC_CONTENT_ARCHIVE_INVALID");
        const auto launch = values.find("launch");
        if (launch == values.end() || launch->is_null()) continue;
        const auto& type = launch->at("type");
        if (type != "specialAction" && (!allowDetail || type != "detailScene")) fail("PUBLIC_CONTENT_EXTERNAL_TARGET");
    }
}

void validatePresetLaunchTargets(const Json& manifest) {
    if (manifest.at("version") != preset_format::packageVersion || manifest.contains("localScene"))
        fail("PUBLIC_CONTENT_ARCHIVE_INVALID");
    validatePresetPlacementLaunchTargets(manifest.at("placements"), true);
    const auto library=manifest.find("objectLibrary");
    if (library==manifest.end()) return;
    if (!library->is_array() || library->size()>memberCountLimit) fail("PUBLIC_CONTENT_ARCHIVE_INVALID");
    for (const auto& item:*library) {
        if (item.contains("recipe") || item.contains("objectLibrary") || item.contains("localScene"))
            fail("PUBLIC_CONTENT_ARCHIVE_INVALID");
        validatePresetPlacementLaunchTargets(item.at("objects"), false);
    }
}

ContentContract validateArchive(const Path& path, ArtifactKind kind, const PublicPackagePin& pin,
    const ContentContract& expected, std::stop_token stop) {
    try {
        hud::library_detail::ZipReader zip(profile_detail::ioPath(path));
        validateArchivePaths(zip, stop);
        const auto manifest = Json::parse(zip.read("manifest.json", manifestLimit));
        const bool asset = kind == ArtifactKind::Asset;
        if (!manifest.is_object() || manifest.at("format") != (asset ? "WallpaperHUD.Asset" : "WallpaperHUD.HudPreset") ||
            manifest.at(asset ? "assetId" : "id") != pin.id ||
            !manifest.at("revision").is_number_unsigned() || manifest.at("revision") != pin.revision ||
            manifest.at("devRevision") != pin.devRevision || manifest.at("hash") != pin.hash)
            fail("PUBLIC_CONTENT_PIN_MISMATCH");
        auto actual = parseContract(manifest.at("contentContract"));
        if (actual.origin.kind != OriginKind::Published ||
            actual.origin.identity != expected.origin.identity ||
            (actual.origin.releaseTag && actual.origin.releaseTag != expected.origin.releaseTag) ||
            (actual.origin.sourceRepository && actual.origin.sourceRepository != expected.origin.sourceRepository) ||
            (actual.origin.sourceCommit && actual.origin.sourceCommit != expected.origin.sourceCommit) ||
            !equivalentRequirements(actual.requirements, expected.requirements))
            fail("PUBLIC_CONTENT_CONTRACT_MISMATCH");
        validateLaunchTargets(manifest);
        if (!asset) validatePresetLaunchTargets(manifest);
        for (const auto& [name, entry] : zip.entries()) {
            checkStop(stop);
            if (name.ends_with(".ascrt")) {
                if (entry.size > manifestLimit) fail("PUBLIC_CONTENT_ARCHIVE_LIMIT");
                validateLaunchTargets(Json::parse(zip.read(name, manifestLimit)));
            }
        }
        // The ordinary native installer validates the compiled scene, all resource
        // bytes and the actual logical content hash before committing the package.
        return actual;
    } catch (const PublicCatalogFailure&) {
        throw;
    } catch (const Json::exception&) {
        fail("PUBLIC_CONTENT_ARCHIVE_INVALID");
    } catch (const std::invalid_argument&) {
        fail("PUBLIC_CONTENT_CONTRACT_MISMATCH");
    } catch (HRESULT) {
        fail("PUBLIC_CONTENT_ARCHIVE_INVALID");
    }
}

HostRuntime strictHost() {
    auto host = wallpaperHudRuntime();
    host.compatibilityPolicy = CompatibilityPolicy::StrictRelease;
    return host;
}

Json view(const PublicCatalog& catalog) {
    auto items = Json::array();
    const auto host = strictHost();
    for (const auto& item : catalog.items) {
        auto versions = Json::array();
        for (const auto& version : item.versions) {
            const auto artifact = primaryArtifact(version);
            if (!artifact) continue;
            versions.push_back({{"packageVersion", version.packageVersion},
                {"status", publicCatalogStatusName(version.status)},
                {"publishedAt", version.publishedAt.value_or("")},
                {"releaseUrl", "https://github.com/" + std::string(publicCatalogRepository) +
                    "/releases/tag/" + version.releaseTag},
                {"sizeBytes", artifact->sizeBytes},
                {"pin", {{"id", version.pin.id}, {"revision", version.pin.revision},
                    {"devRevision", version.pin.devRevision}, {"hash", version.pin.hash}}},
                {"compatibility", compatibilityJson(checkPublicVersionCompatibility(catalog, version, host))}});
        }
        const auto latest = latestCompatiblePublicVersion(catalog, item, host);
        items.push_back({{"publisherId", item.publisherId}, {"packageId", item.packageId},
            {"kind", item.kind == ArtifactKind::Asset ? "asset" : "preset"},
            {"displayName", item.displayName}, {"summary", item.summary},
            {"hasPreview", !item.previewPaths.empty()},
            {"latestCompatibleVersion", latest ? latest->packageVersion : std::string{}},
            {"latestCompatibleRevision", latest ? Json(latest->pin.revision) : Json(nullptr)},
            {"versions", std::move(versions)}});
    }
    return items;
}

bool sameArtifact(const DistributionArtifact& before, const DistributionArtifact& after) {
    return before.kind == after.kind && before.url == after.url &&
        before.sizeBytes == after.sizeBytes && before.archiveSha256 == after.archiveSha256;
}

void requireCurrentPublication(const PublicCatalog& catalog, const StagedPublicPackage& package,
    const DistributionArtifact& artifact, std::stop_token stop) {
    checkStop(stop);
    const auto& identity = package.identity();
    const auto current = findPublicCatalogVersion(catalog, identity, package.pin().revision);
    if (!current || current->status == PublicCatalogStatus::Withdrawn) fail("PUBLIC_CONTENT_WITHDRAWN");
    const auto currentArtifact = primaryArtifact(*current);
    if (!currentArtifact || !sameArtifact(artifact, *currentArtifact) || package.pin() != current->pin ||
        package.releaseTag() != current->releaseTag || package.dependencies() != current->dependencies ||
        !equivalentRequirements(package.contentContract().requirements, current->requirements))
        fail("PUBLIC_CONTENT_CATALOG_CHANGED");
    if (!checkPublicVersionCompatibility(catalog, *current, strictHost()).compatible)
        fail("PUBLIC_CONTENT_INCOMPATIBLE");
    checkStop(stop);
}

const char* downloadFailure(release::ErrorCode code) {
    switch (code) {
    case release::ErrorCode::Cancelled: return "PUBLIC_CONTENT_CANCELLED";
    case release::ErrorCode::TooLarge: return "PUBLIC_CONTENT_ARCHIVE_LIMIT";
    case release::ErrorCode::Integrity: return "PUBLIC_CONTENT_HASH_MISMATCH";
    case release::ErrorCode::FileSystem: return "PUBLIC_CONTENT_STAGE_FAILED";
    case release::ErrorCode::UntrustedRedirect: return "PUBLIC_CONTENT_UNTRUSTED_DOWNLOAD";
    default: return "PUBLIC_CONTENT_DOWNLOAD_FAILED";
    }
}
#endif
} // namespace

struct StagedPublicPackage::Storage {
#if defined(HUD_RELEASE_TRANSPORT_AVAILABLE) && HUD_RELEASE_TRANSPORT_AVAILABLE
    release::VerifiedDownload archive;
#endif
};

StagedPublicPackage::StagedPublicPackage(PublicationIdentity identity, ArtifactKind kind, PublicPackagePin pin,
    ContentContract contract, std::string releaseTag, DistributionArtifact artifact,
    std::vector<PublicCatalogDependency> dependencies,
    std::unique_ptr<Storage> storage)
    : identity_(std::move(identity)), kind_(kind), pin_(std::move(pin)), contract_(std::move(contract)),
      releaseTag_(std::move(releaseTag)), artifact_(std::move(artifact)), dependencies_(std::move(dependencies)),
      storage_(std::move(storage)) {}
StagedPublicPackage::~StagedPublicPackage() = default;
const Path& StagedPublicPackage::path() const noexcept {
#if defined(HUD_RELEASE_TRANSPORT_AVAILABLE) && HUD_RELEASE_TRANSPORT_AVAILABLE
    return storage_->archive.path();
#else
    static const Path empty;
    return empty;
#endif
}

bool publicContentConfigured() noexcept { return !publicKey.empty(); }

struct PublicCatalogService::Impl {
    explicit Impl(PublicCatalogServiceConfig configuredPaths, std::string key = std::string(publicKey))
        : paths(std::move(configuredPaths)), verificationKey(std::move(key)) {}
    PublicCatalogServiceConfig paths;
    std::string verificationKey;
#if defined(HUD_RELEASE_TRANSPORT_AVAILABLE) && HUD_RELEASE_TRANSPORT_AVAILABLE
    struct Accepted {
        PublicCatalog catalog;
        std::string payload;
        Json items;
    };
    std::mutex mutex;
    std::mutex refreshMutex;
    bool loaded{};
    std::shared_ptr<const Accepted> accepted;
    std::string error;
    bool unreadableState{};

    std::shared_ptr<const Accepted> decode(std::string_view envelope) const {
        auto payload = release::verifySignedEnvelope(envelope, verificationKey);
        auto catalog = parsePublicCatalog(payload);
        auto items = view(catalog);
        return std::make_shared<const Accepted>(Accepted{std::move(catalog), std::move(payload), std::move(items)});
    }

    bool readOnce() {
        std::scoped_lock lock(mutex);
        if (loaded) return true;
        try {
            release::PinnedDirectory directory(paths.stateRoot, true);
            if (const auto bytes = readAcceptedIndex(directory.path() / L"signed-index.json"))
                accepted = decode(*bytes);
        } catch (const AcceptedIndexBusy&) {
            return false;
        } catch (const std::exception&) {
            // A damaged watermark is not permission to accept an older one.
            unreadableState = true;
            error = "PUBLIC_CATALOG_CACHE_INVALID";
        }
        loaded = true;
        return true;
    }

    template<class Fetch>
    std::shared_ptr<const Accepted> accept(Fetch&& fetch, std::stop_token stop) {
        std::scoped_lock exclusive(refreshMutex);
        if (!readOnce()) fail("PUBLIC_CATALOG_CACHE_UNREADABLE");
        checkStop(stop);
        std::shared_ptr<const Accepted> previous;
        {
            std::scoped_lock lock(mutex);
            if (unreadableState) fail("PUBLIC_CATALOG_CACHE_INVALID");
            previous = accepted;
        }
        const auto envelope = fetch();
        checkStop(stop);
        std::shared_ptr<const Accepted> candidate;
        try {
            candidate = decode(envelope);
        } catch (const std::exception&) {
            fail("PUBLIC_CATALOG_UNVERIFIED");
        }
        if (previous && candidate->catalog.generation == previous->catalog.generation) {
            if (candidate->payload != previous->payload) fail("PUBLIC_CATALOG_GENERATION_CONFLICT");
            std::scoped_lock lock(mutex);
            error.clear();
            return previous;
        }
        if (previous) {
            try { validatePublicCatalogAdvance(previous->catalog, candidate->catalog); }
            catch (const std::invalid_argument&) { fail("PUBLIC_CATALOG_HISTORY_CHANGED"); }
        }
        checkStop(stop);
        release::PinnedDirectory directory(paths.stateRoot, true);
        saveAcceptedIndex(directory.path(), directory.path() / L"signed-index.json", envelope);
        {
            std::scoped_lock lock(mutex);
            accepted = candidate;
            error.clear();
        }
        return candidate;
    }

    std::shared_ptr<const Accepted> reload(std::stop_token stop) {
        return accept([stop] {
            try {
                return release::fetchGitHub(publicCatalogRepository, release::GitHubEndpoint::RawRepository,
                    publicCatalogUrl, {envelopeLimit, std::chrono::seconds(20),
                        [stop] { return stop.stop_requested(); }, {}});
            } catch (const release::Error&) {
                checkStop(stop);
                fail("PUBLIC_CATALOG_FETCH_FAILED");
            }
        }, stop);
    }
#endif
};

PublicCatalogService::PublicCatalogService(PublicCatalogServiceConfig config)
    : impl_(std::make_unique<Impl>(std::move(config))) {}
PublicCatalogService::~PublicCatalogService() = default;
bool PublicCatalogService::enabled() const noexcept { return !impl_->verificationKey.empty(); }

Json PublicCatalogService::snapshot() {
#if defined(HUD_RELEASE_TRANSPORT_AVAILABLE) && HUD_RELEASE_TRANSPORT_AVAILABLE
    if (enabled()) {
        const bool loaded = impl_->readOnce();
        std::scoped_lock lock(impl_->mutex);
        const auto& saved = impl_->accepted;
        const std::string error = loaded ? impl_->error : "PUBLIC_CATALOG_CACHE_UNREADABLE";
        return {{"enabled", true},
            {"status", error.empty() ? (saved ? "ready" : "idle") : (saved ? "stale" : "error")},
            {"error", error},
            {"generation", saved ? saved->catalog.generation : 0},
            {"generatedAt", saved ? saved->catalog.generatedAt : std::string{}},
            {"items", saved ? saved->items : Json::array()}};
    }
#endif
    return {{"enabled", false}, {"status", "disabled"}, {"error", ""},
        {"generation", 0}, {"generatedAt", ""}, {"items", Json::array()}};
}

Json PublicCatalogService::refresh(std::stop_token stop) {
#if defined(HUD_RELEASE_TRANSPORT_AVAILABLE) && HUD_RELEASE_TRANSPORT_AVAILABLE
    if (enabled()) {
        try { (void)impl_->reload(stop); }
        catch (const PublicCatalogFailure& failure) {
            if (stop.stop_requested()) throw;
            std::scoped_lock lock(impl_->mutex);
            impl_->error = failure.what();
        } catch (const release::Error&) {
            if (stop.stop_requested()) fail("PUBLIC_CONTENT_CANCELLED");
            std::scoped_lock lock(impl_->mutex);
            impl_->error = "PUBLIC_CATALOG_CACHE_WRITE_FAILED";
        }
    }
#else
    (void)stop;
#endif
    return snapshot();
}

std::string PublicCatalogService::fetchPreview(std::string_view publisherId, std::string_view packageId,
    std::uint64_t generation, std::stop_token stop) {
#if defined(HUD_RELEASE_TRANSPORT_AVAILABLE) && HUD_RELEASE_TRANSPORT_AVAILABLE
    if (!enabled() || !impl_->readOnce()) return {};
    std::shared_ptr<const Impl::Accepted> accepted;
    {
        std::scoped_lock lock(impl_->mutex);
        accepted = impl_->accepted;
    }
    if (!accepted || accepted->catalog.generation != generation) return {};
    const auto item = findPublicCatalogItem(accepted->catalog, publisherId, packageId);
    if (!item || item->previewPaths.empty()) return {};
    const auto url = "https://raw.githubusercontent.com/" + std::string(publicCatalogRepository) +
        "/main/" + item->previewPaths.front();
    return release::fetchGitHub(publicCatalogRepository, release::GitHubEndpoint::RawRepository,
        url, {4 * 1024 * 1024, std::chrono::seconds(10), [stop] { return stop.stop_requested(); }, {}});
#else
    (void)publisherId;
    (void)packageId;
    (void)generation;
    (void)stop;
    return {};
#endif
}

std::shared_ptr<const StagedPublicPackage> PublicCatalogService::prepare(const PublicationIdentity& identity,
    std::stop_token stop, const std::function<void(std::optional<int>)>& progress, std::optional<unsigned> revision) {
    return prepareSelection(&identity, revision, stop, progress);
}

std::shared_ptr<const StagedPublicPackage> PublicCatalogService::prepareRecommendedAsset(std::stop_token stop,
    const std::function<void(std::optional<int>)>& progress) {
    return prepareSelection(nullptr, {}, stop, progress);
}

std::shared_ptr<const StagedPublicPackage> PublicCatalogService::prepareRecommendedStarter(std::stop_token stop,
    const std::function<void(std::optional<int>)>& progress, const std::function<void(ArtifactKind)>& selected) {
    return prepareSelection(nullptr, {}, stop, progress, true, selected);
}

void PublicCatalogService::recheckPrepared(const StagedPublicPackage& package, std::stop_token stop) {
#if defined(HUD_RELEASE_TRANSPORT_AVAILABLE) && HUD_RELEASE_TRANSPORT_AVAILABLE
    if (!enabled()) fail("PUBLIC_CATALOG_DISABLED");
    const auto latest = impl_->reload(stop);
    requireCurrentPublication(latest->catalog, package, package.artifact_, stop);
#else
    (void)package;
    (void)stop;
    throw PublicCatalogFailure("PUBLIC_CATALOG_DISABLED");
#endif
}

std::shared_ptr<const StagedPublicPackage> PublicCatalogService::prepareSelection(const PublicationIdentity* selection,
    std::optional<unsigned> revision, std::stop_token stop, const std::function<void(std::optional<int>)>& progress,
    bool preferStarter, const std::function<void(ArtifactKind)>& selected) {
#if defined(HUD_RELEASE_TRANSPORT_AVAILABLE) && HUD_RELEASE_TRANSPORT_AVAILABLE
    if (!enabled()) fail("PUBLIC_CATALOG_DISABLED");
    const auto listing = impl_->reload(stop);
    const auto host = strictHost();
    const auto starter = preferStarter ? findPublicCatalogItem(listing->catalog, publicCatalogPublisher, "sponge-hud-starter") : nullptr;
    const auto* starterVersion = starter && starter->kind == ArtifactKind::Preset ?
        latestCompatiblePublicVersion(listing->catalog, *starter, host) : nullptr;
    const bool useStarter = starterVersion != nullptr;
    const auto item = selection ? findPublicCatalogItem(listing->catalog, selection->publisherId, selection->packageId) :
        useStarter ? starter : findPublicCatalogItem(listing->catalog, publicCatalogPublisher, "sponge-hud");
    if (!item || (!selection && !useStarter && item->kind != ArtifactKind::Asset)) fail("PUBLIC_CONTENT_VERSION_NOT_FOUND");
    const auto entry = selection ? findPublicCatalogVersion(listing->catalog, *selection, revision) :
        useStarter ? starterVersion : latestCompatiblePublicVersion(listing->catalog, *item, host);
    if (!entry) fail("PUBLIC_CONTENT_VERSION_NOT_FOUND");
    const PublicationIdentity identity{item->publisherId, item->packageId, entry->packageVersion};
    if (entry->status == PublicCatalogStatus::Withdrawn) fail("PUBLIC_CONTENT_WITHDRAWN");
    if (!checkPublicVersionCompatibility(listing->catalog, *entry, host).compatible)
        fail("PUBLIC_CONTENT_INCOMPATIBLE");
    const auto artifact = primaryArtifact(*entry);
    if (!artifact || artifact->sizeBytes > archiveLimit) fail("PUBLIC_CONTENT_ARCHIVE_LIMIT");
    if (selected) selected(item->kind);
    if (progress) progress(0);
    auto storage = [&] {
        try {
            release::PinnedDirectory downloads(impl_->paths.cacheRoot / L"downloads", true);
            return std::make_unique<StagedPublicPackage::Storage>(StagedPublicPackage::Storage{
                release::downloadGitHubRelease(publicCatalogRepository, artifact->url, downloads.path(),
                    item->kind == ArtifactKind::Asset ? ".hudasset" : ".hudpreset",
                    artifact->sizeBytes, artifact->archiveSha256, {archiveLimit, std::chrono::seconds(120),
                        [stop] { return stop.stop_requested(); }, [&](std::uint64_t received) {
                            if (progress) progress(static_cast<int>(std::min(received, artifact->sizeBytes) * 100 / artifact->sizeBytes));
                        }})});
        } catch (const release::Error& error) {
            checkStop(stop);
            fail(downloadFailure(error.code()));
        }
    }();
    if (progress) progress(std::nullopt);
    auto contract = validateArchive(storage->archive.path(), item->kind, entry->pin,
        expectedContract(identity, *entry), stop);
    auto package = std::shared_ptr<const StagedPublicPackage>(new StagedPublicPackage(identity, item->kind, entry->pin,
        std::move(contract), entry->releaseTag, *artifact, entry->dependencies, std::move(storage)));
    recheckPrepared(*package, stop);
    return package;
#else
    (void)selection;
    (void)revision;
    (void)stop;
    (void)progress;
    (void)preferStarter;
    (void)selected;
    throw PublicCatalogFailure("PUBLIC_CATALOG_DISABLED");
#endif
}

#if defined(HUD_PUBLIC_CONTENT_TESTING) && HUD_PUBLIC_CONTENT_TESTING
PublicCatalogService::PublicCatalogService(PublicCatalogServiceConfig config, std::string fixturePublicKey)
    : impl_(std::make_unique<Impl>(std::move(config), std::move(fixturePublicKey))) {}

void PublicCatalogService::acceptFixture(std::string_view envelope) {
    (void)impl_->accept([envelope] { return envelope; }, {});
}

std::shared_ptr<const StagedPublicPackage> PublicCatalogService::prepareFixture(
    std::string_view envelope, std::string_view fixturePublicKey, const PublicationIdentity& identity,
    const Path& input, const Path& stagingRoot, std::stop_token stop, std::optional<unsigned> revision) {
    checkStop(stop);
    const auto catalog = parsePublicCatalog(release::verifySignedEnvelope(envelope, fixturePublicKey));
    const auto item = findPublicCatalogItem(catalog, identity.publisherId, identity.packageId);
    const auto entry = findPublicCatalogVersion(catalog, identity, revision);
    if (!item || !entry) fail("PUBLIC_CONTENT_VERSION_NOT_FOUND");
    if (entry->status == PublicCatalogStatus::Withdrawn) fail("PUBLIC_CONTENT_WITHDRAWN");
    if (!checkPublicVersionCompatibility(catalog, *entry, strictHost()).compatible)
        fail("PUBLIC_CONTENT_INCOMPATIBLE");
    const auto artifact = primaryArtifact(*entry);
    if (!artifact || artifact->sizeBytes > archiveLimit) fail("PUBLIC_CONTENT_ARCHIVE_LIMIT");
    release::PinnedDirectory directory(stagingRoot, true);
    auto storage = std::make_unique<StagedPublicPackage::Storage>(StagedPublicPackage::Storage{
        release::stageLocalReleaseFixture(input, directory.path(),
            item->kind == ArtifactKind::Asset ? ".hudasset" : ".hudpreset",
            artifact->sizeBytes, artifact->archiveSha256, {archiveLimit, std::chrono::seconds(120),
                [stop] { return stop.stop_requested(); }, {}})});
    auto contract = validateArchive(storage->archive.path(), item->kind, entry->pin,
        expectedContract(identity, *entry), stop);
    return std::shared_ptr<const StagedPublicPackage>(new StagedPublicPackage(identity, item->kind, entry->pin,
        std::move(contract), entry->releaseTag, *artifact, entry->dependencies, std::move(storage)));
}

void PublicCatalogService::recheckPreparedFixture(const StagedPublicPackage& package, std::string_view envelope,
    std::stop_token stop) {
    const auto latest = impl_->accept([envelope] { return envelope; }, stop);
    requireCurrentPublication(latest->catalog, package, package.artifact_, stop);
}
#endif
} // namespace hud::content
