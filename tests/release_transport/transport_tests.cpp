#include "content/release_transport.hpp"
#include "third_party/nlohmann/json.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>

#include <windows.h>

namespace {
namespace release = hud::content::release;
using nlohmann::json;
using std::string_view;

// Public prehashed verification vector from the pinned minisign-verify crate.
constexpr string_view key = "RWQf6LRCGA9i53mlYecO4IzT51TGPpvWucNSCh1CBM0QTaLn73Y7GFO3";
constexpr string_view signature =
    "untrusted comment: signature from minisign secret key\n"
    "RUQf6LRCGA9i559r3g7V1qNyJDApGip8MfqcadIgT9CuhV3EMhHoN1mGTkUidF/z7SrlQgXdy8ofjb7bNJJylDOocrCo8KLzZwo=\n"
    "trusted comment: timestamp:1633700835\tfile:test\tprehashed\n"
    "wLMDjy9FLAuxZ3q4NlEvkgtyhrr0gtTu6KC4KBJdITbbOeAi1zBIYo0v4iTgt8jJpIidRJnp94ABQkJAgAooBQ==";

void require(bool passed, const char* message) {
    if (!passed) throw std::runtime_error(message);
}

template<class Action>
void rejects(release::ErrorCode expected, Action action) {
    try {
        action();
    } catch (const release::Error& failure) {
        require(failure.code() == expected, "Unexpected release error classification.");
        return;
    }
    throw std::runtime_error("An invalid request succeeded.");
}

void verifySignatures() {
    const auto signedEnvelope = json{{"payload", "test"}, {"signature", signature}};
    require(release::verifySignedEnvelope(signedEnvelope.dump(), key) == "test", "The signature vector did not verify.");
    require(!release::verifyMinisign(key, signature, "test\n"), "Changed bytes passed verification.");
    const auto publicKeyFile = std::string("untrusted comment: test key\r\n") + std::string(key) + "\r\n";
    require(release::verifyMinisign(publicKeyFile, signature, "test"), "The multiline public key did not verify.");
    rejects(release::ErrorCode::InvalidSignature, [&] { (void)release::verifySignedEnvelope(signedEnvelope.dump(), ""); });
    rejects(release::ErrorCode::InvalidSignature, [&] {
        (void)release::verifySignedEnvelope("{\"payload\":\"wrong\"," + signedEnvelope.dump().substr(1), key);
    });
    rejects(release::ErrorCode::InvalidSignature, [&] {
        (void)release::verifySignedEnvelope(json{{"payload", "test"}, {"signature", json::array()}}.dump(), key);
    });
}

void verifyRequestPolicy() {
    using enum release::GitHubEndpoint;
    constexpr string_view repo = "d-meloper/dmelopers-wallpaper-hud-assets";
    const release::TransferOptions options{1024};
    for (const auto url : {"http://raw.githubusercontent.com/d-meloper/dmelopers-wallpaper-hud-assets/main/catalog/v1/signed-index.json",
            "https://raw.githubusercontent.com@localhost/d-meloper/dmelopers-wallpaper-hud-assets/main/catalog.json",
            "https://raw.githubusercontent.com/another/owner/main/catalog.json",
            "https://raw.githubusercontent.com/d-meloper/dmelopers-wallpaper-hud-assets/main/../secret.json",
            "https://raw.githubusercontent.com/d-meloper/dmelopers-wallpaper-hud-assets/main/catalog/%2fsecret.json"}) {
        rejects(release::ErrorCode::InvalidRequest, [&] { (void)release::fetchGitHub(repo, RawRepository, url, options); });
    }
    rejects(release::ErrorCode::InvalidRequest, [&] {
        (void)release::fetchGitHub(repo, ReleaseAsset,
            "https://release-assets.githubusercontent.com/github-production-release-asset/123", options);
    });
    auto cancelled = options;
    cancelled.cancelled = [] { return true; };
    rejects(release::ErrorCode::Cancelled, [&] {
        (void)release::fetchGitHub(repo, RawRepository,
            "https://raw.githubusercontent.com/d-meloper/dmelopers-wallpaper-hud-assets/main/catalog/v1/signed-index.json", cancelled);
    });
}

void verifyDirectory(const std::filesystem::path& buildRoot) {
    const auto stage = buildRoot / (L"스테이징-\U0001f9ea-" + std::to_wstring(GetCurrentProcessId()));
    {
        release::PinnedDirectory directory(stage, true);
        require(directory.path() == stage, "The Unicode staging path changed.");
        require(!RemoveDirectoryW(stage.c_str()) && GetLastError() == ERROR_SHARING_VIOLATION,
            "The live staging directory could be unlinked.");
    }
    require(RemoveDirectoryW(stage.c_str()), "The staging directory was not released.");
    rejects(release::ErrorCode::FileSystem, [&] { release::PinnedDirectory bad(buildRoot / L".." / L"wrong"); });
}

void verifyArtifactStage(const std::filesystem::path& buildRoot) {
    constexpr string_view hash = "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08";
    const auto testRoot = buildRoot / (L"패키지-\U0001f9ea-" + std::to_wstring(GetCurrentProcessId()));
    const auto stageRoot = testRoot / L"stage";
    const auto input = testRoot / L"입력.bin";
    std::filesystem::create_directories(stageRoot);
    {
        std::ofstream file(input, std::ios::binary);
        file.write("test", 4);
        require(static_cast<bool>(file), "Cannot create the staging fixture.");
    }
    const release::TransferOptions options{10};
    std::filesystem::path staged;
    {
        const auto accepted = release::stageLocalReleaseFixture(input, stageRoot, ".hudasset", 4, hash, options);
        staged = accepted.path();
        require(accepted.size() == 4 && release::verifyMinisign(key, signature, accepted), "Cannot verify the staged stream.");
        require(!DeleteFileW(staged.c_str()) && GetLastError() == ERROR_SHARING_VIOLATION,
            "The live staged artifact could be deleted.");
    }
    require(!std::filesystem::exists(staged), "A completed stage was not removed.");
    rejects(release::ErrorCode::Integrity, [&] {
        (void)release::stageLocalReleaseFixture(input, stageRoot, ".hudasset", 3, hash, options);
    });
    rejects(release::ErrorCode::Integrity, [&] {
        (void)release::stageLocalReleaseFixture(input, stageRoot, ".hudasset", 4, std::string(64, '0'), options);
    });
    require(std::filesystem::is_empty(stageRoot), "Rejected artifacts left stage files.");
    require(std::filesystem::remove(input) && std::filesystem::remove(stageRoot) && std::filesystem::remove(testRoot),
        "Cannot remove the test-owned staging paths.");
}
} // namespace

int wmain(int count, const wchar_t* const* args) {
    try {
        if (count < 2) return 2;
        verifySignatures();
        verifyRequestPolicy();
        const auto buildRoot = std::filesystem::path(args[1]).make_preferred();
        verifyDirectory(buildRoot);
        verifyArtifactStage(buildRoot);
        return 0;
    } catch (const release::Error& error) {
        std::cerr << error.what() << " (" << error.nativeCode() << ")\n";
        return 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
