#include "content/public_catalog.hpp"

#include <iostream>
#include <stdexcept>

namespace {
using Json = nlohmann::json;
using namespace hud::content;
constexpr auto koreanDemo = "\xEC\x98\x88\xEC\xA0\x9C"; // Korean label encoded as UTF-8.

void require(bool passed, const char* context) {
    if (!passed) throw std::runtime_error(context);
}

template<class Operation>
void reject(Operation operation, const char* context) {
    try {
        operation();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error(context);
}

Json pin(const char* id, unsigned revision) {
    return {{"id", id}, {"revision", revision}, {"devRevision", "r1.dev." + std::to_string(revision)},
            {"hash", std::string(64, 'a')}};
}

Json catalogVersion(const std::string& kind, const std::string& package, const std::string& version,
                    const Json& packagePin) {
    const auto tag = kind + '-' + package + "-v" + version;
    return {{"packageVersion", version}, {"status", "active"}, {"releaseTag", tag},
        {"packagePin", packagePin}, {"publishedAt", "2026-12-07T23:59:00Z"},
        {"requirements", {{"engine", "wallpaper-hud"}, {"apiVersion", 1},
            {"requiredCapabilities", kind == "preset" ? Json::array({"second", "first", presetV6Capability}) : Json::array({"second", "first"})}}},
        {"artifacts", Json::array({{{"kind", kind}, {"url", "https://github.com/" + std::string(publicCatalogRepository) +
            "/releases/download/" + tag + '/' + package + '-' + version + ".hud" + kind},
            {"sizeBytes", 42000}, {"archiveSha256", std::string(64, 'b')}}})}};
}

Json makeCatalog() {
    const auto assetPin = pin("12345678-1234-4234-8234-123456789abc", firstPublicRevision);
    auto asset = catalogVersion("asset", "demo", "1.0.0", assetPin);
    auto preset = catalogVersion("preset", "fixture", "1.0.0",
        pin("12345678-1234-4234-8234-123456789def", firstPublicRevision));
    preset["dependencies"] = Json::array({{{"publisherId", publicCatalogPublisher}, {"packageId", "demo"},
        {"packageVersion", "1.0.0"}, {"packagePin", assetPin}}});
    return {{"schemaVersion", schemaVersion}, {"generation", 1}, {"generatedAt", "2026-12-08T00:00:00Z"},
        {"items", Json::array({{{"publisherId", publicCatalogPublisher}, {"packageId", "demo"}, {"kind", "asset"},
            {"displayName", {{"ko-KR", koreanDemo}, {"en", "Demo"}}}, {"summary", {{"en", "A preview.\nLocalized text."}}},
            {"readmePath", "assets/demo/README.md"}, {"previewPaths", Json::array({"previews/demo/main.png"})},
            {"versions", Json::array({asset})}},
            {{"publisherId", publicCatalogPublisher}, {"packageId", "fixture"}, {"kind", "preset"},
            {"displayName", {{"en", "Preset"}}}, {"versions", Json::array({preset})}}})}};
}

void parseAndSelect() {
    auto wire = makeCatalog();
    auto& versions = wire["items"][0]["versions"];
    const auto firstPin = versions[0].at("packagePin");
    const auto assetId = firstPin.at("id").get<std::string>();
    auto newer = catalogVersion("asset", "demo", "1.10.0", pin(assetId.c_str(), firstPublicRevision + 1));
    newer["requirements"]["minHudVersion"] = "2.0.0";
    versions.push_back(newer);
    versions.push_back(catalogVersion("asset", "demo", "1.12.0-rc.1", pin(assetId.c_str(), firstPublicRevision + 2)));
    auto deprecated = catalogVersion("asset", "demo", "1.2.0", pin(assetId.c_str(), firstPublicRevision + 3));
    deprecated["status"] = "deprecated";
    versions.push_back(deprecated);

    const auto catalog = parsePublicCatalog(wire.dump());
    const auto* item = findPublicCatalogItem(catalog, publicCatalogPublisher, "demo");
    const auto* old = findPublicCatalogVersion(catalog, {std::string(publicCatalogPublisher), "demo", "1.0.0"});
    require(item && old && item->displayName.at("ko-KR") == koreanDemo, "exact lookup and Unicode");
    require(old->pin.revision == firstPublicRevision && primaryArtifact(*old)->sizeBytes == 42000, "exact primary artifact");
    require(old->requirements.requiredCapabilities == std::vector<std::string>{"first", "second"}, "normalized requirements");
    HostRuntime host{"wallpaper-hud", 1, "1.0.0", {"first", "second", presetV6Capability}, {1}, CompatibilityPolicy::StrictRelease};
    require(latestCompatiblePublicVersion(catalog, *item, host) == old, "hide incompatible, preview and deprecated versions");
    host.hudVersion = "2.0.0";
    const auto* selected = latestCompatiblePublicVersion(catalog, *item, host);
    require(selected && selected->packageVersion == "1.10.0", "normal SemVer precedence");
}

void presetRequiresCompatibleExactAsset() {
    auto wire = makeCatalog();
    wire["items"][0]["versions"][0]["requirements"]["minHudVersion"] = "2.0.0";
    const auto catalog = parsePublicCatalog(wire.dump());
    const auto& preset = catalog.items.at(1);
    HostRuntime host{"wallpaper-hud", 1, "1.0.0", {"first", "second", presetV6Capability}, {1}, CompatibilityPolicy::StrictRelease};
    require(checkCompatibility(preset.versions.front().requirements, host).compatible,
        "The preset alone does not require the higher version.");
    require(!latestCompatiblePublicVersion(catalog, preset, host), "An incompatible exact dependency blocks the preset.");
    host.hudVersion = "2.0.0";
    require(latestCompatiblePublicVersion(catalog, preset, host) == &preset.versions.front(),
        "The same preset becomes available once the host meets both requirements.");
    wire["items"][1]["versions"][0]["requirements"]["requiredCapabilities"] = Json::array({"first", "second"});
    const auto old = parsePublicCatalog(wire.dump());
    require(!latestCompatiblePublicVersion(old, old.items.at(1), host) &&
        !checkPublicVersionCompatibility(old, old.items.at(1).versions.front(), host).compatible,
        "A signed entry from the old format cannot be selected or installed.");
}

void withdrawnExactAssetBlocksPublicPreset() {
    auto wire = makeCatalog();
    auto& assets = wire["items"][0]["versions"];
    const auto id = assets[0]["packagePin"]["id"].get<std::string>();
    assets.push_back(catalogVersion("asset", "demo", "1.1.0", pin(id.c_str(), firstPublicRevision + 1)));
    assets[0]["status"] = "deprecated";
    const auto previous = parsePublicCatalog(wire.dump());
    const HostRuntime host{"wallpaper-hud", 1, "1.0.0", {"first", "second", presetV6Capability}, {1}, CompatibilityPolicy::StrictRelease};
    require(latestCompatiblePublicVersion(previous, previous.items.at(1), host),
        "A deprecated exact dependency remains available to its preset.");

    wire["generation"] = 2;
    assets[0]["status"] = "withdrawn";
    const auto current = parsePublicCatalog(wire.dump());
    validatePublicCatalogAdvance(previous, current);
    const auto& preset = current.items.at(1);
    const auto* samePreset = findPublicCatalogVersion(current, {std::string(publicCatalogPublisher), "fixture", "1.0.0"});
    require(samePreset && samePreset->status == PublicCatalogStatus::Active &&
        samePreset->dependencies == previous.items.at(1).versions.front().dependencies,
        "Retain catalog history, the original preset status and its exact dependency.");
    const auto compatibility = checkPublicVersionCompatibility(current, *samePreset, host);
    require(!compatibility.compatible && compatibility.issues.at(0).code == "CONTENT_DEPENDENCY_WITHDRAWN" &&
        !latestCompatiblePublicVersion(current, preset, host),
        "Exact eligibility and recommendations reject the withdrawn dependency even when a newer asset exists.");
}

void historicalPresetWithMultipleAssetRevisionsIsUnavailable() {
    auto wire = makeCatalog();
    auto& assets = wire["items"][0]["versions"];
    const auto id = assets[0]["packagePin"]["id"].get<std::string>();
    const auto secondPin = pin(id.c_str(), firstPublicRevision + 1);
    assets.push_back(catalogVersion("asset", "demo", "1.1.0", secondPin));
    auto& dependencies = wire["items"][1]["versions"][0]["dependencies"];
    dependencies.push_back({{"publisherId", publicCatalogPublisher}, {"packageId", "demo"},
        {"packageVersion", "1.1.0"}, {"packagePin", secondPin}});
    const auto previous = parsePublicCatalog(wire.dump());
    wire["generation"] = 2;
    const auto current = parsePublicCatalog(wire.dump());
    validatePublicCatalogAdvance(previous, current);

    const auto& preset = current.items.at(1);
    const auto& version = preset.versions.front();
    const HostRuntime host{"wallpaper-hud", 1, "1.0.0", {"first", "second", presetV6Capability}, {1}, CompatibilityPolicy::StrictRelease};
    const auto compatibility = checkPublicVersionCompatibility(current, version, host);
    require(version.dependencies.size() == 2 && !compatibility.compatible &&
        compatibility.issues.at(0).code == "CONTENT_DEPENDENCY_MULTIPLE_REVISIONS" &&
        !latestCompatiblePublicVersion(current, preset, host),
        "Retain the published history but disable offers that need two revisions of one asset.");
}

void rejectMalformedInputs() {
    const auto original = makeCatalog();
    auto duplicate = original.dump();
    duplicate.insert(1, R"("\u0067eneration": 1,)");
    reject([&] { (void)parsePublicCatalog(duplicate); }, "escaped duplicate object field");
    auto duplicateNested = original.dump();
    duplicateNested.insert(duplicateNested.find(R"("engine":)"), R"("engine":"wallpaper-hud",)");
    reject([&] { (void)parsePublicCatalog(duplicateNested); }, "duplicate nested field");
    reject([&] { (void)parsePublicCatalog(std::string(publicCatalogMaxPayloadBytes + 1, ' ')); }, "payload size");

    const auto rejectChange = [&](const Json::json_pointer& path, const Json& value, const char* context) {
        auto modified = original;
        modified[path] = value;
        reject([&] { (void)parsePublicCatalog(modified.dump()); }, context);
    };
    rejectChange("/generation"_json_pointer, publicCatalogMaxGeneration + 1, "unsafe generation integer");
    rejectChange("/generation"_json_pointer, 1.0, "floating-point generation");
    rejectChange("/generatedAt"_json_pointer, "2026-02-29T00:00:00Z", "nonexistent date");
    rejectChange("/items/0/publisherId"_json_pointer, "someone-else", "wrong publisher");
    rejectChange("/items/0/readmePath"_json_pointer, "assets/other/README.md", "other package's detail page");
    rejectChange("/items/0/previewPaths/0"_json_pointer, "previews/demo/../private.png", "preview path traversal");
    rejectChange("/items/0/versions/0/releaseTag"_json_pointer, "asset-demo-v2.0.0", "foreign release tag");
    rejectChange("/items/0/versions/0/artifacts/0/url"_json_pointer,
        "https://github.com/d-meloper/dmelopers-wallpaper-hud-assets/releases/latest/download/demo-1.0.0.hudasset",
        "rolling release URL");
    rejectChange("/items/0/versions/0/artifacts/0/sizeBytes"_json_pointer, 2147483648ULL, "artifact exceeds GitHub limit");
    rejectChange("/items/0/versions/0/packagePin/revision"_json_pointer, 40, "attempt to publish development revision");
    rejectChange("/items/1/versions/0/dependencies/0/packagePin/hash"_json_pointer,
        std::string(64, 'c'), "dependency points at wrong bytes");
    rejectChange("/items/1/versions/0/dependencies/0/packageVersion"_json_pointer, "1.0.1", "missing dependency");
}

void enforcePublishedHistory() {
    const auto first = makeCatalog();
    const auto original = parsePublicCatalog(first.dump());
    reject([&] { validatePublicCatalogAdvance(original, original); }, "same generation is not a replacement");

    auto newer = first;
    newer["generation"] = 2;
    newer["items"][0]["versions"][0]["status"] = "withdrawn";
    const auto withdrawn = parsePublicCatalog(newer.dump());
    validatePublicCatalogAdvance(original, withdrawn);

    auto replay = first;
    replay["generation"] = 3;
    reject([&] { validatePublicCatalogAdvance(withdrawn, parsePublicCatalog(replay.dump())); }, "withdrawn cannot reactivate");

    auto rebind = newer;
    rebind["items"][0]["versions"][0]["artifacts"][0]["archiveSha256"] = std::string(64, 'c');
    reject([&] { validatePublicCatalogAdvance(original, parsePublicCatalog(rebind.dump())); }, "same public identity, different archive");

    auto missing = newer;
    missing["items"].erase(1);
    reject([&] { validatePublicCatalogAdvance(original, parsePublicCatalog(missing.dump())); }, "removed released package");

    auto duplicate = first;
    auto& versions = duplicate["items"][0]["versions"];
    versions.push_back(catalogVersion("asset", "demo", "1.0.0+other",
        pin("12345678-1234-4234-8234-123456789abc", firstPublicRevision + 1)));
    reject([&] { (void)parsePublicCatalog(duplicate.dump()); }, "equal SemVer precedence across different exact strings");
}

void spongeRevisionsShareOneVersion() {
    auto first = makeCatalog();
    auto& item = first["items"][0];
    const auto originalPin = item["versions"][0]["packagePin"];
    const auto uuid = originalPin.at("id").get<std::string>();
    item["packageId"] = "sponge-hud";
    item.erase("readmePath");
    item.erase("previewPaths");
    item["versions"][0] = catalogVersion("asset", "sponge-hud", "1.0.0", originalPin);
    first["items"][1]["versions"][0]["dependencies"][0]["packageId"] = "sponge-hud";
    const auto prior = parsePublicCatalog(first.dump());

    auto newer = first;
    newer["generation"] = 2;
    auto second = catalogVersion("asset", "sponge-hud", "1.0.0", pin(uuid.c_str(), firstPublicRevision + 1));
    auto& file = second["artifacts"][0]["url"].get_ref<std::string&>();
    file.insert(file.rfind(".hudasset"), "-r500002");
    second["artifacts"][0]["archiveSha256"] = std::string(64, 'c');
    newer["items"][0]["versions"].push_back(second);
    const auto current = parsePublicCatalog(newer.dump());
    validatePublicCatalogAdvance(prior, current);
    const PublicationIdentity identity{std::string(publicCatalogPublisher), "sponge-hud", "1.0.0"};
    require(findPublicCatalogVersion(current, identity)->pin.revision == firstPublicRevision + 1,
        "The newest internal Sponge revision is selected for an unchanged displayed version.");
    require(findPublicCatalogVersion(current, identity, firstPublicRevision)->pin.revision == firstPublicRevision,
        "An exact lookup retains the earlier preset dependency.");

    auto overwritten = newer;
    overwritten["items"][0]["versions"][1]["artifacts"][0]["url"] = first["items"][0]["versions"][0]["artifacts"][0]["url"];
    reject([&] { (void)parsePublicCatalog(overwritten.dump()); }, "An internal revision cannot reuse the old download URL.");
    auto tampered = newer;
    tampered["items"][0]["versions"][0]["artifacts"][0]["archiveSha256"] = std::string(64, 'd');
    reject([&] { validatePublicCatalogAdvance(prior, parsePublicCatalog(tampered.dump())); },
        "A signed catalog advance cannot overwrite the earlier revision's bytes.");

    auto nextRelease = newer;
    nextRelease["generation"] = 3;
    nextRelease["items"][0]["versions"][1] = catalogVersion("asset", "sponge-hud", "1.1.0",
        pin(uuid.c_str(), firstPublicRevision + 1));
    auto& secondUrl = nextRelease["items"][0]["versions"][1]["artifacts"][0]["url"].get_ref<std::string&>();
    secondUrl.insert(secondUrl.rfind(".hudasset"), "-r500002");
    const auto newerRelease = parsePublicCatalog(nextRelease.dump());
    validatePublicCatalogAdvance(prior, newerRelease);

    auto oldReleaseAttachment = nextRelease;
    oldReleaseAttachment["generation"] = 4;
    auto third = catalogVersion("asset", "sponge-hud", "1.0.0", pin(uuid.c_str(), firstPublicRevision + 2));
    auto& thirdUrl = third["artifacts"][0]["url"].get_ref<std::string&>();
    thirdUrl.insert(thirdUrl.rfind(".hudasset"), "-r500003");
    oldReleaseAttachment["items"][0]["versions"].push_back(third);
    const auto final = parsePublicCatalog(oldReleaseAttachment.dump());
    validatePublicCatalogAdvance(newerRelease, final);
    const auto* sponge = findPublicCatalogItem(final, publicCatalogPublisher, "sponge-hud");
    require(sponge && sponge->versions.front().pin.revision == firstPublicRevision + 2,
        "The latest Sponge internal revision precedes a higher displayed version.");
    const HostRuntime host{"wallpaper-hud", 1, "1.0.0", {"first", "second", presetV6Capability}, {1}, CompatibilityPolicy::StrictRelease};
    require(latestCompatiblePublicVersion(final, *sponge, host)->pin.revision == firstPublicRevision + 2 &&
        findPublicCatalogVersion(final, identity, firstPublicRevision)->pin.revision == firstPublicRevision,
        "Recommend the newest compatible Sponge revision while preserving the exact preset dependency.");

    auto& latest = oldReleaseAttachment["items"][0]["versions"].back();
    latest["requirements"]["minHudVersion"] = "2.0.0";
    const auto incompatible = parsePublicCatalog(oldReleaseAttachment.dump());
    require(latestCompatiblePublicVersion(incompatible, *findPublicCatalogItem(incompatible, publicCatalogPublisher, "sponge-hud"),
        host)->pin.revision == firstPublicRevision + 1, "Skip an incompatible Sponge revision.");
    latest["requirements"].erase("minHudVersion");
    latest["status"] = "deprecated";
    const auto deprecated = parsePublicCatalog(oldReleaseAttachment.dump());
    require(latestCompatiblePublicVersion(deprecated, *findPublicCatalogItem(deprecated, publicCatalogPublisher, "sponge-hud"),
        host)->pin.revision == firstPublicRevision + 1, "Skip an inactive Sponge revision.");
}
} // namespace

int main() {
    try {
        parseAndSelect();
        presetRequiresCompatibleExactAsset();
        withdrawnExactAssetBlocksPublicPreset();
        historicalPresetWithMultipleAssetRevisionsIsUnavailable();
        rejectMalformedInputs();
        enforcePublishedHistory();
        spongeRevisionsShareOneVersion();
        std::cout << "Public catalog checks passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
