#pragma once
#include "scene_layout_system.hpp"
#include "native/domains/rendering/scene_presentation.hpp"
#include "interaction_policy.hpp"
#include "item_surface_presentation.hpp"
#include "image_input_coverage.hpp"
#include "slot_presentation_system.hpp"
#include "core/activation.hpp"
#include "core/hover_session.hpp"
#include <span>
#include <algorithm>
#include <cmath>
#include <iterator>

namespace hud {
// Borrowed exclusions live only for one prepared pointer query. A retained
// presentation is checked directly instead of allocating a temporary ID set.
struct InputExclusionView {
    const std::set<ObjectId>* external{};
    const ScenePresentation* presentation{};
    const std::map<ObjectId,std::size_t>* indices{};
    InputExclusionView(const std::set<ObjectId>* values=nullptr,const ScenePresentation* held=nullptr,
        const std::map<ObjectId,std::size_t>* ids=nullptr):external(values),presentation(held),indices(ids) {}
    explicit operator bool() const { return external || (presentation && indices); }
    bool contains(ObjectId id) const {
        if (external && external->contains(id)) return true;
        if (!presentation || !indices) return false;
        const auto found=indices->find(id);
        return found!=indices->end() && presentation->held(found->second);
    }
    const InputExclusionView* operator->() const { return this; }
};

class InputSystem {
public:
    static const SlotPresentationView& emptySlotPresentation() {
        static const SlotPresentationView empty;
        return empty;
    }
    static bool hasPointerInput(std::span<const SceneObject> objects) {
        return std::any_of(objects.begin(),objects.end(),[](const SceneObject& object) {
            return objectAcceptsPointer(object.object,PointerTarget::Any);
        });
    }
    // Selection can choose a different target while the original input surface
    // and raw leaf identity remain available to capture and gesture adapters.
    struct PresentedHit {
        std::size_t target{},owner{},physical{target};
        bool throughTransparent{};
        std::size_t bodySource{physical};
    };
    static bool editInputBlocked(const PresentedHit& hit,std::span<const SceneObject> objects) {
        return objects[hit.physical].object.blockEditInput || objects[hit.bodySource].object.blockEditInput;
    }
    struct SlotGroupHoverOwner { std::size_t slot{},group{}; };
    // Bounds also admits the slot group's right-click grid for window hit testing.
    enum class PointCoverage { Body, EditorBounds, Bounds, ItemDrop };

    static constexpr PointCoverage pointCoverageFor(InteractionMode mode,PointCoverage requested) {
        if (requested==PointCoverage::Body && mode!=InteractionMode::Normal) return PointCoverage::EditorBounds;
        return requested;
    }

    static std::optional<SlotGroupHoverOwner> slotGroupHoverOwner(std::span<const SceneObject> objects,
        const ObjectGraph& graph,SceneLayoutSystem& cache,const ScenePresentation& presentation,
        std::optional<ObjectId> hovered,InputExclusionView ignored=nullptr) {
        if (!hovered) return {};
        const auto& hierarchy=cache.hierarchy(objects,graph);
        const auto found=hierarchy.indices.find(*hovered);
        if (found==hierarchy.indices.end()) return {};
        const auto slot=found->second,parent=hierarchy.parents[slot];
        if (!hoverLayoutGroupForCell(objects,slot,parent) ||
            !cache.active(parent) || !presentation.inputEnabled(parent) || !presentation.present(parent) ||
            presentation.opacity(parent)<=0 || (ignored && ignored->contains(objects[parent].id)) ||
            !captureAllowed({slot,slot},objects,graph,cache,presentation,ignored) ||
            !graphInputAllowed(objects,graph,hierarchy.indices,*hovered,PointerTarget::Hover)) return {};
        return SlotGroupHoverOwner{slot,parent};
    }

