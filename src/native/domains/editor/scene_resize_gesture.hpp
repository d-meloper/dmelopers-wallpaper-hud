#pragma once

#include "resize_geometry.hpp"
#include "scene_transform_edit.hpp"
#include "native/domains/scene/drag_snap.hpp"

#include <array>
#include <cmath>
#include <span>

namespace hud {

struct SceneResizeTarget {
    ObjectId id{};
    bool sizeAllowed{true},resizeLinkedSlot{};
    const Object* presentedPose{};
    const Object* presentedParent{};
    bool centerManagedSlot{};
    bool keepSlotSize{};
};

namespace scene_resize_detail {

inline double dot(Point a,Point b) { return a.x*b.x+a.y*b.y; }

inline Point localPointerDelta(const Screen& screen,const Object& parent,Point pixels) {
    const auto pixelsPerUnit=screen.forMonitor(parent.monitorId).layoutFactor()*parent.scale;
    if (!std::isfinite(pixelsPerUnit) || pixelsPerUnit<=0) throw E_INVALIDARG;
    return unrotateScenePoint({pixels.x/pixelsPerUnit,-pixels.y/pixelsPerUnit},parent.rotation);
}

inline bool validFrame(const SceneResizeFrame& frame) {
    constexpr double tolerance=1e-9;
    return std::isfinite(frame.center.x) && std::isfinite(frame.center.y) &&
        resize_geometry::valid({frame.width,frame.height}) &&
        std::abs(dot(frame.xAxis,frame.xAxis)-1)<=tolerance &&
        std::abs(dot(frame.yAxis,frame.yAxis)-1)<=tolerance &&
        std::abs(dot(frame.xAxis,frame.yAxis))<=tolerance;
}

struct AxisSize {
    bool width{};
    double initial{},pixelsPerUnit{},otherAxisPixels{};

