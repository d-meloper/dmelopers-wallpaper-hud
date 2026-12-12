#pragma once

#include <windows.h>
#include <shlobj.h>
#include <filesystem>
#include <memory>
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD && HUD_DISTRIBUTION_BUILD
#include "hud_app_update_policy.hpp"
#endif

namespace hud {

struct InstalledUserProfilePaths {
    std::filesystem::path durableRoot;
    std::filesystem::path localRoot;
    std::filesystem::path cacheRoot;
    std::filesystem::path logRoot;
    std::filesystem::path webViewRoot;
};

enum class InstalledUserChannel { official, test };

// Shared by the installed application and its installer-side lifecycle code.
inline InstalledUserProfilePaths installedUserProfilePaths(InstalledUserChannel channel=InstalledUserChannel::official) {
    const auto knownFolder=[](REFKNOWNFOLDERID id) {
        PWSTR raw{};
        const auto result=SHGetKnownFolderPath(id,KF_FLAG_DONT_VERIFY,nullptr,&raw);
        const std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> value(raw,CoTaskMemFree);
        if (FAILED(result)) throw result;
        const std::filesystem::path path=value?std::filesystem::path(value.get()):std::filesystem::path{};
        if (!path.is_absolute()) throw E_INVALIDARG;
        return path;
    };
    const auto test=channel==InstalledUserChannel::test;
    const auto publisher=std::filesystem::path(L"DMeloper");
    const auto durable=knownFolder(FOLDERID_SavedGames)/publisher/(test?L"WallpaperHUD-Test":L"WallpaperHUD");
    const auto local=knownFolder(FOLDERID_LocalAppData)/publisher/L"WallpaperHUD"/(test?L"test":L"release");
    return {durable,local,local/L"cache",local/L"logs",local/L"webview"};
}

#if defined(HUD_USER_BUILD) && HUD_USER_BUILD && HUD_DISTRIBUTION_BUILD
inline InstalledUserProfilePaths currentInstalledUserProfilePaths() {
    return installedUserProfilePaths(app_update::installedChannel==app_update::Channel::test?
        InstalledUserChannel::test:InstalledUserChannel::official);
}
#endif

} // namespace hud
