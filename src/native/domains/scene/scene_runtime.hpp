#pragma once
#include "scene_cache.hpp"
#include "input_system.hpp"
#include "action_system.hpp"
namespace hud {
inline std::optional<TransformMap> sceneTransforms(std::span<const SceneObject> objects,const ObjectGraph& graph) {
    return SceneLayoutSystem::sceneTransforms(objects,graph);
}
inline std::optional<std::size_t> hitScene(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const Screen& screen,Point point,PointerTarget purpose,SceneCache* cache=nullptr,const std::set<ObjectId>* ignored=nullptr) {
    return InputSystem::hitScene(objects,graph,screen,point,purpose,cache,ignored);
}
inline const LaunchAction* sceneAction(std::span<const SceneObject> objects,const ObjectGraph& graph,
    ObjectId id,SceneCache* cache=nullptr,std::optional<ObjectId> inputSurface={},const SlotPresentationView* preparedPolicy=nullptr,
    PointerTarget purpose=PointerTarget::LeftClick) {
    return ActionSystem::sceneAction(objects,graph,id,cache,inputSurface,preparedPolicy,purpose);
}
}
