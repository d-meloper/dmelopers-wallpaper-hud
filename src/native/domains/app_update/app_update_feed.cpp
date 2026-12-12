#include "app_update_feed.hpp"

#include "third_party/nlohmann/json.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <initializer_list>
#include <unordered_set>
#include <vector>

namespace hud::app_update {
namespace {

using Json = nlohmann::json;
constexpr std::uint64_t maxExactInteger = (1ULL << 53) - 1;

[[noreturn]] void invalid() { throw Failure{Error::invalidFeed}; }

bool digit(char value) noexcept { return value >= '0' && value <= '9'; }

bool guid(std::string_view value) noexcept {
    if (value.size() != 38 || value.front() != '{' || value.back() != '}') return false;
    for (std::size_t i = 1; i < value.size() - 1; ++i) {
        const auto c = value[i];
        if (i == 9 || i == 14 || i == 19 || i == 24) {
            if (c != '-') return false;
        } else if (!digit(c) && (c < 'A' || c > 'F')) return false;
    }
    return value != "{00000000-0000-0000-0000-000000000000}";
}

bool lowerDigest(std::string_view value) noexcept {
    return value.size() == 64 && std::all_of(value.begin(), value.end(), [](char c) {
        return digit(c) || (c >= 'a' && c <= 'f');
    });
}

bool lowerAlphanumeric(char value) noexcept {
    return digit(value) || (value >= 'a' && value <= 'z');
}

bool testRepository(std::string_view value) noexcept {
    const auto separator = value.find('/');
    if (separator == std::string_view::npos) return false;
    const auto owner = value.substr(0, separator);
    const auto leaf = value.substr(separator + 1);
    return !owner.empty() && owner.size() <= 39 && lowerAlphanumeric(owner.front()) &&
        std::all_of(owner.begin(), owner.end(), [](char c) { return lowerAlphanumeric(c) || c == '-'; }) &&
        !leaf.empty() && leaf.size() <= 100 && lowerAlphanumeric(leaf.front()) &&
        std::all_of(leaf.begin(), leaf.end(), [](char c) { return lowerAlphanumeric(c) || c == '-' || c == '_' || c == '.'; }) &&
        value != officialRepository && leaf != "dmelopers-wallpaper-hud-assets" &&
        leaf != "dmelopers-wallpaper-hud-assets-downloads";
}

void fields(const Json& value, std::initializer_list<const char*> keys) {
    if (!value.is_object() || value.size() != keys.size()) invalid();
    for (auto key : keys) if (!value.contains(key)) invalid();
}

const std::string& string(const Json& value, const char* key) {
    const auto& field = value.at(key);
    if (!field.is_string()) invalid();
    return field.get_ref<const std::string&>();
}

std::uint64_t positive(const Json& value, const char* key, std::uint64_t maximum) {
    const auto& field = value.at(key);
    if (!field.is_number_unsigned()) invalid();
    const auto number = field.get<std::uint64_t>();
    if (!number || number > maximum) invalid();
    return number;
}

Json parseExact(std::string_view payload, bool feed = true) {
    if (payload.empty() || payload.size() > (feed ? maxFeedBytes : maxReleaseMetadataBytes) ||
        payload.starts_with("\xEF\xBB\xBF")) invalid();
    std::vector<std::unordered_set<std::string>> keys;
    return Json::parse(payload.begin(), payload.end(), [&](int depth, Json::parse_event_t event, Json& item) {
        // The only nested collection permitted by v1 is the named asset object.
        if (depth > (feed ? 2 : 16) || (feed && event == Json::parse_event_t::array_start)) invalid();
        if (event == Json::parse_event_t::object_start) keys.emplace_back();
        if (event == Json::parse_event_t::key && !keys.back().insert(item.get<std::string>()).second) invalid();
        if (event == Json::parse_event_t::object_end) keys.pop_back();
        return true;
    });
}

std::string assetName(Channel channel, std::string_view version) {
    return std::string(channel == Channel::stable ? "WallpaperHUD-" : "WallpaperHUD-Test-") +
        std::string(version) + "-win-x64-setup.exe";
}

} // namespace

std::optional<Version> parseVersion(std::string_view value) noexcept {
    std::array<unsigned, 3> parts{};
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto dot = value.find('.');
        if ((i == parts.size() - 1) != (dot == std::string_view::npos)) return {};
        const auto part = value.substr(0, dot);
        if (part.empty() || !digit(part.front()) || (part.size() > 1 && part.front() == '0')) return {};
        const auto [end, result] = std::from_chars(part.data(), part.data() + part.size(), parts[i]);
        if (result != std::errc{} || end != part.data() + part.size()) return {};
        if (dot != std::string_view::npos) value.remove_prefix(dot + 1);
    }
    if (parts[0] > 255 || parts[1] > 255 || parts[2] > 65535) return {};
    Version result{static_cast<std::uint16_t>(parts[0]), static_cast<std::uint16_t>(parts[1]), static_cast<std::uint16_t>(parts[2])};
    return result == Version{} ? std::nullopt : std::optional{result};
}

std::string versionText(Version version) {
    return std::to_string(version.major) + '.' + std::to_string(version.minor) + '.' + std::to_string(version.patch);
}

