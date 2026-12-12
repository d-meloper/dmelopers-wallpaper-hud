#pragma once
#include "selection_manager.hpp"
namespace hud {
inline constexpr double gridSlotSize=SlotManager::gridSlotSize;
inline bool objectGroupHoverLayoutEnabled(const ObjectGroupComponent& group) {
    if (!group.hoverLayout) return false;
    if (group.usesGridHoverLayout()) return true;
    return group.countY==1 && group.cellWidth+group.spaceX>0;
}
// Structural ownership of a managed cell's runtime hover scale.
inline const ObjectGroupComponent* hoverLayoutGroupForCell(std::span<const SceneObject> objects,
    std::size_t cellIndex,std::size_t parentIndex) {
    if (cellIndex>=objects.size() || parentIndex>=objects.size()) return nullptr;
    const auto& member=objects[cellIndex];const auto& parent=objects[parentIndex];
    if (!parent.componentEnabled(ComponentType::ObjectGroup)) return nullptr;
    const auto* group=parent.slotGroup();
    if (!group || !objectGroupHoverLayoutEnabled(*group) ||
        (!group->usesGridHoverLayout() && (!member.slot() || !member.componentEnabled(ComponentType::Slot)))) return nullptr;
    if (const auto* slot=member.slot();slot && slot->cell) {
        const auto cell=group->cells.find(*slot->cell);
        return cell!=group->cells.end() && cell->second==member.id?group:nullptr;
    }
    // Cell poses are grid positions. The non-slot member has no Slot address.
    return std::any_of(group->cells.begin(),group->cells.end(),[&](const auto& cell) {
        return cell.second==member.id;
    })?group:nullptr;
}
inline std::optional<ObjectId> slotGroupOf(std::span<const SceneObject> objects,const ObjectGraph& graph,ObjectId id) {
    return SlotManager::slotGroupOf(objects,graph,id);
}
inline std::optional<ObjectId> slotGroupOf(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId id) {
    return SlotManager::slotGroupOf(objects,graph,indices,id);
}
inline std::set<ObjectId> sceneSubtree(const ObjectGraph& graph,ObjectId root) {
    return SlotManager::sceneSubtree(graph,root);
}
// Selection normalization uses generic InputGroup ownership.
inline std::set<ObjectId> normalizeSlotSelection(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::set<ObjectId>& ids) {
    return SelectionManager::normalizeSlotSelection(objects,graph,ids);
}
inline void remapObjectGroupReferences(ObjectGroupComponent& group,const std::map<ObjectId,ObjectId>& ids) {
    SlotManager::remapObjectGroupReferences(group,ids);
}
inline std::pair<double,double> objectGroupTemplateSize(std::span<const SceneObject> objects,
    const ObjectGraph& graph,ObjectId root) {
    return SlotManager::objectGroupTemplateSize(objects,graph,root);
}
inline bool normalizeSlotGroups(std::vector<SceneObject>& objects,ObjectGraph& graph,ObjectId& nextId,
    const std::wstring& backgroundPath,std::set<ObjectId>& moved,
    ObjectTransformPolicy transformPolicy=ObjectTransformPolicy::Whole,bool normalizeHighlight=true) {
    return SlotManager::normalizeSlotGroups(objects,graph,nextId,backgroundPath,moved,transformPolicy,normalizeHighlight);
}
}
