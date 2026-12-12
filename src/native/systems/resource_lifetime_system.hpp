#pragma once

#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace hud {

// Keep every live and durable resource root for one profile in one owner.
class ResourceLifetimeSystem final {
    struct Domain {
        std::vector<std::wstring> paths;
        std::uint64_t generation{};
        bool readable{};
    };
public:
    class PreparedDomain {
    public:
        PreparedDomain(PreparedDomain&&)=default;

        // Publish without allocating a profile/domain key or resource paths.
        void publish() && {
            std::lock_guard lock(owner_.mutex_);
            if (value_.generation>=target_.generation) target_=std::move(value_);
        }

    private:
        friend class ResourceLifetimeSystem;
        PreparedDomain(ResourceLifetimeSystem& owner,Domain& target,Domain value)
            :owner_(owner),target_(target),value_(std::move(value)) {}
        ResourceLifetimeSystem& owner_;
        Domain& target_;
        Domain value_;
    };

    static ResourceLifetimeSystem& instance() {
        static ResourceLifetimeSystem value;
        return value;
    }

    void registerDomain(const std::filesystem::path& root,const std::string& domain,
                        std::vector<std::wstring> paths,std::uint64_t generation,bool readable) {
        std::lock_guard lock(mutex_);
        auto& current=profiles_[profileKey(root)][domain];
        if (generation<current.generation) return;
        current={std::move(paths),generation,readable};
    }

    PreparedDomain prepareDomain(const std::filesystem::path& root,const std::string& domain,
                                 std::vector<std::wstring> paths,std::uint64_t generation,bool readable) {
        std::lock_guard lock(mutex_);
        // Map entries are stable for the registry lifetime. A newly reserved
        // entry remains unreadable until a transaction publishes it.
        return PreparedDomain(*this,profiles_[profileKey(root)][domain],{std::move(paths),generation,readable});
    }

    bool appendPinnedPaths(const std::filesystem::path& root,std::vector<std::wstring>& paths) const {
        std::lock_guard lock(mutex_);
        const auto found=profiles_.find(profileKey(root));
        // Both independent durable domains must have been read before collection.
        if (found==profiles_.end() || !found->second.contains("scene") || !found->second.contains("library")) return false;
        for (const auto& [_,domain]:found->second) {
            if (!domain.readable) return false;
            paths.insert(paths.end(),domain.paths.begin(),domain.paths.end());
        }
        return true;
    }

private:
    ResourceLifetimeSystem()=default;
    static std::wstring profileKey(const std::filesystem::path& root) {
        auto key=std::filesystem::absolute(root).lexically_normal().wstring();
        std::transform(key.begin(),key.end(),key.begin(),[](wchar_t c){return static_cast<wchar_t>(towlower(c));});
        return key;
    }
    mutable std::mutex mutex_;
    std::map<std::wstring,std::map<std::string,Domain>> profiles_;
};

} // namespace hud
