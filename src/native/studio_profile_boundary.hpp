#pragma once

#include "favorites.hpp"
#include "native/domains/persistence/profile_paths.hpp"

namespace hud {

inline std::filesystem::path checkedStudioStatePath(const std::filesystem::path& supplied) {
    using namespace profile_detail;
    const auto state=normalized(supplied);
    const auto userRoot=normalized(favoritesPath().parent_path());
    const auto check=[](const auto& root,const auto& target) {
        if (within(root,target) && !within(root/L"studio",target)) throw E_ACCESSDENIED;
    };
    const auto canonical=[](const auto& path) {
        std::error_code error;
        const auto actual=std::filesystem::weakly_canonical(ioPath(path),error);
        if (error) throw E_ACCESSDENIED;
        return normalized(actual);
    };
    check(userRoot,state.parent_path());
    check(userRoot,state);
    const auto actualUserRoot=canonical(userRoot);
    check(actualUserRoot,canonical(state.parent_path()));
    check(actualUserRoot,canonical(state));
    // Resolve an existing state file through a hard link as well as through directory aliases.
    std::error_code error;
    if (std::filesystem::equivalent(ioPath(state),ioPath(userRoot/L"probe-state.bin"),error)) throw E_ACCESSDENIED;
    return state;
}

}
