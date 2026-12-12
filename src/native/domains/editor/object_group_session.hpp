#pragma once

#include "edit_mode_source.hpp"
#include "native/domains/persistence/probe_state.hpp"
#include "third_party/nlohmann/json.hpp"
#include <deque>
#include <memory>

namespace hud {

// Reserved cells are outside the saved scene and belong to one edit-mode
// session. History entries and candidate copies share the detached payloads.
struct PublicObjectGroupSession {
    struct AuthoredMember {
        std::string instanceId;
        std::string stableId;
        std::string script;
    };
    struct Member {
        SavedObject object;
        std::optional<edit_mode::ObjectOrigin> origin;
        nlohmann::json gallery;
        nlohmann::json resourceSelection;
        nlohmann::json stableResourceOwner;
        std::optional<AuthoredMember> authored;
    };
    struct TemplateDefaults {
        std::string member,item;
    };
    struct Cell {
        ObjectId id{};
        PublicObjectGroupBaseline baseline;
        std::shared_ptr<const TemplateDefaults> templateDefaults;
        std::vector<Member> members;
        std::vector<ObjectLink> links;
        std::vector<ParticleEventBinding> particleEvents;
        std::vector<AudioEventBinding> audioEvents;
        ImageVisualMap imageVisuals;
        std::vector<std::wstring> paths;
    };
    struct Group {
        std::deque<std::shared_ptr<const Cell>> parked;
        std::set<ObjectId> generated;
        std::set<ObjectId> pendingDefaults;
    };
    using Images=std::map<std::wstring,std::shared_ptr<const DecodedImage>>;
    std::map<ObjectId,std::shared_ptr<const Group>> groups;
    Images images;

    bool markParkedDefaults(ObjectId groupId) {
        const auto found=groups.find(groupId);
        if (found==groups.end() || found->second->pendingDefaults.size()==found->second->parked.size()) return false;
        auto group=*found->second;
        for (const auto& cell:group.parked) group.pendingDefaults.insert(cell->id);
        found->second=std::make_shared<const Group>(std::move(group));
        return true;
    }

    void appendResourcePaths(std::vector<std::wstring>& paths) const {
        for (const auto& [_,group]:groups) for (const auto& cell:group->parked)
            paths.insert(paths.end(),cell->paths.begin(),cell->paths.end());
    }

    void retainImages(const Images& available) {
        Images retained;
        for (const auto& [_,group]:groups) for (const auto& cell:group->parked)
            for (const auto& path:cell->paths) {
                if (const auto old=images.find(path);old!=images.end()) retained.try_emplace(path,old->second);
                else if (const auto current=available.find(path);current!=available.end())
                    retained.try_emplace(path,current->second);
            }
        images=std::move(retained);
    }
};

} // namespace hud
