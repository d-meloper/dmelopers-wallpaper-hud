#pragma once

#include "core/object_sorting.hpp"
#include "scene_object.hpp"

namespace hud {
template<class SceneNode>
inline bool slotItemPaintPair(const SceneNode& child,const SceneNode& parent) {
    return child.custom.item && child.componentEnabled(ComponentType::Item) &&
        parent.custom.slot && parent.componentEnabled(ComponentType::Slot);
}

template<class Objects,class Pose>
inline std::optional<ParentDisplayMap> sceneParentDisplayChanges(const Objects& objects,
    const ObjectGraph& before,const ObjectGraph& after,Pose pose) {
    return newParentDisplayChanges(objects,before,after,pose,[](const auto& child,const auto& parent) {
        // Paint order comes from the live Slot edge while the Item is attached.
        return slotItemPaintPair(child,parent);
    });
}
}