    // One connected run of eligible cells owns the hover bridge. Missing,
    // inactive and hover-disabled cells split it; foreign surfaces still use
    // the normal painter-order hit selector before this fallback is reached.
    static std::optional<Geometry> slotGroupHoverGeometry(std::span<const SceneObject> objects,
        const ObjectGraph& graph,SceneLayoutSystem& cache,const ScenePresentation& presentation,
        const Screen& screen,const TransformMap* animatedWorld,const SlotGroupHoverOwner& owner,
        bool conservative=false,InputExclusionView ignored=nullptr) {
        if (owner.slot>=objects.size() || owner.group>=objects.size()) return {};
        const auto& hierarchy=cache.hierarchy(objects,graph);
        const auto* group=objects[owner.group].slotGroup();
        if (!group || !objectGroupHoverLayoutEnabled(*group)) return {};
        const auto current=std::find_if(group->cells.begin(),group->cells.end(),[&](const auto& cell) {
            return cell.second==objects[owner.slot].id;
        });
        if (current==group->cells.end()) return {};
        const auto steadyWorld=animatedWorld?std::shared_ptr<const TransformMap>{}:cache.activeWorld(objects,graph);
        const auto* world=animatedWorld?animatedWorld:steadyWorld.get();
        if (!world || !world->contains(objects[owner.group].id) || !world->contains(objects[owner.slot].id)) return {};
        const auto reference=presentation.inputTransform(owner.group,world->at(objects[owner.group].id));
        const auto focusSurface=sceneSurface(world->at(objects[owner.slot].id));
        const auto eligible=[&](const auto& cell)->std::optional<std::size_t> {
            const auto found=hierarchy.indices.find(cell.second);
            if (found==hierarchy.indices.end()) return {};
            const auto index=found->second;
            if (hierarchy.parents[index]!=owner.group || (!group->usesGridHoverLayout() && (!objects[index].slot() ||
                !objects[index].componentEnabled(ComponentType::Slot))) || !world->contains(cell.second) ||
                !captureAllowed({index,index},objects,graph,cache,presentation,ignored) ||
                !graphInputAllowed(objects,graph,hierarchy.indices,cell.second,PointerTarget::Hover)) return {};
            const auto& pose=world->at(cell.second);
            if (pose.monitorId!=reference.monitorId || sceneSurface(pose)!=focusSurface) return {};
            return index;
        };
        if (!eligible(*current)) return {};
        std::optional<BoundsRect> bounds;
        const auto include=[&](std::size_t index,const Object& display) {
            const auto center=unrotateScenePoint({display.x-reference.x,display.y-reference.y},reference.rotation);
            const auto angle=std::remainder(display.rotation-reference.rotation,360.0)*3.14159265358979323846/180.0;
            const auto cosine=std::abs(std::cos(angle)),sine=std::abs(std::sin(angle));
            const auto halfWidth=objects[index].object.width*display.scale/2;
            const auto halfHeight=objects[index].object.height*display.scale/2;
            const auto dx=cosine*halfWidth+sine*halfHeight,dy=sine*halfWidth+cosine*halfHeight;
            bounds=unionBounds(bounds,BoundsRect{center.x-dx,center.y-dy,center.x+dx,center.y+dy});
        };
        const auto includeMember=[&](std::size_t index) {
            const auto& base=world->at(objects[index].id);
            include(index,presentation.inputTransform(index,base));
            if (conservative) {
                include(index,presentation.inputTargetTransform(index,base));
                include(index,presentation.inputControlTransform(index,base));
                const auto sweep=presentation.animationCoverage(index,base,true);
                auto covering=base;covering.x=sweep.center.x;covering.y=sweep.center.y;
                covering.scale=1;covering.rotation=reference.rotation;
                // The conservative proxy reserves the entire arc. The actual
                // gap and object hover decision still use the current pose.
                const auto center=unrotateScenePoint({covering.x-reference.x,covering.y-reference.y},reference.rotation);
                bounds=unionBounds(bounds,BoundsRect{center.x-sweep.radius,center.y-sweep.radius,
                    center.x+sweep.radius,center.y+sweep.radius});
            }
        };
        if (group->usesGridHoverLayout() && group->countY>1) {
            std::set<SlotGridCell> visited{current->first};
            std::vector<SlotGridCell> connected{current->first};
            for (std::size_t at=0;at<connected.size();++at) {
                const auto coordinate=connected[at];
                const auto extend=[&](SlotGridCell neighbor) {
                    if (!visited.insert(neighbor).second) return;
                    if (const auto found=group->cells.find(neighbor);found!=group->cells.end() && eligible(*found))
                        connected.push_back(neighbor);
                };
                if (coordinate.x>0) extend({coordinate.x-1,coordinate.y});
                if (coordinate.x<group->countX-1) extend({coordinate.x+1,coordinate.y});
                if (coordinate.y>0) extend({coordinate.x,coordinate.y-1});
                if (coordinate.y<group->countY-1) extend({coordinate.x,coordinate.y+1});
            }
            if (connected.size()==1) return {};
            for (const auto& coordinate:connected) includeMember(hierarchy.indices.at(group->cells.at(coordinate)));
        } else {
            auto first=current,last=current;
            while (first!=group->cells.begin()) {
                const auto previous=std::prev(first);
                if (previous->first.x+1!=first->first.x || !eligible(*previous)) break;
                first=previous;
            }
            while (std::next(last)!=group->cells.end()) {
                const auto next=std::next(last);
                if (last->first.x+1!=next->first.x || !eligible(*next)) break;
                last=next;
            }
            if (first==last) return {};
            for (auto cell=first;;++cell) {
                includeMember(hierarchy.indices.at(cell->second));
                if (cell==last) break;
            }
        }
        if (!bounds) return {};
        auto bridge=reference;
        const auto center=rotateScenePoint({(bounds->left+bounds->right)/2,(bounds->top+bounds->bottom)/2},reference.rotation);
        bridge.x+=center.x;bridge.y+=center.y;bridge.scale=1;
        return geometry(bridge,bounds->width(),bounds->height(),screen);
    }


