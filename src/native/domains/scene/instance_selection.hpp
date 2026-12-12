#pragma once

#include "scene_object.hpp"
#include "third_party/nlohmann/json.hpp"
#include <windows.h>
#include <algorithm>
#include <map>
#include <span>
#include <set>
#include <string>

namespace hud {
struct ExplicitInstanceSelection {
    std::string instanceId,sceneId;
    std::uint64_t epoch{};
    std::set<ObjectId> ids;
};
// Metadata membership is the authority. Interaction aliases and Slot/Item
// promotion are deliberately absent from this explicit editor operation.
namespace instance_selection_detail {
template<class Visit>
void visitMembership(const std::string& metadata,std::span<const SceneObject> objects,Visit&& visit) {
    if (metadata.empty()) throw E_INVALIDARG;
    const auto value=nlohmann::json::parse(metadata);
    if (!value.is_object() || value.value("version",0)!=2 || !value.at("instances").is_array()) throw E_INVALIDARG;
    std::set<ObjectId> live,owned;std::set<std::string> identities;
    for (const auto& object:objects) if (!live.insert(object.id).second) throw E_INVALIDARG;
    for (const auto& instance:value.at("instances")) {
        const auto id=instance.at("id").get<std::string>();
        if (id.empty() || !identities.insert(id).second || !instance.at("elements").is_object()) throw E_INVALIDARG;
        const auto tombstones=instance.value("tombstones",nlohmann::json::array());
        if (!tombstones.is_array()) throw E_INVALIDARG;
        for (const auto& element:instance.at("elements").items()) {
            if (!element.value().is_number_unsigned()) throw E_INVALIDARG;
            const auto object=element.value().get<ObjectId>();
            if (object==UINT64_MAX || !owned.insert(object).second) throw E_INVALIDARG;
            std::size_t used{};const auto stable=std::stoull(element.key(),&used);
            if (used!=element.key().size() || std::to_string(stable)!=element.key()) throw E_INVALIDARG;
            const bool deleted=std::find(tombstones.begin(),tombstones.end(),nlohmann::json(stable))!=tombstones.end();
            if (deleted) {if (live.contains(object)) throw E_INVALIDARG;continue;}
            if (!live.contains(object)) throw E_INVALIDARG;
            visit(id,object);
        }
    }
}
} // namespace instance_selection_detail

inline std::set<ObjectId> instanceSelectionIds(const std::string& metadata,
    std::span<const SceneObject> objects,const std::string& instanceId) {
    if (instanceId.empty()) throw E_INVALIDARG;
    std::set<ObjectId> result;
    instance_selection_detail::visitMembership(metadata,objects,[&](const auto& id,ObjectId object) {
        if (id==instanceId) result.insert(object);
    });
    if (result.empty()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    return result;
}
inline std::map<std::string,std::set<ObjectId>,std::less<>> instanceSelectionMembership(
    const std::string& metadata,std::span<const SceneObject> objects) {
    std::map<std::string,std::set<ObjectId>,std::less<>> result;
    instance_selection_detail::visitMembership(metadata,objects,[&](const auto& id,ObjectId object) {
        result[id].insert(object);
    });
    return result;
}
template<class CanDrag> inline std::set<ObjectId> instanceTransformRoots(const ObjectGraph& graph,
    const std::set<ObjectId>& members,CanDrag&& canDrag) {
    std::set<ObjectId> roots;
    for (const auto id:members) {
        if (!graph.contains(id)) throw E_INVALIDARG;
        bool selectedParent=false;
        for (auto parent=graph.parent(id);parent;parent=graph.parent(*parent))
            if (members.contains(*parent)) {selectedParent=true;break;}
        if (selectedParent) continue;
        if (!canDrag(id)) throw E_ACCESSDENIED;
        std::vector<ObjectId> remaining{id};std::set<ObjectId> visited;
        while (!remaining.empty()) {
            const auto current=remaining.back();remaining.pop_back();
            if (!visited.insert(current).second || !members.contains(current)) throw E_ACCESSDENIED;
            for (const auto child:graph.children(current)) remaining.push_back(child);
        }
        roots.insert(id);
    }
    if (roots.empty()) throw E_INVALIDARG;
    return roots;
}
} // namespace hud
