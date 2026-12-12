#pragma once

#include "native/profile_transaction.hpp"
#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace hud::asset_resource_paths {
using Path = std::filesystem::path;

inline bool digest(std::string_view value) {
    return value.size() == 64 && std::ranges::all_of(value, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

inline bool imageFileName(std::string_view name) {
    return name.size() == 72 && name.ends_with(".whasset") && digest(name.substr(0, 64));
}

inline Path imageStore(const Path& profileRoot) {
    return profileRoot / L"asset-resources" / L"repository" / L"images";
}

// Managed image names still represent raw source SHA-256. Namespace exact
// package bytes independently so a newer encoding cannot replace an older one.
inline Path retainedImagePath(const Path& profileRoot, std::string_view runtimeFile, std::string_view memberSha256) {
    if (!imageFileName(runtimeFile) || !digest(memberSha256)) throw E_INVALIDARG;
    return imageStore(profileRoot) / profile_detail::path(std::string(memberSha256)) /
        profile_detail::path(std::string(runtimeFile));
}

inline std::optional<std::string> retainedImageCacheKey(const Path& profileRoot, const Path& supplied) {
    if (profileRoot.empty() || !supplied.is_absolute()) return {};
    const auto root = profile_detail::normalized(profileRoot);
    const auto path = profile_detail::normalized(supplied);
    const auto version = path.parent_path();
    if (!profile_detail::same(version.parent_path(), imageStore(root))) return {};
    const auto member = profile_detail::utf8(version.filename().wstring());
    const auto filename = profile_detail::utf8(path.filename().wstring());
    if (!digest(member) || !imageFileName(filename)) throw E_INVALIDARG;
    profile_detail::ordinaryPath(root, path);
    return "asset-resource:" + member + ":" + filename.substr(0, 64);
}
} // namespace hud::asset_resource_paths
