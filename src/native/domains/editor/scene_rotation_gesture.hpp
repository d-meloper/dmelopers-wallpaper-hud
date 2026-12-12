#pragma once

#include "resize_geometry.hpp"
#include "scene_transform_edit.hpp"

#include <numbers>

namespace hud {

struct SceneRotationBasis {
    Point pivot;
    double minimumRadius{};
    bool aggregate{};
    Screen screen;
    std::vector<ObjectId> roots;
    TransformMap world;
};

inline std::optional<SceneRotationBasis> makeSceneRotationBasis(const SceneSnapshot& scene,const ObjectGraph& graph,
    const Screen& screen,const SceneResizeFrame& frame,const std::set<ObjectId>& selection,
    std::optional<Point> singlePivot={}) {
    if (selection.empty()) return {};
    SceneRotationBasis basis;
    basis.aggregate=selection.size()>1;
    basis.screen=screen;
    basis.roots.reserve(selection.size());
    for (const auto id:selection) {
        if (!scene.object(id) || !graph.contains(id)) return {};
        // The selected ancestor rotates its whole subtree. Do not also edit a
        // descendant's local pose when both are included in the selection.
        auto parent=graph.parent(id);
        while (parent && !selection.contains(*parent)) parent=graph.parent(*parent);
        if (!parent) basis.roots.push_back(id);
    }

    auto world=readSceneTransformPaths(scene,graph,basis.roots);
    if (!world || basis.roots.empty()) return {};
    for (const auto id:basis.roots) {
        const auto& object=*scene.object(id);
        const auto& pose=world->at(id);
        const auto restrictions=sceneTransformRestrictions(scene,graph,object);
        if (object.transform.blockEditInput || !pose.active || restrictions.reason(ProjectProperty::Rotation) ||
            (basis.aggregate && (restrictions.reason(ProjectProperty::X) || restrictions.reason(ProjectProperty::Y))))
            return {};
        const auto viewport=screen.forMonitor(pose.monitorId);
        if (!std::isfinite(viewport.layoutFactor()) || viewport.layoutFactor()<=0) return {};
    }
    const auto& first=world->at(basis.roots.front());
    basis.pivot=basis.aggregate?frame.center:singlePivot.value_or(screen.toPixels({first.x,first.y},first.monitorId));
    const auto* monitor=screen.monitorAt(basis.pivot);
    basis.minimumRadius=4*(monitor?monitor->dpi/96.0:screen.factor());
    if (!std::isfinite(basis.pivot.x) || !std::isfinite(basis.pivot.y) ||
        !std::isfinite(basis.minimumRadius) || basis.minimumRadius<=0) return {};
    basis.world=std::move(*world);
    return basis;
}

inline SceneTransformEditPlan planSceneRotationGesture(const SceneSnapshot& scene,const ObjectGraph& graph,
    const SceneRotationBasis& basis,Point press,Point point,bool shiftDown) {
    if (basis.roots.empty()) throw E_INVALIDARG;
    if (press.x==point.x && press.y==point.y) return {};
    Point start{press.x-basis.pivot.x,press.y-basis.pivot.y};
    Point current{point.x-basis.pivot.x,point.y-basis.pivot.y};
    const auto startRadius=std::hypot(start.x,start.y),radius=std::hypot(current.x,current.y);
    if (!std::isfinite(startRadius) || !std::isfinite(radius)) throw E_INVALIDARG;
    if (startRadius<basis.minimumRadius || radius<basis.minimumRadius) throw E_BOUNDS;
    start={start.x/startRadius,start.y/startRadius};
    current={current.x/radius,current.y/radius};
    // Screen Y points down, so the oriented ray angle is already clockwise.
    const auto delta=std::atan2(start.x*current.y-start.y*current.x,start.x*current.x+start.y*current.y)*180/std::numbers::pi;
    const auto quantize=[shiftDown](double angle) {
        constexpr double snapDegrees=15;
        return shiftDown?std::round(angle/snapDegrees)*snapDegrees:wholeObjectUnit(angle);
    };
    if (std::abs(delta)<1e-9) return {};
    if (!basis.aggregate) {
        const auto id=basis.roots.front();
        const auto startAngle=displayAngleDegrees(basis.world.at(id).rotation);
        const auto angle=displayAngleDegrees(quantize(startAngle+delta));
        return planSceneTransformEdit(scene,graph,{id},{ProjectProperty::Rotation,angle});
    }

    const auto angle=quantize(delta);
    if (angle==0) return {};
    SceneTransformEditPlan plan;
    plan.objects.reserve(basis.roots.size());
    TransformMap moved;
    for (const auto id:basis.roots) {
        const auto* before=scene.object(id);
        if (!before) throw E_INVALIDARG;
        auto world=basis.world.at(id);
        const auto viewport=basis.screen.forMonitor(world.monitorId);
        const auto pixels=viewport.toPixels({world.x,world.y});
        const auto offset=rotateScenePoint({pixels.x-basis.pivot.x,basis.pivot.y-pixels.y},angle);
        const auto target=viewport.toLogical({basis.pivot.x+offset.x,basis.pivot.y-offset.y});
        world.x=target.x;
        world.y=target.y;
        const auto parent=graph.parent(id);
        const auto local=parent?relativeTransform(world,basis.world.at(*parent)):world;
        auto replacement=*before;
        auto& pose=replacement.transform;
        pose.x=wholeObjectUnit(local.x);
        pose.y=wholeObjectUnit(local.y);
        pose.rotation=displayAngleDegrees(displayAngleDegrees(pose.rotation)+angle);
        const bool positionChanged=pose.x!=before->transform.x || pose.y!=before->transform.y;
        moved.emplace(id,pose);
        plan.objects.push_back(std::move(replacement));

        if (!positionChanged) continue;
        const auto slotId=sceneSlotForItem(scene,graph,id);
        if (!slotId) continue;
        // An Item orbit changes its relative position as well as its angle.
        // Update the owning Slot's existing ratios in the same scene edit.
        auto slot=*scene.object(*slotId);
        const auto& item=plan.objects.back();
        auto& link=slot.custom.slot->itemSizeLink;
        if (!link) link=captureSlotItemLink(slot,item,false);
        if (link->itemId!=id || !rebaseEditedSlotItemPosition(*link,slot.transform,before->transform,item.transform))
            throw E_INVALIDARG;
        plan.objects.push_back(std::move(slot));
    }
    const auto proposed=resolveTransformPaths(graph,basis.roots,[&](ObjectId id,const Object*) -> std::optional<Object> {
        if (const auto changed=moved.find(id);changed!=moved.end()) return changed->second;
        if (const auto* currentObject=scene.object(id)) return currentObject->transform;
        return {};
    });
    if (!proposed) throw E_INVALIDARG;
    validateAffectedSceneTransformPaths(scene,graph,*proposed,plan.objects);
    return plan;
}

} // namespace hud