    // Every rendered leaf has one explicit receiver. The cache maps only
    // enabled InputGroup components; ordinary parents are never receivers.
    static PresentedHit surfaceHit(std::size_t physical,const SceneHierarchy& hierarchy) {
        const auto owner=physical<hierarchy.interactionOwners.size()?hierarchy.interactionOwners[physical]:physical;
        return {owner,owner,physical};
    }
    static bool hasPaintSurface(const SceneObject& object) {
        return (object.basic.image && object.componentEnabled(ComponentType::Image)) ||
            (object.basic.rectangle && object.componentEnabled(ComponentType::Rectangle)) ||
            (object.basic.text && object.componentEnabled(ComponentType::Text)) ||
            (object.basic.outline && object.componentEnabled(ComponentType::Outline) && object.basic.outline->enabled);
    }
    static bool hasSlotGroupRightClickSurface(std::span<const SceneObject> objects,const SceneHierarchy& hierarchy,
        std::size_t index) {
        const auto& object=objects[index];
        const auto* group=object.slotGroup();
        if (!group || !object.componentEnabled(ComponentType::ObjectGroup) || !group->templateId || group->cells.empty() ||
            !objectAcceptsPointer(object.object,PointerTarget::RightClick) || hierarchy.interactionOwners[index]!=index)
            return false;
        // The grid contributes right-click coverage. Its cells still compete
        // for each point through the same paint-order walk.
        return group->hasAuthoredCells() || std::all_of(group->cells.begin(),group->cells.end(),[&](const auto& cell) {
            const auto member=hierarchy.indices.find(cell.second);
            if (member==hierarchy.indices.end() || hierarchy.parents[member->second]!=index) return false;
            return objects[member->second].slot()!=nullptr;
        });
    }
    static bool hitAllowed(const PresentedHit& hit,std::span<const SceneObject> objects,
        const ObjectGraph& graph,const std::map<ObjectId,std::size_t>& indices,PointerTarget purpose=PointerTarget::Any) {
        if (hit.target>=objects.size() || hit.owner>=objects.size()) return false;
        const auto& owner=objects[hit.owner];
        return objectAcceptsPointer(owner.object,purpose) || (purpose==PointerTarget::Drag &&
            objectAcceptsPointer(owner.object,PointerTarget::LeftClick) &&
            publicObjectGroupInputOwner(objects,graph,indices,owner.id).has_value());
    }
    static bool hitBlocksPointer(const PresentedHit& hit,std::span<const SceneObject> objects,
        const ObjectGraph& graph,const std::map<ObjectId,std::size_t>& indices,PointerTarget purpose) {
        // Hover subscription does not make an otherwise interactive surface
        // transparent. Drag belongs to the same front left-click receiver.
        const auto admission=purpose==PointerTarget::Drag?PointerTarget::LeftClick:
            purpose==PointerTarget::Hover?PointerTarget::Any:purpose;
        return hitAllowed(hit,objects,graph,indices,admission);
    }

private:
    static bool routePublicObjectGroupRightClick(PresentedHit& hit,std::span<const SceneObject> objects,
        const ObjectGraph& graph,const SceneHierarchy& hierarchy) {
        const auto group=publicObjectGroupSelectionOwner(objects,graph,hierarchy.indices,objects[hit.physical].id);
        if (!group) return false;
        hit.target=hit.owner=hierarchy.indices.at(*group);
        return true;
    }

    struct PresentedSurface {
        std::size_t source;
        const std::optional<Geometry>* steadyBody;
        const Object* pose{};
        double itemScale{1};
        bool itemProjection{};
        double linkedScale{};
        bool slotGroupRightClick{};
        ObjectId linkedPresentation{};
    };

