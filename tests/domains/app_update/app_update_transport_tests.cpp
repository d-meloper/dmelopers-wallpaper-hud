#include "content/release_transport.hpp"
#include "native/domains/app_update/app_update_feed.hpp"

#include <iostream>
#include <stdexcept>

namespace {

namespace update = hud::app_update;
namespace transport = hud::content::release;
using transport::ErrorCode;
using transport::GitHubEndpoint;
using namespace std::chrono_literals;

// The real D adapter performs input validation before observing cancellation.
// Cancellation then prevents staging, connecting, and requesting any URL.
constexpr auto canceled = [] { return true; };

template<class Action> void expect(ErrorCode expected, Action&& action) {
    try { action(); }
    catch (const transport::Error& error) {
        if (error.code() == expected) return;
        throw std::runtime_error(std::string("Unexpected transport result: ") + error.what());
    }
    throw std::runtime_error("Expected the release transport to stop before network access");
}

void verifyRequests(update::Channel channel) {
    const update::Policy policy{channel, channel == update::Channel::stable ? std::string(update::officialRepository) :
        "fixture/wallpaper-hud-test", channel == update::Channel::stable ? update::officialRepositoryId : 33,
        "{11111111-1111-1111-1111-111111111111}",
        "{22222222-2222-2222-2222-222222222222}"};
    expect(ErrorCode::Cancelled, [&] {
        static_cast<void>(transport::fetchGitHubAppUpdate(policy.repositoryId, {},
            {update::maxFeedBytes, update::feedTransferTimeout, canceled}));
    });
    expect(ErrorCode::Cancelled, [&] {
        static_cast<void>(transport::fetchGitHubAppUpdate(policy.repositoryId, "v1.2.3",
            {update::maxReleaseMetadataBytes, update::feedTransferTimeout, canceled}));
    });
    expect(ErrorCode::InvalidRequest, [&] {
        static_cast<void>(transport::fetchGitHubAppUpdate(0, {},
            {update::maxFeedBytes, update::feedTransferTimeout, canceled}));
    });
    expect(ErrorCode::InvalidRequest, [&] {
        static_cast<void>(transport::fetchGitHubAppUpdate(policy.repositoryId, "../v1.2.3",
            {update::maxReleaseMetadataBytes, update::feedTransferTimeout, canceled}));
    });

    update::Feed feed;
    feed.version = {1, 2, 3};
    feed.tag = "v1.2.3";
    feed.asset.name = channel == update::Channel::stable ? "WallpaperHUD-1.2.3-win-x64-setup.exe" :
        "WallpaperHUD-Test-1.2.3-win-x64-setup.exe";
    feed.asset.sizeBytes = update::maxInstallerBytes;
    feed.asset.sha256 = std::string(64, 'a');
    const auto url = update::candidateUrl(policy, feed);
    expect(ErrorCode::Cancelled, [&] {
        static_cast<void>(transport::downloadGitHubRelease(policy.repository, url, {}, ".exe", feed.asset.sizeBytes,
            feed.asset.sha256, {update::maxInstallerBytes, update::installerTransferTimeout, canceled}));
    });
    expect(ErrorCode::InvalidRequest, [&] {
        static_cast<void>(transport::downloadGitHubRelease(policy.repository, url, {}, ".exe", feed.asset.sizeBytes,
            feed.asset.sha256, {update::maxInstallerBytes, 15min, canceled}));
    });
}

} // namespace

int main() try {
    verifyRequests(update::Channel::stable);
    verifyRequests(update::Channel::test);
    std::cout << "App update requests passed the shared release transport policy without network access\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
