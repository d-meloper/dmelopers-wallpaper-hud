#pragma once
#include "native/systems/resource_lifetime_system.hpp"

namespace hud {
inline void registerProfileResources(const std::filesystem::path& root,const std::string& domain,
    std::vector<std::wstring> paths,std::uint64_t generation=0,bool readable=true) {
    ResourceLifetimeSystem::instance().registerDomain(root,domain,std::move(paths),generation,readable);
}
inline bool appendProfileResources(const std::filesystem::path& root,std::vector<std::wstring>& paths) {
    return ResourceLifetimeSystem::instance().appendPinnedPaths(root,paths);
}
}