    static bool surfaceCoversPoint(const PresentedSurface& surface,const Geometry& covering,
        std::span<const SceneObject> objects,const ObjectGraph& graph,SceneLayoutSystem& cache,
        const Screen& screen,Point point) {
        if (surface.slotGroupRightClick) return true;
        const auto& object=objects[surface.source];
        if ((object.slot() && object.componentEnabled(ComponentType::Slot)) ||
            (object.basic.text && object.componentEnabled(ComponentType::Text))) return true;

        std::optional<Geometry> displayed;
        const auto* body=*surface.steadyBody?&**surface.steadyBody:nullptr;
        if (surface.pose) {
            if (&cache.inputGeometry(surface.source)==surface.steadyBody) body=&covering;
            else {
                displayed=objectGeometry(object,*surface.pose,screen);
                body=displayed?&*displayed:nullptr;
            }
        }
        if (object.basic.rectangle && object.componentEnabled(ComponentType::Rectangle) &&
            object.basic.rectangle->opacity>0 &&
            body && (body==&covering || containsGeometry(*body,point,screen))) return true;
        if (!object.basic.image || !object.componentEnabled(ComponentType::Image)) return false;
        if (!object.object.transparentClickThrough) return true;

        const auto& component=*object.basic.image;
        if (component.scale==0) return false;
        const auto* image=component.image.get();
        if (!image || isMissingResourceImage(*image)) return true;
        const auto raster=cache.imageInputRaster(surface.linkedPresentation?surface.linkedPresentation:object.id,
            surface.linkedPresentation!=0,image);
        if (raster) image=raster.get();
        const auto pixels=imageBodyPixels(*image);
        const auto imageFit=objectImageFit(object);
        if (!pixels && imageFit==ImageFit::Stretch) return true;
        const bool standalonePixels=image->atlas.empty();
        const bool nineSlice=standalonePixels && component.nineSlice.enabled;
        const auto grid=standalonePixels && !surface.itemProjection && (component.pixelGrid==16 || component.pixelGrid==64)?
            component.pixelGrid:0u;
        if (grid && object.custom.clock && object.componentEnabled(ComponentType::Clock)) return true;

        const bool separateImageBox=imageFit==ImageFit::Contain || imageVisualTransformed(component);
        const auto* pose=surface.pose;
        if (!pose && (separateImageBox || nineSlice)) {
            pose=cache.preparedDisplayPose(object.id);
            if (!pose) return true;
        }
        if (pose && separateImageBox) {
            displayed=imageVisualGeometry(object,*pose,screen,surface.itemScale,{},imageFit);
            body=displayed?&*displayed:nullptr;
        }
        // Animated frames retain a stable hit surface as they advance. The
        // letterbox around that surface belongs only to the logical object.
        if (!pixels) return body && containsGeometry(*body,point,screen);
        double borderScale=1;
        if (nineSlice && pose) {
            const auto* logical=cache.preparedDisplayPose(object.id);
            if (!logical) return true;
            const auto scale=surface.linkedScale>0?surface.linkedScale:logical->scale*surface.itemScale;
            borderScale=scale*screen.forMonitor(pose->monitorId).layoutFactor()*component.scale;
        }
        if (body && imageBodyCoversPoint(component,*image,*pixels,*body,screen,point,borderScale,grid)) return true;

        // Indicator bars can replace or crop a source at runtime. Only check
        // these existing bindings when a static point sample would pass through.
        for (const auto index:cache.indicatorBarIndices(objects,graph)) {
            const auto& bar=objects[index];
            if (!bar.custom.indicatorBar || !bar.componentEnabled(ComponentType::IndicatorBar)) continue;
            if (std::any_of(bar.custom.indicatorBar->cells.begin(),bar.custom.indicatorBar->cells.end(),
                [&](const auto& cell) { return cell.filledImageId==object.id; })) return true;
        }
        return false;
    }

