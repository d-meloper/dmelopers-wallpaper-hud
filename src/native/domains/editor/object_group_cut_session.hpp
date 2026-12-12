#pragma once

#include "native/domains/scene/detail_scene_state.hpp"
#include "object_group_session.hpp"

namespace hud::edit_mode {

template<class Rebind>
std::optional<PublicObjectGroupSession> rebindCutParkedGroupTooltips(const PublicObjectGroupSession& session,
    const ProbeState& candidate,const ObjectGraph& previous,const ObjectGraph& next,const detail_scene::Registry& details,
    const std::set<ObjectId>& moved,std::string_view instance,Rebind&& rebind) {
    std::vector<ObjectId> groups;
    std::set<ObjectId> queued;
    for (const auto& [groupId,group]:session.groups)
        if (!group->parked.empty() && moved.contains(groupId) &&
            detail_scene::contentAncestor(details,previous,groupId)!=detail_scene::contentAncestor(details,next,groupId)) {
            groups.push_back(groupId);
            queued.insert(groupId);
        }
    if (groups.empty()) return {};

    // The normal Item rebind sees the same authored destinations and the
    // dormant parents on both sides. These objects never enter the live scene.
    auto scratch=candidate;
    auto before=previous;
    auto after=next;
    std::set<ObjectId> parkedIds;
    for (std::size_t i=0;i<groups.size();++i) for (const auto& cell:session.groups.at(groups[i])->parked) {
        for (const auto& member:cell->members) {
            const auto id=member.object.id;
            const bool owned=member.origin?member.origin->instanceId==instance:
                member.authored && member.authored->instanceId==instance;
            if (!owned || !parkedIds.insert(id).second || !before.add(id) || !after.add(id)) throw E_ACCESSDENIED;
            scratch.objects.push_back(member.object);
            if (const auto child=session.groups.find(id);child!=session.groups.end() && !child->second->parked.empty() &&
                queued.insert(id).second) groups.push_back(id);
        }
        for (const auto& link:cell->links)
            if (!before.connect(link.parent,link.child) || !after.connect(link.parent,link.child)) throw E_ACCESSDENIED;
    }
    scratch.links.assign(after.links().begin(),after.links().end());
    rebind(scratch,before,after,parkedIds);

    std::map<ObjectId,std::optional<ItemTooltipOptions>> rebound;
    for (const auto& object:scratch.objects) if (parkedIds.contains(object.id) && object.custom.item)
        rebound.emplace(object.id,object.custom.item->tooltip);
    std::optional<PublicObjectGroupSession> result;
    for (const auto groupId:groups) {
        auto group=*session.groups.at(groupId);
        bool groupChanged=false;
        for (auto& cell:group.parked) {
            std::optional<PublicObjectGroupSession::Cell> updated;
            for (std::size_t index=0;index<cell->members.size();++index) {
                const auto& object=cell->members[index].object;
                const auto found=rebound.find(object.id);
                if (found==rebound.end() || found->second==object.custom.item->tooltip) continue;
                if (!updated) updated=*cell;
                updated->members[index].object.custom.item->tooltip=found->second;
            }
            if (updated) {
                cell=std::make_shared<const PublicObjectGroupSession::Cell>(std::move(*updated));
                groupChanged=true;
            }
        }
        if (groupChanged) {
            if (!result) result=session;
            result->groups.at(groupId)=std::make_shared<const PublicObjectGroupSession::Group>(std::move(group));
        }
    }
    return result;
}

} // namespace hud::edit_mode
