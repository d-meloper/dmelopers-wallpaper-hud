#pragma once
#include "scene_object.hpp"
#include "core/bounds.hpp"
#include <algorithm>
#include <cmath>
#include <optional>

namespace hud {
inline Point objectGroupCellCenter(const ObjectGroupComponent& group,unsigned x,unsigned y,
    ObjectTransformPolicy policy=ObjectTransformPolicy::Whole) {
    const auto px=x?x*(group.cellWidth+group.spaceX):0.0;
    const auto py=y?y*(group.cellHeight+group.spaceY):0.0;
    return policy==ObjectTransformPolicy::Whole?Point{wholeObjectUnit(px),wholeObjectUnit(py)}:Point{px,py};
}

// The first and last cell centres determine the grid extent even when signed
// spacing makes cells overlap or reverses their order along an axis.
inline std::optional<BoundsRect> objectGroupCellBounds(const ObjectGroupComponent& group,
    ObjectTransformPolicy policy=ObjectTransformPolicy::Whole) {
    if (!group.valid()) return {};
    const auto [lastX,lastY]=objectGroupCellCenter(group,group.countX-1,group.countY-1,policy);
    const BoundsRect bounds{std::min(0.0,lastX)-group.cellWidth/2,
        std::min(0.0,lastY)-group.cellHeight/2,
        std::max(0.0,lastX)+group.cellWidth/2,
        std::max(0.0,lastY)+group.cellHeight/2};
    if (!std::isfinite(lastX) || !std::isfinite(lastY) ||
        !std::isfinite(bounds.left) || !std::isfinite(bounds.top) ||
        !std::isfinite(bounds.right) || !std::isfinite(bounds.bottom) ||
        !std::isfinite(bounds.width()) || !std::isfinite(bounds.height())) return {};
    return bounds;
}
// Grid origin is cell (0,0), not the centre of the whole group. Shift the
// rectangle in local space before applying the shared scene/DPI projection.
inline std::optional<Geometry> objectGroupCellGeometry(const BoundsRect& bounds,const Object& world,const Screen& screen) {
    auto display=world;
    const auto offset=rotateScenePoint({(bounds.left+bounds.right)*world.scale/2,
        (bounds.top+bounds.bottom)*world.scale/2},world.rotation);
    display.x+=offset.x;display.y+=offset.y;
    return geometry(display,bounds.width(),bounds.height(),screen);
}
}
