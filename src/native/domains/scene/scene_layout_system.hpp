#pragma once
#include "native/slot_highlights.hpp"
#include "slot_group_scene.hpp"
#include "core/bounds.hpp"
#include "object_group_geometry.hpp"
#include "core/scene.hpp"
#include "core/object_sorting.hpp"
#include "core/pointer_input.hpp"
#include "native/domains/rendering/text_scene.hpp"
#include "native/domains/rendering/image_visual_transform.hpp"
#include "interaction_policy.hpp"
#include "item_surface_presentation.hpp"
#include "native/domains/rendering/hover_text_geometry.hpp"
#include "native/domains/rendering/hover_feedback_geometry.hpp"
#include "detail_scene_paint.hpp"
#include "slot_presentation_system.hpp"
#include "slot_item_order.hpp"
#include <array>
#include <cmath>
#include <iterator>
#include <numeric>
#include <span>
#include <tuple>
#include <utility>

namespace hud {
inline std::vector<std::size_t> sceneOrder(std::span<const SceneObject> objects,bool byPosition=true,const TransformMap* world=nullptr) {
    std::vector<std::size_t> order(objects.size()); std::iota(order.begin(),order.end(),0);
    std::stable_sort(order.begin(),order.end(),[&](auto a,auto b) {
        const auto& x=world?world->at(objects[a].id):objects[a].object;
        const auto& y=world?world->at(objects[b].id):objects[b].object;
        if (byPosition && presentationPriority(x)!=presentationPriority(y)) return presentationPriority(x)<presentationPriority(y);
        return sortingLess(x,y);
    });
    return order;
}

struct SceneHierarchy {
    static constexpr auto none=static_cast<std::size_t>(-1);
    std::map<ObjectId,std::size_t> indices;
    // [start,end) is the complete transform subtree in traversal, independent of draw order.
    std::vector<std::size_t> parents,roots,traversal,start,end,depth,interactionOwners;
    std::size_t detailRoot{none},detailBackdrop{none};
};

struct DetailSceneDisplay {
    ObjectId root{},backdrop{},active{};
    bool operator==(const DetailSceneDisplay&) const = default;
};

inline DetailPaintTier detailPaintTier(const SceneHierarchy& hierarchy,std::size_t index) {
    if (hierarchy.detailRoot==SceneHierarchy::none || hierarchy.roots[index]!=hierarchy.detailRoot)
        return DetailPaintTier::Scene;
    return index==hierarchy.detailBackdrop?DetailPaintTier::Backdrop:DetailPaintTier::Content;
}

struct SlotPaintRoles {
    bool slot{},item{};
    bool operator==(const SlotPaintRoles&) const = default;
};

inline SlotPaintRoles slotPaintRoles(const SceneObject& object) {
    return {object.slot() && object.componentEnabled(ComponentType::Slot),
        object.item() && object.componentEnabled(ComponentType::Item)};
}

struct ScenePaintOrder {
    const Object* pose{};
    unsigned slotDepth{};
    DetailPaintTier detailTier{};
};

// An attached Item paints immediately above its Slot at the Slot's scene order.
// Nested Slot/Item pairs share the outer Slot's order with an increasing depth.
inline ScenePaintOrder scenePaintOrder(std::span<const SceneObject> objects,const SceneHierarchy& hierarchy,
    const TransformMap& world,std::size_t index) {
    auto anchor=index;
    unsigned depth=0;
    for (auto parent=hierarchy.parents[anchor];parent!=SceneHierarchy::none && slotItemPaintPair(objects[anchor],objects[parent]);
        parent=hierarchy.parents[anchor]) {
        anchor=parent;
        ++depth;
    }
    return {&world.at(objects[anchor].id),depth,detailPaintTier(hierarchy,index)};
}

inline auto scenePaintOrderKey(std::span<const SceneObject> objects,const SceneHierarchy& hierarchy,
    const TransformMap& world,std::size_t index) {
    const auto order=scenePaintOrder(objects,hierarchy,world,index);
    const auto& pose=*order.pose;
    return std::tuple{order.detailTier==DetailPaintTier::Scene?presentationPriority(pose):presentationPriority(Object{}),
        order.detailTier,sortingLayerPriority(pose.sortingLayer),pose.loadOrder,order.slotDepth,index};
}

// Local edits, effective activity and spatial transforms have independent
// invalidation. Dormant transforms are resolved only on activation or explicit
// editing requests. Cached runtime lists never include inactive subtrees.
class SceneLayoutSystem {
public:
static std::optional<TransformMap> sceneTransforms(std::span<const SceneObject> objects,const ObjectGraph& graph) {
    TransformMap local; for (const auto& object:objects) local.emplace(object.id,object.object);
    return resolveTransforms(graph,local);
}