    // The domain adapter below emits output surfaces in reverse painter order.
    // Owned/linked content supplies displayed geometry and identity; choosing
    // the receiver is exclusively the generic InputGroup cache's decision.
    template<class Visitor> static bool visitPresentedSurfaces(std::span<const SceneObject> objects,
        const ObjectGraph& graph,SceneLayoutSystem& cache,const ScenePresentation& presentation,
        const Screen& screen,const TransformMap* animatedWorld,InputExclusionView ignored,
        const SlotPresentationView& slotPresentation,bool preferPresentedItem,bool strictCovering,Visitor&& visitor,
        bool preserveIdentity=false,const Point* queryPoint=nullptr,bool includeEmptyDropSlots=false,
        bool includeSlotGroupRightClick=false) {
        (void)preferPresentedItem;(void)strictCovering;(void)preserveIdentity;
        const bool animated=presentation.usesTransforms();
        if ((animated || !slotPresentation.empty()) && !animatedWorld) return false;
        const auto& steadyOrder=cache.renderOrder(objects,graph,screen);
        const auto order=animated?presentation.ordered():std::span<const std::size_t>(steadyOrder);
        const auto& bodies=cache.geometries(objects,graph,screen);
        const auto& hierarchy=cache.hierarchy(objects,graph);
        const bool noSlotProjection=slotPresentation.empty();
        const auto eligible=[&](std::size_t index) {
            return index<objects.size() && cache.active(index) && presentation.inputEnabled(index) &&
                presentation.present(index) && presentation.opacity(index)>0 &&
                cache.hoverDirectInputVisible(objects[index].id) && !(ignored && ignored->contains(objects[index].id));
        };
        for (auto it=order.rbegin();it!=order.rend();++it) {
            const auto index=*it;
            // A moving subtree does not invalidate the prepared boxes of unrelated surfaces.
            // Keep projected Items, aliases and dynamically sized bodies on the full path.
            if (queryPoint && index<objects.size() &&
                (noSlotProjection || (!objects[index].slot() && !objects[index].item())) &&
                (!animated || (presentation.usesBaseInput(index) &&
                    cache.usesPreparedInputGeometry(objects[index],animatedWorld)))) {
                const auto& projected=cache.inputGeometry(index);
                if (!projected || queryPoint->x<projected->window.left || queryPoint->x>=projected->window.right ||
                    queryPoint->y<projected->window.top || queryPoint->y>=projected->window.bottom) continue;
            }
            if (!eligible(index)) continue;
            // Owned Items follow the shared scene paint order. Linked aliases
            // are visited as a foreground part of the displayed Slot.
            const auto& object=objects[index];
            const auto owningSlot=object.item()?activeItemSlot(objects,graph,hierarchy.indices,object.id):std::nullopt;
            if (owningSlot && slotPresentation.sourceSlot(*owningSlot)) continue;
            const bool slot=object.slot() && object.componentEnabled(ComponentType::Slot);
            const auto alias=slot?slotPresentation.sourceSlot(object.id):std::nullopt;
            const auto linkedItem=alias?activeSlotItem(objects,graph,hierarchy.indices,*alias):std::nullopt;
            if (linkedItem) {
                const auto source=hierarchy.indices.find(*linkedItem);
                if (source!=hierarchy.indices.end() && eligible(source->second) && itemHasOutputContent(objects[source->second])) {
                    auto hit=surfaceHit(index,hierarchy);
                    hit.bodySource=source->second;
                    if ((hit.owner==index || eligible(hit.owner)) && animatedWorld && animatedWorld->contains(object.id) &&
                        animatedWorld->contains(*alias) && animatedWorld->contains(*linkedItem)) {
                        const auto& sourceObject=objects[source->second];
                        const auto& destination=animatedWorld->at(object.id);
                        const auto& sourceSlot=animatedWorld->at(*alias);
                        const auto& sourceItem=animatedWorld->at(*linkedItem);
                        const auto factor=slotPresentation.itemScale(object.id);
                        const auto display=linkedItemSurfaceDisplay(presentation.inputTransform(index,destination),sourceSlot,
                            presentation.inputLocalTransform(source->second,sourceItem),factor);
                        const auto linkedScale=sourceObject.basic.image && sourceObject.basic.image->nineSlice.enabled?
                            destination.scale*(sourceItem.scale/sourceSlot.scale)*factor:0;
                        if (const auto content=cache.inputGeometry(source->second,sourceObject,display,screen);
                            content && visitor(hit,*content,PresentedSurface{source->second,&bodies[source->second],&display,
                                factor,true,linkedScale,false,object.id})) return true;
                    }
                }
            }
            // An empty Slot has a drop area even when neither its body nor an
            // Item paints it. Keep that area in the same front-to-back walk.
            const bool paints=hasPaintSurface(object);
            const bool slotGroupRightClick=includeSlotGroupRightClick && hasSlotGroupRightClickSurface(objects,hierarchy,index);
            if (!paints && !slotGroupRightClick && (!includeEmptyDropSlots || !slot ||
                !itemTransferInputAllowed(objects,graph,hierarchy.indices,object.id) ||
                (alias?linkedItem:activeSlotItem(objects,graph,hierarchy.indices,object.id)))) continue;
            if (owningSlot && !itemHasOutputContent(object)) continue;
            const auto hit=surfaceHit(index,hierarchy);
            if (hit.owner!=index && (!paints || !eligible(hit.owner))) continue;
            const auto factor=owningSlot?slotPresentation.itemScale(*owningSlot):1.0;
            if (animated || factor!=1.0) {
                if (!animatedWorld || !animatedWorld->contains(objects[index].id)) continue;
                auto display=presentation.inputTransform(index,animatedWorld->at(objects[index].id));
                display.scale*=factor;
                if (const auto g=cache.inputGeometry(index,objects[index],display,screen);
                    g && visitor(hit,*g,PresentedSurface{index,&bodies[index],&display,factor,bool(owningSlot),0,slotGroupRightClick})) return true;
            } else if (const auto& g=cache.inputGeometry(index);g && visitor(hit,*g,
                PresentedSurface{index,&bodies[index],nullptr,1,bool(owningSlot),0,slotGroupRightClick})) return true;
        }
        return false;
    }

public:
    template<class Visitor> static bool visitPresentedTargets(std::span<const SceneObject> objects,
        const ObjectGraph& graph,SceneLayoutSystem& cache,const ScenePresentation& presentation,
        const Screen& screen,const TransformMap* animatedWorld,InputExclusionView ignored,
        const SlotPresentationView& slotPresentation,bool preferPresentedItem,bool strictCovering,Visitor&& visitor,
        bool preserveIdentity=false) {
        return visitPresentedSurfaces(objects,graph,cache,presentation,screen,animatedWorld,ignored,
            slotPresentation,preferPresentedItem,strictCovering,
            [&](PresentedHit hit,const Geometry& geometry,const PresentedSurface&) {
                return visitor(hit,geometry);
            },preserveIdentity);
    }

    struct AcceptPresentedHit { bool operator()(const PresentedHit&) const { return true; } };

    template<class Allowed=AcceptPresentedHit> static bool captureAllowed(const PresentedHit& candidate,
        std::span<const SceneObject> objects,const ObjectGraph& graph,SceneLayoutSystem& cache,
        const ScenePresentation& presentation,InputExclusionView ignored=nullptr,Allowed allowed={},
        const PointerSelectionContext* selection=nullptr) {
        (void)selection;
        if (candidate.target>=objects.size() || candidate.owner>=objects.size() || candidate.physical>=objects.size()) return false;
        const auto& hierarchy=cache.hierarchy(objects,graph);
        const auto eligible=[&](std::size_t index) {
            return cache.active(index) && presentation.inputEnabled(index) && presentation.present(index) &&
                presentation.opacity(index)>0 && cache.hoverDirectInputVisible(objects[index].id) &&
                !(ignored && ignored->contains(objects[index].id));
        };
        return eligible(candidate.physical) && eligible(candidate.owner) &&
            hitAllowed(candidate,objects,graph,hierarchy.indices) && allowed(candidate);
    }

