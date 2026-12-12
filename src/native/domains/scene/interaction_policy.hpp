#pragma once
#include "slot_group_scene.hpp"
#include <algorithm>
#include <set>
#include <span>

namespace hud {
inline std::optional<ObjectId> activeSlotItem(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId slot) {
    const auto owner=indices.find(slot);
    if (owner==indices.end() || !objects[owner->second].slot() ||
        !objects[owner->second].componentEnabled(ComponentType::Slot)) return {};
    const auto item=slotItem(objects,graph,indices,slot);
    if (!item) return {};
    const auto found=indices.find(*item);
    return found!=indices.end() && objects[found->second].componentEnabled(ComponentType::Item)?item:std::nullopt;
}
inline std::optional<ObjectId> activeItemSlot(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId item) {
    const auto found=indices.find(item);
    if (found==indices.end() || !objects[found->second].item() ||
        !objects[found->second].componentEnabled(ComponentType::Item)) return {};
    const auto slot=itemSlot(objects,graph,indices,item);
    if (!slot) return {};
    const auto owner=indices.find(*slot);
    return owner!=indices.end() && objects[owner->second].componentEnabled(ComponentType::Slot)?slot:std::nullopt;
}
inline bool itemHasOutputContent(const SceneObject& item) {
    return (item.componentEnabled(ComponentType::Image) && item.image()) ||
        (item.componentEnabled(ComponentType::Rectangle) && item.basic.rectangle) ||
        (item.componentEnabled(ComponentType::Text) && item.basic.text && item.preparedText);
}
// A present context enables single-selection hierarchy picking. An empty
// anchor is the first pick; no context retains the ordinary pointer policy.
struct PointerSelectionContext {
    std::optional<ObjectId> selected;
};

class PointerSelectionSession {
public:
    void begin(PointerSelectionContext context) { context_=context; }
    const PointerSelectionContext* context() const { return context_?&*context_:nullptr; }
    void reset() { context_.reset(); }
private:
    std::optional<PointerSelectionContext> context_;
};

// Kept as source adapters while native callers move to paint-order queries.
// A selection anchor is never a reason to replace the displayed receiver.
template<class Parent,class Covers,class Accepts> inline std::optional<ObjectId> resolveHierarchyPointerTarget(
    ObjectId leaf,const PointerSelectionContext&,Parent&&,Covers&& covers,Accepts&& accepts) {
    return covers(leaf) && accepts(leaf)?std::optional(leaf):std::nullopt;
}


enum class InteractionMode { Normal, Edit };

struct SceneEffectsPolicy {
    bool animation;
    bool objectHover;
    bool particles;
    bool clickAudio;
};

constexpr SceneEffectsPolicy sceneEffectsFor(InteractionMode mode) noexcept {
    if (mode==InteractionMode::Normal) {
        return {.animation=true,.objectHover=true,.particles=true,.clickAudio=true};
    }
    return {.animation=false,.objectHover=false,.particles=false,.clickAudio=false};
}

enum class DragKind { None, Object, ItemTransfer };
struct DragTarget {
    DragKind kind{DragKind::None};
    ObjectId object{};
};
struct DragContext {
    InteractionMode mode;
    bool selectionModifier{}, isolation{}; // Ctrl selects; Shift only controls object snapping.
    bool allowsMovement() const { return mode==InteractionMode::Edit; }
    bool allowsItemTransfer() const {
        return allowsMovement() && !selectionModifier && !isolation;
    }
};
// Grid membership owns movement. An ordinary graph parent or input group
// does not make a Slot a managed cell.
inline std::optional<ObjectId> managedSlotGroup(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId slot) {
    const auto found=indices.find(slot);
    if (found==indices.end()) return {};
    const auto* member=objects[found->second].slot();
    if (!member) return {};
    const auto parent=graph.parent(slot);
    if (!parent) return {};
    const auto owner=indices.find(*parent);
    if (owner==indices.end()) return {};
    const auto* group=objects[owner->second].slotGroup();
    if (!group) return {};
    if (member->cell) {
        const auto cell=group->cells.find(*member->cell);
        return cell!=group->cells.end() && cell->second==slot?parent:std::nullopt;
    }
    return std::ranges::any_of(group->cells,[slot](const auto& cell) { return cell.second==slot; })?
        parent:std::nullopt;
}
inline bool isPublicObjectGroup(const SceneObject& object) {
    const auto* group=object.slotGroup();
    return group && group->publicPrefab && object.componentEnabled(ComponentType::ObjectGroup);
}
inline bool isAuthoredObjectGroup(const SceneObject& object) {
    const auto* group=object.slotGroup();
    return group && group->hasAuthoredCells() && object.componentEnabled(ComponentType::ObjectGroup);
}
using PublicObjectGroupCellCache=std::map<ObjectId,std::set<ObjectId>>;
inline std::optional<ObjectId> publicObjectGroupOf(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId member,PublicObjectGroupCellCache* cellCache=nullptr) {
    const auto parent=graph.parent(member);
    if (!parent) return {};
    const auto owner=indices.find(*parent);
    if (owner==indices.end()) return {};
    const auto& object=objects[owner->second];
    const auto* group=object.slotGroup();
    if (!isAuthoredObjectGroup(object) || group->templateId==member) return {};
    if (const auto child=indices.find(member);child!=indices.end()) {
        if (const auto* slot=objects[child->second].slot();slot && slot->cell) {
            const auto cell=group->cells.find(*slot->cell);
            return cell!=group->cells.end() && cell->second==member?parent:std::nullopt;
        }
    }
    if (cellCache) {
        const auto [cached,fresh]=cellCache->try_emplace(*parent);
        if (fresh) for (const auto& entry:group->cells) cached->second.insert(entry.second);
        return cached->second.contains(member)?parent:std::nullopt;
    }
    return std::ranges::any_of(group->cells,[member](const auto& cell) { return cell.second==member; })?
        parent:std::nullopt;
}
inline std::optional<ObjectId> publicObjectGroupInputOwner(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId id,PublicObjectGroupCellCache* cellCache=nullptr) {
    return publicObjectGroupOf(objects,graph,indices,activeItemSlot(objects,graph,indices,id).value_or(id),cellCache);
}
inline std::optional<ObjectId> publicSlotGroupOf(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId slot) {
    const auto found=indices.find(slot);
    if (found==indices.end() || !objects[found->second].slot() ||
        !objects[found->second].componentEnabled(ComponentType::Slot)) return {};
    const auto parent=publicObjectGroupOf(objects,graph,indices,slot);
    if (!parent) return {};
    const auto& owner=objects[indices.at(*parent)];
    if (!isPublicObjectGroup(owner)) return {};
    const auto source=indices.find(owner.slotGroup()->templateId);
    return source!=indices.end() && objects[source->second].slot()?parent:std::nullopt;
}
inline bool itemTransferInputAllowed(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId surface) {
    return graphInputAllowed(objects,graph,indices,surface,PointerTarget::Drag) ||
        (publicSlotGroupOf(objects,graph,indices,activeItemSlot(objects,graph,indices,surface).value_or(surface)) &&
            graphInputAllowed(objects,graph,indices,surface,PointerTarget::LeftClick));
}
inline std::optional<ObjectId> publicObjectGroupSelectionOwner(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId id,PublicObjectGroupCellCache* cellCache=nullptr) {
    const auto found=indices.find(id);
    if (found==indices.end()) return {};
    if (isAuthoredObjectGroup(objects[found->second])) return id;
    return publicObjectGroupOf(objects,graph,indices,itemSlot(objects,graph,indices,id).value_or(id),cellCache);
}

inline bool selectablePublicPrefabPointerGroup(const SceneObject& owner) {
    return isPublicObjectGroup(owner) && !owner.slotGroup()->fixedCells && !owner.object.blockEditInput;
}

struct PublicObjectGroupClickSelection {
    ObjectId surface,group,target;
    bool operator==(const PublicObjectGroupClickSelection&) const = default;
};

inline std::optional<PublicObjectGroupClickSelection> publicObjectGroupClickSelection(
    std::span<const SceneObject> objects,const ObjectGraph& graph,const std::map<ObjectId,std::size_t>& indices,
    ObjectId surface,ObjectId admitted) {
    PublicObjectGroupCellCache cells;
    const auto owner=[&](ObjectId id) {return publicObjectGroupSelectionOwner(objects,graph,indices,id,&cells);};
    const auto group=owner(surface);
    if (!group || admitted==*group || owner(admitted)!=group) return {};
    return PublicObjectGroupClickSelection{surface,*group,admitted};
}
// Saved movement eligibility for an object that actually changes pose.
inline bool objectDragAllowed(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId id) {
    const auto found=indices.find(id);
    return found!=indices.end() && objects[found->second].object.dragEnabled &&
        !managedSlotGroup(objects,graph,indices,id) && !publicObjectGroupOf(objects,graph,indices,id) &&
        !activeItemSlot(objects,graph,indices,id);
}
inline bool itemDragAllowed(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId id) {
    const auto found=indices.find(id);
    if (found==indices.end() || !objects[found->second].item() ||
        !objects[found->second].componentEnabled(ComponentType::Item)) return false;
    const bool itemMovementEnabled=objects[found->second].object.dragEnabled;
    const auto slot=activeItemSlot(objects,graph,indices,id);
    if (!slot) return itemMovementEnabled;
    if (const auto group=managedSlotGroup(objects,graph,indices,*slot)) {
        const auto& controller=objects[indices.at(*group)];
        // A public Slot cell uses the group lock. Generated Items have no local movement.
        if (controller.componentEnabled(ComponentType::ObjectGroup))
            return !controller.object.dragEnabled &&
                (itemMovementEnabled || publicSlotGroupOf(objects,graph,indices,*slot).has_value());
    }
    return itemMovementEnabled && !objects[indices.at(*slot)].object.dragEnabled;
}

// The single runtime decision, shared by cursor, gesture start and transfer
// guards. Edit mode allows movement when the input surface grants drag
// permission and the saved movement policy allows it. Item transfer uses
// its own input and movement policy and excludes selection or isolation.
inline DragTarget resolveDragTarget(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId owner,const DragContext& context,
    std::optional<ObjectId> displayedInputOwner=std::nullopt,std::optional<ObjectId> linkedSourceSlot=std::nullopt) {
    if (!context.allowsMovement()) return {};
    const auto found=indices.find(owner);
    if (found==indices.end()) return {};
    const auto& object=objects[found->second];
    const auto inputOwner=displayedInputOwner.value_or(owner);
    const auto publicGroup=publicObjectGroupInputOwner(objects,graph,indices,inputOwner);
    if (publicGroup && objectDragAllowed(objects,graph,indices,*publicGroup)) {
        return graphInputAllowed(objects,graph,indices,inputOwner,PointerTarget::LeftClick)?
            DragTarget{DragKind::Object,*publicGroup}:DragTarget{};
    }
    if (!itemTransferInputAllowed(objects,graph,indices,inputOwner)) return {};
    const auto slot=object.slot() && object.componentEnabled(ComponentType::Slot)?
        std::optional(owner):activeItemSlot(objects,graph,indices,owner);
    if (slot) {
        const auto item=activeSlotItem(objects,graph,indices,linkedSourceSlot.value_or(*slot));
        if (item) {
            if (const auto group=managedSlotGroup(objects,graph,indices,*slot);
                group && objects[indices.at(*group)].componentEnabled(ComponentType::ObjectGroup) &&
                objectDragAllowed(objects,graph,indices,*group)) return {DragKind::Object,*group};
            if (context.allowsItemTransfer() && itemDragAllowed(objects,graph,indices,*item))
                return {DragKind::ItemTransfer,*item};
        } else if (linkedSourceSlot || *slot!=owner || inputOwner!=owner || slotItem(objects,graph,indices,*slot)) {
            // A vacant Slot must own its input and contents to use its own movement setting.
            return {};
        }
    } else if (!publicGroup && context.allowsItemTransfer() && itemDragAllowed(objects,graph,indices,owner)) {
        return {DragKind::ItemTransfer,owner};
    }
    if (!publicGroup && objectDragAllowed(objects,graph,indices,owner)) {
        return {DragKind::Object,owner};
    }
    return {};
}
}