    void invalidateStructure() {
        dragSnapDisplayChanged();
        structureDirty_=hoverPresentationDirty_=true;
        slotPresentationCheck_=true;
        hoverPresentationObjects_.clear();hoverPresentationDependencies_.clear();
    }
    void invalidateObjects() {
        dragSnapDisplayChanged();
        allLocalDirty_=hoverPresentationDirty_=slotPresentationCheck_=true;
    }
    void watchDragSnapDisplay(std::set<ObjectId> moving) {
        dragSnapMoving_=std::move(moving);
        ++dragSnapDisplayRevision_;
    }
    void stopWatchingDragSnapDisplay() noexcept { dragSnapMoving_.reset(); }
    const std::set<ObjectId>& dragSnapMovingObjects() const { return *dragSnapMoving_; }
    std::uint64_t dragSnapDisplayRevision() const noexcept { return dragSnapDisplayRevision_; }
    void setDetailSceneDisplay(DetailSceneDisplay next) {
        if (detailScene_==next) return;
        const auto previous=std::exchange(detailScene_,next);
        if (previous.root!=next.root || previous.backdrop!=next.backdrop) {
            invalidateStructure();
            return;
        }
        if (!!previous.active!=!!next.active) detailActivityDirty_.insert(next.root);
        if (previous.active) detailActivityDirty_.insert(previous.active);
        if (next.active) detailActivityDirty_.insert(next.active);
        refreshDetailIndices();
        if (hierarchy_.detailBackdrop!=SceneHierarchy::none) displayNodes_.insert(hierarchy_.detailBackdrop);
    }
    bool detailSceneSuppressed(std::size_t index) const {
        if (detailPaintTier(hierarchy_,index)==DetailPaintTier::Scene) return false;
        if (detailActiveIndex_==SceneHierarchy::none) return true;
        if (index==hierarchy_.detailRoot || index==hierarchy_.detailBackdrop) return false;
        return !inActiveDetail(index);
    }
    bool managedTooltipTarget(ObjectId id) const {
        const auto* binding=bindingFor(id);
        return tooltipTargetOwners_.contains(id) || (binding && binding->tooltipItem);
    }
    void setTooltipRuntimeEnabled(bool enabled) {
        if (tooltipRuntimeEnabled_==enabled) return;
        tooltipRuntimeEnabled_=enabled;inputDirty_=true;
        for (const auto& [id,_]:tooltipTargetOwners_)
            if (const auto found=hierarchy_.indices.find(id);found!=hierarchy_.indices.end()) tooltipActivationDirty_.insert(found->second);
        for (const auto& binding:hoverBindings_) if (binding.tooltipItem)
            if (const auto found=hierarchy_.indices.find(binding.receiver);found!=hierarchy_.indices.end()) tooltipActivationDirty_.insert(found->second);
    }
    bool refreshTooltipManagement(std::span<const SceneObject> objects,const ObjectGraph& graph) {
        return refreshState(objects,graph);
    }
    void invalidateObject(ObjectId id) {
        dragSnapDisplayChanged(id);
        slotPresentationCheck_=true;
        if (hoverPresentationDependencies_.contains(id)) hoverPresentationDirty_=true;
        dirtyObjects_.insert(id);
        if (const auto found=hoverSourceReceivers_.find(id);found!=hoverSourceReceivers_.end())
            for (const auto receiver:found->second) { dirtyObjects_.insert(receiver); dirtyGeometry_.insert(receiver); }
    }
    using PreviewRotations=std::map<ObjectId,double>;
    void setPreviewRotations(std::shared_ptr<const PreviewRotations> rotations) {
        if (previewRotations_==rotations) return;
        for (const auto* angles:{previewRotations_.get(),rotations.get()}) if (angles)
            for (const auto& [id,_]:*angles) dirtyObjects_.insert(id);
        previewRotations_=std::move(rotations);
    }
    void clearPreviewRotations() noexcept {
        try { setPreviewRotations({}); }
        catch (...) { previewRotations_.reset();allLocalDirty_=true; }
    }
    struct PreviewResizeObject {
        std::size_t index{};
        Object transform;
        std::optional<SceneObject> body;
    };
    using PreviewResizeObjects=std::map<ObjectId,PreviewResizeObject>;
    void setPreviewResizeObjects(std::shared_ptr<const PreviewResizeObjects> objects) {
        if (previewResizeObjects_==objects) return;
        for (const auto* values:{previewResizeObjects_.get(),objects.get()}) if (values)
            for (const auto& [id,preview]:*values) {
                invalidateObject(id);
                if (preview.body) invalidateGeometry(id);
            }
        previewResizeObjects_=std::move(objects);
    }
    void clearPreviewResizeObjects() noexcept {
        try { setPreviewResizeObjects({}); }
        catch (...) { previewResizeObjects_.reset();invalidateObjects();invalidateGeometry(); }
    }
    void invalidateGeometry() { dragSnapDisplayChanged();allGeometryDirty_=true; }
    void invalidateGeometry(ObjectId id) {
        dragSnapDisplayChanged(id);
        if (hoverPresentationDependencies_.contains(id)) hoverPresentationDirty_=true;
        dirtyGeometry_.insert(id);
        if (const auto found=hoverSourceReceivers_.find(id);found!=hoverSourceReceivers_.end())
            for (const auto receiver:found->second) dirtyGeometry_.insert(receiver);
    }
    // A shared image transform affects paint visibility. Hover-derived copies
    // still need the full geometry invalidation for their presentation state.
    bool invalidateImageVisual(ObjectId id) {
        if (hoverPresentationDependencies_.contains(id) || hoverSourceReceivers_.contains(id)) {
            invalidateGeometry(id);
            return true;
        }
        dragSnapDisplayChanged(id);
        dirtyImageVisuals_.insert(id);
        return false;
    }
    void invalidateOutlines() { dragSnapDisplayChanged();renderOrderDirty_=true; aggregateAllDirty_=true; }
    void setOutlineWidth(double width) {
        if (outlineWidth_==width || !std::isfinite(width) || width<0) return;
        outlineWidth_=width;
    }
    bool setHoverCallBindings(std::vector<HoverCallBinding> bindings) {
        if (hoverBindings_==bindings) return false;
        ++hoverBindingRevision_;
        const auto previous=std::move(hoverBindings_); hoverBindings_=std::move(bindings);
        hoverPresentationDirty_=true;
        for (const auto& [id,_]:hoverPresentationObjects_) {
            dirtyObjects_.insert(id);dirtyGeometry_.insert(id);
        }
        hoverPresentationObjects_.clear();hoverPresentationDependencies_.clear();
        hoverBindingIndex_.clear();
        hoverSourceReceivers_.clear();
        for (const auto& value:hoverBindings_) {
            hoverBindingIndex_.emplace(value.receiver,value);
            if (!value.frozenWorld) hoverSourceReceivers_[value.source].insert(value.receiver);
        }
        for (const auto& values:{previous,hoverBindings_}) for (const auto& value:values) {
            dirtyObjects_.insert(value.receiver);
            activityChecks_.insert(value.receiver);
            const auto found=hierarchy_.indices.find(value.receiver);
            if (hierarchyValid_ && found!=hierarchy_.indices.end()) {
                ++stamps_[found->second].local; markSpatial(found->second);
                if (value.tooltipItem || managedTooltipTarget(value.receiver)) tooltipActivationDirty_.insert(found->second);
            }
        }
        visibleDirty_=animatedDirty_=inputDirty_=renderOrderDirty_=true;
        return true;
    }
    const std::vector<HoverCallBinding>& hoverCallBindings() const { return hoverBindings_; }
    std::uint64_t hoverBindingRevision() const { return hoverBindingRevision_; }
    const HoverCallBinding* hoverBinding(ObjectId id) const { return bindingFor(id); }
    const SceneObject* hoverPresentationObject(ObjectId id) const {
        const auto found=hoverPresentationObjects_.find(id);
        return found==hoverPresentationObjects_.end()?nullptr:&found->second;
    }
    const SceneObject& resizePresentationObject(const SceneObject& object) const {
        if (const auto* resize=previewResizeObject(object.id);resize && resize->body) return *resize->body;
        return object;
    }
    const SceneObject& presentationObject(const SceneObject& object) const {
        const auto& resized=resizePresentationObject(object);
        if (&resized!=&object) return resized;
        if (const auto* hover=hoverPresentationObject(object.id)) return *hover;
        return object;
    }
    SubtreeBounds hoverDisplayLocalBounds(std::size_t index) const {
        return index<localBounds_.size()?localBounds_[index].bounds():SubtreeBounds{};
    }
    std::optional<std::pair<double,double>> hoverFollowSize(std::span<const SceneObject> objects,ObjectId id) const {
        const auto* binding=bindingFor(id);
        if (!binding || binding->mode!=HoverDisplayMode::FollowHoveredObject) return {};
        if (binding->frozenWorld) return std::pair{binding->frozenWidth,binding->frozenHeight};
        const auto source=hierarchy_.indices.find(binding->source);
        if (source==hierarchy_.indices.end()) return {};
        if (const auto* resize=previewResizeObject(binding->source))
            return std::pair{resize->transform.width,resize->transform.height};
        const auto& object=objects[source->second];
        return std::pair{object.object.width,object.object.height};
    }
    bool hoverOutputVisible(ObjectId id) const {
        const auto found=hierarchy_.indices.find(id);
        return found!=hierarchy_.indices.end() && outputVisible(found->second);
    }
    bool hoverDirectInputVisible(ObjectId id) const {
        const auto found=hierarchy_.indices.find(id);
        if (found==hierarchy_.indices.end() || !active_[found->second]) return false;
        return !tooltipRuntimeEnabled_ || !tooltipInputExcluded_[found->second];
    }
    const SceneHierarchy& hierarchy(std::span<const SceneObject> objects,const ObjectGraph& graph) {
        ensureHierarchy(objects,graph); return hierarchy_;
    }
    std::shared_ptr<const SlotPresentationView> slotPresentation(std::span<const SceneObject> objects,const ObjectGraph& graph) {
        if (slotPresentationGraphRevision_!=graph.revision() || slotPresentationObjectCount_!=objects.size())
            slotPresentationCheck_=true;
        if (!slotPresentationCheck_ && slotPresentation_) return slotPresentation_;
        const auto& indices=hierarchy(objects,graph).indices;
        ++slotPresentationProjectionChecks_;
        if (!slotPresentation_ || !SlotPresentationSystem::projectionMatches(slotPresentationProjection_,objects,graph,indices)) {
            auto projection=SlotPresentationSystem::project(objects,graph,indices);
            auto snapshot=std::make_shared<SlotPresentationView>(SlotPresentationSystem::resolve(objects,graph,indices));
            snapshot->prepareSourceIndex();
            slotPresentationProjection_=std::move(projection);
            slotPresentation_=std::move(snapshot);
            ++slotPresentationRevision_;++slotPresentationRebuilds_;
            animatedDirty_=true;
        }
        slotPresentationGraphRevision_=graph.revision();slotPresentationObjectCount_=objects.size();
        slotPresentationCheck_=false;
        return slotPresentation_;
    }
    // These observe the last lazy acquisition; they never prepare a policy.
    std::uint64_t slotPresentationRevision() const { return slotPresentationRevision_; }
    std::uint64_t slotPresentationProjectionChecks() const { return slotPresentationProjectionChecks_; }
    std::uint64_t slotPresentationRebuilds() const { return slotPresentationRebuilds_; }
    const std::vector<std::size_t>& indicatorBarIndices(std::span<const SceneObject> objects,const ObjectGraph& graph) {
        ensureHierarchy(objects,graph); return indicatorBarIndices_;
    }
    ObjectId rootOf(std::span<const SceneObject> objects,const ObjectGraph& graph,ObjectId id) {
        ensureHierarchy(objects,graph);
        if (const auto* binding=bindingFor(id);binding && !binding->frozenWorld &&
            binding->mode==HoverDisplayMode::FollowHoveredObject && binding->source) id=binding->source;
        const auto found=hierarchy_.indices.find(id);
        return found==hierarchy_.indices.end()?id:ids_[placementRoot(found->second)];
    }
    std::shared_ptr<const TransformMap> displayedWorld(std::span<const SceneObject> objects,const ObjectGraph& graph,
        const Screen&,double outlineWidth=2,bool includeInactive=false) {
        setOutlineWidth(outlineWidth);
        if (!(includeInactive?world(objects,graph):activeWorld(objects,graph))) return {};
        refreshDisplay();
        return displayed_;
    }
    SubtreeBounds localBounds(std::span<const SceneObject> objects,const ObjectGraph& graph,ObjectId id) {
        if (!refreshState(objects,graph)) return {};
        const auto found=hierarchy_.indices.find(id);
        return found==hierarchy_.indices.end()?SubtreeBounds{}:localBounds_[found->second].bounds();
    }
    std::optional<BoundsRect> physicalBounds(std::span<const SceneObject> objects,const ObjectGraph& graph,ObjectId id,
        const Screen& screen,std::optional<Object> pose={}) {
        if (!pose) {
            const auto displayed=displayedWorld(objects,graph,screen,outlineWidth_);
            if (!displayed || !displayed->contains(id)) return {};
            pose=displayed->at(id);
        }
        return boundsInPixels(localBounds(objects,graph,id),*pose,screen,outlineWidth_);
    }
    std::uint64_t aggregateUpdates() const { return aggregateUpdates_; }
    // Inactive xyz/scale may be deferred; effective Active is always current.
    std::shared_ptr<const TransformMap> activeWorld(std::span<const SceneObject> objects,const ObjectGraph& graph) {
        if (!refreshState(objects,graph)) return {};
        for (const auto start:spatialRoots_) {
            const auto root=hierarchy_.traversal[start],parent=hierarchy_.parents[root];
            if (!active_[root]) continue;
            if (parent!=SceneHierarchy::none && !resolvePath(parent)) return {};
            for (auto pos=start;pos<hierarchy_.end[root];) {
                const auto index=hierarchy_.traversal[pos];
                if (!active_[index]) { pos=hierarchy_.end[index]; continue; }
                if (!resolveOne(index)) return {};
                ++pos;
            }
        }
        spatialRoots_.clear();
        for (const auto& binding:hoverBindings_) {
            const auto found=hierarchy_.indices.find(binding.receiver);
            if (found!=hierarchy_.indices.end() && active_[found->second] && !resolveOne(found->second)) return {};
        }
        return world_;
    }
    // Full snapshots are reserved for structural editing, not frame/input work.
    std::shared_ptr<const TransformMap> world(std::span<const SceneObject> objects,const ObjectGraph& graph) {
        if (!activeWorld(objects,graph)) return {};
        for (auto index:hierarchy_.traversal) if (!resolveOne(index)) return {};
        return world_;
    }
    std::shared_ptr<const TransformMap> worldForNodes(std::span<const SceneObject> objects,const ObjectGraph& graph,
        std::span<const ObjectId> ids) {
        if (!activeWorld(objects,graph)) return {};
        for (auto id:ids) if (const auto found=hierarchy_.indices.find(id);found!=hierarchy_.indices.end())
            if (!resolvePath(found->second)) return {};
        return world_;
    }
    ObjectPosition position(std::span<const SceneObject> objects,const ObjectGraph& graph,ObjectId id) {
        ensureHierarchy(objects,graph);
        const auto found=hierarchy_.indices.find(id);
        return found==hierarchy_.indices.end()?ObjectPosition::Desktop:objects[found->second].object.position;
    }
    const std::vector<std::size_t>& order(std::span<const SceneObject> objects,const ObjectGraph& graph,bool byPosition=true) {
        if (byPosition) { activeWorld(objects,graph); refreshOrder(objects); return drawOrder_; }
        refreshState(objects,graph);
        if (loadOrderDirty_) { loadOrder_=sceneOrder(objects,false); loadOrderDirty_=false; }
        return loadOrder_;
    }
    const std::vector<std::size_t>& visibleOrder(std::span<const SceneObject> objects,const ObjectGraph& graph,const Screen& screen) {
        refreshGeometry(objects,graph,screen); refreshLists(objects,graph,screen); return visibleOrder_;
    }
    const std::vector<std::size_t>& renderOrder(std::span<const SceneObject> objects,const ObjectGraph& graph,const Screen& screen) {
        visibleOrder(objects,graph,screen); return renderOrder_;
    }
    const std::vector<std::size_t>& inputOrder(std::span<const SceneObject> objects,const ObjectGraph& graph,
        const Screen& screen,PointerTarget purpose) {
        visibleOrder(objects,graph,screen); return inputOrder_[static_cast<std::size_t>(purpose)];
    }
    const std::vector<std::size_t>& animatedActive(std::span<const SceneObject> objects,const ObjectGraph& graph,const Screen& screen) {
        visibleOrder(objects,graph,screen); return animatedActive_;
    }
    const std::vector<std::size_t>& animatedVisible(std::span<const SceneObject> objects,const ObjectGraph& graph,const Screen& screen) {
        visibleOrder(objects,graph,screen); return animatedVisible_;
    }
    template<class Presentation>
    bool animatedImagePresented(std::size_t index,const Presentation& presentation) const {
        if (!presentation.present(index)) return false;
        const bool directPresented=!presentation.held(index) && presentation.opacity(index)>0;
        const auto aliases=animatedAliases_.find(index);
        if (aliases==animatedAliases_.end()) return directPresented;
        if (aliases->second.direct && directPresented) return true;
        const auto localOpacity=presentation.localOpacity(index);
        return std::ranges::any_of(aliases->second.slots,[&](std::size_t slot) {
            return presentation.present(slot) && !presentation.held(slot) &&
                presentation.opacity(slot)*localOpacity>0;
        });
    }
    const std::vector<std::optional<Geometry>>& geometries(std::span<const SceneObject> objects,
        const ObjectGraph& graph,const Screen& screen) {
        refreshGeometry(objects,graph,screen); return geometry_;
    }
    bool usesPreparedInputGeometry(const SceneObject& object,const TransformMap* world) const {
        return displayed_.get()==world && !bindingFor(object.id) && &presentationObject(object)==&object;
    }
    // Borrow only after the input geometry has been prepared for this scene.
    const Object* preparedDisplayPose(ObjectId id) const {
        if (!displayed_) return nullptr;
        const auto found=displayed_->find(id);
        return found==displayed_->end()?nullptr:&found->second;
    }
    using ImageInputRasters=std::map<std::pair<ObjectId,bool>,
        std::pair<const DecodedImage*,std::weak_ptr<const DecodedImage>>>;
    void setImageInputRasters(ImageInputRasters rasters) { imageInputRasters_=std::move(rasters); }
    std::shared_ptr<const DecodedImage> imageInputRaster(ObjectId display,bool alias,const DecodedImage* source) const {
        if (imageInputRasters_.empty()) return {};
        const auto found=imageInputRasters_.find({display,alias});
        return found!=imageInputRasters_.end() && found->second.first==source?found->second.second.lock():nullptr;
    }
    ScenePaintOrder preparedPaintOrder(std::span<const SceneObject> objects,std::size_t index) const {
        if (!displayed_ || index>=objects.size() || index>=hierarchy_.parents.size() ||
            !displayed_->contains(objects[index].id)) return {};
        return scenePaintOrder(objects,hierarchy_,*displayed_,index);
    }
    // geometries/inputOrder/renderOrder prepare both projections. Visual
    // geometry keeps the stored Object size; managed grids own input only.
    const std::optional<Geometry>& inputGeometry(std::size_t index) const {
        const auto group=groupInputGeometry_.find(index);
        return group!=groupInputGeometry_.end()?group->second.projected:geometry_[index];
    }
    template<class Visitor> void visitPreparedGroupInputGeometry(Visitor&& visit) const {
        for (const auto& [index,group]:groupInputGeometry_)
            if (group.projected) visit(index,*group.projected);
    }
    std::optional<Geometry> inputGeometry(std::size_t index,const SceneObject& object,
        const Object& display,const Screen& screen) const {
        const auto group=groupInputGeometry_.find(index);
        return group!=groupInputGeometry_.end()?objectGroupCellGeometry(group->second.bounds,display,screen):
            objectGeometry(object,display,screen);
    }
    const std::vector<std::optional<PixelRect>>& selectionBounds(std::span<const SceneObject> objects,
        const ObjectGraph& graph,const Screen& screen) {
        refreshGeometry(objects,graph,screen);
        if (selectionBounds_.size()!=objects.size() || subtreeBounds_.size()!=objects.size()) {
            selectionBounds_.assign(objects.size(),{});
            subtreeBounds_.assign(objects.size(),{});
            boundsDirty_=true;
        }
        if (!boundsDirty_) return selectionBounds_;
        refreshActiveTraversal();
        for (auto index:activeTraversal_) {
            subtreeBounds_[index]=geometry_[index]?std::optional(geometry_[index]->window):std::nullopt;
            selectionBounds_[index]=subtreeBounds_[index];
        }
        for (auto it=activeTraversal_.rbegin();it!=activeTraversal_.rend();++it) {
            const auto index=*it,parent=hierarchy_.parents[index];
            if (!objects[index].basic.image || !objects[index].componentEnabled(ComponentType::Image)) {
                selectionBounds_[index]=subtreeBounds_[index];
                if (!selectionBounds_[index]) if (const auto handle=geometry(displayed_->at(ids_[index]),12,12,screen))
                    selectionBounds_[index]=handle->window;
            }
            if (parent!=SceneHierarchy::none && subtreeBounds_[index]) {
                const auto r=*subtreeBounds_[index]; auto& bounds=subtreeBounds_[parent];
                if (!bounds) bounds=r;
                else bounds=PixelRect{std::min(bounds->left,r.left),std::min(bounds->top,r.top),
                    std::max(bounds->right,r.right),std::max(bounds->bottom,r.bottom)};
            }
        }
        boundsDirty_=false; return selectionBounds_;
    }
    void releaseSelectionBounds() {
        std::vector<std::optional<PixelRect>>{}.swap(selectionBounds_);
        std::vector<std::optional<PixelRect>>{}.swap(subtreeBounds_);
        boundsDirty_=true;
    }
    std::set<ObjectId> takeActivityChecks() { auto result=std::move(activityChecks_); activityChecks_.clear(); return result; }
    void checkActivity(ObjectId id) { activityChecks_.insert(id); }
    bool active(std::size_t index) const { return active_[index]; }
    std::uint64_t layoutRevision() const { return layoutRevision_; }
    std::uint64_t listRevision() const { return listRevision_; }
    std::uint64_t inputRevision() const { return inputRevision_; }
    std::uint64_t activityRevision() const { return activityRevision_; }
    std::uint64_t orderRevision() const { return orderRevision_; }
private:
    const PreviewResizeObject* previewResizeObject(ObjectId id) const {
        if (!previewResizeObjects_) return nullptr;
        const auto found=previewResizeObjects_->find(id);
        return found==previewResizeObjects_->end()?nullptr:&found->second;
    }
    struct TransformStamp { std::uint64_t local{1},resolvedLocal{},parent{},world{}; };
    struct GroupInputShape {
        unsigned countX{},countY{};
        double cellWidth{},cellHeight{},spaceX{},spaceY{};
        bool operator==(const GroupInputShape&) const = default;
    };
    struct GroupInputGeometry {
        GroupInputShape shape;
        BoundsRect bounds;
        std::optional<Geometry> projected;
    };
    bool refreshGroupInputGeometry(std::size_t index,const SceneObject& object) {
        const auto previous=groupInputGeometry_.find(index);
        if (const auto* group=object.slotGroup();group && object.componentEnabled(ComponentType::ObjectGroup) &&
            group->templateId && !group->cells.empty()) {
            const GroupInputShape shape{group->countX,group->countY,group->cellWidth,group->cellHeight,
                group->spaceX,group->spaceY};
            if (previous!=groupInputGeometry_.end() && previous->second.shape==shape) return false;
            if (const auto bounds=objectGroupCellBounds(*group)) {
                groupInputGeometry_.insert_or_assign(index,GroupInputGeometry{shape,*bounds,{}});
                return true;
            }
        }
        if (previous==groupInputGeometry_.end()) return false;
        groupInputGeometry_.erase(previous);return true;
    }
    const HoverCallBinding* bindingFor(ObjectId id) const {
        const auto found=hoverBindingIndex_.find(id);
        return found==hoverBindingIndex_.end()?nullptr:&found->second;
    }
    bool outputVisible(std::size_t index) const {
        return active_[index];
    }
    void writableWorld() {
        if (!world_) world_=std::make_shared<TransformMap>();
        else if (world_.use_count()>1) world_=std::make_shared<TransformMap>(*world_);
    }
    bool ensureHierarchy(std::span<const SceneObject> objects,const ObjectGraph& graph) {
        if (!structureDirty_ && graphRevision_==graph.revision() && hierarchy_.parents.size()==objects.size()) {
            bool changed=false;
            const auto check=[&](std::size_t index) {
                const bool grouped=objects[index].basic.inputGroup && objects[index].componentEnabled(ComponentType::InputGroup);
                if ((inputGroupFlags_[index]!=0)!=grouped) {inputGroupFlags_[index]=grouped;changed=true;}
                const auto roles=slotPaintRoles(objects[index]);
                if (slotPaintRoles_[index]!=roles) {
                    slotPaintRoles_[index]=roles;
                    drawOrderDirty_=true;
                }
            };
            if (allLocalDirty_) for (std::size_t index=0;index<objects.size();++index) check(index);
            else for (const auto id:dirtyObjects_) if (const auto found=hierarchy_.indices.find(id);found!=hierarchy_.indices.end()) check(found->second);
            if (changed) {
                for (const auto index:hierarchy_.traversal) {
                    const auto parent=hierarchy_.parents[index];
                    const auto inherited=parent==SceneHierarchy::none?index:hierarchy_.interactionOwners[parent];
                    hierarchy_.interactionOwners[index]=inputGroupFlags_[index]?index:
                        parent!=SceneHierarchy::none && inputGroupFlags_[inherited]?inherited:index;
                }
                inputDirty_=true;++inputRevision_;
            }
            return hierarchyValid_;
        }
        slotPresentationCheck_=true;
        structureDirty_=false; graphRevision_=graph.revision(); hierarchyValid_=false;
        hoverPresentationDirty_=true;
        hierarchy_={}; const auto count=objects.size();
        hierarchy_.parents.assign(count,SceneHierarchy::none);
        hierarchy_.roots.resize(count); hierarchy_.start.resize(count); hierarchy_.end.resize(count);
        hierarchy_.depth.resize(count); hierarchy_.interactionOwners.resize(count);inputGroupFlags_.assign(count,0);
        slotPaintRoles_.resize(count);
        std::vector<std::vector<std::size_t>> children(count);
        std::vector<std::size_t> roots;
        for (std::size_t index=0;index<count;++index)
            if (!graph.contains(objects[index].id) || !hierarchy_.indices.emplace(objects[index].id,index).second) return false;
        const auto removedBindings=std::erase_if(hoverBindings_,[&](const HoverCallBinding& binding) {
            const auto receiver=hierarchy_.indices.find(binding.receiver);
            if (receiver==hierarchy_.indices.end()) return true;
            const auto source=hierarchy_.indices.find(binding.source);
            if (source==hierarchy_.indices.end()) return true;
            if (binding.tooltipItem) {
                const auto item=hierarchy_.indices.find(binding.tooltipItem);
                return item==hierarchy_.indices.end() || !objects[item->second].custom.item ||
                    !objects[item->second].componentEnabled(ComponentType::Item);
            }
            if (!objects[receiver->second].hoverDisplay() || !objects[receiver->second].componentEnabled(ComponentType::HoverReceive)) return true;
            return !objects[source->second].basic.hoverSend ||
                !objects[source->second].componentEnabled(ComponentType::HoverSend);
        });
        if (removedBindings) ++hoverBindingRevision_;
        hoverBindingIndex_.clear();
        hoverSourceReceivers_.clear();
        for (const auto& binding:hoverBindings_) {
            hoverBindingIndex_.emplace(binding.receiver,binding);
            if (!binding.frozenWorld) hoverSourceReceivers_[binding.source].insert(binding.receiver);
        }
        for (std::size_t index=0;index<count;++index) {
            if (const auto parent=graph.parent(objects[index].id)) {
                const auto found=hierarchy_.indices.find(*parent); if (found==hierarchy_.indices.end()) return false;
                hierarchy_.parents[index]=found->second; children[found->second].push_back(index);
            } else roots.push_back(index);
        }
        std::vector<std::size_t> pending(roots.rbegin(),roots.rend()),open;
        while (!pending.empty()) {
            const auto index=pending.back(); pending.pop_back();
            if (hierarchy_.traversal.size()>=count) return false;
            const auto parent=hierarchy_.parents[index];
            hierarchy_.depth[index]=parent==SceneHierarchy::none?0:hierarchy_.depth[parent]+1;
            hierarchy_.roots[index]=parent==SceneHierarchy::none?index:hierarchy_.roots[parent];
            const bool grouped=objects[index].basic.inputGroup && objects[index].componentEnabled(ComponentType::InputGroup);
            inputGroupFlags_[index]=grouped;
            const auto inherited=parent==SceneHierarchy::none?index:hierarchy_.interactionOwners[parent];
            hierarchy_.interactionOwners[index]=grouped?index:
                parent!=SceneHierarchy::none && objects[inherited].basic.inputGroup &&
                    objects[inherited].componentEnabled(ComponentType::InputGroup)?inherited:index;
            const auto start=hierarchy_.traversal.size();
            while (!open.empty() && hierarchy_.depth[open.back()]>=hierarchy_.depth[index]) {
                hierarchy_.end[open.back()]=start; open.pop_back();
            }
            hierarchy_.start[index]=start; open.push_back(index); hierarchy_.traversal.push_back(index);
            pending.insert(pending.end(),children[index].rbegin(),children[index].rend());
        }
        if (hierarchy_.traversal.size()!=count) return false;
        for (auto index:open) hierarchy_.end[index]=count;
        refreshDetailIndices();
        detailActivityDirty_.clear();
        tooltipSources_.clear();tooltipTargetOwners_.clear();tooltipActivationDirty_.clear();tooltipDefinitionsDirty_=false;
        for (std::size_t index=0;index<objects.size();++index) {
            const auto& object=objects[index];const auto targets=tooltipTargets(objects,index);
            if (!targets[0] && !targets[1]) continue;
            tooltipSources_.emplace(object.id,targets);
            for (const auto target:targets) if (target) ++tooltipTargetOwners_[target];
        }
        writableWorld(); world_->clear(); ids_.clear(); locals_.clear(); hoverDisplayNodes_.clear();
        indicatorBarIndices_.clear();
        ids_.reserve(count); locals_.reserve(count);
        activityChecks_.clear(); dirtyObjects_.clear(); dirtyGeometry_.clear(); dirtyImageVisuals_.clear();
        spatialRoots_.clear(); geometryPending_.clear();
        for (std::size_t index=0;index<count;++index) {
            const auto& object=objects[index];
            ids_.push_back(object.id); locals_.push_back(object.object);
            slotPaintRoles_[index]=slotPaintRoles(object);
            const auto* binding=bindingFor(object.id);
            hoverDisplayNodes_.push_back((object.hoverDisplay() && object.componentEnabled(ComponentType::HoverReceive)) ||
                managedTooltipTarget(object.id) || (binding && binding->tooltipItem));
            if (object.custom.indicatorBar && object.componentEnabled(ComponentType::IndicatorBar)) indicatorBarIndices_.push_back(index);
            auto value=object.object; value.active=false; world_->emplace(object.id,value);
            activityChecks_.insert(object.id);
        }
        stamps_.assign(count,{}); active_.assign(count,false); geometryStale_.assign(count,true); geometryEpoch_.assign(count,0);
        tooltipInputExcluded_.assign(count,false);
        tooltipTextKinds_.assign(count,false);
        for (const auto index:hierarchy_.traversal) {
            const auto parent=hierarchy_.parents[index];
            tooltipInputExcluded_[index]=managedTooltipTarget(ids_[index]) ||
                (parent!=SceneHierarchy::none && tooltipInputExcluded_[parent]);
            tooltipTextKinds_[index]=objects[index].basic.text.has_value();
        }
        geometry_.assign(count,{}); imageVisible_.assign(count,false); releaseSelectionBounds();
        groupInputGeometry_.clear();
        for (std::size_t index=0;index<count;++index) refreshGroupInputGeometry(index,objects[index]);
        localBounds_.clear(); localBounds_.resize(count); siblingSlots_.assign(count,0);
        for (std::size_t index=0;index<count;++index) {
            localBounds_[index].reset(children[index].size()+1);
            for (std::size_t slot=0;slot<children[index].size();++slot) siblingSlots_[children[index][slot]]=slot+1;
        }
        for (auto it=hierarchy_.traversal.rbegin();it!=hierarchy_.traversal.rend();++it) {
            const auto index=*it;
            localBounds_[index].set(0,ownBounds(objects[index]));
            for (auto child:children[index]) localBounds_[index].set(siblingSlots_[child],boundsContribution(child));
            ++aggregateUpdates_;
        }
        aggregateDirty_.clear(); aggregateAllDirty_=false;
        displayed_.reset(); displayNodes_.clear();
        for (auto index:hierarchy_.traversal) displayNodes_.insert(index);
        activeTraversalDirty_=drawOrderDirty_=loadOrderDirty_=visibleDirty_=animatedDirty_=inputDirty_=boundsDirty_=true;
        renderOrderDirty_=true;
        allLocalDirty_=allGeometryDirty_=false; hierarchyValid_=true;
        for (auto index:roots) { propagateActive(index); markSpatial(index); }
        ++layoutRevision_; return true;
    }
    void markSpatial(std::size_t index) {
        const auto start=hierarchy_.start[index],end=hierarchy_.end[index];
        auto it=spatialRoots_.upper_bound(start);
        if (it!=spatialRoots_.begin()) {
            const auto previous=std::prev(it);
            if (hierarchy_.end[hierarchy_.traversal[*previous]]>=end) return;
        }
        it=spatialRoots_.lower_bound(start);
        while (it!=spatialRoots_.end() && *it<end) it=spatialRoots_.erase(it);
        spatialRoots_.insert(start);
    }
    void propagateActive(std::size_t root) {
        for (auto pos=hierarchy_.start[root];pos<hierarchy_.end[root];) {
            const auto index=hierarchy_.traversal[pos],parent=hierarchy_.parents[index];
            bool local=locals_[index].active;
            if (tooltipRuntimeEnabled_ && managedTooltipTarget(ids_[index])) {
                const auto* binding=bindingFor(ids_[index]);
                local=binding && !binding->releasePending;
            }
            if (index==hierarchy_.detailRoot) local=detailActiveIndex_!=SceneHierarchy::none;
            else if (parent!=SceneHierarchy::none && parent==hierarchy_.detailRoot)
                local=index==hierarchy_.detailBackdrop || index==detailActiveIndex_;
            bool enabled=local && (parent==SceneHierarchy::none || active_[parent]);
            if (enabled==active_[index]) { pos=hierarchy_.end[index]; continue; }
            active_[index]=enabled; writableWorld(); world_->at(ids_[index]).active=enabled; activityChecks_.insert(ids_[index]);
            dragSnapDisplayChanged(ids_[index]);
            if (hoverDisplayNodes_[index]) aggregateDirty_.insert(hierarchy_.start[index]);
            displayNodes_.insert(index);
            ++activityRevision_;
            if (enabled) geometryPending_.insert(index);
            else if (!selectionBounds_.empty()) { selectionBounds_[index].reset(); subtreeBounds_[index].reset(); }
            activeTraversalDirty_=drawOrderDirty_=visibleDirty_=animatedDirty_=inputDirty_=boundsDirty_=true;
            ++layoutRevision_; ++pos;
        }
        if (active_[root]) markSpatial(root);
    }
    void refreshDetailIndices() {
        const auto indexOf=[this](ObjectId id) {
            const auto found=hierarchy_.indices.find(id);
            return found==hierarchy_.indices.end()?SceneHierarchy::none:found->second;
        };
        hierarchy_.detailRoot=indexOf(detailScene_.root);
        hierarchy_.detailBackdrop=indexOf(detailScene_.backdrop);
        detailActiveIndex_=indexOf(detailScene_.active);
        if (detailActiveIndex_!=SceneHierarchy::none && hierarchy_.parents[detailActiveIndex_]!=hierarchy_.detailRoot)
            detailActiveIndex_=SceneHierarchy::none;
    }
    bool inActiveDetail(std::size_t index) const {
        if (detailActiveIndex_==SceneHierarchy::none) return false;
        const auto at=hierarchy_.start[index];
        return at>=hierarchy_.start[detailActiveIndex_] && at<hierarchy_.end[detailActiveIndex_];
    }
    std::array<ObjectId,2> tooltipTargets(std::span<const SceneObject> objects,std::size_t index) const {
        const auto& object=objects[index];
        if (!object.custom.item || !object.custom.item->tooltip) return {};
        const auto& options=*object.custom.item->tooltip;
        const auto root=hierarchy_.indices.find(options.displayObjectId),text=hierarchy_.indices.find(options.textObjectId);
        if (root==hierarchy_.indices.end() || text==hierarchy_.indices.end() || !objects[text->second].basic.text) return {};
        const auto contains=[&](std::size_t parent,std::size_t child) {
            return hierarchy_.start[parent]<=hierarchy_.start[child] && hierarchy_.start[child]<hierarchy_.end[parent];
        };
        if (!contains(root->second,text->second) || contains(root->second,index)) return {};
        // Keeping the configured role while its switch is Off hides the
        // popup, without rewriting the target's authored Active value.
        return {options.displayObjectId,options.textObjectId};
    }
    void propagateTooltipInput(std::size_t root) {
        for (auto pos=hierarchy_.start[root];pos<hierarchy_.end[root];) {
            const auto index=hierarchy_.traversal[pos],parent=hierarchy_.parents[index];
            const bool excluded=managedTooltipTarget(ids_[index]) ||
                (parent!=SceneHierarchy::none && tooltipInputExcluded_[parent]);
            if (tooltipInputExcluded_[index]==excluded) {pos=hierarchy_.end[index];continue;}
            tooltipInputExcluded_[index]=excluded;inputDirty_=true;++pos;
        }
    }
    void refreshTooltipSource(std::span<const SceneObject> objects,std::size_t index) {
        const auto id=objects[index].id;const auto next=tooltipTargets(objects,index);
        const auto found=tooltipSources_.find(id);
        const auto previous=found==tooltipSources_.end()?std::array<ObjectId,2>{}:found->second;
        if (previous==next) return;
        for (const auto target:previous) if (target) {
            const auto owner=tooltipTargetOwners_.find(target);
            if (owner!=tooltipTargetOwners_.end() && --owner->second==0) tooltipTargetOwners_.erase(owner);
        }
        if (next[0] || next[1]) tooltipSources_.insert_or_assign(id,next);
        else if (found!=tooltipSources_.end()) tooltipSources_.erase(found);
        for (const auto target:next) if (target) ++tooltipTargetOwners_[target];
        for (const auto values:{previous,next}) for (const auto target:values) if (target) {
            const auto node=hierarchy_.indices.find(target);if (node==hierarchy_.indices.end()) continue;
            const auto* binding=bindingFor(target);const auto& object=objects[node->second];
            hoverDisplayNodes_[node->second]=(object.hoverDisplay() && object.componentEnabled(ComponentType::HoverReceive)) ||
                managedTooltipTarget(target) || (binding && binding->tooltipItem);
            tooltipActivationDirty_.insert(node->second);aggregateDirty_.insert(hierarchy_.start[node->second]);
        }
    }
    bool refreshState(std::span<const SceneObject> objects,const ObjectGraph& graph) {
        if (!ensureHierarchy(objects,graph)) return false;
        if (hoverPresentationDirty_) {
            auto next=prepareHoverTextGeometry(objects,graph,hierarchy_.indices,hoverBindings_);
            for (const auto* values:{&hoverPresentationObjects_,&next.objects}) for (const auto& [id,_]:*values) {
                dirtyObjects_.insert(id);dirtyGeometry_.insert(id);
            }
            hoverPresentationObjects_=std::move(next.objects);
            hoverPresentationDependencies_=std::move(next.dependencies);
            hoverPresentationDirty_=false;
        }
        std::vector<std::size_t> activityRoots;
        auto update=[&](std::size_t index) {
            const bool text=objects[index].basic.text.has_value();
            if (tooltipTextKinds_[index]!=text) {tooltipTextKinds_[index]=text;tooltipDefinitionsDirty_=true;}
            refreshTooltipSource(objects,index);
            const auto* binding=bindingFor(ids_[index]);
            hoverDisplayNodes_[index]=(objects[index].hoverDisplay() && objects[index].componentEnabled(ComponentType::HoverReceive)) ||
                managedTooltipTarget(ids_[index]) || (binding && binding->tooltipItem);
            auto next=presentationObject(objects[index]).object;
            if (const auto* resize=previewResizeObject(ids_[index])) {
                const auto& transform=resize->transform;
                next.x=transform.x; next.y=transform.y; next.scale=transform.scale; next.rotation=transform.rotation;
                next.width=transform.width; next.height=transform.height; next.sizeExplicit=transform.sizeExplicit;
            }
            if (previewRotations_)
                if (const auto angle=previewRotations_->find(ids_[index]);angle!=previewRotations_->end())
                    next.rotation=angle->second;
            const auto previous=locals_[index];
            if (next.x!=previous.x || next.y!=previous.y || next.scale!=previous.scale || next.rotation!=previous.rotation ||
                next.position!=previous.position || next.behindDesktopIcons!=previous.behindDesktopIcons ||
                next.monitorId!=previous.monitorId) {
                ++stamps_[index].local; markSpatial(index);
            }
            aggregateDirty_.insert(hierarchy_.start[index]); displayNodes_.insert(index);
            if (next.active!=previous.active) activityRoots.push_back(index);
            if (next.updateMs!=previous.updateMs) activityChecks_.insert(ids_[index]);
            if (next.sortingLayer!=previous.sortingLayer || next.loadOrder!=previous.loadOrder) {
                loadOrderDirty_=true; if (active_[index]) drawOrderDirty_=true;
            }
            if (next.leftClickAllowed!=previous.leftClickAllowed || next.dragAllowed!=previous.dragAllowed ||
                next.rightClickAllowed!=previous.rightClickAllowed || next.hoverEnabled!=previous.hoverEnabled)
                if (active_[index]) inputDirty_=true;
            if (next.width!=previous.width || next.height!=previous.height ||
                objectAcceptsPointer(next,PointerTarget::Any)!=objectAcceptsPointer(previous,PointerTarget::Any))
                dirtyGeometry_.insert(ids_[index]);
            writableWorld(); auto& value=world_->at(ids_[index]);
            value.sortingLayer=next.sortingLayer; value.loadOrder=next.loadOrder;
            value.leftClickAllowed=next.leftClickAllowed; value.dragAllowed=next.dragAllowed;
            value.rightClickAllowed=next.rightClickAllowed; value.hoverEnabled=next.hoverEnabled;
            value.transparentClickThrough=next.transparentClickThrough;
            value.blockEditInput=next.blockEditInput;
            value.dragEnabled=next.dragEnabled;
            value.dragSnapAlways=next.dragSnapAlways;
            value.updateMs=next.updateMs;
            value.width=next.width; value.height=next.height;
            value.sizeExplicit=next.sizeExplicit;
            locals_[index]=next;
        };
        if (allLocalDirty_) for (std::size_t index=0;index<objects.size();++index) update(index);
        else for (auto id:dirtyObjects_) if (const auto found=hierarchy_.indices.find(id);found!=hierarchy_.indices.end()) update(found->second);
        dirtyObjects_.clear(); allLocalDirty_=false;
        if (tooltipDefinitionsDirty_) {
            for (std::size_t index=0;index<objects.size();++index)
                if (objects[index].custom.item && objects[index].custom.item->tooltip) refreshTooltipSource(objects,index);
            tooltipDefinitionsDirty_=false;
        }
        activityRoots.insert(activityRoots.end(),tooltipActivationDirty_.begin(),tooltipActivationDirty_.end());
        tooltipActivationDirty_.clear();
        for (auto id:detailActivityDirty_) if (const auto found=hierarchy_.indices.find(id);found!=hierarchy_.indices.end())
            activityRoots.push_back(found->second);
        detailActivityDirty_.clear();
        std::sort(activityRoots.begin(),activityRoots.end(),[&](auto a,auto b) { return hierarchy_.start[a]<hierarchy_.start[b]; });
        for (auto index:activityRoots) {propagateActive(index);propagateTooltipInput(index);}
        auto dirtyGeometry=[&](std::size_t index) {
            geometryStale_[index]=true; activityChecks_.insert(ids_[index]);
            aggregateDirty_.insert(hierarchy_.start[index]);
            if (active_[index]) { geometryPending_.insert(index); animatedDirty_=true; }
        };
        if (allGeometryDirty_) for (std::size_t index=0;index<objects.size();++index) dirtyGeometry(index);
        else for (auto id:dirtyGeometry_) if (const auto found=hierarchy_.indices.find(id);found!=hierarchy_.indices.end()) dirtyGeometry(found->second);
        dirtyGeometry_.clear(); allGeometryDirty_=false;
        refreshLocalBounds(objects);
        return true;
    }
    bool resolveOne(std::size_t index) {
        auto& stamp=stamps_[index]; auto parent=hierarchy_.parents[index];
        bool boundHover=false;
        const auto* binding=hoverDisplayNodes_[index]?bindingFor(ids_[index]):nullptr;
        if (binding && binding->frozenWorld) parent=SceneHierarchy::none;
        else if (binding && binding->mode==HoverDisplayMode::FollowHoveredObject && binding->source) {
            const auto target=hierarchy_.indices.find(binding->source);
            if (target!=hierarchy_.indices.end() && target->second!=index &&
                !(hierarchy_.start[index]<=hierarchy_.start[target->second] &&
                    hierarchy_.start[target->second]<hierarchy_.end[index])) {
                parent=target->second;
                boundHover=true;
                if ((!stamps_[parent].world || !active_[parent] || !active_[index]) && !resolvePath(parent)) return false;
            }
        }
        // The shell gates visibility but is a neutral transform envelope.
        // Each former top-level detail keeps its own viewport placement policy.
        if (!boundHover && parent==hierarchy_.detailRoot) parent=SceneHierarchy::none;
        const auto parentVersion=parent==SceneHierarchy::none?0:stamps_[parent].world;
        if (stamp.world && stamp.resolvedLocal==stamp.local && stamp.parent==parentVersion) return true;
        auto value=locals_[index];
        if (binding && binding->frozenWorld) {
            const auto& frozen=*binding->frozenWorld;
            value.x=frozen.x; value.y=frozen.y; value.scale=frozen.scale; value.rotation=frozen.rotation;
            value.position=frozen.position; value.behindDesktopIcons=frozen.behindDesktopIcons;
            value.monitorId=frozen.monitorId;
        }
        if (parent!=SceneHierarchy::none) {
            const auto& inherited=world_->at(ids_[parent]);
            if (boundHover) { value.x=inherited.x; value.y=inherited.y; }
            else {
                const auto offset=rotateScenePoint({value.x*inherited.scale,value.y*inherited.scale},inherited.rotation);
                value.x=inherited.x+offset.x; value.y=inherited.y+offset.y;
            }
            value.scale*=inherited.scale;
            value.rotation+=inherited.rotation;
            if (boundHover) value.position=inherited.position;
            value.behindDesktopIcons=inherited.behindDesktopIcons;
            value.monitorId=inherited.monitorId;
        }
        if (!validTransform(value)) return false;
        const auto previous=world_->at(ids_[index]);
        const bool moved=!stamp.world || previous.x!=value.x || previous.y!=value.y || previous.scale!=value.scale ||
            previous.rotation!=value.rotation ||
            previous.monitorId!=value.monitorId;
        const bool positionChanged=!stamp.world || previous.position!=value.position || previous.behindDesktopIcons!=value.behindDesktopIcons;
        if (moved || positionChanged) {
            writableWorld(); auto& result=world_->at(ids_[index]);
            result.x=value.x; result.y=value.y; result.scale=value.scale; result.rotation=value.rotation;
            result.position=value.position; result.behindDesktopIcons=value.behindDesktopIcons;
            result.monitorId=value.monitorId;
            displayNodes_.insert(index);
            if (index==detailActiveIndex_ && hierarchy_.detailBackdrop!=SceneHierarchy::none)
                displayNodes_.insert(hierarchy_.detailBackdrop);
            stamp.world=++transformSerial_;
            if (moved) { geometryStale_[index]=true; if (active_[index]) { geometryPending_.insert(index); boundsDirty_=true; } }
            if (active_[index]) { if (positionChanged) drawOrderDirty_=true; ++layoutRevision_; }
        }
        stamp.resolvedLocal=stamp.local; stamp.parent=parentVersion; return true;
    }
    bool resolvePath(std::size_t index) {
        std::vector<std::size_t> path;
        for (auto current=index;current!=SceneHierarchy::none;current=hierarchy_.parents[current]) path.push_back(current);
        for (auto it=path.rbegin();it!=path.rend();++it) if (!resolveOne(*it)) return false;
        return true;
    }
    void refreshActiveTraversal() {
        if (!activeTraversalDirty_) return;
        activeTraversal_.clear();
        for (std::size_t pos=0;pos<hierarchy_.traversal.size();) {
            const auto index=hierarchy_.traversal[pos];
            if (!active_[index]) { pos=hierarchy_.end[index]; continue; }
            activeTraversal_.push_back(index); ++pos;
        }
        activeTraversalDirty_=false;
    }
    void refreshOrder(std::span<const SceneObject> objects) {
        if (!drawOrderDirty_) return;
        refreshActiveTraversal(); drawOrder_=activeTraversal_;
        std::sort(drawOrder_.begin(),drawOrder_.end(),[&](auto a,auto b) {
            return scenePaintOrderKey(objects,hierarchy_,*world_,a)<scenePaintOrderKey(objects,hierarchy_,*world_,b);
        });
        drawOrderDirty_=false; visibleDirty_=true; ++orderRevision_;
    }
    static SubtreeBounds ownBounds(const SceneObject& object) {
        SubtreeBounds result;
        // An indicator bar's otherwise empty root is a logical owner. Its
        // stored size must not add invisible hit or selection area beside cells.
        const bool image=object.basic.image && object.componentEnabled(ComponentType::Image);
        const bool rectangle=object.basic.rectangle && object.componentEnabled(ComponentType::Rectangle);
        const bool text=object.basic.text && object.componentEnabled(ComponentType::Text);
        const bool feedbackOutline=object.basic.hoverFeedback && object.componentEnabled(ComponentType::HoverFeedback) &&
            object.basic.hoverFeedback->outlineEnabled;
        const bool baseOutline=object.basic.outline && object.componentEnabled(ComponentType::Outline) &&
            object.basic.outline->enabled;
        const bool outline=baseOutline || feedbackOutline;
        const auto outlinePercent=std::max(baseOutline?object.basic.outline->resolved.width:0.0,
            feedbackOutline?object.basic.hoverFeedback->outlineStyle.width:0.0);
        const auto addOutline=[&](const std::optional<BoundsRect>& bounds) {
            if (!bounds) return;
            const auto padding=relativeOutlineWidth(outlinePercent,bounds->width(),bounds->height());
            result.plain=unionBounds(result.plain,BoundsRect{bounds->left-padding,bounds->top-padding,
                bounds->right+padding,bounds->bottom+padding});
        };
        const bool bar=object.custom.indicatorBar && object.componentEnabled(ComponentType::IndicatorBar);
        if ((!rectangle || !object.basic.rectangle->fillViewport) &&
            (image || rectangle || text || (objectAcceptsPointer(object.object,PointerTarget::Any) && !bar)))
            result.plain=BoundsRect{-object.object.width/2,-object.object.height/2,object.object.width/2,object.object.height/2};
        if (image) {
            const auto width=object.basic.image->displayWidth(),height=object.basic.image->displayHeight();
            const BoundsRect imageBounds{-width/2,-height/2,width/2,height/2};
            result.plain=imageBounds;
            if (outline) addOutline(imageBounds);
        }
        if (rectangle && !object.basic.rectangle->fillViewport) {
            const auto& visual=*object.basic.rectangle;
            result.plain=unionBounds(result.plain,BoundsRect{-visual.width/2,-visual.height/2,
                visual.width/2,visual.height/2});
        }
        if (text) {
            const auto width=object.textWidth,height=object.textHeight;
            result.plain=unionBounds(result.plain,textPaintBounds(object,1,false).value_or(BoundsRect{-width/2,-height/2,width/2,height/2}));
        }
        if (const auto* group=object.slotGroup();group && object.componentEnabled(ComponentType::ObjectGroup) &&
            group->templateId && !group->cells.empty() && outline) {
            addOutline(objectGroupCellBounds(*group));
        }
        if (feedbackOutline)
            addOutline(hoverFeedbackRectangleOutlineBounds(object));
        return result;
    }
    SubtreeBounds boundsContribution(std::size_t index) const {
        if (hoverDisplayNodes_[index] && !active_[index]) return {};
        return transformBounds(localBounds_[index].bounds(),locals_[index]);
    }
    void propagateBounds(std::size_t index) {
        for (auto parent=hierarchy_.parents[index];parent!=SceneHierarchy::none;parent=hierarchy_.parents[index]) {
            if (!localBounds_[parent].set(siblingSlots_[index],boundsContribution(index))) break;
            ++aggregateUpdates_; index=parent;
        }
    }
    void refreshLocalBounds(std::span<const SceneObject> objects) {
        if (aggregateAllDirty_) for (auto index:hierarchy_.traversal) aggregateDirty_.insert(hierarchy_.start[index]);
        for (auto it=aggregateDirty_.rbegin();it!=aggregateDirty_.rend();++it) {
            const auto index=hierarchy_.traversal[*it];
            const auto& object=presentationObject(objects[index]);
            if (refreshGroupInputGeometry(index,objects[index])) {
                geometryStale_[index]=true;
                if (active_[index]) geometryPending_.insert(index);
                inputDirty_=renderOrderDirty_=true;
            }
            if (localBounds_[index].set(0,ownBounds(object))) ++aggregateUpdates_;
            // A changed local transform can change the parent's contribution
            // even when this node's own local rectangle stayed identical.
            propagateBounds(index);
        }
        aggregateDirty_.clear(); aggregateAllDirty_=false;
    }
    std::size_t placementRoot(std::size_t index) const {
        if (index==hierarchy_.detailBackdrop) return index;
        if (inActiveDetail(index)) return detailActiveIndex_;
        return hierarchy_.roots[index];
    }
    void refreshDisplay() {
        if (displayed_ && displayNodes_.empty()) return;
        if (!displayed_) displayed_=std::make_shared<TransformMap>(*world_);
        else if (!displayNodes_.empty() && displayed_.use_count()>1) displayed_=std::make_shared<TransformMap>(*displayed_);
        for (auto index:displayNodes_) {
            auto value=world_->at(ids_[index]);
            // Both legacy overlays used the desktop-front band. Keep authored
            // Position intact and compose the shared backdrop and its content there.
            if (detailPaintTier(hierarchy_,index)!=DetailPaintTier::Scene) {
                value.position=ObjectPosition::Desktop;
                value.behindDesktopIcons=false;
                if (index==hierarchy_.detailBackdrop && detailActiveIndex_!=SceneHierarchy::none)
                    value.monitorId=world_->at(ids_[detailActiveIndex_]).monitorId;
            }
            auto& previous=displayed_->at(ids_[index]);
            const bool moved=previous.x!=value.x || previous.y!=value.y || previous.scale!=value.scale || previous.monitorId!=value.monitorId;
            if (moved || previous.rotation!=value.rotation) dragSnapDisplayChanged(ids_[index]);
            previous=std::move(value);
            if (moved) {
                geometryStale_[index]=true;
                if (active_[index]) geometryPending_.insert(index);
                boundsDirty_=true;
            }
        }
        displayNodes_.clear();
    }
    void refreshImageVisibility(std::size_t index,const SceneObject& object,const Screen& screen,
        std::optional<Point> localSize) {
        const auto& image=object.basic.image;
        const auto fit=objectImageFit(object);
        const bool visible=image && object.componentEnabled(ComponentType::Image) &&
            (fit==ImageFit::Contain || imageVisualTransformed(*image)?
                imageVisualGeometry(object,displayed_->at(ids_[index]),screen,1,localSize,fit).has_value():
                geometry_[index].has_value());
        if (imageVisible_[index]==visible) return;
        imageVisible_[index]=visible;
        renderOrderDirty_=true;
    }
    void refreshGeometry(std::span<const SceneObject> objects,const ObjectGraph& graph,const Screen& screen) {
        if (!activeWorld(objects,graph)) return;
        refreshDisplay();
        if (!screen_ || *screen_!=screen) {
            screen_=screen; ++screenEpoch_; refreshActiveTraversal();
            geometryPending_.insert(activeTraversal_.begin(),activeTraversal_.end()); boundsDirty_=true;
        }
        bool changed=false;
        for (auto index:geometryPending_) if (active_[index] && (geometryStale_[index] || geometryEpoch_[index]!=screenEpoch_)) {
            const bool wasVisible=geometry_[index].has_value();
            const bool wasInputVisible=inputGeometry(index).has_value();
            const auto& object=presentationObject(objects[index]);
            const auto size=hoverFollowSize(objects,ids_[index]);
            const bool followsSize=size && size->first>0 && size->second>0;
            if (followsSize)
                geometry_[index]=geometry(displayed_->at(ids_[index]),size->first,size->second,screen);
            else geometry_[index]=objectGeometry(object,displayed_->at(ids_[index]),screen);
            if (const auto group=groupInputGeometry_.find(index);group!=groupInputGeometry_.end())
                group->second.projected=objectGroupCellGeometry(group->second.bounds,displayed_->at(ids_[index]),screen);
            if (wasVisible!=geometry_[index].has_value()) visibleDirty_=true;
            if (wasInputVisible!=inputGeometry(index).has_value()) inputDirty_=renderOrderDirty_=true;
            refreshImageVisibility(index,object,screen,followsSize?std::optional(Point{size->first,size->second}):std::nullopt);
            geometryStale_[index]=false; geometryEpoch_[index]=screenEpoch_; changed=true;
        }
        for (const auto id:dirtyImageVisuals_) {
            const auto found=hierarchy_.indices.find(id);
            if (found==hierarchy_.indices.end() || !active_[found->second] || geometryPending_.contains(found->second)) continue;
            const auto index=found->second;
            const auto size=hoverFollowSize(objects,id);
            refreshImageVisibility(index,presentationObject(objects[index]),screen,
                size && size->first>0 && size->second>0?std::optional(Point{size->first,size->second}):std::nullopt);
            const auto& image=objects[index].basic.image;
            // Linked and scaled Slot surfaces can enter or leave independently
            // of the source's unscaled paint visibility.
            if (image && image->animation && image->image && image->image->animated()) animatedDirty_=true;
        }
        dirtyImageVisuals_.clear();
        geometryPending_.clear();
        if (changed) { boundsDirty_=true; animatedDirty_=true; ++layoutRevision_; }
    }
    void refreshLists(std::span<const SceneObject> objects,const ObjectGraph& graph,const Screen& screen) {
        const auto slots=slotPresentation(objects,graph);
        refreshOrder(objects); bool changed=false;
        if (visibleDirty_) {
            visibleOrder_.clear();
            for (auto index:drawOrder_) if (geometry_[index] && outputVisible(index)) visibleOrder_.push_back(index);
            visibleDirty_=false; animatedDirty_=inputDirty_=renderOrderDirty_=true; changed=true;
        }
        if (renderOrderDirty_) {
            renderOrder_.clear();
            for (auto index:drawOrder_) if (outputVisible(index) && (geometry_[index] || imageVisible_[index] ||
                // Strict pointer coverage also visits a visible grid whose
                // stored visual rectangle is outside the viewport.
                (groupInputGeometry_.contains(index) && inputGeometry(index)) ||
                // A Slot's Item paint can reach the viewport independently of
                // the handle, including scaled content and linked surfaces.
                (objects[index].slot() && objects[index].componentEnabled(ComponentType::Slot)) ||
                (objects[index].basic.text && objects[index].componentEnabled(ComponentType::Text)) ||
                (objects[index].slotGroup() && objects[index].componentEnabled(ComponentType::ObjectGroup) &&
                    objects[index].basic.outline && objects[index].componentEnabled(ComponentType::Outline) &&
                    (objects[index].basic.outline->enabled || (objects[index].basic.hoverFeedback &&
                        objects[index].componentEnabled(ComponentType::HoverFeedback) && objects[index].basic.hoverFeedback->outlineEnabled))))) renderOrder_.push_back(index);
            renderOrderDirty_=false;
            ++orderRevision_;
        }
        if (animatedDirty_) {
            auto animated=[&](auto index) { const auto& v=objects[index].basic.image;
                return objects[index].componentEnabled(ComponentType::Image) && v && v->animation && v->image && v->image->animated(); };
            refreshActiveTraversal(); animatedActive_.clear(); animatedVisible_.clear(); animatedAliases_.clear();
            for (auto index:activeTraversal_) if (outputVisible(index) && animated(index)) animatedActive_.push_back(index);
            std::vector<bool> painted(objects.size());
            for (auto index:drawOrder_) if (outputVisible(index) && animated(index) &&
                !activeItemSlot(objects,graph,hierarchy_.indices,objects[index].id) && imageVisible_[index])
                painted[index]=true;
            for (auto index:drawOrder_) {
                const auto& slot=objects[index];
                if (!outputVisible(index) || !slot.slot() || !slot.componentEnabled(ComponentType::Slot)) continue;
                const auto alias=slots->sourceSlot(slot.id);
                const auto contentSlot=alias.value_or(slot.id);
                const auto item=activeSlotItem(objects,graph,hierarchy_.indices,contentSlot);
                if (!item) continue;
                const auto found=hierarchy_.indices.find(*item);
                if (found==hierarchy_.indices.end() || !outputVisible(found->second) || !animated(found->second)) continue;
                const auto& source=objects[found->second];
                auto display=displayed_->at(*item);
                const auto factor=slots->itemScale(slot.id);
                if (alias) display=linkedItemSurfaceDisplay(displayed_->at(slot.id),displayed_->at(contentSlot),display,factor);
                else display.scale*=factor;
                if (!imageVisualGeometry(source,display,screen,factor,{},objectImageFit(source))) continue;
                if (alias) animatedAliases_[found->second].slots.push_back(index);
                else painted[found->second]=true;
            }
            for (auto index:drawOrder_) {
                const auto aliases=animatedAliases_.find(index);
                if (aliases!=animatedAliases_.end()) aliases->second.direct=painted[index];
                if (painted[index] || aliases!=animatedAliases_.end()) animatedVisible_.push_back(index);
            }
            animatedDirty_=false; changed=true;
        }
        if (inputDirty_) {
            for (auto& list:inputOrder_) list.clear();
            for (auto index:drawOrder_) {
                // Slot content may be visible even when its handle is clipped.
                // Consumers still require a real handle or Item surface hit.
                const bool slot=objects[index].slot() && objects[index].componentEnabled(ComponentType::Slot);
                if ((!inputGeometry(index) && !slot) || !outputVisible(index)) continue;
                const auto owner=hierarchy_.interactionOwners[index];
                for (std::size_t purpose=0;purpose<static_cast<std::size_t>(PointerTarget::Count);++purpose)
                    if (objectAcceptsPointer(objects[owner].object,static_cast<PointerTarget>(purpose)))
                        inputOrder_[purpose].push_back(index);
            }
            inputDirty_=false;
            ++inputRevision_;
        }
        if (changed) ++listRevision_;
    }
    void dragSnapDisplayChanged(std::optional<ObjectId> id={}) noexcept {
        if (dragSnapMoving_ && (!id || !dragSnapMoving_->contains(*id))) ++dragSnapDisplayRevision_;
    }
    std::optional<std::set<ObjectId>> dragSnapMoving_;
    std::uint64_t dragSnapDisplayRevision_{};
    SceneHierarchy hierarchy_;
    DetailSceneDisplay detailScene_;
    std::size_t detailActiveIndex_{SceneHierarchy::none};
    std::set<ObjectId> detailActivityDirty_;
    std::vector<unsigned char> inputGroupFlags_;
    std::vector<SlotPaintRoles> slotPaintRoles_;
    SlotPresentationSystem::Projection slotPresentationProjection_;
    std::shared_ptr<const SlotPresentationView> slotPresentation_;
    std::uint64_t slotPresentationRevision_{},slotPresentationGraphRevision_{},slotPresentationProjectionChecks_{},slotPresentationRebuilds_{};
    std::size_t slotPresentationObjectCount_{};
    bool slotPresentationCheck_{true};
    std::shared_ptr<const PreviewRotations> previewRotations_;
    std::shared_ptr<const PreviewResizeObjects> previewResizeObjects_;
    std::shared_ptr<TransformMap> world_;
    std::shared_ptr<TransformMap> displayed_;
    std::vector<ObjectId> ids_;
    std::vector<Object> locals_;
    std::vector<TransformStamp> stamps_;
    std::vector<bool> active_,geometryStale_;
    std::vector<bool> hoverDisplayNodes_,tooltipInputExcluded_,tooltipTextKinds_;
    std::vector<std::size_t> indicatorBarIndices_;
    std::vector<HoverCallBinding> hoverBindings_;
    std::map<ObjectId,HoverCallBinding> hoverBindingIndex_;
    std::map<ObjectId,std::set<ObjectId>> hoverSourceReceivers_;
    std::map<ObjectId,std::array<ObjectId,2>> tooltipSources_;
    std::map<ObjectId,std::size_t> tooltipTargetOwners_;
    std::set<std::size_t> tooltipActivationDirty_;
    bool tooltipRuntimeEnabled_{true},tooltipDefinitionsDirty_{};
    std::map<ObjectId,SceneObject> hoverPresentationObjects_;
    std::set<ObjectId> hoverPresentationDependencies_;
    bool hoverPresentationDirty_{true};
    std::uint64_t hoverBindingRevision_{};
    std::vector<std::uint64_t> geometryEpoch_;
    std::vector<std::size_t> activeTraversal_,drawOrder_,loadOrder_,visibleOrder_,renderOrder_,animatedActive_,animatedVisible_;
    struct AnimatedAliases { bool direct{}; std::vector<std::size_t> slots; };
    std::map<std::size_t,AnimatedAliases> animatedAliases_;
    std::array<std::vector<std::size_t>,static_cast<std::size_t>(PointerTarget::Count)> inputOrder_;
    std::vector<std::optional<Geometry>> geometry_;
    ImageInputRasters imageInputRasters_;
    // Sparse derived state: only managed grids allocate an entry. Structure
    // rebuilds clear it; local layout edits refresh bounds, poses refresh projection.
    std::map<std::size_t,GroupInputGeometry> groupInputGeometry_;
    std::vector<bool> imageVisible_;
    std::vector<std::optional<PixelRect>> selectionBounds_,subtreeBounds_;
    std::vector<BoundsIndex> localBounds_;
    std::vector<std::size_t> siblingSlots_;
    std::set<std::size_t> aggregateDirty_,displayNodes_;
    double outlineWidth_{2};
    std::uint64_t aggregateUpdates_{};
    bool aggregateAllDirty_{};
    std::set<ObjectId> dirtyObjects_,dirtyGeometry_,dirtyImageVisuals_,activityChecks_;
    std::set<std::size_t> spatialRoots_,geometryPending_;
    std::optional<Screen> screen_;
    std::uint64_t graphRevision_{},layoutRevision_{},listRevision_{},transformSerial_{},screenEpoch_{1};
    std::uint64_t activityRevision_{},orderRevision_{},inputRevision_{};
    bool structureDirty_{true},hierarchyValid_{},allLocalDirty_{true},allGeometryDirty_{true};
    bool activeTraversalDirty_{true},drawOrderDirty_{true},loadOrderDirty_{true},visibleDirty_{true};
    bool animatedDirty_{true},inputDirty_{true},boundsDirty_{true};
    bool renderOrderDirty_{true};
};
}