    template<class Allowed=AcceptPresentedHit> static bool capturesPresentedPoint(std::span<const SceneObject> objects,
        const ObjectGraph& graph,SceneLayoutSystem& cache,const ScenePresentation& presentation,
        const Screen& screen,const TransformMap* animatedWorld,Point point,
        InputExclusionView ignored=nullptr,const SlotPresentationView& slotPresentation=emptySlotPresentation(),Allowed allowed={},
        std::optional<ObjectId> continuitySlot={},const PointerSelectionContext* selection=nullptr,
        PointCoverage coverage=PointCoverage::Body) {
        (void)selection;
        const auto& hierarchy=cache.hierarchy(objects,graph);
        bool throughTransparent=false;
        const bool captured=visitPresentedSurfaces(objects,graph,cache,presentation,screen,animatedWorld,ignored,slotPresentation,
            false,true,[&](PresentedHit candidate,const Geometry& covering,const PresentedSurface& surface) {
                if (!containsGeometry(covering,point,screen) || !hitAllowed(candidate,objects,graph,hierarchy.indices)) return false;
                if (coverage==PointCoverage::Body && !surfaceCoversPoint(surface,covering,objects,graph,cache,screen,point)) {
                    throughTransparent=true;
                    return false;
                }
                candidate.throughTransparent=throughTransparent;
                return allowed(candidate);
            },false,&point,false,coverage==PointCoverage::Bounds);
        if (captured || !continuitySlot) return captured;
        const auto continuation=slotGroupHoverOwner(objects,graph,cache,presentation,continuitySlot,ignored);
        if (!continuation) return false;
        const auto bridge=slotGroupHoverGeometry(objects,graph,cache,presentation,screen,animatedWorld,*continuation,false,ignored);
        auto candidate=surfaceHit(continuation->slot,hierarchy);
        candidate.throughTransparent=throughTransparent;
        return bridge && containsGeometry(*bridge,point,screen) &&
            captureAllowed(candidate,objects,graph,cache,presentation,ignored,allowed);
    }

    template<class Allowed=AcceptPresentedHit> static std::optional<PresentedHit> hitPresentedTarget(std::span<const SceneObject> objects,
        const ObjectGraph& graph,SceneLayoutSystem& cache,const ScenePresentation& presentation,
        const Screen& screen,const TransformMap* animatedWorld,Point point,PointerTarget purpose,
        InputExclusionView ignored=nullptr,
        const SlotPresentationView& slotPresentation=emptySlotPresentation(),bool preferPresentedItem=false,bool strictCovering=false,
        Allowed allowed={},std::optional<ObjectId> continuitySlot={},const std::set<ObjectId>* preferredRightClickTargets=nullptr,
        const PointerSelectionContext* selection=nullptr,PointCoverage coverage=PointCoverage::Body) {
        (void)preferredRightClickTargets;
        const auto& hierarchy=cache.hierarchy(objects,graph);
        std::optional<PresentedHit> result;
        bool consumed=false,throughTransparent=false;
        // Resolve the front input surface before checking effect delivery.
        visitPresentedSurfaces(objects,graph,cache,presentation,screen,animatedWorld,ignored,slotPresentation,
            preferPresentedItem,strictCovering,[&](PresentedHit candidate,const Geometry& covering,const PresentedSurface& surface) {
                if (!containsGeometry(covering,point,screen)) return false;
                if (purpose==PointerTarget::RightClick && routePublicObjectGroupRightClick(candidate,objects,graph,hierarchy) &&
                    !captureAllowed(candidate,objects,graph,cache,presentation,ignored)) return false;
                const auto& physical=objects[candidate.physical];
                const bool leftGesture=purpose==PointerTarget::LeftClick || purpose==PointerTarget::Drag;
                const auto directSlot=selection && leftGesture && selectsDirectSlotItem(physical)?
                    activeItemSlot(objects,graph,hierarchy.indices,physical.id):std::nullopt;
                if (!hitBlocksPointer(candidate,objects,graph,hierarchy.indices,purpose)) {
                    if (!directSlot || candidate.owner!=candidate.physical ||
                        (physical.basic.inputGroup && physical.componentEnabled(ComponentType::InputGroup))) return false;
                    const auto slotReceiver=surfaceHit(hierarchy.indices.at(*directSlot),hierarchy);
                    if (!hitBlocksPointer(slotReceiver,objects,graph,hierarchy.indices,purpose) ||
                        !captureAllowed(slotReceiver,objects,graph,cache,presentation,ignored)) return false;
                }
                // A direct Item can borrow the Slot's left-click permission.
                // Its front surface still occludes drag without borrowing movement.
                const bool directSelection=directSlot && purpose==PointerTarget::LeftClick;
                if (directSelection) candidate.target=candidate.physical;
                // Any is the rectangular foreground query used by Item drops.
                if (purpose!=PointerTarget::Any && coverage==PointCoverage::Body &&
                    !surfaceCoversPoint(surface,covering,objects,graph,cache,screen,point)) {
                    throughTransparent=true;
                    return false;
                }
                consumed=true;
                candidate.throughTransparent=throughTransparent;
                if ((directSelection || hitAllowed(candidate,objects,graph,hierarchy.indices,purpose)) && allowed(candidate))
                    result=candidate;
                return true;
            },false,&point,purpose==PointerTarget::Any && coverage==PointCoverage::ItemDrop,purpose==PointerTarget::RightClick);
        if (consumed || purpose!=PointerTarget::Hover || !continuitySlot) return result;
        // The row effect may continue hover through its current connected gap.
        // This adapter never supplies a click, selection or drag target.
        const auto continuation=slotGroupHoverOwner(objects,graph,cache,presentation,continuitySlot,ignored);
        if (continuation) {
            auto candidate=surfaceHit(continuation->slot,hierarchy);
            candidate.throughTransparent=throughTransparent;
            if (hitAllowed(candidate,objects,graph,hierarchy.indices,PointerTarget::Hover) && allowed(candidate))
                if (const auto bridge=slotGroupHoverGeometry(objects,graph,cache,presentation,screen,animatedWorld,*continuation,false,ignored);
                    bridge && containsGeometry(*bridge,point,screen)) return candidate;
        }
        return {};
    }