bool configured(const Policy& policy) noexcept {
    if (policy.channel != Channel::stable && policy.channel != Channel::test) return false;
    const bool validRepository = policy.channel == Channel::stable
        ? policy.repository == officialRepository && policy.repositoryId == officialRepositoryId
        : testRepository(policy.repository) && policy.repositoryId != officialRepositoryId;
    return validRepository && policy.repositoryId && policy.repositoryId <= maxExactInteger &&
        guid(policy.bundleUpgradeCode) && guid(policy.msiUpgradeCode) && policy.bundleUpgradeCode != policy.msiUpgradeCode;
}

std::string candidateUrl(const Policy& policy, const Feed& feed) {
    if (!configured(policy)) throw Failure{Error::disabled};
    const auto version = versionText(feed.version);
    const auto name = assetName(policy.channel, version);
    if (feed.tag != "v" + version || feed.asset.name != name) invalid();
    return "https://github.com/" + policy.repository + "/releases/download/" + feed.tag + '/' + name;
}

Feed parseFeed(std::string_view payload, const Policy& policy) try {
    if (!configured(policy)) throw Failure{Error::disabled};
    const auto document = parseExact(payload);
    fields(document, {"schemaVersion", "product", "repository", "repositoryId", "channel", "sequence",
        "state", "version", "tag", "asset"});
    const auto channel = policy.channel == Channel::stable ? "stable" : "test";
    if (positive(document, "schemaVersion", 1) != 1 || string(document, "product") != "wallpaper-hud" ||
        string(document, "repository") != policy.repository || positive(document, "repositoryId", maxExactInteger) != policy.repositoryId ||
        string(document, "channel") != channel) invalid();
    const auto& state = string(document, "state");
    if (state != "active" && state != "withdrawn") invalid();
    const auto& version = string(document, "version");
    const auto parsedVersion = parseVersion(version);
    if (!parsedVersion || string(document, "tag") != 'v' + version) invalid();

    const auto& asset = document.at("asset");
    fields(asset, {"name", "sizeBytes", "sha256", "architecture", "installer", "protocol", "bundleUpgradeCode",
        "msiUpgradeCode", "msiProductCode"});
    if (string(asset, "architecture") != "win-x64" || string(asset, "installer") != "wix-burn-msi" ||
        positive(asset, "protocol", 1) != 1 || string(asset, "name") != assetName(policy.channel, version) ||
        string(asset, "bundleUpgradeCode") != policy.bundleUpgradeCode || string(asset, "msiUpgradeCode") != policy.msiUpgradeCode ||
        !lowerDigest(string(asset, "sha256"))) invalid();
    const auto& productCode = string(asset, "msiProductCode");
    if (!guid(productCode) || productCode == policy.msiUpgradeCode || productCode == policy.bundleUpgradeCode) invalid();

    return {*parsedVersion, positive(document, "sequence", maxExactInteger), state == "withdrawn", string(document, "tag"),
        {string(asset, "name"), positive(asset, "sizeBytes", maxInstallerBytes), string(asset, "sha256"),
            policy.bundleUpgradeCode, policy.msiUpgradeCode, productCode}};
} catch (const Json::exception&) {
    invalid();
}

void verifyGitHubRelease(std::string_view metadata, const Policy& policy, const Feed& feed) try {
    const auto document = parseExact(metadata, false);
    const auto url = candidateUrl(policy, feed);
    static_cast<void>(positive(document, "id", maxExactInteger));
    if (document.at("immutable") != Json(true) || document.at("draft") != Json(false) ||
        document.at("prerelease") != Json(false) || string(document, "tag_name") != feed.tag ||
        string(document, "html_url") != "https://github.com/" + policy.repository + "/releases/tag/" + feed.tag)
        invalid();

    const auto& assets = document.at("assets");
    if (!assets.is_array()) invalid();
    bool found{};
    for (const auto& asset : assets) {
        if (string(asset, "name") != feed.asset.name) continue;
        if (found || string(asset, "state") != "uploaded" || string(asset, "browser_download_url") != url ||
            positive(asset, "size", maxInstallerBytes) != feed.asset.sizeBytes ||
            string(asset, "digest") != "sha256:" + feed.asset.sha256) invalid();
        static_cast<void>(positive(asset, "id", maxExactInteger));
        found = true;
    }
    if (!found) invalid();
} catch (const Json::exception&) {
    throw Failure{Error::integrity};
} catch (const Failure&) {
    throw Failure{Error::integrity};
}

bool advanceWatermark(const Watermark* current, const Watermark& proposed) {
    if (!current) return true;
    const auto& before = current->feed;
    const auto& after = proposed.feed;
    if (after.sequence < before.sequence || after.version < before.version) throw Failure{Error::replay};
    if (after.sequence == before.sequence) {
        if (current->payload != proposed.payload) throw Failure{Error::replay};
        return false;
    }
    if (after.version == before.version && after.asset != before.asset) throw Failure{Error::replay};
    if (after.version > before.version && after.asset.msiProductCode == before.asset.msiProductCode) throw Failure{Error::invalidFeed};
    return true;
}

} // namespace hud::app_update