    double extent() const { return initial*pixelsPerUnit+otherAxisPixels; }
    double minimumFactor() const { return (pixelsPerUnit+otherAxisPixels)/extent(); }
    bool valid() const {
        return initial>=1 && std::isfinite(pixelsPerUnit) && pixelsPerUnit>0 &&
            std::isfinite(extent()) && extent()>0;
    }
};

struct Target {
    ObjectId id{};
    Point center;
    Point authoredCenter;
    SceneObjectSize size;
    std::array<AxisSize,2> axes;
    bool resizeLinkedSlot{},keepSlotSize{};
    std::optional<Object> presentedParent;
};

inline AxisSize axisSize(const SceneResizeFrame& frame,bool horizontal,SceneObjectSize size,double angle,double pixelsPerUnit) {
    if (!frame.aggregate) {
        const auto initial=horizontal?size.first:size.second;
        return {horizontal,initial,(horizontal?frame.width:frame.height)/initial,0};
    }
    const auto axis=horizontal?frame.xAxis:frame.yAxis;
    const auto widthAlignment=std::abs(dot(axis,unrotateScenePoint({1,0},angle)));
    const auto heightAlignment=std::abs(dot(axis,unrotateScenePoint({0,1},angle)));
    constexpr double alignmentTolerance=1e-9;
    const bool width=std::abs(widthAlignment-heightAlignment)<=alignmentTolerance?horizontal:widthAlignment>heightAlignment;
    if (width) return {true,size.first,pixelsPerUnit*widthAlignment,pixelsPerUnit*heightAlignment*size.second};
    return {false,size.second,pixelsPerUnit*heightAlignment,pixelsPerUnit*widthAlignment*size.first};
}

inline bool resizeMovesAncestor(const SceneSnapshot& scene,const ObjectGraph& graph,ObjectId child,bool width,bool keepSlotSize) {
    bool widthChanges=width,heightChanges=!width;
    const auto resized=child;
    const auto find=[&](ObjectId id) { return scene.object(id); };
    for (auto parent=graph.parent(child);parent;parent=graph.parent(child)) {
        const auto* object=scene.object(*parent);
        if (!object) return true;
        const auto* slotLink=activeSlotItemSizeLink(scene,graph,*parent);
        if (slotLink && slotLink->sizeEnabled && slotLink->itemId==child && !(keepSlotSize && child==resized)) {
            widthChanges=heightChanges=true;
        } else {
            const auto* sizeLink=activeChildSizeBinding(*object);
            if (!sizeLink || sizeLink->childId!=child) return false;
            widthChanges&=sizeLink->widthEnabled;
            heightChanges&=sizeLink->heightEnabled;
            if (!widthChanges && !heightChanges) return false;
            if (((widthChanges && object->transform.resizePivotX!=ResizePivotX::Center) ||
                (heightChanges && object->transform.resizePivotY!=ResizePivotY::Center)) &&
                !objectGroupOwnsChild(graph,*parent,find)) return true;
        }
        child=*parent;
    }
    return false;
}

} // namespace scene_resize_detail

struct SceneResizeBasis {
    SceneResizeFrame frame;
    SceneResizeAvailability availability;
    std::set<ObjectId> selection;
    TransformMap world;
    std::vector<scene_resize_detail::Target> targets;
    bool centered{};
};

inline std::optional<SceneResizeBasis> makeSceneResizeBasis(const SceneSnapshot& scene,const ObjectGraph& graph,
    const Screen& screen,const TransformMap& displayed,const SceneResizeFrame& frame,std::span<const SceneResizeTarget> selection) {
    using namespace scene_resize_detail;
    if (selection.empty() || !validFrame(frame)) return {};
    std::set<ObjectId> ids;
    for (const auto& target:selection) if (!ids.insert(target.id).second || !scene.object(target.id)) return {};
    SceneResizeBasis basis{frame,{true,true,true}};
    for (const auto id:ids) {
        auto parent=graph.parent(id);
        while (parent && !ids.contains(*parent)) parent=graph.parent(*parent);
        if (!parent) basis.selection.insert(id);
    }
    if (basis.selection.empty() || (!frame.aggregate && basis.selection.size()!=1)) return {};
    const std::vector<ObjectId> roots(basis.selection.begin(),basis.selection.end());
    auto world=readSceneTransformPaths(scene,graph,roots);
    if (!world) return {};
    basis.world=std::move(*world);
    basis.targets.reserve(basis.selection.size());
    for (const auto& target:selection) {
        if (!basis.selection.contains(target.id)) continue;
        const auto& object=*scene.object(target.id);
        const auto& pose=basis.world.at(target.id);
        const auto found=displayed.find(target.id);
        const auto* shown=target.presentedPose?target.presentedPose:found!=displayed.end()?&found->second:nullptr;
        if (!shown) return {};
        const auto viewport=screen.forMonitor(pose.monitorId);
        const auto displayViewport=screen.forMonitor(shown->monitorId);
        const auto pixelsPerUnit=displayViewport.layoutFactor()*shown->scale;
        const auto center=displayViewport.toPixels({shown->x,shown->y});
        const auto authoredCenter=viewport.toPixels({pose.x,pose.y});
        if (!pose.active || !validTransform(pose) || !std::isfinite(pixelsPerUnit) || pixelsPerUnit<=0 ||
            !std::isfinite(center.x) || !std::isfinite(center.y) ||
            !std::isfinite(authoredCenter.x) || !std::isfinite(authoredCenter.y)) return {};
        const auto size=savedObjectSize(object);
        const auto horizontal=axisSize(frame,true,size,pose.rotation,pixelsPerUnit);
        const auto vertical=axisSize(frame,false,size,pose.rotation,pixelsPerUnit);
        const auto restrictions=sceneTransformRestrictions(scene,graph,object);
        const bool driveSlot=target.resizeLinkedSlot && restrictions.linkedSlotSize &&
            sceneTransformCanDriveLinkedSlot(scene,graph,object);
        const bool item=object.custom.item && object.componentEnabled(ComponentType::Item);
        const bool centered=!frame.aggregate && (item || (target.centerManagedSlot && restrictions.managedCell));
        basis.centered|=centered;
        const bool placeable=!restrictions.reason(ProjectProperty::X) && !restrictions.reason(ProjectProperty::Y);
        const bool fixedToViewport=object.basic.rectangle && object.basic.rectangle->fillViewport &&
            object.componentEnabled(ComponentType::Rectangle);
        const bool inheritedFrame=frame.aggregate && !driveSlot &&
            (!object.basic.image || !object.componentEnabled(ComponentType::Image)) &&
            std::ranges::any_of(graph.children(target.id),[&](ObjectId child) {
                const auto at=displayed.find(child);
                return at!=displayed.end() && at->second.active;
            });
        const bool canPlaceSize=target.sizeAllowed && (placeable || centered) && !fixedToViewport && !inheritedFrame;
        const bool widthEditable=canPlaceSize && !restrictions.reason(ProjectProperty::Width,driveSlot) &&
            !resizeMovesAncestor(scene,graph,target.id,true,target.keepSlotSize);
        const bool heightEditable=canPlaceSize && !restrictions.reason(ProjectProperty::Height,driveSlot) &&
            !resizeMovesAncestor(scene,graph,target.id,false,target.keepSlotSize);
        // Corners use the same dimensions as ObjectEditor's Size. The entire
        // selection must allow both axes for the ratio to remain meaningful.
        basis.availability.corners&=widthEditable && heightEditable;
        basis.availability.horizontal&=horizontal.valid() && (horizontal.width?widthEditable:heightEditable);
        basis.availability.vertical&=vertical.valid() && (vertical.width?widthEditable:heightEditable);
        basis.targets.push_back({target.id,center,authoredCenter,size,{horizontal,vertical},driveSlot,target.keepSlotSize,
            target.presentedParent?std::optional(*target.presentedParent):std::nullopt});
    }
    return basis;
}

inline SceneTransformEditPlan planSceneResizeGesture(const SceneSnapshot& scene,const ObjectGraph& graph,
    const Screen& screen,const SceneResizeBasis& basis,SceneResizeHandle handle,Point pointerDelta) {
    using namespace scene_resize_detail;
    if (!basis.availability.allows(handle)) throw E_ACCESSDENIED;
    if (!std::isfinite(pointerDelta.x) || !std::isfinite(pointerDelta.y)) throw E_INVALIDARG;
    const auto& frame=basis.frame;
    const auto activePoint=sceneResizeHandlePoint(frame,handle);
    const auto anchor=sceneResizeHandlePoint(frame,{-handle.x,-handle.y});
    const auto* monitor=screen.monitorAt(activePoint);
    if (!monitor) monitor=screen.monitorAt(frame.center);
    const double minimumPixels=16*(monitor?monitor->dpi/96.0:screen.factor());
    if (!std::isfinite(minimumPixels) || minimumPixels<=0) throw E_INVALIDARG;
    const bool corner=handle.corner();
    const bool horizontal=handle.x!=0;
    const auto axis=horizontal?frame.xAxis:frame.yAxis;
    const auto axisIndex=horizontal?0u:1u;
    const auto extent=horizontal?frame.width:frame.height;
    const int direction=horizontal?handle.x:handle.y;
    const auto minimumExtent=std::min(minimumPixels,extent);
    double minimumFactor=minimumExtent/extent;
    double deltaFactor;
    if (corner) {
        minimumFactor=std::max(minimumFactor,std::min(minimumPixels,frame.height)/frame.height);
        if (!frame.aggregate) {
            const auto& size=basis.targets.front().size;
            const auto axisMinimum=[&](double extent,double dimension) {
                const auto minimumDimension=std::min(dimension,std::ceil(std::min(minimumPixels,extent)/extent*dimension));
                return minimumDimension/dimension;
            };
            minimumFactor=std::max({minimumFactor,axisMinimum(frame.width,size.first),axisMinimum(frame.height,size.second)});
        }
        const auto diagonal=std::hypot(frame.width,frame.height);
        const Point diagonalUnit{(activePoint.x-anchor.x)/diagonal,(activePoint.y-anchor.y)/diagonal};
        deltaFactor=dot(pointerDelta,diagonalUnit)/diagonal;
    } else {
        deltaFactor=direction*dot(pointerDelta,axis)/extent;
        if (frame.aggregate) for (const auto& target:basis.targets)
            minimumFactor=std::max(minimumFactor,target.axes[axisIndex].minimumFactor());
    }
    const auto factor=std::max(1+deltaFactor*(basis.centered?2:1),minimumFactor);
    if (!std::isfinite(factor) || factor<=0) throw E_INVALIDARG;
    if (factor==1) return {};

    SceneTransformEditRequest request;
    auto& anchored=request.anchored.emplace();
    for (const auto& target:basis.targets) {
        auto desired=basis.world.at(target.id);
        const auto viewport=screen.forMonitor(desired.monitorId);
        Point offset{};
        SceneAnchoredTransformEdit edit;
        edit.resizeLinkedSlot=target.resizeLinkedSlot;
        edit.keepSlotSize=target.keepSlotSize;
        edit.stretchItemImage=!corner;
        if (corner) {
            edit.size=resize_geometry::scaledSize(target.size,target.size,factor);
            if (!edit.size) throw E_INVALIDARG;
            if (!frame.aggregate) {
                // The accepted dimensions are whole local units. Compensate
                // by the rounded change to keep the opposite corner fixed.
                const auto dx=handle.x*(edit.size->first-target.size.first)*target.axes[0].pixelsPerUnit/2;
                const auto dy=handle.y*(edit.size->second-target.size.second)*target.axes[1].pixelsPerUnit/2;
                offset={frame.xAxis.x*dx+frame.yAxis.x*dy,frame.xAxis.y*dx+frame.yAxis.y*dy};
            } else {
                offset={(target.center.x-anchor.x)*(factor-1),(target.center.y-anchor.y)*(factor-1)};
            }
        } else {
            const auto& sizing=target.axes[axisIndex];
            // Scale the projected span of each rotated rectangle. The local
            // dimension nearest the drag axis accounts for that span change.
            const auto requestedSize=sizing.initial+(factor-1)*sizing.extent()/sizing.pixelsPerUnit;
            if (!std::isfinite(requestedSize)) throw E_INVALIDARG;
            const auto minimumSize=frame.aggregate?1.0:std::min(sizing.initial,std::ceil(minimumExtent/sizing.pixelsPerUnit));
            const auto size=std::max(minimumSize,wholeObjectSize(requestedSize));
            if (!std::isfinite(size) || size<1) throw E_INVALIDARG;
            auto dimensions=target.size;
            (sizing.width?dimensions.first:dimensions.second)=size;
            edit.size=dimensions;
            const auto shift=frame.aggregate?
                dot({target.center.x-anchor.x,target.center.y-anchor.y},axis)*(factor-1):
                direction*(size-sizing.initial)*sizing.pixelsPerUnit/2;
            offset={axis.x*shift,axis.y*shift};
        }
        const auto parent=graph.parent(target.id);
        if (basis.centered || target.presentedParent) {
            const auto& before=scene.object(target.id)->transform;
            if (basis.centered) edit.localCentre={before.x,before.y};
            else {
                const auto delta=localPointerDelta(screen,*target.presentedParent,offset);
                edit.localCentre={wholeObjectUnit(before.x+delta.x),wholeObjectUnit(before.y+delta.y)};
            }
        } else {
            const auto worldCenter=viewport.toLogical({target.authoredCenter.x+offset.x,target.authoredCenter.y+offset.y});
            desired.x=worldCenter.x;
            desired.y=worldCenter.y;
            const auto local=parent?relativeTransform(std::move(desired),basis.world.at(*parent)):std::move(desired);
            edit.localCentre={wholeObjectUnit(local.x),wholeObjectUnit(local.y)};
        }
        anchored.emplace(target.id,std::move(edit));
    }
    return planSceneTransformEdit(scene,graph,basis.selection,request);
}

struct SceneSlotItemMovePresentation {
    Point itemCentre;
    SceneResizeFrame slotFrame;
    bool operator==(const SceneSlotItemMovePresentation& other) const {
        return itemCentre.x==other.itemCentre.x && itemCentre.y==other.itemCentre.y && slotFrame==other.slotFrame;
    }
};

struct SceneSlotItemMoveBasis {
    ObjectId slot{},item{};
    Object presentedSlot;
    std::optional<SceneSlotItemMovePresentation> presentation;
    bool operator==(const SceneSlotItemMoveBasis&) const = default;
};

inline std::optional<SceneSlotItemMoveBasis> makeSceneSlotItemMoveBasis(const SceneSnapshot& scene,
    const ObjectGraph& graph,ObjectId item,const Object& presentedSlot,
    std::optional<SceneSlotItemMovePresentation> presentation={}) {
    const auto slot=sceneSlotForItem(scene,graph,item);
    if (!slot || !validTransform(presentedSlot)) return {};
    const auto restrictions=sceneTransformRestrictions(scene,graph,*scene.object(item));
    if (restrictions.reason(ProjectProperty::X) || restrictions.reason(ProjectProperty::Y)) return {};
    return SceneSlotItemMoveBasis{*slot,item,presentedSlot,std::move(presentation)};
}

namespace scene_resize_detail {
// Intersect each screen axis with the oriented Slot body through its centre.
// An enclosing AABB would draw outside a narrow Slot at a diagonal angle.
inline BoundsRect slotItemSnapBounds(const SceneResizeFrame& slot) {
    if (!validFrame(slot)) return {};
    const auto halfCrossSection=[&](Point direction) {
        const auto width=std::abs(dot(direction,slot.xAxis));
        const auto height=std::abs(dot(direction,slot.yAxis));
        const auto infinity=std::numeric_limits<double>::infinity();
        return std::min(width>0?slot.width/(2*width):infinity,height>0?slot.height/(2*height):infinity);
    };
    const auto width=halfCrossSection({1,0}),height=halfCrossSection({0,1});
    return {slot.center.x-width,slot.center.y-height,slot.center.x+width,slot.center.y+height};
}

inline Point slotItemDeltaInPixels(const Screen& viewport,const Object& slot,Point local) {
    const auto rotated=rotateScenePoint(local,slot.rotation);
    const auto factor=slot.scale*viewport.layoutFactor();
    return {rotated.x*factor,-rotated.y*factor};
}
}

inline SceneTransformEditPlan planSceneSlotItemMoveGesture(const SceneSnapshot& scene,const ObjectGraph& graph,
    const Screen& screen,const SceneSlotItemMoveBasis& basis,Point pointerDelta,bool shiftDown=false,
    DragSnapResult* actualSnap=nullptr) {
    if (actualSnap) *actualSnap={};
    const auto current=makeSceneSlotItemMoveBasis(scene,graph,basis.item,basis.presentedSlot);
    if (!current || current->slot!=basis.slot) throw E_ACCESSDENIED;
    const auto& slot=*scene.object(basis.slot);
    const auto& item=*scene.object(basis.item);
    auto ratios=sceneSlotItemPosition(slot,item);
    DragSnapResult snap;
    if (shiftDown && basis.presentation && scene_resize_detail::validFrame(basis.presentation->slotFrame)) {
        const auto& displayed=*basis.presentation;
        const auto viewport=screen.forMonitor(basis.presentedSlot.monitorId);
        const Point raw{displayed.itemCentre.x+pointerDelta.x,displayed.itemCentre.y+pointerDelta.y};
        snap=slotCentreDragSnap(raw,displayed.slotFrame.center,scene_resize_detail::slotItemSnapBounds(displayed.slotFrame),viewport);
        if (snap.x || snap.y) {
            // Ratios can keep finer precision than the whole units used for
            // display. Remove that difference only along a snapping screen axis.
            const auto fraction=scene_resize_detail::slotItemDeltaInPixels(viewport,basis.presentedSlot,
                {ratios.x*slot.transform.width-item.transform.x,ratios.y*slot.transform.height-item.transform.y});
            if (snap.x) pointerDelta.x+=snap.offset.x-fraction.x;
            if (snap.y) pointerDelta.y+=snap.offset.y-fraction.y;
        }
    }
    const auto delta=scene_resize_detail::localPointerDelta(screen,basis.presentedSlot,pointerDelta);
    ratios.x+=delta.x/slot.transform.width;
    ratios.y+=delta.y/slot.transform.height;
    SceneTransformEditRequest request;
    request.slotPositionRatios=ratios;
    auto plan=planSceneTransformEdit(scene,graph,{basis.item},request);
    if (actualSnap && (snap.x || snap.y)) {
        const auto changed=std::ranges::find(plan.objects,basis.item,&SavedObject::id);
        const auto& actual=changed==plan.objects.end()?item.transform:changed->transform;
        const auto viewport=screen.forMonitor(basis.presentedSlot.monitorId);
        const auto pixels=scene_resize_detail::slotItemDeltaInPixels(viewport,basis.presentedSlot,
            {actual.x-item.transform.x,actual.y-item.transform.y});
        const auto& start=basis.presentation->itemCentre;
        // A one-axis snap can be represented visually even when integer local
        // coordinates cannot put the centre exactly through the stripe.
        const auto tolerance=0.00001+(snap.x && snap.y?0:viewport.factor()/2);
        *actualSnap=constrainDragSnap(std::move(snap),{start.x+pixels.x,start.y+pixels.y},tolerance);
    }
    return plan;
}

} // namespace hud
