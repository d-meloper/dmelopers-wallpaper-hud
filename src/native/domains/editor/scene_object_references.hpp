#pragma once

#include "native/domains/scene/object_action.hpp"
#include "native/domains/persistence/probe_state.hpp"

namespace hud::edit_mode::scene_detail {

enum class RemovalReferenceKind { ChildSize, Hover, Click, Tooltip, Group, SlotPresentation, IndicatorBar };
struct RemovalReference { ObjectId target; RemovalReferenceKind kind; };

template<class Matches>
inline std::optional<RemovalReference> removalReferenceMatching(const SavedObject& object,
    const Matches& matches,bool includeGroupCells=true) {
    if (object.basic.childSize && matches(object.basic.childSize->childId))
        return RemovalReference{object.basic.childSize->childId,RemovalReferenceKind::ChildSize};
    if (object.basic.hoverSend) for (const auto id:object.basic.hoverSend->targetIds)
        if (matches(id)) return RemovalReference{id,RemovalReferenceKind::Hover};
    if (object.basic.clickAction && isObjectAction(*object.basic.clickAction))
        if (const auto target=parseObjectAction(object.basic.clickAction->path);target && matches(target->id))
            return RemovalReference{target->id,RemovalReferenceKind::Click};
    if (object.custom.item && object.custom.item->tooltip) {
        const auto& tooltip=*object.custom.item->tooltip;
        for (const auto id:{tooltip.displayObjectId,tooltip.textObjectId})
            if (id && matches(id)) return RemovalReference{id,RemovalReferenceKind::Tooltip};
    }
    if (object.custom.objectGroup) {
        const auto& group=*object.custom.objectGroup;
        if (group.templateId && matches(group.templateId))
            return RemovalReference{group.templateId,RemovalReferenceKind::Group};
        if (includeGroupCells) for (const auto& [_,id]:group.cells)
            if (matches(id)) return RemovalReference{id,RemovalReferenceKind::Group};
    }
    if (object.custom.slotPresentation && object.custom.slotPresentation->sourceGroupId &&
        matches(*object.custom.slotPresentation->sourceGroupId))
        return RemovalReference{*object.custom.slotPresentation->sourceGroupId,RemovalReferenceKind::SlotPresentation};
    if (object.custom.indicatorBar) for (const auto& cell:object.custom.indicatorBar->cells)
        for (const auto id:{cell.cellId,cell.emptyImageId,cell.filledImageId})
            if (id && matches(id)) return RemovalReference{id,RemovalReferenceKind::IndicatorBar};
    return {};
}

inline std::optional<RemovalReference> removalReference(const SavedObject& object,
    const std::set<ObjectId>& removed,bool includeGroupCells=true) {
    return removalReferenceMatching(object,[&](ObjectId id) {return removed.contains(id);},includeGroupCells);
}

inline bool referencesRemoval(const SavedObject& object,const std::set<ObjectId>& removed) {
    return removalReference(object,removed).has_value();
}

} // namespace hud::edit_mode::scene_detail