    static std::optional<PresentedHit> hitItemDropForeground(std::span<const SceneObject> objects,
        const ObjectGraph& graph,SceneLayoutSystem& cache,const ScenePresentation& presentation,
        const Screen& screen,const TransformMap* world,Point point,InputExclusionView ignored,
        const SlotPresentationView& slots) {
        return hitPresentedTarget(objects,graph,cache,presentation,screen,world,point,PointerTarget::Any,
            ignored,slots,false,false,AcceptPresentedHit{},std::nullopt,nullptr,nullptr,PointCoverage::ItemDrop);
    }

    // Compatibility entry point: the shared paint-order policy also governs
    // editor and drop queries, regardless of the former selection anchor.
    template<class Allowed> static std::optional<PresentedHit> hitHierarchyPresentedTarget(
        std::span<const SceneObject> objects,const ObjectGraph& graph,SceneLayoutSystem& cache,
        const ScenePresentation& presentation,const Screen& screen,const TransformMap* animatedWorld,Point point,
        PointerTarget purpose,InputExclusionView ignored,const SlotPresentationView& slotPresentation,
        const PointerSelectionContext& selection,const std::set<ObjectId>* preferredRightClickTargets,Allowed&& allowed) {
        return hitPresentedTarget(objects,graph,cache,presentation,screen,animatedWorld,point,purpose,
            ignored,slotPresentation,false,false,std::forward<Allowed>(allowed),std::nullopt,preferredRightClickTargets,&selection);
    }
    static std::optional<std::size_t> hitPresentedScene(std::span<const SceneObject> objects,
        const ObjectGraph& graph,SceneLayoutSystem& cache,const ScenePresentation& presentation,
        const Screen& screen,const TransformMap* animatedWorld,Point point,PointerTarget purpose,
        InputExclusionView ignored=nullptr,
        const SlotPresentationView& slotPresentation=emptySlotPresentation(),bool preferPresentedItem=false,bool strictCovering=false) {
        const auto hit=hitPresentedTarget(objects,graph,cache,presentation,screen,animatedWorld,point,purpose,
            ignored,slotPresentation,preferPresentedItem,strictCovering);
        return hit?std::optional(hit->target):std::nullopt;
    }
    bool dragActive() const { return drag_.active(); }
    bool dragMoved() const { return drag_.moved(); }
    bool actualDrag() const { return dragActive() && dragMoved(); }
    void beginAuthorizedDrag(Object object,Point pointer,Screen screen,double width,double height,
        bool allowMonitorTransfer=true) {
        drag_.begin(std::move(object),pointer,std::move(screen),width,height,allowMonitorTransfer);
    }
    Object moveDrag(Point pointer) { return drag_.move(pointer); }
    Object commitDrag() { return drag_.commit(); }
    Object cancelDrag() { return drag_.cancel(); }

    bool clickActive() const { return click_.active(); }
    void beginClick(ObjectId id) { click_.begin(id); }
    bool clickMatches(std::optional<ObjectId> hit) const { return click_.matches(hit); }
    std::optional<ObjectId> releaseClick(std::optional<ObjectId> hit={}) { return click_.release(hit); }
    void cancelClick() { click_.cancel(); }

