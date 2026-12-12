#include "native/domains/app_update/app_update_feed.hpp"

#include "third_party/nlohmann/json.hpp"

#include <iostream>
#include <stdexcept>

using namespace hud::app_update;
using Json = nlohmann::json;

namespace {

void expect(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

template<class Action> void reject(Error error, Action&& action) {
    try { action(); }
    catch (const Failure& failure) {
        expect(failure.error == error, "Wrong typed update failure");
        return;
    }
    throw std::runtime_error("The update accepted an invalid input");
}

Policy policy(Channel channel = Channel::stable) {
    return {channel, channel == Channel::stable ? std::string(officialRepository) : "fixture/wallpaper-hud-test",
        channel == Channel::stable ? officialRepositoryId : 33,
        "{11111111-1111-1111-1111-111111111111}", "{22222222-2222-2222-2222-222222222222}"};
}

Json valid(const Policy& config) {
    return Json{{"schemaVersion", 1}, {"product", "wallpaper-hud"}, {"repository", config.repository},
        {"repositoryId", config.repositoryId}, {"channel", config.channel == Channel::stable ? "stable" : "test"},
        {"sequence", 4}, {"state", "active"}, {"version", "1.2.3"}, {"tag", "v1.2.3"},
        {"asset", {{"name", config.channel == Channel::stable ? "WallpaperHUD-1.2.3-win-x64-setup.exe" :
            "WallpaperHUD-Test-1.2.3-win-x64-setup.exe"}, {"sizeBytes", 100}, {"sha256", std::string(64, 'a')},
            {"architecture", "win-x64"}, {"installer", "wix-burn-msi"}, {"protocol", 1},
            {"bundleUpgradeCode", config.bundleUpgradeCode}, {"msiUpgradeCode", config.msiUpgradeCode},
            {"msiProductCode", "{33333333-3333-3333-3333-333333333333}"}}}};
}

Watermark mark(const Policy& config, const Json& document) {
    auto bytes = document.dump();
    auto feed = parseFeed(bytes, config);
    return {std::move(feed), std::move(bytes)};
}

void testIdentity() {
    const auto official = policy();
    const auto test = policy(Channel::test);
    expect(configured(official) && configured(test) && !configured(Policy{}), "Compiled channel validity");
    auto crossed = test;
    crossed.repository = std::string(officialRepository);
    expect(!configured(crossed), "Test cannot use official source");
    crossed.repository = "fixture/dmelopers-wallpaper-hud-assets";
    expect(!configured(crossed), "App cannot use content source");
    crossed = test;
    crossed.repositoryId = officialRepositoryId;
    expect(!configured(crossed), "Test cannot use the official numeric repository ID");
    crossed = official;
    crossed.repositoryId = 33;
    expect(!configured(crossed), "Stable requires the exact official repository ID");
    const auto accepted = parseFeed(valid(official).dump(), official);
    expect(candidateUrl(official, accepted) ==
        "https://github.com/d-meloper/dmelopers-wallpaper-hud/releases/download/v1.2.3/WallpaperHUD-1.2.3-win-x64-setup.exe", "Exact official release URL");
    const auto testFeed = parseFeed(valid(test).dump(), test);
    expect(candidateUrl(test, testFeed) ==
        "https://github.com/fixture/wallpaper-hud-test/releases/download/v1.2.3/WallpaperHUD-Test-1.2.3-win-x64-setup.exe", "Exact isolated release URL");
    reject(Error::invalidFeed, [&] { parseFeed(valid(test).dump(), official); });
    reject(Error::invalidFeed, [&] { parseFeed(valid(official).dump(), test); });
}

void testStrictFields() {
    const auto config = policy();
    auto replaced = [&](const char* pointer, Json value) {
        auto candidate = valid(config);
        candidate[Json::json_pointer(pointer)] = std::move(value);
        reject(Error::invalidFeed, [&] { parseFeed(candidate.dump(), config); });
    };
    replaced("/schemaVersion", 2);
    replaced("/repository", "fixture/other");
    replaced("/repositoryId", 34);
    replaced("/channel", "test");
    replaced("/state", "draft");
    replaced("/sequence", 0);
    replaced("/sequence", 9007199254740992ULL);
    replaced("/version", "1.2.03");
    replaced("/tag", "v1.2.30");
    replaced("/asset/architecture", "win-arm64");
    replaced("/asset/installer", "msix");
    replaced("/asset/protocol", 2);
    replaced("/asset/name", "../WallpaperHUD-1.2.3-win-x64-setup.exe");
    replaced("/asset/name", "WallpaperHUD-Test-1.2.3-win-x64-setup.exe");
    replaced("/asset/sizeBytes", maxInstallerBytes + 1);
    replaced("/asset/sizeBytes", 100.0);
    replaced("/asset/sha256", std::string(64, 'A'));
    replaced("/asset/bundleUpgradeCode", config.msiUpgradeCode);
    replaced("/asset/msiProductCode", "{00000000-0000-0000-0000-000000000000}");
    auto malicious = valid(config);
    malicious["asset"]["url"] = "https://example.invalid/setup.exe";
    reject(Error::invalidFeed, [&] { parseFeed(malicious.dump(), config); });
    const auto payload = valid(config).dump();
    reject(Error::invalidFeed, [&] { parseFeed("{\"sequence\":4," + payload.substr(1), config); });
    auto duplicate = payload;
    duplicate.insert(payload.find("\"asset\":{") + 9, "\"architecture\":\"win-x64\",");
    reject(Error::invalidFeed, [&] { parseFeed(duplicate, config); });
    reject(Error::invalidFeed, [&] { parseFeed(payload + "{}", config); });
    reject(Error::invalidFeed, [&] { parseFeed("\xEF\xBB\xBF" + payload, config); });
    expect(parseVersion("1.15.3") > parseVersion("1.2.32") && !parseVersion("256.1.1") &&
        !parseVersion("1.1.65536") && !parseVersion("0.0.0") && !parseVersion("1.2.3-test"), "MSI version order and bounds");
}

void testWatermark() {
    const auto config = policy();
    const auto base = valid(config);
    const auto accepted = mark(config, base);
    expect(advanceWatermark(nullptr, accepted) && !advanceWatermark(&accepted, accepted), "First acceptance and replay of same bytes");
    auto changed = base;
    changed["sequence"] = 3;
    reject(Error::replay, [&] { advanceWatermark(&accepted, mark(config, changed)); });
    changed["sequence"] = 4;
    changed["state"] = "withdrawn";
    reject(Error::replay, [&] { advanceWatermark(&accepted, mark(config, changed)); });
    changed["sequence"] = 5;
    const auto withdrawal = mark(config, changed);
    expect(advanceWatermark(&accepted, withdrawal) && withdrawal.feed.withdrawn, "Higher sequence withdraws candidate");
    reject(Error::replay, [&] { advanceWatermark(&withdrawal, accepted); });
    changed["asset"]["sha256"] = std::string(64, 'b');
    reject(Error::replay, [&] { advanceWatermark(&accepted, mark(config, changed)); });
    changed = base;
    changed["sequence"] = 6;
    changed["version"] = "1.2.4";
    changed["tag"] = "v1.2.4";
    changed["asset"]["name"] = "WallpaperHUD-1.2.4-win-x64-setup.exe";
    reject(Error::invalidFeed, [&] { advanceWatermark(&accepted, mark(config, changed)); });
    changed["asset"]["msiProductCode"] = "{44444444-4444-4444-4444-444444444444}";
    const auto next = mark(config, changed);
    expect(advanceWatermark(&withdrawal, next), "Higher immutable version accepted after withdrawal");
    auto older = base;
    older["sequence"] = 7;
    reject(Error::replay, [&] { advanceWatermark(&next, mark(config, older)); });
}

void testGitHubRelease() {
    const auto config = policy();
    const auto feed = parseFeed(valid(config).dump(), config);
    const Json asset = {{"id", 81}, {"state", "uploaded"}, {"name", feed.asset.name},
        {"browser_download_url", candidateUrl(config, feed)}, {"size", feed.asset.sizeBytes},
        {"digest", "sha256:" + feed.asset.sha256}};
    const Json release = {{"id", 13}, {"immutable", true}, {"draft", false}, {"prerelease", false},
        {"tag_name", feed.tag}, {"html_url", "https://github.com/" + config.repository + "/releases/tag/" + feed.tag},
        {"assets", Json::array({asset})}};
    verifyGitHubRelease(release.dump(), config, feed);
    const auto rejects = [&](const char* pointer, Json value) {
        auto changed = release;
        changed[Json::json_pointer(pointer)] = std::move(value);
        reject(Error::integrity, [&] { verifyGitHubRelease(changed.dump(), config, feed); });
    };
    rejects("/immutable", false);
    rejects("/draft", true);
    rejects("/prerelease", true);
    rejects("/tag_name", "v1.2.4");
    rejects("/assets", Json::array({asset, asset}));
    rejects("/assets/0/digest", nullptr);
    rejects("/assets/0/digest", "sha256:" + std::string(64, 'b'));
    rejects("/assets/0/size", 99);
    rejects("/assets/0/browser_download_url", "https://example.com/setup.exe");
    reject(Error::integrity, [&] { verifyGitHubRelease("{\"immutable\":true," + release.dump().substr(1), config, feed); });
}

} // namespace

int main() try {
    testIdentity();
    testStrictFields();
    testWatermark();
    testGitHubRelease();
    std::cout << "App update feed tests passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
} catch (const Failure& failure) {
    std::cerr << "Unexpected update failure " << static_cast<int>(failure.error) << '\n';
    return 1;
}
