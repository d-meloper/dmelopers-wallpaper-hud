#pragma once
#include "launch.hpp"
#include <filesystem>
namespace hud {
struct Favorite {
    std::wstring name;
    LaunchAction action;
    bool builtIn{};
};
struct FavoriteCatalog {
    HRESULT code{S_OK};
    std::vector<Favorite> entries;
};
std::vector<Favorite> builtInFavorites();
std::filesystem::path favoritesPath();
FavoriteCatalog loadFavorites(const std::filesystem::path& path);
HRESULT saveFavorites(const std::filesystem::path& path, const std::vector<Favorite>& entries);
}
