#pragma once
#include "object.hpp"
#include "object_graph.hpp"
#include <functional>
#include <span>
#include <utility>
#include <vector>
namespace hud {
// Coordinates, scale and rotation follow the parent; Position stays object-owned.
// An inactive ancestor suspends its subtree.
inline Object composeTransform(const Object& parent,Object local) {
    const auto offset=rotateScenePoint({local.x*parent.scale,local.y*parent.scale},parent.rotation);
    local.x=parent.x+offset.x;
    local.y=parent.y+offset.y;
    local.scale*=parent.scale;
    local.rotation+=parent.rotation;
    local.active=parent.active && local.active;
    local.behindDesktopIcons=parent.behindDesktopIcons;
    local.monitorId=parent.monitorId;
    return local;
}
inline Object relativeTransform(Object world,const Object& parent) {
    const auto offset=unrotateScenePoint({world.x-parent.x,world.y-parent.y},parent.rotation);
    world.x=offset.x/parent.scale;
    world.y=offset.y/parent.scale;
    world.scale/=parent.scale;
    world.rotation-=parent.rotation;
    return world;
}
using TransformMap=std::map<ObjectId,Object>;
// Resolve only the requested objects and their ancestors. The callback may
// derive a new local pose from the already resolved parent pose.
template<class Local>
std::optional<TransformMap> resolveTransformPaths(const ObjectGraph& graph,std::span<const ObjectId> targets,Local&& getLocal) {
    TransformMap world;
    std::vector<ObjectId> path;
    for (const auto target:targets) {
        const Object* parentWorld=nullptr;
        // ObjectGraph rejects cycles, so every path reaches a root or a
        // previously resolved ancestor without its own visited set.
        for (std::optional<ObjectId> id=target;id;id=graph.parent(*id)) {
            const auto resolved=world.find(*id);
            if (resolved!=world.end()) {
                parentWorld=&resolved->second;
                break;
            }
            if (!graph.contains(*id)) return {};
            path.push_back(*id);
        }
        while (!path.empty()) {
            const auto id=path.back();
            path.pop_back();
            auto local=getLocal(id,parentWorld);
            if (!local || !validTransform(*local)) return {};
            auto pose=parentWorld?composeTransform(*parentWorld,std::move(*local)):std::move(*local);
            if (!validTransform(pose)) return {};
            parentWorld=&world.emplace(id,std::move(pose)).first->second;
        }
    }
    return world;
}

inline std::optional<TransformMap> resolveTransforms(const ObjectGraph& graph,const TransformMap& local) {
    TransformMap world;
    std::set<ObjectId> visiting;
    std::function<bool(ObjectId)> resolve=[&](ObjectId id) {
        if (world.contains(id)) return true;
        const auto found=local.find(id);
        if (found==local.end() || !validTransform(found->second) || !visiting.insert(id).second) return false;
        auto value=found->second;
        if (const auto parent=graph.parent(id)) {
            if (!resolve(*parent)) return false;
            value=composeTransform(world.at(*parent),value);
        }
        if (!validTransform(value)) return false;
        visiting.erase(id); world.emplace(id,value); return true;
    };
    for (const auto& [id,_]:local) if (!resolve(id)) return {};
    return world;
}
// Keep world placement when attaching, reparenting, detaching or deleting a parent.
inline TransformMap rebaseTransforms(const ObjectGraph& graph,const TransformMap& previousWorld) {
    TransformMap local;
    for (const auto& [id,world]:previousWorld) {
        const auto parent=graph.parent(id);
        local.emplace(id,parent?relativeTransform(world,previousWorld.at(*parent)):world);
    }
    return local;
}
}
