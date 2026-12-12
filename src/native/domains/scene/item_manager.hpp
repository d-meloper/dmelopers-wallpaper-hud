#pragma once
#include "child_size.hpp"
#include "interaction_policy.hpp"
#include "item_surface_presentation.hpp"
#include "native/domains/rendering/image_visual_transform.hpp"
#include "native/domains/rendering/scene_presentation.hpp"
#include "native/pixel_polygon.hpp"
#include "slot_presentation_system.hpp"
#include "core/object_sorting.hpp"
#include <span>

namespace hud {
enum class ItemDropKind { Slot, ExternalItem, EmptySlot };
struct SlotItemDropFit {
    double rotation{},scale{},surfaceFactor{1.0};

    Object apply(Object item) const {
        item.x=0; item.y=0;
        item.rotation=rotation;
        item.scale=scale;
        return item;
    }
    bool operator==(const SlotItemDropFit&) const=default;
};
struct ItemDropTarget {
    ObjectId object{};
    ObjectPosition position{ObjectPosition::Desktop};
    ItemDropKind kind{ItemDropKind::Slot};
    bool behindDesktopIcons{};
    ObjectId surface{};
    std::optional<SlotItemDropFit> fit;
};
struct ItemDragState {
    ObjectId item{};
    std::optional<ObjectId> parent,slot,target,targetSurface;
    std::optional<ObjectId> inputSurface; // Captured displayed owner, independent of the drop target.
    Object local,world;
    double displayScaleFactor{1.0};
    ObjectPosition previewPosition{ObjectPosition::Desktop};
    bool previewBehindDesktopIcons{};
    std::optional<SlotItemDropFit> fit;
    Point pointer{};
    std::set<ObjectId> members;
    std::vector<std::optional<PixelRect>> selectionBounds;
};
struct ItemTransferPlan {
    ObjectGraph graph;
    Object incoming;
    std::optional<Object> outgoing;
    std::optional<ObjectId> displaced;
    ObjectId selection{};
    ParentDisplayMap display;
};
class ItemManager {
public:
    bool dragActive() const { return drag_.has_value(); }
    const ItemDragState* drag() const { return drag_?&*drag_:nullptr; }
    void beginDrag(ItemDragState state) { drag_=std::move(state); }
    ItemDragState takeDrag() { auto value=std::move(*drag_); drag_.reset(); return value; }
    void setPointer(Point pointer) { if (drag_) drag_->pointer=pointer; }
    bool setPreview(const std::optional<ItemDropTarget>& target) {
        if (!drag_) return false;
        const auto id=target?std::optional(target->object):std::nullopt;
        const auto surface=target?std::optional(target->surface):std::nullopt;
        const auto fit=target?target->fit:std::nullopt;
        const bool changed=drag_->target!=id || drag_->targetSurface!=surface || drag_->fit!=fit;
        drag_->target=id; drag_->targetSurface=surface; drag_->fit=fit;
        drag_->previewPosition=target?target->position:drag_->world.position;
        drag_->previewBehindDesktopIcons=target?target->behindDesktopIcons:drag_->world.behindDesktopIcons;
        return changed;
    }
    template<class Accept> std::optional<ItemDropTarget> resolveDrop(Point pointer,
        const std::optional<Geometry>& draggedBody,std::span<const SceneObject> objects,const ObjectGraph& graph,
        SceneCache& cache,ScenePresentation& presentation,const Screen& screen,const TransformMap& world,
        Accept&& accept,const SlotPresentationView& slotPresentation={}) const {
        if (!drag_) return {};
        const auto& state=*drag_;
        const auto& steadyOrder=cache.inputOrder(objects,graph,screen,PointerTarget::Any);
        const auto order=presentation.usesTransforms()?presentation.ordered():std::span<const std::size_t>(steadyOrder);
        const auto& geometry=cache.geometries(objects,graph,screen);
        const auto& indices=cache.hierarchy(objects,graph).indices;
        std::optional<ItemDropTarget> slotTarget,externalTarget;
        double bestArea=0;
        // Front-to-back iteration breaks ties between equally overlapping Slots.
        for (auto it=order.rbegin();it!=order.rend();++it) {
            const auto& object=objects[*it];
            if (state.members.contains(object.id) || !cache.active(*it) || !presentation.inputEnabled(*it) ||
                !presentation.present(*it) || presentation.opacity(*it)<=0 || !cache.hoverDirectInputVisible(object.id)) continue;
            const bool slot=object.slot() && object.componentEnabled(ComponentType::Slot);
            const bool external=!slot && !externalTarget && state.slot && object.item() &&
                object.componentEnabled(ComponentType::Item) && !graph.parent(object.id) && itemHasOutputContent(object);
            if ((!slot && !external) || (slot && !draggedBody) ||
                !itemTransferInputAllowed(objects,graph,indices,object.id)) continue;
            const auto targetId=slot?slotPresentation.sourceSlot(object.id).value_or(object.id):object.id;
            if (state.members.contains(targetId)) continue;
            const auto display=presentation.inputTransform(*it,world.at(object.id));
            const auto placement=presentation.transformed(*it)?objectGeometry(object,display,screen):geometry[*it];
            if (!placement) continue;
            const auto item=slot?slotItem(objects,graph,indices,targetId):std::nullopt;
            const auto kind=!slot?ItemDropKind::ExternalItem:item?ItemDropKind::Slot:ItemDropKind::EmptySlot;
            ItemDropTarget target{targetId,display.position,kind,display.behindDesktopIcons,object.id};
            if (slot) {
                const auto overlap=overlapGeometry(*draggedBody,*placement,screen.renderFactor());
                if (overlap && overlap->area>bestArea && accept(target,overlap->sample)) {
                    bestArea=overlap->area;
                    slotTarget=target;
                }
            } else if (containsGeometry(*placement,pointer,screen) && accept(target,pointer)) {
                externalTarget=target;
            }
        }
        return slotTarget?slotTarget:externalTarget;
    }
static void copyItemPose(Object& destination,const Object& source) {
    destination.x=source.x; destination.y=source.y; destination.scale=source.scale; destination.rotation=source.rotation;
}

static bool shouldFitSlotDrop(ItemDropKind kind,const ItemDragState& origin) {
    return kind==ItemDropKind::EmptySlot || (kind==ItemDropKind::Slot && !origin.slot);
}

static std::optional<SlotItemDropFit> fitSlotDrop(const SceneObject& item,const TransformMap& world,
    const ItemDragState& origin,ObjectId surface,double surfaceFactor) {
    const auto slot=world.find(surface),source=world.find(item.id);
    if (slot==world.end() || source==world.end() || !std::isfinite(surfaceFactor) || surfaceFactor<=0) return {};
    if (item.basic.rectangle && item.componentEnabled(ComponentType::Rectangle) && item.basic.rectangle->fillViewport)
        return {};
    auto rotation=source->second.rotation;
    if (origin.slot && origin.inputSurface && origin.slot!=origin.inputSurface) {
        const auto owner=world.find(*origin.slot),displayed=world.find(*origin.inputSurface);
        if (owner==world.end() || displayed==world.end()) return {};
        rotation+=displayed->second.rotation-owner->second.rotation;
    }
    const auto localRotation=wholeObjectUnit(rotation-slot->second.rotation);
    const auto axis=rotateScenePoint({1,0},localRotation);
    const auto rotated=[&](Point size) {
        return Point{std::abs(axis.x)*size.x+std::abs(axis.y)*size.y,
            std::abs(axis.y)*size.x+std::abs(axis.x)*size.y};
    };
    const Point box{item.object.width*surfaceFactor,item.object.height*surfaceFactor};
    auto footprint=rotated(box);
    if (item.basic.image && item.componentEnabled(ComponentType::Image) && item.basic.image->scale>0) {
        const auto& image=*item.basic.image;
        const auto offset=rotateScenePoint({image.offsetX,image.offsetY},localRotation);
        const auto imageExtent=rotated(imageDrawSize(box,image.image.get(),objectImageFit(item)));
        // The Slot's display multiplier changes the image size, but not its offset.
        footprint.x=std::max(footprint.x,2*std::abs(offset.x)+imageExtent.x*image.scale);
        footprint.y=std::max(footprint.y,2*std::abs(offset.y)+imageExtent.y*image.scale);
    }
    constexpr double interior=0.90;
    if (!std::isfinite(footprint.x) || !std::isfinite(footprint.y) || footprint.x<=0 || footprint.y<=0) return {};
    // Convert the drag's original displayed size to the destination Slot's local scale.
    const auto originalScale=origin.world.scale/slot->second.scale*(origin.displayScaleFactor/surfaceFactor);
    if (!std::isfinite(localRotation) || !std::isfinite(originalScale) || originalScale<=0) return {};
    const auto slotLimit=std::min(slot->second.width/footprint.x,slot->second.height/footprint.y);
    const auto scale=originalScale<=slotLimit?originalScale:interior*slotLimit;
    if (!std::isfinite(scale) || scale<=0) return {};
    return SlotItemDropFit{localRotation,scale,surfaceFactor};
}

static std::optional<ItemTransferPlan> planItemTransfer(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,const TransformMap& world,
    const ItemDragState& origin,std::optional<ObjectId> destination,Object preview) {
    const auto source=indices.find(origin.item);
    if (source==indices.end() || !objects[source->second].item() ||
        !objects[source->second].componentEnabled(ComponentType::Item) ||
        graph.parent(origin.item)!=origin.parent || activeItemSlot(objects,graph,indices,origin.item)!=origin.slot) return {};
    const auto destinationIndex=destination?indices.find(*destination):indices.end();
    if (destination && destinationIndex==indices.end()) return {};
    const bool destinationSlot=destination && objects[destinationIndex->second].slot() &&
        objects[destinationIndex->second].componentEnabled(ComponentType::Slot);
    if (destination && !destinationSlot && (!origin.slot || !objects[destinationIndex->second].item() ||
        !objects[destinationIndex->second].componentEnabled(ComponentType::Item) ||
        graph.parent(*destination) || activeItemSlot(objects,graph,indices,*destination))) return {};
    if (!destination && !origin.slot) return {};
    if (destination && destinationSlot && origin.slot==destination) return {};
    const auto displaced=!destination?std::optional<ObjectId>{}:
        destinationSlot?slotItem(objects,graph,indices,*destination):destination;
    if (displaced==origin.item) return {};
    const auto displacedIndex=displaced?indices.find(*displaced):indices.end();
    if (displaced && (displacedIndex==indices.end() || !objects[displacedIndex->second].item() ||
        !objects[displacedIndex->second].componentEnabled(ComponentType::Item))) return {};
    ItemTransferPlan plan{graph,origin.local,{},displaced,origin.item,{}};
    if (displaced) plan.outgoing=objects[displacedIndex->second].object;
    if (origin.parent) plan.graph.disconnect(*origin.parent,origin.item);
    const auto displacedParent=displaced?graph.parent(*displaced):std::optional<ObjectId>{};
    if (displacedParent) plan.graph.disconnect(*displacedParent,*displaced);
    if (destinationSlot && !plan.graph.connect(*destination,origin.item)) return {};
    if (displaced && origin.slot && !plan.graph.connect(*origin.slot,*displaced)) return {};
    if (displaced && !origin.slot && origin.parent && !plan.graph.connect(*origin.parent,*displaced)) return {};
    if (destinationSlot) plan.selection=origin.targetSurface.value_or(*destination);
    double destinationSurfaceScale=1.0;
    if (destinationSlot && shouldFitSlotDrop(displaced?ItemDropKind::Slot:ItemDropKind::EmptySlot,origin)) {
        const auto fit=origin.target==destination && origin.fit?origin.fit:
            fitSlotDrop(objects[source->second],world,origin,plan.selection,1.0);
        if (!fit) return {};
        plan.incoming=fit->apply(origin.local);
        destinationSurfaceScale=fit->surfaceFactor;
    } else if (!destinationSlot) {
        // A free target supplies the new root placement. Keep the dragged Item's
        // own size and carry the scale and rotation of its starting surface.
        const auto& placement=destination?objects[destinationIndex->second].object:preview;
        auto& incoming=plan.incoming;
        incoming.x=placement.x;incoming.y=placement.y;
        incoming.position=placement.position;incoming.behindDesktopIcons=placement.behindDesktopIcons;
        incoming.monitorId=placement.monitorId;
        incoming.scale=origin.world.scale*origin.displayScaleFactor;
        incoming.rotation=origin.world.rotation;
        incoming.leftClickAllowed=incoming.dragAllowed=incoming.rightClickAllowed=incoming.dragEnabled=true;
    }
    if (displaced && origin.slot && !destinationSlot) {
        // A free Item entering the vacated Slot crosses from root placement
        // to the Slot's local space, centred on the original occupant.
        const auto parent=world.find(*origin.slot);
        if (parent==world.end()) return {};
        auto& outgoing=*plan.outgoing;
        outgoing.x=origin.local.x; outgoing.y=origin.local.y;
        outgoing.scale=objects[displacedIndex->second].object.scale/parent->second.scale;
    }
    if (displaced && !origin.slot) {
        // An outside Item vacates its root origin for the displaced occupant.
        auto& outgoing=*plan.outgoing;
        const auto oldWorld=world.find(*displaced);
        if (oldWorld==world.end()) return {};
        // Bake the same Slot projection that showed this occupant before it was displaced.
        auto displayed=oldWorld->second;
        if (plan.selection==*destination) displayed.scale*=destinationSurfaceScale;
        else {
            const auto source=world.find(*destination),surface=world.find(plan.selection);
            if (source==world.end() || surface==world.end()) return {};
            displayed=linkedItemSurfaceDisplay(surface->second,source->second,displayed,destinationSurfaceScale);
        }
        outgoing.rotation=displayed.rotation;
        if (origin.parent) {
            const auto parent=world.find(*origin.parent);
            if (parent==world.end()) return {};
            outgoing.x=origin.local.x; outgoing.y=origin.local.y;
            outgoing.scale=displayed.scale/parent->second.scale;
            outgoing.rotation-=parent->second.rotation;
        } else {
            outgoing.x=origin.world.x; outgoing.y=origin.world.y;
            outgoing.scale=displayed.scale;
            outgoing.position=origin.world.position;
            outgoing.behindDesktopIcons=origin.world.behindDesktopIcons;
            outgoing.monitorId=origin.world.monitorId;
        }
        outgoing.leftClickAllowed=true;outgoing.dragAllowed=true;outgoing.rightClickAllowed=true;
        outgoing.dragEnabled=true;
    }
    if (!validTransform(plan.incoming) || (plan.outgoing && !validTransform(*plan.outgoing))) return {};
    // Only the two Items can change parent in a transfer. Both keep their
    // standalone layer, even when the displaced Item returns to a scene root.
    auto display=newParentDisplayChanges(objects,graph,plan.graph,
        [](const auto& object)->const Object& { return object.object; },
        [](const auto&,const auto&) { return true; });
    if (!display) return {};
    plan.display=std::move(*display);
    return plan;
}
private:
    std::optional<ItemDragState> drag_;
};
}