    std::optional<ObjectId> hoveredObject() const { return hover_.current(); }
    template<class Sink> void updateHover(std::optional<ObjectId> hit,Sink&& sink) {
        hover_.update(hit,std::forward<Sink>(sink));
    }
    void forgetHover(ObjectId id) { hover_.forget(id); }
    template<class Sink> bool forgetHover(ObjectId id,Sink&& sink) {
        return hover_.forget(id,std::forward<Sink>(sink));
    }
    void clearHover() { hover_.reset(); }
    template<class Sink> bool clearNormalHover(HoverClearReason reason,Sink&& sink) {
        return hover_.clear(reason,std::forward<Sink>(sink));
    }
    const std::optional<Point>& hoverPoint() const { return hover_.point(); }
    void setHoverPoint(Point point) { hover_.setPoint(point); }
    void clearHoverPoint() { hover_.clearPoint(); }
    bool contextMenuOpen() const { return hover_.contextMenuOpen(); }
    bool contextMenuPreservesHover() const { return hover_.contextMenuPreservesHover(); }
    void cancelContextMenuHover() { hover_.cancelContextMenuHover(); }
    void setContextMenuOpen(bool value,bool preserveHover=false) {
        hover_.setContextMenuOpen(value,preserveHover);
    }
    void requestHoverResume(bool withoutPreservedHover=false) { hover_.requestResume(withoutPreservedHover); }
    void requestHoverRecheck() { hover_.requestRecheck(); }
    bool hoverResumePending() const { return hover_.resumePending(); }
    std::optional<HoverResume> beginHoverResume() { return hover_.beginResume(); }

    static std::optional<std::size_t> hitScene(std::span<const SceneObject> objects,const ObjectGraph& graph,
        const Screen& screen,Point point,PointerTarget purpose,SceneLayoutSystem* cache=nullptr,InputExclusionView ignored=nullptr) {
        if (!hasPointerInput(objects)) return {};
        SceneLayoutSystem local;auto& layout=cache?*cache:local;
        const auto slots=layout.slotPresentation(objects,graph);
        const auto world=layout.displayedWorld(objects,graph,screen);
        if (!world) return {};
        const auto& order=layout.renderOrder(objects,graph,screen);
        const auto& bodies=layout.geometries(objects,graph,screen);
        const auto& hierarchy=layout.hierarchy(objects,graph);
        const auto eligible=[&](std::size_t index) {
            return index<objects.size() && layout.active(index) && layout.hoverDirectInputVisible(objects[index].id) &&
                !(ignored && ignored->contains(objects[index].id));
        };
        std::optional<std::size_t> result;
        const auto pick=[&](std::size_t physical,const Geometry& covering,const PresentedSurface& surface) {
            auto candidate=surfaceHit(physical,hierarchy);
            if (purpose==PointerTarget::RightClick) routePublicObjectGroupRightClick(candidate,objects,graph,hierarchy);
            if (!eligible(candidate.owner) || !containsGeometry(covering,point,screen) ||
                !hitBlocksPointer(candidate,objects,graph,hierarchy.indices,purpose)) return false;
            if (purpose!=PointerTarget::Any && !surfaceCoversPoint(surface,covering,objects,graph,layout,screen,point)) return false;
            if (hitAllowed(candidate,objects,graph,hierarchy.indices,purpose)) result=candidate.target;
            return true;
        };
        for (auto it=order.rbegin();it!=order.rend();++it) {
            const auto index=*it;
            if (!eligible(index)) continue;
            const auto owningSlot=activeItemSlot(objects,graph,hierarchy.indices,objects[index].id);
            if (owningSlot && slots->sourceSlot(*owningSlot)) continue;
            if (objects[index].slot() && objects[index].componentEnabled(ComponentType::Slot)) {
                if (const auto alias=slots->sourceSlot(objects[index].id)) {
                    if (const auto item=activeSlotItem(objects,graph,hierarchy.indices,*alias)) {
                        const auto source=hierarchy.indices.find(*item);
                        if (source!=hierarchy.indices.end() && eligible(source->second) && itemHasOutputContent(objects[source->second])) {
                            const auto factor=slots->itemScale(objects[index].id);
                            const auto display=linkedItemSurfaceDisplay(world->at(objects[index].id),world->at(*alias),world->at(*item),factor);
                            if (const auto g=layout.inputGeometry(source->second,objects[source->second],display,screen);
                                g && pick(index,*g,{source->second,&bodies[source->second],&display,factor,true,display.scale})) return result;
                        }
                    }
                }
            }
            const bool slotGroupRightClick=purpose==PointerTarget::RightClick && hasSlotGroupRightClickSurface(objects,hierarchy,index);
            if ((!hasPaintSurface(objects[index]) && !slotGroupRightClick) ||
                (owningSlot && !itemHasOutputContent(objects[index]))) continue;
            const auto factor=owningSlot?slots->itemScale(*owningSlot):1.0;
            if (factor!=1.0) {
                auto display=world->at(objects[index].id);display.scale*=factor;
                if (const auto covering=layout.inputGeometry(index,objects[index],display,screen);
                    covering && pick(index,*covering,{index,&bodies[index],&display,factor,bool(owningSlot),0,slotGroupRightClick})) return result;
            } else if (const auto& covering=layout.inputGeometry(index);covering && pick(index,*covering,
                {index,&bodies[index],nullptr,1,bool(owningSlot),0,slotGroupRightClick})) return result;
        }
        return {};
    }
private:
    DragGesture drag_;
    ClickGesture click_;
    HoverSession hover_;
};
}
