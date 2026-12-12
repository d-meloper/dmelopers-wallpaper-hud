#pragma once
#include "native/domains/scene/scene_object.hpp"
#include "native/domains/scene/object_group_geometry.hpp"

namespace hud {
// Hover-only fallback for objects whose visible body has no image/grid
// outline path. The shared logical box is also the reserved coverage box;
// glyph overhang, glyph outlines and shadows keep their own existing rules.
inline std::optional<BoundsRect> hoverFeedbackRectangleOutlineBounds(const SceneObject& object) {
    if (!object.basic.hoverFeedback || !object.componentEnabled(ComponentType::HoverFeedback) ||
        !object.basic.hoverFeedback->outlineEnabled) return {};
    if (object.componentEnabled(ComponentType::Image) && object.image()) return {};
    if (const auto* group=object.slotGroup();group && object.componentEnabled(ComponentType::ObjectGroup) &&
        group->templateId && !group->cells.empty() && objectGroupCellBounds(*group)) return {};
    const bool rectangle=object.basic.rectangle && object.componentEnabled(ComponentType::Rectangle);
    const bool text=object.basic.text && object.componentEnabled(ComponentType::Text);
    if ((!rectangle && !text) || !std::isfinite(object.object.width) || !std::isfinite(object.object.height) ||
        object.object.width<=0 || object.object.height<=0) return {};
    return BoundsRect{-object.object.width/2,-object.object.height/2,object.object.width/2,object.object.height/2};
}
}
