#pragma once

#include "native/domains/persistence/state_core.hpp"
#include <variant>

namespace hud::edit_mode {

using EditGroupId=std::string;
using GroupMember=std::variant<ObjectId,EditGroupId>;

struct EditGroup {
    std::vector<GroupMember> members;
    bool dragEnabled{};
    bool operator==(const EditGroup&) const=default;
};
using EditGroups=std::map<EditGroupId,EditGroup>;

inline bool validEditGroupId(std::string_view id) {
    return !id.empty() && id.size()<=128 && std::all_of(id.begin(),id.end(),[](char ch) {
        return (ch>='a' && ch<='z') || (ch>='A' && ch<='Z') || (ch>='0' && ch<='9') || ch=='-' || ch=='_';
    });
}

// Build once for an accepted scene. This also enforces a forest: one parent
// per unit, valid components, and a child-before-parent traversal order.
class EditGroupIndex {
public:
    explicit EditGroupIndex(const EditGroups& groups) {
        if (groups.size()>stateLimits::objects) throw E_INVALIDARG;
        std::map<EditGroupId,std::size_t> pending;
        for (const auto& [id,group]:groups) {
            if (!validEditGroupId(id) || group.members.size()<2 || group.members.size()>stateLimits::objects)
                throw E_INVALIDARG;
            std::size_t subgroups{};
            for (const auto& member:group.members) {
                if (!parents_.emplace(member,id).second || parents_.size()>2*stateLimits::objects)
                    throw E_INVALIDARG;
                if (const auto* object=std::get_if<ObjectId>(&member)) {
                    if (*object>=UINT64_MAX-1) throw E_INVALIDARG;
                } else {
                    if (!groups.contains(std::get<EditGroupId>(member))) throw E_INVALIDARG;
                    ++subgroups;
                }
            }
            pending.emplace(id,subgroups);
            if (!subgroups) bottomUp_.push_back(id);
        }
        for (std::size_t index=0;index<bottomUp_.size();++index) {
            const auto owner=parent(bottomUp_[index]);
            if (owner && --pending.at(*owner)==0) bottomUp_.push_back(*owner);
        }
        if (bottomUp_.size()!=groups.size()) throw E_INVALIDARG;
        for (auto item=bottomUp_.rbegin();item!=bottomUp_.rend();++item) {
            const auto owner=parent(*item);
            const auto& root=owner?outer_.at(*owner):*item;
            outer_.emplace(*item,root);
            for (const auto& member:groups.at(*item).members)
                if (std::holds_alternative<ObjectId>(member)) outer_.emplace(member,root);
        }
    }

    std::optional<EditGroupId> parent(const GroupMember& member) const {
        const auto found=parents_.find(member);
        return found==parents_.end()?std::nullopt:std::optional(found->second);
    }

    GroupMember outer(const GroupMember& member) const {
        const auto found=outer_.find(member);
        return found==outer_.end()?member:GroupMember(found->second);
    }

    std::set<ObjectId> leaves(const EditGroups& groups,const GroupMember& unit) const {
        std::set<ObjectId> result;
        std::vector<GroupMember> pending{unit};
        while (!pending.empty()) {
            const auto member=std::move(pending.back());
            pending.pop_back();
            if (const auto* object=std::get_if<ObjectId>(&member)) result.insert(*object);
            else {
                const auto& children=groups.at(std::get<EditGroupId>(member)).members;
                pending.insert(pending.end(),children.begin(),children.end());
            }
        }
        return result;
    }

    const std::vector<EditGroupId>& bottomUp() const { return bottomUp_; }

private:
    std::map<GroupMember,EditGroupId> parents_,outer_;
    std::vector<EditGroupId> bottomUp_;
};

// A complete selected subgroup is one unit. An incomplete group leaves its
// selected objects (or complete lower groups) available to the editor.
inline std::set<GroupMember> selectedEditUnits(const EditGroups& groups,const EditGroupIndex& index,
    const std::set<ObjectId>& objects) {
    std::set<GroupMember> selected(objects.begin(),objects.end());
    for (const auto& id:index.bottomUp()) {
        const auto& children=groups.at(id).members;
        if (!std::all_of(children.begin(),children.end(),[&](const auto& member){return selected.contains(member);}))
            continue;
        for (const auto& member:children) selected.erase(member);
        selected.insert(id);
    }
    return selected;
}

inline EditGroups remapEditGroups(const EditGroups& groups,const std::map<ObjectId,ObjectId>& objects) {
    const EditGroupIndex index(groups);
    EditGroups result;
    std::map<EditGroupId,std::optional<GroupMember>> retained;
    for (const auto& id:index.bottomUp()) {
        const auto& group=groups.at(id);
        EditGroup mapped{{},group.dragEnabled};
        for (const auto& member:group.members) {
            if (const auto* object=std::get_if<ObjectId>(&member)) {
                if (const auto found=objects.find(*object);found!=objects.end()) mapped.members.emplace_back(found->second);
            } else if (const auto& child=retained.at(std::get<EditGroupId>(member))) mapped.members.push_back(*child);
        }
        if (mapped.members.size()>=2) {
            result.emplace(id,std::move(mapped));
            retained.emplace(id,id);
        } else retained.emplace(id,mapped.members.empty()?std::nullopt:std::optional(std::move(mapped.members.front())));
    }
    (void)EditGroupIndex(result);
    return result;
}

inline EditGroups readEditGroups(const nlohmann::json& rows) {
    if (!rows.is_array() || rows.size()>stateLimits::objects) throw E_INVALIDARG;
    EditGroups result;
    std::size_t members{};
    for (const auto& row:rows) {
        if (!row.is_object() || row.size()!=3 || !row.at("members").is_array() ||
            row.at("members").size()>2*stateLimits::objects-members) throw E_INVALIDARG;
        EditGroup group{{},row.at("dragEnabled").get<bool>()};
        members+=row.at("members").size();
        for (const auto& member:row.at("members")) {
            if (!member.is_object() || member.size()!=1) throw E_INVALIDARG;
            if (member.contains("objectId")) group.members.emplace_back(stateUnsigned(member.at("objectId")));
            else group.members.emplace_back(member.at("groupId").get<EditGroupId>());
        }
        if (!result.emplace(row.at("id").get<EditGroupId>(),std::move(group)).second) throw E_INVALIDARG;
    }
    (void)EditGroupIndex(result);
    return result;
}

inline EditGroups readSceneGroupsFromJson(const nlohmann::json& root) {
    if (!root.contains("editMode")) return {};
    const auto& edits=root.at("editMode");
    return stateUnsigned(edits.at("version"))==2?readEditGroups(edits.at("groups")):EditGroups{};
}

inline EditGroups readSceneGroups(std::string_view metadata) {
    if (metadata.empty()) return {};
    if (metadata.size()>stateLimits::metadataBytes) throw E_INVALIDARG;
    return readSceneGroupsFromJson(nlohmann::json::parse(metadata.begin(),metadata.end()));
}

inline nlohmann::json editGroupsJson(const EditGroups& groups) {
    (void)EditGroupIndex(groups);
    auto rows=nlohmann::json::array();
    for (const auto& [id,group]:groups) {
        auto members=nlohmann::json::array();
        for (const auto& member:group.members) {
            if (const auto* object=std::get_if<ObjectId>(&member)) members.push_back({{"objectId",*object}});
            else members.push_back({{"groupId",std::get<EditGroupId>(member)}});
        }
        rows.push_back({{"id",id},{"dragEnabled",group.dragEnabled},{"members",std::move(members)}});
    }
    return rows;
}

}
