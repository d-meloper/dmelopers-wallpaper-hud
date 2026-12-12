#pragma once
#include "native/domains/scene/item_manager.hpp"

namespace hud::test {

inline std::optional<ItemDropTarget> itemDropAtBody(ItemManager& manager,Point pointer,Point centre,
    std::span<const SceneObject> objects,const ObjectGraph& graph,SceneCache& cache,
    ScenePresentation& presentation,const Screen& screen,const TransformMap& world,
    std::optional<std::size_t> foreground,const SlotPresentationView& slots={},double halfWidth=1) {
    const auto body=pixelGeometry(centre.x-halfWidth,centre.y-halfWidth,centre.x+halfWidth,centre.y+halfWidth,screen);
    return manager.resolveDrop(pointer,body,objects,graph,cache,presentation,screen,world,
        [&](const ItemDropTarget& target,Point) {return !foreground || objects[*foreground].id==target.surface;},slots);
}

} // namespace hud::test
