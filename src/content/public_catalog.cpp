#include "public_catalog.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <initializer_list>
#include <ranges>
#include <set>
#include <stdexcept>
#include <tuple>

namespace hud::content {
namespace {
using Json = nlohmann::json;
using PackageKey = std::pair<std::string_view, std::string_view>;
using VersionKey = std::tuple<std::string_view, std::string_view, std::string_view, unsigned>;
constexpr std::uint64_t maxArtifactBytes = 2147483647;

[[noreturn]] void invalid(const char* reason) {
    throw std::invalid_argument(reason);
}

Json parsePayload(std::string_view payload) {
    if (payload.empty() || payload.size() > publicCatalogMaxPayloadBytes || payload.starts_with("\xef\xbb\xbf"))
        invalid("Invalid public catalog size or encoding.");
    constexpr int maxDepth = 16;
    std::array<std::set<std::string>, maxDepth + 1> keys;
    return Json::parse(payload, [&](int depth, Json::parse_event_t event, Json& value) {
        if (depth > maxDepth) invalid("Public catalog nesting exceeds the limit.");
        if (event == Json::parse_event_t::object_start) keys.at(depth).clear();
        if (event == Json::parse_event_t::key &&
            !keys.at(depth - 1).insert(value.get_ref<const std::string&>()).second)
            invalid("Duplicate field in public catalog.");
        return true;
    });
}

void checkObject(const Json& object, std::initializer_list<std::string_view> required,
                 std::initializer_list<std::string_view> optional = {}) {
    if (!object.is_object()) invalid("Public catalog requires an object.");
    for (const auto key : required) {
        if (!object.contains(key)) invalid("Missing public catalog field.");
    }
    for (const auto& field : object.items()) {
        if (std::ranges::find(required, field.key()) == required.end() &&
            std::ranges::find(optional, field.key()) == optional.end())
            invalid("Unknown public catalog field.");
    }
}

void checkArray(const Json& list, std::size_t min, std::size_t max) {
    if (!list.is_array() || list.size() < min || list.size() > max)
        invalid("Public catalog array is outside its bounds.");
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isLower(char c) { return c >= 'a' && c <= 'z'; }
bool isUpper(char c) { return c >= 'A' && c <= 'Z'; }
bool isHex(char c) { return isDigit(c) || (c >= 'a' && c <= 'f'); }
bool isIdentifierCharacter(char c) { return isLower(c) || isDigit(c) || c == '-'; }

std::string readText(const Json& value, std::size_t max, bool multiline = false) {
    if (!value.is_string()) invalid("Public catalog requires text.");
    const auto& text = value.get_ref<const std::string&>();
    if (text.empty() || text.size() > max || std::ranges::any_of(text, [=](unsigned char c) {
        return c == 127 || (c < 32 && (!multiline || (c != '\t' && c != '\n')));
    })) invalid("Public catalog text is invalid or outside its bounds.");
    return text;
}

std::string readIdentifier(const Json& entry) {
    auto text = readText(entry, 128);
    if (text.front() == '-' || !std::ranges::all_of(text, isIdentifierCharacter))
        invalid("Invalid public catalog identifier.");
    return text;
}

std::string readPublisher(const Json& entry) {
    auto publisher = readText(entry, 128);
    if (publisher != publicCatalogPublisher) invalid("Unexpected publisher in official catalog.");
    return publisher;
}

std::string readVersion(const Json& entry) {
    auto text = readText(entry, 256);
    if (!validSemVer(text)) invalid("Invalid public catalog SemVer.");
    return text;
}

std::uint64_t readInteger(const Json& entry, std::uint64_t min, std::uint64_t max) {
    if (!entry.is_number_integer() || (!entry.is_number_unsigned() && entry.get<std::int64_t>() < 0))
        invalid("Public catalog requires an unsigned integer.");
    const auto number = entry.get<std::uint64_t>();
    if (number < min || number > max) invalid("Public catalog integer is outside its bounds.");
    return number;
}

std::string readHash(const Json& entry, bool commit = false) {
    auto text = readText(entry, 64);
    if ((text.size() != 64 && (!commit || text.size() != 40)) || !std::ranges::all_of(text, isHex))
        invalid("Invalid public catalog digest.");
    return text;
}

unsigned decimal(std::string_view text) {
    unsigned result{};
    for (const auto c : text) {
        if (!isDigit(c)) invalid("Expected a digit in public catalog timestamp.");
        result = result * 10 + static_cast<unsigned>(c - '0');
    }
    return result;
}

std::string readTimestamp(const Json& entry) {
    auto text = readText(entry, 20);
    if (text.size() != 20 || text[4] != '-' || text[7] != '-' || text[10] != 'T' ||
        text[13] != ':' || text[16] != ':' || text[19] != 'Z')
        invalid("Public catalog timestamps must use UTC seconds.");
    using namespace std::chrono;
    const std::string_view view{text};
    const auto yyyy = decimal(view.substr(0, 4));
    const auto date = year_month_day{year{static_cast<int>(yyyy)}, month{decimal(view.substr(5, 2))},
                                     day{decimal(view.substr(8, 2))}};
    if (yyyy == 0 || !date.ok() || decimal(view.substr(11, 2)) > 23 ||
        decimal(view.substr(14, 2)) > 59 || decimal(view.substr(17, 2)) > 59)
        invalid("Invalid public catalog timestamp.");
    return text;
}

bool isLanguageTag(std::string_view tag) {
    if (tag.size() > 35) return false;
    const auto separator = tag.find('-');
    const auto primary = tag.substr(0, separator);
    if (primary.size() < 2 || primary.size() > 8 || !std::ranges::all_of(primary, isLower)) return false;
    auto position = separator;
    while (position != std::string_view::npos) {
        tag.remove_prefix(position + 1);
        position = tag.find('-');
        const auto part = tag.substr(0, position);
        if (part.empty() || part.size() > 8 || !std::ranges::all_of(part, [](char c) {
            return isLower(c) || isUpper(c) || isDigit(c);
        })) return false;
    }
    return true;
}

LocalizedContentText readLocalized(const Json& entry, std::size_t maxText, bool multiline = false) {
    if (!entry.is_object() || entry.empty() || entry.size() > 16)
        invalid("Invalid localized public catalog text.");
    LocalizedContentText result;
    for (const auto& field : entry.items()) {
        if (!isLanguageTag(field.key())) invalid("Invalid public catalog language tag.");
        result.emplace(field.key(), readText(field.value(), maxText, multiline));
    }
    return result;
}

bool isPackageUuid(std::string_view id) {
    if (id.size() != 36) return false;
    for (std::size_t i = 0; i < id.size(); ++i) {
        const bool separator = i == 8 || i == 13 || i == 18 || i == 23;
        if (separator ? id[i] != '-' : !isHex(id[i])) return false;
    }
    return true;
}

PublicPackagePin readPin(const Json& entry) {
    checkObject(entry, {"id", "revision", "devRevision", "hash"});
    PublicPackagePin result;
    result.id = readText(entry.at("id"), 36);
    if (!isPackageUuid(result.id)) invalid("Invalid public package UUID.");
    result.revision = static_cast<unsigned>(readInteger(entry.at("revision"), firstPublicRevision, lastPublicRevision));
    result.devRevision = readText(entry.at("devRevision"), 14);
    if (result.devRevision != "r1.dev." + std::to_string(result.revision))
        invalid("Public package revision does not match its internal label.");
    result.hash = readHash(entry.at("hash"));
    return result;
}

PublicCatalogDependency readDependency(const Json& entry) {
    checkObject(entry, {"publisherId", "packageId", "packageVersion", "packagePin"});
    return {{readPublisher(entry.at("publisherId")), readIdentifier(entry.at("packageId")),
             readVersion(entry.at("packageVersion"))}, readPin(entry.at("packagePin"))};
}

PublicCatalogStatus readStatus(const Json& entry) {
    const auto status = readText(entry, 16);
    if (status == "active") return PublicCatalogStatus::Active;
    if (status == "deprecated") return PublicCatalogStatus::Deprecated;
    if (status == "withdrawn") return PublicCatalogStatus::Withdrawn;
    invalid("Unknown public catalog status.");
}

bool isPreviewPath(std::string_view path, const std::string& packageId) {
    const auto prefix = "previews/" + packageId + '/';
    if (!path.starts_with(prefix)) return false;
    path.remove_prefix(prefix.size());
    const auto extension = path.rfind('.');
    if (extension == path.npos) return false;
    constexpr std::array<std::string_view, 5> supported{".png", ".jpg", ".jpeg", ".webp", ".gif"};
    if (std::ranges::find(supported, path.substr(extension)) == supported.end()) return false;
    path = path.substr(0, extension);
    for (;;) {
        const auto separator = path.find('/');
        const auto part = path.substr(0, separator);
        if (part.empty() || !std::ranges::all_of(part, [](char c) {
            return isIdentifierCharacter(c) || c == '_';
        })) return false;
        if (separator == path.npos) return true;
        path.remove_prefix(separator + 1);
    }
}

const char* kindName(ArtifactKind kind) {
    return kind == ArtifactKind::Preset ? "preset" : "asset";
}

std::string expectedArtifactUrl(const PublicCatalogItem& item, const PublicCatalogVersion& version,
                                const DistributionArtifact& artifact) {
    std::string tag = version.releaseTag;
    std::string file = item.packageId + '-' + version.packageVersion;
    if (artifact.kind == ArtifactKind::Standalone) {
        const auto suffix = version.packageVersion + "-runner-" + *artifact.runnerVersion +
            "-b" + std::to_string(*artifact.bundleRevision);
        tag = "standalone-" + item.packageId + "-v" + suffix;
        file = item.packageId + "-standalone-" + suffix + "-win-x64.zip";
    } else {
        if (item.kind == ArtifactKind::Asset && revisionedPublicAsset(item.publisherId, item.packageId) &&
            (version.packageVersion != "1.0.0" || version.pin.revision != 500001))
            file += "-r" + std::to_string(version.pin.revision);
        file += (item.kind == ArtifactKind::Asset ? ".hudasset" : ".hudpreset");
    }
    return "https://github.com/" + std::string(publicCatalogRepository) + "/releases/download/" + tag + '/' + file;
}

RuntimeRequirements readRequirements(const Json& requirements) {
    auto normalized = parseContract(Json{{"schemaVersion", schemaVersion},
        {"origin", {{"kind", "local"}}}, {"requirements", requirements}}).requirements;
    std::ranges::sort(normalized.requiredCapabilities);
    return normalized;
}

PublicCatalogVersion readCatalogVersion(const Json& entry, const PublicCatalogItem& item) {
    checkObject(entry, {"packageVersion", "requirements", "status", "releaseTag", "packagePin", "artifacts"},
                      {"sourceCommit", "publishedAt", "dependencies"});
    PublicCatalogVersion result;
    result.packageVersion = readVersion(entry.at("packageVersion"));
    result.requirements = readRequirements(entry.at("requirements"));
    result.status = readStatus(entry.at("status"));
    result.releaseTag = readText(entry.at("releaseTag"), 256);
    if (result.releaseTag != std::string(kindName(item.kind)) + '-' + item.packageId + "-v" + result.packageVersion)
        invalid("Public catalog release tag is not canonical.");
    if (entry.contains("sourceCommit")) result.sourceCommit = readHash(entry.at("sourceCommit"), true);
    if (entry.contains("publishedAt")) result.publishedAt = readTimestamp(entry.at("publishedAt"));
    result.pin = readPin(entry.at("packagePin"));
    if (entry.contains("dependencies")) {
        if (item.kind != ArtifactKind::Preset) invalid("Only public presets can reference dependencies.");
        const auto& dependencies = entry.at("dependencies");
        checkArray(dependencies, 1, 128);
        for (const auto& dependency : dependencies) result.dependencies.push_back(readDependency(dependency));
        std::ranges::sort(result.dependencies, {}, [](const PublicCatalogDependency& dependency) {
            const auto& id = dependency.identity;
            return std::tie(id.publisherId, id.packageId, id.packageVersion, dependency.pin.revision);
        });
        if (std::ranges::adjacent_find(result.dependencies, [](const auto& left, const auto& right) {
            return left.identity == right.identity && left.pin.revision == right.pin.revision;
        }) != result.dependencies.end()) invalid("Duplicate public preset dependency.");
    }
    const auto& artifacts = entry.at("artifacts");
    checkArray(artifacts, 1, 16);
    std::set<std::string> urls;
    std::size_t primaryCount{};
    for (const auto& artifactValue : artifacts) {
        auto artifact = parseArtifact(artifactValue);
        if (artifact.kind == item.kind) ++primaryCount;
        else if (item.kind != ArtifactKind::Asset || artifact.kind != ArtifactKind::Standalone)
            invalid("Public catalog artifact kind does not match its item.");
        if (artifact.sizeBytes > maxArtifactBytes || artifact.url != expectedArtifactUrl(item, result, artifact) ||
            !urls.insert(artifact.url).second) invalid("Invalid or repeated public catalog artifact.");
        result.artifacts.push_back(std::move(artifact));
    }
    if (primaryCount != 1) invalid("Public catalog requires one primary artifact per version.");
    return result;
}

PublicCatalogItem readCatalogItem(const Json& entry) {
    checkObject(entry, {"publisherId", "packageId", "kind", "displayName", "versions"},
                      {"summary", "readmePath", "previewPaths"});
    PublicCatalogItem result;
    result.publisherId = readPublisher(entry.at("publisherId"));
    result.packageId = readIdentifier(entry.at("packageId"));
    const auto kind = readText(entry.at("kind"), 16);
    if (kind == "asset") result.kind = ArtifactKind::Asset;
    else if (kind == "preset") result.kind = ArtifactKind::Preset;
    else invalid("Unsupported public catalog item kind.");
    result.displayName = readLocalized(entry.at("displayName"), 256);
    if (entry.contains("summary")) result.summary = readLocalized(entry.at("summary"), 2048, true);
    if (entry.contains("readmePath")) {
        result.readmePath = readText(entry.at("readmePath"), 256);
        if (*result.readmePath != std::string(kindName(result.kind)) + "s/" + result.packageId + "/README.md")
            invalid("Public catalog detail page does not belong to its item.");
    }
    if (entry.contains("previewPaths")) {
        const auto& previews = entry.at("previewPaths");
        checkArray(previews, 1, 16);
        for (const auto& preview : previews) {
            auto path = readText(preview, 512);
            if (!isPreviewPath(path, result.packageId) || std::ranges::find(result.previewPaths, path) != result.previewPaths.end())
                invalid("Invalid or repeated public catalog preview.");
            result.previewPaths.push_back(std::move(path));
        }
    }
    const auto& versions = entry.at("versions");
    checkArray(versions, 1, 1024);
    for (const auto& version : versions) result.versions.push_back(readCatalogVersion(version, result));
    const bool revisioned = result.kind == ArtifactKind::Asset && revisionedPublicAsset(result.publisherId, result.packageId);
    std::ranges::sort(result.versions, [](const auto& left, const auto& right) {
        const auto order = compareSemVer(left.packageVersion, right.packageVersion);
        return order == 0 ? left.pin.revision > right.pin.revision : order > 0;
    });
    if (std::ranges::adjacent_find(result.versions, [revisioned](const auto& left, const auto& right) {
        return compareSemVer(left.packageVersion, right.packageVersion) == 0 &&
            (!revisioned || left.packageVersion != right.packageVersion);
    }) != result.versions.end()) invalid("Public versions must have distinct SemVer precedence.");
    if (revisioned) std::ranges::sort(result.versions, std::greater{}, [](const auto& version) { return version.pin.revision; });
    return result;
}

void validateCatalogReferences(const PublicCatalog& catalog) {
    std::set<PackageKey> packages;
    std::set<std::string_view> internalIds;
    std::map<VersionKey, const PublicCatalogVersion*> assetVersions;
    for (const auto& item : catalog.items) {
        if (!packages.emplace(item.publisherId, item.packageId).second)
            invalid("Duplicate package in public catalog.");
        const auto& uuid = item.versions.front().pin.id;
        if (!internalIds.insert(uuid).second) invalid("Public package UUID is owned by multiple items.");
        std::set<unsigned> revisions;
        std::set<std::string_view> artifactUrls;
        for (const auto& version : item.versions) {
            if (version.pin.id != uuid || !revisions.insert(version.pin.revision).second)
                invalid("Public package UUID changed or an internal revision was reused.");
            if (item.kind == ArtifactKind::Asset && revisionedPublicAsset(item.publisherId, item.packageId))
                for (const auto& artifact : version.artifacts)
                    if (!artifactUrls.insert(artifact.url).second) invalid("Public revisions cannot share an artifact URL.");
            if (version.publishedAt && *version.publishedAt > catalog.generatedAt)
                invalid("Public package date is later than its catalog.");
            if (item.kind == ArtifactKind::Asset) {
                const VersionKey key{item.publisherId, item.packageId, version.packageVersion, version.pin.revision};
                assetVersions.emplace(key, &version);
            }
        }
    }
    for (const auto& item : catalog.items) {
        for (const auto& version : item.versions) {
            for (const auto& dependency : version.dependencies) {
                const auto& identity = dependency.identity;
                const auto found = assetVersions.find({identity.publisherId, identity.packageId, identity.packageVersion,
                    dependency.pin.revision});
                if (found == assetVersions.end() || found->second->pin != dependency.pin)
                    invalid("Public preset dependency does not match an exact asset in the catalog.");
            }
        }
    }
}

bool sameRequirements(const RuntimeRequirements& left, const RuntimeRequirements& right) {
    return left.engine == right.engine && left.apiVersion == right.apiVersion && left.minHudVersion == right.minHudVersion &&
        left.requiredCapabilities == right.requiredCapabilities;
}

bool retainedArtifact(const std::vector<DistributionArtifact>& candidate, const DistributionArtifact& previous) {
    return std::ranges::any_of(candidate, [&](const auto& artifact) {
        return artifact.kind == previous.kind && artifact.url == previous.url && artifact.sizeBytes == previous.sizeBytes &&
            artifact.archiveSha256 == previous.archiveSha256 && artifact.platform == previous.platform &&
            artifact.runnerVersion == previous.runnerVersion && artifact.bundleRevision == previous.bundleRevision;
    });
}

bool stableSemVer(std::string_view version) {
    return version.substr(0, version.find('+')).find('-') == version.npos;
}
} // namespace

PublicCatalog parsePublicCatalog(std::string_view payload) {
    try {
        const auto root = parsePayload(payload);
        checkObject(root, {"schemaVersion", "generation", "generatedAt", "items"});
        (void)readInteger(root.at("schemaVersion"), schemaVersion, schemaVersion);
        PublicCatalog result;
        result.generation = readInteger(root.at("generation"), 1, publicCatalogMaxGeneration);
        result.generatedAt = readTimestamp(root.at("generatedAt"));
        const auto& items = root.at("items");
        checkArray(items, 0, 1024);
        for (const auto& item : items) result.items.push_back(readCatalogItem(item));
        validateCatalogReferences(result);
        return result;
    } catch (const Json::exception&) {
        invalid("Malformed JSON or invalid field type in public catalog.");
    }
}

const DistributionArtifact* primaryArtifact(const PublicCatalogVersion& version) noexcept {
    const auto found = std::ranges::find_if(version.artifacts, [](const auto& artifact) {
        return artifact.kind == ArtifactKind::Asset || artifact.kind == ArtifactKind::Preset;
    });
    return found == version.artifacts.end() ? nullptr : &*found;
}

const PublicCatalogItem* findPublicCatalogItem(const PublicCatalog& catalog, std::string_view publisherId,
                                               std::string_view packageId) noexcept {
    const auto found = std::ranges::find_if(catalog.items, [&](const auto& item) {
        return item.publisherId == publisherId && item.packageId == packageId;
    });
    return found == catalog.items.end() ? nullptr : &*found;
}

bool revisionedPublicAsset(std::string_view publisherId, std::string_view packageId) noexcept {
    return publisherId == publicCatalogPublisher && packageId == "sponge-hud";
}

const PublicCatalogVersion* findPublicCatalogVersion(const PublicCatalog& catalog,
    const PublicationIdentity& identity, std::optional<unsigned> revision) noexcept {
    const auto* item = findPublicCatalogItem(catalog, identity.publisherId, identity.packageId);
    if (!item) return nullptr;
    const auto version = std::ranges::find_if(item->versions, [&](const auto& row) {
        return row.packageVersion == identity.packageVersion && (!revision || row.pin.revision == *revision);
    });
    return version == item->versions.end() ? nullptr : &*version;
}

CompatibilityResult checkPublicVersionCompatibility(const PublicCatalog& catalog, const PublicCatalogVersion& version,
    const HostRuntime& host) {
    auto result = checkCompatibility(version.requirements, host);
    if (!result.compatible) return result;
    const auto unavailable = [](const char* code, const std::string& required, const char* available,
                                const char* reason) -> CompatibilityResult {
        return {false, reason, {{code, required, available, reason}}};
    };
    // Older presets stay in the signed history but cannot be installed by this reader.
    const auto* artifact = primaryArtifact(version);
    const auto& required = version.requirements.requiredCapabilities;
    if (artifact && artifact->kind == ArtifactKind::Preset &&
        std::ranges::find(required, presetV6Capability) == required.end())
        return unavailable("PRESET_FORMAT_UNSUPPORTED", presetV6Capability, "",
            "This preset uses a retired file format.");
    std::set<std::string_view> assetIds;
    for (const auto& dependency : version.dependencies) {
        const auto* asset = findPublicCatalogVersion(catalog, dependency.identity, dependency.pin.revision);
        if (!asset || asset->pin != dependency.pin) invalid("Public preset dependency does not match an exact asset in the catalog.");
        if (asset->status == PublicCatalogStatus::Withdrawn)
            return unavailable("CONTENT_DEPENDENCY_WITHDRAWN", dependency.pin.devRevision, "withdrawn",
                "This preset requires a withdrawn asset revision.");
        if (!assetIds.insert(dependency.pin.id).second)
            return unavailable("CONTENT_DEPENDENCY_MULTIPLE_REVISIONS", dependency.pin.id, "",
                "This preset requires multiple revisions of one asset.");
        result = checkCompatibility(asset->requirements, host);
        if (!result.compatible) return result;
    }
    return result;
}

const PublicCatalogVersion* latestCompatiblePublicVersion(const PublicCatalog& catalog, const PublicCatalogItem& item,
    const HostRuntime& host) {
    const auto found = std::ranges::find_if(item.versions, [&](const auto& version) {
        return version.status == PublicCatalogStatus::Active && stableSemVer(version.packageVersion) &&
            checkPublicVersionCompatibility(catalog, version, host).compatible;
    });
    return found == item.versions.end() ? nullptr : &*found;
}

std::string_view publicCatalogStatusName(PublicCatalogStatus status) noexcept {
    switch (status) {
    case PublicCatalogStatus::Active: return "active";
    case PublicCatalogStatus::Deprecated: return "deprecated";
    case PublicCatalogStatus::Withdrawn: return "withdrawn";
    }
    return "withdrawn";
}

void validatePublicCatalogAdvance(const PublicCatalog& current, const PublicCatalog& candidate) {
    if (candidate.generation <= current.generation) invalid("Public catalog generation did not advance.");
    for (const auto& oldItem : current.items) {
        const auto* newItem = findPublicCatalogItem(candidate, oldItem.publisherId, oldItem.packageId);
        if (!newItem || newItem->kind != oldItem.kind) invalid("Public catalog changed or removed a released item.");
        for (const auto& previous : oldItem.versions) {
            const auto next = std::ranges::find_if(newItem->versions, [&](const auto& row) {
                return row.packageVersion == previous.packageVersion && row.pin.revision == previous.pin.revision;
            });
            if (next == newItem->versions.end() || previous.pin != next->pin || previous.releaseTag != next->releaseTag ||
                previous.sourceCommit != next->sourceCommit || previous.dependencies != next->dependencies ||
                (previous.publishedAt && previous.publishedAt != next->publishedAt) ||
                !sameRequirements(previous.requirements, next->requirements))
                invalid("Public catalog changed or removed a released version.");
            if (previous.status == PublicCatalogStatus::Withdrawn && next->status != PublicCatalogStatus::Withdrawn)
                invalid("Public catalog restored a withdrawn version.");
            for (const auto& artifact : previous.artifacts) {
                if (!retainedArtifact(next->artifacts, artifact))
                    invalid("Public catalog changed or removed bytes from a released artifact.");
            }
        }
        if (oldItem.kind == ArtifactKind::Asset && revisionedPublicAsset(oldItem.publisherId, oldItem.packageId)) {
            std::set<unsigned> released;
            for (const auto& row : oldItem.versions) released.insert(row.pin.revision);
            for (const auto& row : newItem->versions)
                if (!released.contains(row.pin.revision) && row.pin.revision <= *released.rbegin())
                    invalid("A new public revision must follow existing revisions.");
        }
    }
}
} // namespace hud::content
